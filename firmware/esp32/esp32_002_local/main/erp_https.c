#include "erp_https.h"

#include <limits.h>
#include <stdio.h>
#include <errno.h>
#include "esp_transport.h"
#include "esp_transport_ssl.h"
#include <string.h>
#include <stdlib.h>
#include "erp_gateway.h"
#include "network_manager.h"
#include "server_session.h"
#include "ml307_tls.h"
#include "esp_timer.h"
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lwip/dns.h"
#include "lwip/tcpip.h"

/* Two references: caller and queued resolver. A timed-out caller drops only
 * its own reference; late DNS completion owns the semaphore until it returns.
 * tcpip_try_callback never waits for mailbox space. No stack callback argument. */
typedef struct {
    SemaphoreHandle_t done;
    unsigned refs;
    esp_err_t result;
    char host[128], address[48];
} dns_probe_t;
static portMUX_TYPE dns_mux = portMUX_INITIALIZER_UNLOCKED;
static void dns_release(dns_probe_t *p)
{
    portENTER_CRITICAL(&dns_mux);
    bool last = --p->refs == 0;
    portEXIT_CRITICAL(&dns_mux);
    if (last) { vSemaphoreDelete(p->done); free(p); }
}
static void dns_done(const char *host, const ip_addr_t *address, void *arg)
{
    (void)host;
    dns_probe_t *p = arg;
    p->result = address && !ip_addr_isany(address) && ipaddr_ntoa_r(address, p->address, sizeof p->address) ? ESP_OK : ESP_FAIL;
    xSemaphoreGive(p->done);
    dns_release(p);
}
static void dns_start(void *arg)
{
    dns_probe_t *p = arg;
    ip_addr_t address;
    err_t e = dns_gethostbyname(p->host, &address, dns_done, p);
    if (e != ERR_INPROGRESS) dns_done(p->host, e == ERR_OK ? &address : NULL, p);
}
static esp_err_t dns_resolve(const char *host, uint32_t timeout_ms, char address[48])
{
    if (!host || !*host || strlen(host) >= 128 || !timeout_ms || timeout_ms > 8000) return ESP_ERR_INVALID_ARG;
    dns_probe_t *p = calloc(1, sizeof *p);
    if (!p) return ESP_ERR_NO_MEM;
    p->done = xSemaphoreCreateBinary();
    if (!p->done) { free(p); return ESP_ERR_NO_MEM; }
    p->refs = 2; strcpy(p->host, host);
    esp_err_t result;
    if (tcpip_try_callback(dns_start, p) != ERR_OK) { dns_release(p); result = ESP_FAIL; }
    else result = xSemaphoreTake(p->done, pdMS_TO_TICKS(timeout_ms)) == pdTRUE ? p->result : ESP_ERR_TIMEOUT;
    if (result == ESP_OK && address) strcpy(address, p->address);
    dns_release(p);
    return result;
}
esp_err_t https_dns_probe(const char *host, uint32_t timeout_ms)
{
    return dns_resolve(host, timeout_ms, NULL);
}

/* Public transport decorator: every native TLS operation is bounded even when
 * esp_http_client stays inside its own header/body read loop. No cross-task close,
 * no private HTTP/TLS structures, and no replacement certificate verifier. */
