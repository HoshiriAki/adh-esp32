#include "cellular_https.h"
#include "modem_tcp.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include "esp_crt_bundle.h"
#include "esp_timer.h"
#include "mbedtls/ctr_drbg.h"
#include "mbedtls/entropy.h"
#include "mbedtls/net_sockets.h"
#include "mbedtls/ssl.h"

enum {
    TOTAL_TIMEOUT_MS = 25000,
    CONNECT_TIMEOUT_MS = 12000,
    MODEM_IO_CHUNK = 512,
    MAX_RESPONSE_HEADER_BYTES = 8192,
    MAX_REQUEST_BODY_BYTES = 4096,
};

typedef struct {
    char hostname[254];
    const char *authority;
    const char *path;
    uint16_t port;
    int authority_length;
} https_target_t;

typedef struct {
    int64_t deadline_us;
    mbedtls_ssl_context *ssl;
    unsigned char data[MODEM_IO_CHUNK];
    size_t position;
    size_t length;
    bool clean_eof;
} tls_stream_t;

static bool parse_number(const char *input, unsigned base, size_t *result)
{
    if (!*input) return false;
    size_t value = 0;
    for (; *input; ++input) {
        unsigned digit;
        if (*input >= '0' && *input <= '9') digit = (unsigned)(*input - '0');
        else if (*input >= 'a' && *input <= 'f') digit = (unsigned)(*input - 'a' + 10);
        else if (*input >= 'A' && *input <= 'F') digit = (unsigned)(*input - 'A' + 10);
        else return false;
        if (digit >= base || value > (SIZE_MAX - digit) / base) return false;
        value = value * base + digit;
    }
    *result = value;
    return true;
}