typedef struct {
    esp_transport_handle_t base;
    int64_t deadline;
    bool expired;
} deadline_transport_t;
static int deadline_budget(deadline_transport_t *d, int requested)
{
    int64_t us = d->deadline - esp_timer_get_time();
    if (us <= 0) { d->expired = true; errno = ETIMEDOUT; return -1; }
    int ms = (int)((us + 999) / 1000);
    return requested < 0 || requested > ms ? ms : requested;
}
static int deadline_connect(esp_transport_handle_t t, const char *host, int port, int timeout)
{
    deadline_transport_t *d = esp_transport_get_context_data(t); int ms = deadline_budget(d, timeout);
    return ms < 0 ? -1 : esp_transport_connect(d->base, host, port, ms);
}
static int deadline_async(esp_transport_handle_t t, const char *host, int port, int timeout)
{
    deadline_transport_t *d = esp_transport_get_context_data(t); int ms = deadline_budget(d, timeout);
    return ms < 0 ? -1 : esp_transport_connect_async(d->base, host, port, ms);
}
static int deadline_read(esp_transport_handle_t t, char *buf, int len, int timeout)
{
    deadline_transport_t *d = esp_transport_get_context_data(t); int ms = deadline_budget(d, timeout);
    return ms < 0 ? -1 : esp_transport_read(d->base, buf, len, ms);
}
static int deadline_write(esp_transport_handle_t t, const char *buf, int len, int timeout)
{
    deadline_transport_t *d = esp_transport_get_context_data(t); int ms = deadline_budget(d, timeout);
    return ms < 0 ? -1 : esp_transport_write(d->base, buf, len, ms);
}
static int deadline_poll_read(esp_transport_handle_t t, int timeout)
{
    deadline_transport_t *d = esp_transport_get_context_data(t); int ms = deadline_budget(d, timeout);
    return ms < 0 ? -1 : esp_transport_poll_read(d->base, ms);
}
static int deadline_poll_write(esp_transport_handle_t t, int timeout)
{
    deadline_transport_t *d = esp_transport_get_context_data(t); int ms = deadline_budget(d, timeout);
    return ms < 0 ? -1 : esp_transport_poll_write(d->base, ms);
}
static int deadline_close(esp_transport_handle_t t)
{
    deadline_transport_t *d = esp_transport_get_context_data(t);
    return esp_transport_close(d->base);
}
static int deadline_destroy(esp_transport_handle_t t)
{
    deadline_transport_t *d = esp_transport_get_context_data(t);
    esp_transport_destroy(d->base); d->base = NULL; return 0;
}
static esp_transport_handle_t deadline_create(deadline_transport_t *d, const char *hostname)
{
    d->base = esp_transport_ssl_init();
    if (!d->base) return NULL;
    esp_transport_ssl_crt_bundle_attach(d->base, esp_crt_bundle_attach);
    esp_transport_ssl_set_common_name(d->base, hostname);
    esp_transport_handle_t t = esp_transport_init();
    if (!t) { esp_transport_destroy(d->base); d->base = NULL; return NULL; }
    esp_transport_set_context_data(t, d);
    esp_transport_set_func(t, deadline_connect, deadline_read, deadline_write, deadline_close,
        deadline_poll_read, deadline_poll_write, deadline_destroy);
    esp_transport_set_async_connect_func(t, deadline_async);
    esp_transport_set_default_port(t, 443);
    return t;
}
typedef struct {
    char *body;
    size_t capacity;
    size_t used;
    esp_err_t error;
    https_diagnostics_t *diagnostics;
    int64_t deadline;
} http_response_t;

static esp_err_t receive(esp_http_client_event_t *event)
{
    http_response_t *response = event->user_data;
    if (event->event_id == HTTP_EVENT_ON_CONNECTED && response->diagnostics)
        response->diagnostics->connected = true;
    if (event->event_id != HTTP_EVENT_ON_DATA) return ESP_OK;
    if (response->error != ESP_OK) return response->error;
    size_t length = (size_t)event->data_len;
    if (length >= response->capacity - response->used) {
        response->error = ESP_ERR_INVALID_SIZE;
    } else if (length > 0 && memchr(event->data, '\0', length)) {
        response->error = ESP_ERR_INVALID_RESPONSE;
    } else if (length > 0) {
        memcpy(response->body + response->used, event->data, length);
        response->used += length;
        response->body[response->used] = '\0';
    }
    return response->error;
}