static bool parse_target(const char *url, https_target_t *target)
{
    if (strncmp(url, "https://", 8) != 0) return false;
    const char *authority = url + 8;
    const char *path = strchr(authority, '/');
    const char *end = path ? path : authority + strlen(authority);
    const char *colon = memchr(authority, ':', (size_t)(end - authority));
    const char *host_end = colon ? colon : end;
    size_t host_length = (size_t)(host_end - authority);
    if (!host_length || host_length >= sizeof target->hostname) return false;
    for (const char *p = authority; p < host_end; ++p) {
        char ch = *p;
        if (!((ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') ||
              (ch >= '0' && ch <= '9') || ch == '.' || ch == '-')) return false;
    }
    size_t port = 443;
    if (colon) {
        size_t length = (size_t)(end - colon - 1);
        char port_text[6];
        if (!length || length >= sizeof port_text) return false;
        memcpy(port_text, colon + 1, length);
        port_text[length] = '\0';
        if (!parse_number(port_text, 10, &port) || port == 0 || port > UINT16_MAX) return false;
    }
    if (path) {
        for (const unsigned char *p = (const unsigned char *)path; *p; ++p) {
            if (*p <= 32 || *p >= 127 || *p == '#') return false;
        }
    }
    memcpy(target->hostname, authority, host_length);
    target->hostname[host_length] = '\0';
    target->authority = authority;
    target->authority_length = (int)(end - authority);
    target->path = path ? path : "/";
    target->port = (uint16_t)port;
    return true;
}

static unsigned remaining_ms(const tls_stream_t *stream)
{
    int64_t left = stream->deadline_us - esp_timer_get_time();
    return left > 0 ? (unsigned)((left + 999) / 1000) : 0;
}

static int send_tls(void *context, const unsigned char *bytes, size_t length)
{
    if (!length) return 0;
    unsigned timeout = remaining_ms(context);
    if (!timeout) return MBEDTLS_ERR_SSL_TIMEOUT;
    if (length > MODEM_IO_CHUNK) length = MODEM_IO_CHUNK;
    int sent = modem_tcp_send(bytes, length, timeout);
    if (sent > 0 && (size_t)sent <= length) return sent;
    return sent == -2 ? MBEDTLS_ERR_SSL_TIMEOUT : MBEDTLS_ERR_NET_SEND_FAILED;
}

static int receive_tls(void *context, unsigned char *bytes, size_t length)
{
    if (!length) return 0;
    unsigned timeout = remaining_ms(context);
    if (!timeout) return MBEDTLS_ERR_SSL_TIMEOUT;
    if (length > MODEM_IO_CHUNK) length = MODEM_IO_CHUNK;
    int received = modem_tcp_receive(bytes, length, timeout);
    if (received >= 0 && (size_t)received <= length) return received;
    return received == -2 ? MBEDTLS_ERR_SSL_TIMEOUT : MBEDTLS_ERR_NET_RECV_FAILED;
}

static bool retry_tls(int value)
{
    return value == MBEDTLS_ERR_SSL_WANT_READ || value == MBEDTLS_ERR_SSL_WANT_WRITE;
}

static esp_err_t tls_error(int value)
{
    return value == MBEDTLS_ERR_SSL_TIMEOUT ? ESP_ERR_TIMEOUT : ESP_ERR_INVALID_RESPONSE;
}

static esp_err_t write_all(tls_stream_t *stream, const char *data, size_t length)
{
    while (length) {
        if (!remaining_ms(stream)) return ESP_ERR_TIMEOUT;
        int written = mbedtls_ssl_write(stream->ssl, (const unsigned char *)data, length);
        if (retry_tls(written)) continue;
        if (written <= 0) return tls_error(written);
        data += written;
        length -= (size_t)written;
    }
    return ESP_OK;
}

static esp_err_t fill_stream(tls_stream_t *stream)
{
    if (stream->position < stream->length || stream->clean_eof) return ESP_OK;
    int count;
    do {
        if (!remaining_ms(stream)) return ESP_ERR_TIMEOUT;
        count = mbedtls_ssl_read(stream->ssl, stream->data, sizeof stream->data);
    } while (retry_tls(count));
    if (count == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY) {
        stream->clean_eof = true;
        return ESP_OK;
    }
    // A TCP EOF without TLS close_notify cannot delimit an unauthenticated body length.
    if (count <= 0) return tls_error(count);
    stream->position = 0;
    stream->length = (size_t)count;
    return ESP_OK;
}

static esp_err_t read_byte(tls_stream_t *stream, unsigned char *result)
{
    esp_err_t error = fill_stream(stream);
    if (error != ESP_OK) return error;
    if (stream->clean_eof) return ESP_ERR_INVALID_RESPONSE;
    *result = stream->data[stream->position++];
    return ESP_OK;
}

static esp_err_t read_line(tls_stream_t *stream, char *line, size_t capacity, size_t *budget)
{
    size_t used = 0;
    while (*budget) {
        unsigned char byte;
        esp_err_t error = read_byte(stream, &byte);
        if (error != ESP_OK) return error;
        --*budget;
        if (byte == '\r') {
            if (!*budget) return ESP_ERR_INVALID_SIZE;
            error = read_byte(stream, &byte);
            if (error != ESP_OK) return error;
            --*budget;
            if (byte != '\n') return ESP_ERR_INVALID_RESPONSE;
            line[used] = '\0';
            return ESP_OK;
        }
        if ((byte < 32 && byte != '\t') || byte == 127) return ESP_ERR_INVALID_RESPONSE;
        if (used + 1 >= capacity) return ESP_ERR_INVALID_SIZE;
        line[used++] = (char)byte;
    }
    return ESP_ERR_INVALID_SIZE;
}

static esp_err_t read_body_bytes(tls_stream_t *stream, char *response, size_t length)
{
    while (length) {
        esp_err_t error = fill_stream(stream);
        if (error != ESP_OK) return error;
        if (stream->clean_eof) return ESP_ERR_INVALID_RESPONSE;
        size_t chunk = stream->length - stream->position;
        if (chunk > length) chunk = length;
        const unsigned char *bytes = stream->data + stream->position;
        if (memchr(bytes, 0, chunk)) return ESP_ERR_INVALID_RESPONSE;
        memcpy(response, bytes, chunk);
        stream->position += chunk;
        response += chunk;
        length -= chunk;
    }
    return ESP_OK;
}

static esp_err_t read_chunked(tls_stream_t *stream, char *response, size_t capacity, size_t budget)
{
    size_t used = 0;
    char line[1024];
    for (;;) {
        esp_err_t error = read_line(stream, line, sizeof line, &budget);
        if (error != ESP_OK) return error;
        char *extension = strchr(line, ';');
        if (extension) *extension = '\0';
        size_t length;
        if (!parse_number(line, 16, &length)) return ESP_ERR_INVALID_RESPONSE;
        if (length >= capacity - used) return ESP_ERR_INVALID_SIZE;
        if (!length) {
            do {
                error = read_line(stream, line, sizeof line, &budget);
                if (error != ESP_OK) return error;
            } while (*line);
            response[used] = '\0';
            return ESP_OK;
        }
        error = read_body_bytes(stream, response + used, length);
        if (error != ESP_OK) return error;
        used += length;
        char crlf[1];
        error = read_line(stream, crlf, sizeof crlf, &budget);
        if (error != ESP_OK) return error;
    }
}

static bool valid_field_name(const char *name)
{
    if (!*name) return false;
    for (; *name; ++name) {
        char c = *name;
        if (!(c >= '0' && c <= '9') && !(c >= 'A' && c <= 'Z') &&
            !(c >= 'a' && c <= 'z') && !strchr("!#$%&'*+-.^_`|~", c)) return false;
    }
    return true;
}

static esp_err_t read_http_response(tls_stream_t *stream, char *response, size_t capacity, int *status)
{
    char line[1024];
    size_t budget = MAX_RESPONSE_HEADER_BYTES;
    esp_err_t error = read_line(stream, line, sizeof line, &budget);
    if (error != ESP_OK) return error;
    if ((strncmp(line, "HTTP/1.1 ", 9) != 0 && strncmp(line, "HTTP/1.0 ", 9) != 0) ||
        strlen(line) < 12 || line[9] < '2' || line[9] > '5' || line[10] < '0' || line[10] > '9' ||
        line[11] < '0' || line[11] > '9' || (line[12] && line[12] != ' ')) return ESP_ERR_INVALID_RESPONSE;
    int code = (line[9] - '0') * 100 + (line[10] - '0') * 10 + (line[11] - '0');

    bool has_length = false, chunked = false;
    size_t length = 0;
    for (;;) {
        error = read_line(stream, line, sizeof line, &budget);
        if (error != ESP_OK) return error;
        if (!*line) break;
        char *value = strchr(line, ':');
        if (!value) return ESP_ERR_INVALID_RESPONSE;
        *value++ = '\0';
        if (!valid_field_name(line)) return ESP_ERR_INVALID_RESPONSE;
        while (*value == ' ' || *value == '\t') ++value;
        char *end = value + strlen(value);
        while (end > value && (end[-1] == ' ' || end[-1] == '\t')) *--end = '\0';
        if (strcasecmp(line, "Content-Length") == 0) {
            if (has_length || !parse_number(value, 10, &length)) return ESP_ERR_INVALID_RESPONSE;
            has_length = true;
        } else if (strcasecmp(line, "Transfer-Encoding") == 0) {
            if (chunked || strcasecmp(value, "chunked") != 0) return ESP_ERR_INVALID_RESPONSE;
            chunked = true;
        }
    }
    if (chunked && has_length) return ESP_ERR_INVALID_RESPONSE;
    if (code == 204 || code == 304) {
        response[0] = '\0';
    } else if (chunked) {
        error = read_chunked(stream, response, capacity, budget);
    } else if (has_length) {
        if (length >= capacity) return ESP_ERR_INVALID_SIZE;
        error = read_body_bytes(stream, response, length);
        if (error == ESP_OK) response[length] = '\0';
    } else {
        size_t used = 0;
        while ((error = fill_stream(stream)) == ESP_OK && !stream->clean_eof) {
            size_t count = stream->length - stream->position;
            if (count >= capacity - used) return ESP_ERR_INVALID_SIZE;
            error = read_body_bytes(stream, response + used, count);
            if (error != ESP_OK) break;
            used += count;
        }
        if (error == ESP_OK) response[used] = '\0';
    }
    if (error == ESP_OK) *status = code;
    return error;
}

esp_err_t cellular_https_post(const char *url, const char *json, const char *authorization,
                              char *response, size_t capacity, int *status)
{
    if (!url || !json || !response || !capacity || !status) return ESP_ERR_INVALID_ARG;
    response[0] = '\0';
    *status = 0;
#ifndef MBEDTLS_HAVE_TIME_DATE
    // The fallback may only send credentials with certificate dates checked.
    return ESP_ERR_NOT_SUPPORTED;
#endif
    https_target_t target;
    if (!parse_target(url, &target)) return ESP_ERR_INVALID_ARG;
    bool has_authorization = authorization && *authorization;
    if (has_authorization) {
        for (const unsigned char *p = (const unsigned char *)authorization; *p; ++p) {
            if (*p < 32 || *p >= 127) return ESP_ERR_INVALID_ARG;
        }
    }
    size_t length = strnlen(json, MAX_REQUEST_BODY_BYTES + 1);
    if (length > MAX_REQUEST_BODY_BYTES) return ESP_ERR_INVALID_SIZE;
    char headers[1024];
    int header_size = snprintf(headers, sizeof headers,
        "POST %s HTTP/1.1\r\nHost: %.*s\r\n"
        "Content-Type: application/json\r\nContent-Length: %zu\r\nConnection: close\r\n%s%s%s\r\n",
        target.path, target.authority_length, target.authority, length,
        has_authorization ? "Authorization: " : "", has_authorization ? authorization : "",
        has_authorization ? "\r\n" : "");
    if (header_size < 0 || (size_t)header_size >= sizeof headers) return ESP_ERR_INVALID_SIZE;

    mbedtls_ssl_context ssl;
    mbedtls_ssl_config config;
    mbedtls_entropy_context entropy;
    mbedtls_ctr_drbg_context rng;
    mbedtls_ssl_init(&ssl);
    mbedtls_ssl_config_init(&config);
    mbedtls_entropy_init(&entropy);
    mbedtls_ctr_drbg_init(&rng);
    tls_stream_t stream = {.deadline_us = esp_timer_get_time() + TOTAL_TIMEOUT_MS * 1000, .ssl = &ssl};
    bool connected = false;
    esp_err_t error = ESP_FAIL;
    static const unsigned char seed[] = "erp_cellular_https";
    if (mbedtls_ctr_drbg_seed(&rng, mbedtls_entropy_func, &entropy, seed, sizeof seed - 1) != 0 ||
        mbedtls_ssl_config_defaults(&config, MBEDTLS_SSL_IS_CLIENT,
                                    MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT) != 0) goto done;
    mbedtls_ssl_conf_rng(&config, mbedtls_ctr_drbg_random, &rng);
    mbedtls_ssl_conf_min_tls_version(&config, MBEDTLS_SSL_VERSION_TLS1_2);
    mbedtls_ssl_conf_authmode(&config, MBEDTLS_SSL_VERIFY_REQUIRED);
    error = esp_crt_bundle_attach(&config);
    if (error != ESP_OK) goto done;
    if (mbedtls_ssl_setup(&ssl, &config) != 0 || mbedtls_ssl_set_hostname(&ssl, target.hostname) != 0) {
        error = ESP_FAIL;
        goto done;
    }
    error = modem_tcp_connect(target.hostname, target.port, CONNECT_TIMEOUT_MS);
    if (error != ESP_OK) goto done;
    connected = true;
    mbedtls_ssl_set_bio(&ssl, &stream, send_tls, receive_tls, NULL);
    int result;
    do {
        if (!remaining_ms(&stream)) {
            error = ESP_ERR_TIMEOUT;
            goto done;
        }
        result = mbedtls_ssl_handshake(&ssl);
    } while (retry_tls(result));
    if (result != 0 || mbedtls_ssl_get_verify_result(&ssl) != 0) {
        error = tls_error(result);
        goto done;
    }
    error = write_all(&stream, headers, (size_t)header_size);
    if (error == ESP_OK) error = write_all(&stream, json, length);
    if (error == ESP_OK) error = read_http_response(&stream, response, capacity, status);

done:
    if (connected) modem_tcp_close();
    mbedtls_ssl_free(&ssl);
    mbedtls_ssl_config_free(&config);
    mbedtls_ctr_drbg_free(&rng);
    mbedtls_entropy_free(&entropy);
    if (error != ESP_OK) response[0] = '\0';
    return error;
}