esp_err_t https_post(const char *url, const char *json, const char *authorization,
                     char *response, size_t capacity, int *status)
{
    return https_post_diagnosed(url, json, authorization, response, capacity, status, NULL);
}
esp_err_t https_post_diagnosed(const char *url, const char *json, const char *authorization,
                     char *response, size_t capacity, int *status, https_diagnostics_t *diagnostics)
{
    if (diagnostics) memset(diagnostics, 0, sizeof *diagnostics);
#if !CONFIG_ESP_HTTP_CLIENT_ENABLE_CUSTOM_TRANSPORT
    if (diagnostics) return ESP_ERR_NOT_SUPPORTED; /* Never silently lose deadline. */
#endif
    if (!url || strncmp(url, "https://", 8) != 0 || !json || !response || !capacity || !status) {
        return ESP_ERR_INVALID_ARG;
    }
    const size_t length = strlen(json);
    if (length > INT_MAX) return ESP_ERR_INVALID_SIZE;

    response[0] = '\0';
    *status = 0;
    http_response_t body = {.body = response, .capacity = capacity, .diagnostics = diagnostics};
    char hostname[128], address[48], pinned_url[256];
    const char *connect_url = url;
    if (diagnostics) {
        /* Pin the bounded asynchronous DNS result. Connecting to a numeric IP
         * prevents esp-tls from entering another unbounded getaddrinfo. TLS SNI
         * and verification name, and HTTP Host, remain the ORIGINAL authority. */
        const char *path = strchr(url + 8, '/');
        size_t n = path ? (size_t)(path - (url + 8)) : strlen(url + 8);
        if (!n || n >= sizeof hostname) return ESP_ERR_INVALID_ARG;
        memcpy(hostname, url + 8, n); hostname[n] = 0;
        for (const char *c = hostname; *c; ++c) if (!((*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') ||
            (*c >= '0' && *c <= '9') || *c == '.' || *c == '-')) return ESP_ERR_INVALID_ARG;
        esp_err_t e = dns_resolve(hostname, 5000, address);
        if (e != ESP_OK) { diagnostics->dns_error = e; return e; }
        bool v6 = strchr(address, ':') != NULL;
        int written = snprintf(pinned_url, sizeof pinned_url, "https://%s%s%s%s", v6 ? "[" : "", address, v6 ? "]" : "", path ? path : "/");
        if (written < 0 || written >= (int)sizeof pinned_url) return ESP_ERR_INVALID_SIZE;
        connect_url = pinned_url;
    }
    deadline_transport_t bounded = {.deadline=esp_timer_get_time() + 20000000};
    esp_transport_handle_t custom = diagnostics ? deadline_create(&bounded, hostname) : NULL;
    if (diagnostics && !custom) return ESP_ERR_NO_MEM;
    esp_http_client_config_t config = {
#if CONFIG_ESP_HTTP_CLIENT_ENABLE_CUSTOM_TRANSPORT
        .transport = custom,
#endif
        .url = connect_url,
        .common_name = diagnostics ? hostname : NULL,
        .method = HTTP_METHOD_POST,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .timeout_ms = 8000,
        .is_async = diagnostics != NULL,
        .disable_auto_redirect = true,
        .max_authorization_retries = -1,
        .event_handler = receive,
        .user_data = &body,
    };
    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (!client) { if (custom) esp_transport_destroy(custom); return ESP_ERR_NO_MEM; }
    if (diagnostics) body.deadline = bounded.deadline;

    esp_err_t error = esp_http_client_set_header(client, "Content-Type", "application/json");
    if (error == ESP_OK && diagnostics) error = esp_http_client_set_header(client, "Host", hostname);
    if (error == ESP_OK && authorization && *authorization) {
        error = esp_http_client_set_header(client, "Authorization", authorization);
    }
    if (error == ESP_OK) error = esp_http_client_set_post_field(client, json, (int)length);
    if (error == ESP_OK && !diagnostics) error = esp_http_client_perform(client);
    else if (error == ESP_OK) {
        do {
            if (esp_timer_get_time() >= body.deadline) { error = ESP_ERR_TIMEOUT; break; }
            error = esp_http_client_perform(client);
            if (body.error != ESP_OK) { error = body.error; break; }
            if (esp_timer_get_time() >= body.deadline) { error = ESP_ERR_TIMEOUT; break; }
            if (error == ESP_ERR_HTTP_EAGAIN) vTaskDelay(1);
        } while (error == ESP_ERR_HTTP_EAGAIN);
    }
    if (body.error != ESP_OK) {
        error = body.error;
    } else if (error == ESP_OK && !esp_http_client_is_complete_data_received(client)) {
        error = ESP_ERR_INVALID_RESPONSE;
    }
    *status = esp_http_client_get_status_code(client);
    if (diagnostics) {
        /* Read before cleanup destroys the TLS error handle. Hostname and time
         * verification remain enabled (no insecure/skip_common_name options). */
        esp_http_client_get_and_clear_last_tls_error(client, &diagnostics->tls_error, &diagnostics->certificate_flags);
        /* Custom wrapper has its own error storage. Actual certificate errors
         * belong to native TLS base; read them before destroying either handle. */
        int tls_error = 0, flags = 0;
        esp_tls_get_and_clear_last_error(esp_transport_get_error_handle(bounded.base), &tls_error, &flags);
        if (tls_error) diagnostics->tls_error = tls_error;
        if (flags) diagnostics->certificate_flags = flags;
        if (bounded.expired) error = ESP_ERR_TIMEOUT;
    }
    esp_http_client_cleanup(client);
    /* IDF5.5.6 cleanup closes custom transport but destroys only its INTERNAL
     * transport_list (1049..1052); caller owns this decorator and native base. */
    if (custom) esp_transport_destroy(custom);
    return error;
}

typedef struct {
    esp_http_client_handle_t client;
    ml307_tls_stream_t *cell;
    network_transport_t route;
    uint32_t generation;
    int64_t deadline;
} ota_stream_t;
static bool stream_valid(void *opaque)
{
    ota_stream_t *s = opaque;
    /* The signed, prevalidated manifest grants this bounded download, not a
     * physical-operation lease. A long transfer must not extend command rights. */
    return s && esp_timer_get_time() < s->deadline && network_manager_is_current(s->generation) && network_manager_transport() == s->route &&
        (s->route == NETWORK_WIFI || (s->route == NETWORK_CELLULAR && ml307_tls_valid(s->cell)));
}
static void stream_close(void *opaque)
{
    ota_stream_t *s = opaque;
    if (s) {
        if (s->cell) ml307_tls_close(s->cell);
        if (s->client) { esp_http_client_close(s->client); esp_http_client_cleanup(s->client); }
        free(s);
    }
}
static esp_err_t stream_open(void *ctx, const char *url, void **out)
{
    (void)ctx;
    if (!out) return ESP_ERR_INVALID_ARG;
    *out = NULL;
    const char *origin = erp_gateway_origin(), *auth = erp_gateway_authorization();
    if (!url || !origin || !auth || server_session_legacy_mode() || !server_session_ready()) return ESP_ERR_INVALID_STATE;
    size_t n = strlen(origin);
    /* Origin configuration is a strict https DNS authority, no path/port/userinfo.
     * Boundary slash prevents example.com.evil credential exfiltration. */
    if (strncmp(url, origin, n) || url[n] != '/' || strchr(url, '#') || strchr(url, '\\')) return ESP_ERR_INVALID_ARG;
    for (const unsigned char *p = (const unsigned char *)url; *p; ++p) if (*p < 0x21 || *p > 0x7e) return ESP_ERR_INVALID_ARG;
    ota_stream_t *s = calloc(1, sizeof *s); if (!s) return ESP_ERR_NO_MEM;
    s->generation = server_session_generation(); s->route = network_manager_transport();
    s->deadline = esp_timer_get_time() + 900000000LL; /* fixed total 15-minute grant */
    if (s->route == NETWORK_CELLULAR) {
        int status = 0;
        esp_err_t e = ml307_tls_open(url, auth, NULL, &s->cell, &status);
        if (e == ESP_OK && (status != 200 || !stream_valid(s))) e = ESP_ERR_INVALID_RESPONSE;
        if (e != ESP_OK) { stream_close(s); return e; }
        *out = s; return ESP_OK;
    }
    if (s->route != NETWORK_WIFI) { free(s); return ESP_ERR_INVALID_STATE; }
    esp_http_client_config_t cfg = {.url=url, .method=HTTP_METHOD_GET, .crt_bundle_attach=esp_crt_bundle_attach,
        .timeout_ms=8000, .disable_auto_redirect=true, .max_authorization_retries=-1};
    s->client = esp_http_client_init(&cfg);
    if (!s->client) { free(s); return ESP_ERR_NO_MEM; }
    esp_err_t e = esp_http_client_set_header(s->client, "Authorization", auth);
    if (e == ESP_OK) e = esp_http_client_open(s->client, 0);
    if (e == ESP_OK && esp_http_client_fetch_headers(s->client) < 0) e = ESP_ERR_INVALID_RESPONSE;
    if (e == ESP_OK && (esp_http_client_get_status_code(s->client) != 200 || !stream_valid(s))) e = ESP_ERR_INVALID_RESPONSE;
    if (e != ESP_OK) { stream_close(s); return e; }
    *out = s; return ESP_OK;
}
static int stream_read(void *opaque, void *buffer, size_t size)
{
    ota_stream_t *s = opaque;
    if (!stream_valid(s) || !buffer || !size || size > INT_MAX) return -1;
    int n = s->route == NETWORK_CELLULAR ? ml307_tls_read(s->cell, buffer, size) : esp_http_client_read(s->client, buffer, (int)size);
    if (!stream_valid(s) || n < 0 || (n == 0 && s->route == NETWORK_WIFI && !esp_http_client_is_complete_data_received(s->client))) return -1;
    return n;
}
ota_transport_t https_ota_transport(void)
{
    return (ota_transport_t){.open=stream_open, .read=stream_read, .valid=stream_valid, .close=stream_close};
}
