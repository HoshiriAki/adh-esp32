#include "r1_wss.h"
#include "r1_transport.h"
#include "esp_timer.h"
#include "runtime_random.h"
#include "mbedtls/base64.h"
#include "mbedtls/sha1.h"
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define UPGRADE_US 12000000LL
#define RECEIVE_US 1500000LL
#define FRAME_US 12000000LL
#define MESSAGE_US 25000000LL
#define SEND_US 15000000LL
#define CLOSE_US 500000LL
#define HEADER_BUDGET 4096u
#define FRAGMENT_LIMIT 16u
#define RX_BYTES 1024u
#define TX_BYTES 1024u

struct r1_wss {
    r1_transport_t *stream;
    bool upgraded, dead, fragmented, fin;
    unsigned opcode, fragments;
    unsigned char frame[4], control[125], message[R1_WSS_MAX_JSON];
    unsigned frame_have, frame_need;
    size_t payload_have, payload_size, message_size;
    int64_t frame_deadline, message_deadline;
    unsigned char rx[RX_BYTES], tx[TX_BYTES];
    size_t rx_pos, rx_size;
};

static bool digit(unsigned char c) { return c >= '0' && c <= '9'; }
static bool alpha(unsigned char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
static unsigned char lower(unsigned char c) { return c >= 'A' && c <= 'Z' ? (unsigned char)(c + 32) : c; }
static bool dns_origin(const char *origin, char host[120])
{
    if (!origin || strncmp(origin, "https://", 8)) return false;
    const unsigned char *p = (const unsigned char *)origin + 8;
    size_t n = 0, label = 0;
    bool name = false;
    for (; *p; ++p) {
        if (n >= 119) return false;
        if (*p == '.') {
            if (!label || p[-1] == '-') return false;
            label = 0;
        } else {
            if (!(alpha(*p) || digit(*p) || (*p == '-' && label))) return false;
            if (alpha(*p)) name = true;
            if (++label > 63) return false;
        }
        host[n++] = (char)*p;
    }
    if (!label || p[-1] == '-' || !name) return false;
    host[n] = 0;
    return true;
}

static bool utf8(const unsigned char *p, size_t n)
{
    for (size_t i = 0; i < n;) {
        unsigned c = p[i++], count, min = 0x80, max = 0xbf;
        if (c < 0x80) continue;
        if (c >= 0xc2 && c <= 0xdf) count = 1;
        else if (c >= 0xe0 && c <= 0xef) {
            count = 2;
            if (c == 0xe0) min = 0xa0;
            if (c == 0xed) max = 0x9f;
        } else if (c >= 0xf0 && c <= 0xf4) {
            count = 3;
            if (c == 0xf0) min = 0x90;
            if (c == 0xf4) max = 0x8f;
        } else return false;
        if (count > n - i || p[i] < min || p[i] > max) return false;
        ++i;
        while (--count) if ((p[i++] & 0xc0) != 0x80) return false;
    }
    return true;
}

/* Validate the original wire bytes, not a permissive cJSON parse/roundtrip.
 * Depth is bounded and escaped NUL is rejected to protect C-string decoders. */
static void ws_space(const unsigned char **p, const unsigned char *end)
{
    while (*p < end && (**p == ' ' || **p == '\t' || **p == '\r' || **p == '\n')) ++*p;
}
static int hex4(const unsigned char **p, const unsigned char *end)
{
    if (end - *p < 4) return -1;
    int v = 0;
    for (unsigned i = 0; i < 4; ++i) {
        unsigned char c = lower(*(*p)++);
        if (digit(c)) v = v * 16 + c - '0';
        else if (c >= 'a' && c <= 'f') v = v * 16 + c - 'a' + 10;
        else return -1;
    }
    return v;
}
static bool json_string(const unsigned char **p, const unsigned char *end)
{
    if (*p == end || *(*p)++ != '"') return false;
    while (*p < end) {
        unsigned c = *(*p)++;
        if (c == '"') return true;
        if (c < 0x20) return false;
        if (c != '\\') continue;
        if (*p == end) return false;
        c = *(*p)++;
        if (c && strchr("\"\\/bfnrt", (int)c)) continue;
        if (c != 'u') return false;
        int a = hex4(p, end);
        if (a <= 0 || (a >= 0xdc00 && a <= 0xdfff)) return false;
        if (a >= 0xd800 && a <= 0xdbff) {
            if (end - *p < 2 || (*p)[0] != '\\' || (*p)[1] != 'u') return false;
            *p += 2;
            int b = hex4(p, end);
            if (b < 0xdc00 || b > 0xdfff) return false;
        }
    }
    return false;
}
static bool json_number(const unsigned char **p, const unsigned char *end)
{
    if (*p < end && **p == '-') ++*p;
    if (*p == end || !digit(**p)) return false;
    if (**p == '0') ++*p;
    else while (*p < end && digit(**p)) ++*p;
    if (*p < end && **p == '.') {
        ++*p;
        if (*p == end || !digit(**p)) return false;
        do { ++*p; } while (*p < end && digit(**p));
    }
    if (*p < end && (**p == 'e' || **p == 'E')) {
        ++*p;
        if (*p < end && (**p == '+' || **p == '-')) ++*p;
        if (*p == end || !digit(**p)) return false;
        do { ++*p; } while (*p < end && digit(**p));
    }
    return true;
}
static bool json_value(const unsigned char **p, const unsigned char *end, unsigned depth)
{
    ws_space(p, end);
    if (*p == end) return false;
    unsigned c = **p;
    if (c == '"') return json_string(p, end);
    if (c == '{' || c == '[') {
        if (depth == 16) return false;
        unsigned close = c == '{' ? '}' : ']';
        ++*p;
        ws_space(p, end);
        if (*p < end && **p == close) { ++*p; return true; }
        for (;;) {
            if (c == '{') {
                if (!json_string(p, end)) return false;
                ws_space(p, end);
                if (*p == end || *(*p)++ != ':') return false;
            }
            if (!json_value(p, end, depth + 1)) return false;
            ws_space(p, end);
            if (*p == end) return false;
            unsigned mark = *(*p)++;
            if (mark == close) return true;
            if (mark != ',') return false;
            ws_space(p, end);
        }
    }
    if (c == '-' || digit(c)) return json_number(p, end);
    const char *word = c == 't' ? "true" : c == 'f' ? "false" : c == 'n' ? "null" : NULL;
    if (!word) return false;
    size_t n = strlen(word);
    if ((size_t)(end - *p) < n || memcmp(*p, word, n)) return false;
    *p += n;
    return true;
}
static bool json(const unsigned char *p, size_t n)
{
    if (!n || !utf8(p, n)) return false;
    const unsigned char *end = p + n;
    if (!json_value(&p, end, 0)) return false;
    ws_space(&p, end);
    return p == end;
}

static int write_all(r1_wss_t *w, const void *p, size_t n, int64_t deadline)
{
    const unsigned char *b = p;
    while (n && esp_timer_get_time() < deadline && r1_transport_valid(w->stream)) {
        int got = r1_transport_write(w->stream, b, n, deadline);
        if (got <= 0 || (size_t)got > n) return -1;
        b += got;
        n -= (size_t)got;
    }
    return n || esp_timer_get_time() >= deadline || !r1_transport_valid(w->stream) ? -1 : 0;
}
static int refill(r1_wss_t *w, int64_t deadline)
{
    if (w->rx_pos < w->rx_size) return 1;
    if (esp_timer_get_time() >= deadline) return 0;
    int n = r1_transport_read(w->stream, w->rx, sizeof w->rx, deadline);
    if (n <= 0) return n;
    if ((size_t)n > sizeof w->rx) return -1;
    w->rx_pos = 0;
    w->rx_size = (size_t)n;
    return 1;
}
static int header_line(r1_wss_t *w, char line[1024], size_t *total, int64_t deadline)
{
    size_t n = 0;
    bool cr = false;
    while (*total && esp_timer_get_time() < deadline) {
        int got = refill(w, deadline);
        if (got < 0) return -1;
        if (!got) continue;
        unsigned c = w->rx[w->rx_pos++];
        --*total;
        if (cr) {
            if (c != '\n') return -1;
            line[n] = 0;
            return 0;
        }
        if (c == '\r') cr = true;
        else {
            if ((c < 0x20 && c != '\t') || c >= 0x7f || n >= 1023) return -1;
            line[n++] = (char)c;
        }
    }
    return -1;
}
static bool ci(const char *p, size_t n, const char *match)
{
    if (n != strlen(match)) return false;
    for (size_t i = 0; i < n; ++i) if (lower((unsigned char)p[i]) != lower((unsigned char)match[i])) return false;
    return true;
}
static bool token(unsigned char c)
{
    return c && (alpha(c) || digit(c) || strchr("!#$%&'*+-.^_`|~", c));
}
static bool ws_upgrade_token(const char *p)
{
    bool found = false;
    for (;;) {
        while (*p == ' ' || *p == '\t') ++p;
        const char *start = p;
        while (token((unsigned char)*p)) ++p;
        if (p == start) return false;
        if (ci(start, (size_t)(p - start), "Upgrade")) found = true;
        while (*p == ' ' || *p == '\t') ++p;
        if (!*p) return found;
        if (*p++ != ',') return false;
    }
}
static bool check_upgrade(r1_wss_t *w, const char *accept, int64_t deadline)
{
    char line[1024];
    size_t total = HEADER_BUDGET;
    bool connection = false, upgrade = false, nonce = false, protocol = false;
    if (header_line(w, line, &total, deadline) || strncmp(line, "HTTP/1.1 101", 12) || (line[12] && line[12] != ' ')) return false;
    while (!header_line(w, line, &total, deadline)) {
        if (!*line) return connection && upgrade && nonce && protocol && r1_transport_valid(w->stream);
        char *p = line;
        while (token((unsigned char)*p)) ++p;
        if (p == line || *p != ':') return false;
        size_t namelen = (size_t)(p - line);
        do { ++p; } while (*p == ' ' || *p == '\t');
        char *last = p + strlen(p);
        while (last > p && (last[-1] == ' ' || last[-1] == '\t')) *--last = 0;
        if (ci(line, namelen, "Connection")) {
            if (connection || !ws_upgrade_token(p)) return false;
            connection = true;
        } else if (ci(line, namelen, "Upgrade")) {
            if (upgrade || !ci(p, (size_t)(last - p), "websocket")) return false;
            upgrade = true;
        } else if (ci(line, namelen, "Sec-WebSocket-Accept")) {
            if (nonce || strcmp(p, accept)) return false;
            nonce = true;
        } else if (ci(line, namelen, "Sec-WebSocket-Protocol")) {
            if (protocol || strcmp(p, "adh.v2")) return false;
            protocol = true;
        } else if (ci(line, namelen, "Sec-WebSocket-Extensions") || ci(line, namelen, "Content-Length") ||
                   ci(line, namelen, "Transfer-Encoding")) return false;
    }
    return false;
}

esp_err_t r1_wss_connect(network_transport_t route, const char *origin, r1_wss_t **out)
{
    if (!out) return ESP_ERR_INVALID_ARG;
    *out = NULL;
    char host[120];
    if ((route != NETWORK_WIFI && route != NETWORK_ETHERNET && route != NETWORK_CELLULAR) || !dns_origin(origin, host)) return ESP_ERR_INVALID_ARG;
    static const char guid[] = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
    unsigned char random[16], key[25], accept[29], digest[20];
    char material[24 + sizeof guid];
    size_t len;
    /* RFC 6455 specifies SHA-1 for the public upgrade challenge. Device/server
     * authentication comes from TLS and the separate app HELLO challenge. */
    if (runtime_random_fill(random, sizeof random) != ESP_OK ||
        mbedtls_base64_encode(key, sizeof key, &len, random, sizeof random) || len != 24) return ESP_FAIL;
    memcpy(material, key, 24);
    memcpy(material + 24, guid, sizeof guid);
    if (mbedtls_sha1((const unsigned char *)material, sizeof material - 1, digest) ||
        mbedtls_base64_encode(accept, sizeof accept, &len, digest, sizeof digest) || len != 28) return ESP_FAIL;
    char request[384];
    int n = snprintf(request, sizeof request, "GET /api/device/v2/link HTTP/1.1\r\nHost: %s\r\n"
        "Upgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: %s\r\n"
        "Sec-WebSocket-Version: 13\r\nSec-WebSocket-Protocol: adh.v2\r\n\r\n", host, (char *)key);
    if (n <= 0 || (size_t)n >= sizeof request) return ESP_FAIL;
    r1_wss_t *w = calloc(1, sizeof *w);
    if (!w) return ESP_ERR_NO_MEM;
    esp_err_t error = r1_transport_open(route, host, &w->stream);
    if (error == ESP_OK) {
        int64_t deadline = esp_timer_get_time() + UPGRADE_US;
        if (write_all(w, request, (size_t)n, deadline) || !check_upgrade(w, (const char *)accept, deadline)) error = ESP_ERR_INVALID_RESPONSE;
    }
    if (error != ESP_OK) { r1_wss_close(w); return error; }
    w->frame_need = 2;
    w->upgraded = true;
    *out = w;
    return ESP_OK;
}

static int send_frame(r1_wss_t *w, unsigned opcode, const void *data, size_t n, int64_t deadline)
{
    unsigned char mask[4];
    if (runtime_random_fill(mask, sizeof mask) != ESP_OK) return -1;
    w->tx[0] = (unsigned char)(0x80 | opcode);
    w->tx[1] = (unsigned char)(0x80 | (n < 126 ? n : 126));
    size_t header = 2;
    if (n >= 126) { w->tx[header++] = (unsigned char)(n >> 8); w->tx[header++] = (unsigned char)n; }
    memcpy(w->tx + header, mask, sizeof mask);
    header += sizeof mask;
    const unsigned char *p = data;
    size_t offset = 0;
    do {
        size_t chunk = n - offset;
        if (chunk > sizeof w->tx - header) chunk = sizeof w->tx - header;
        for (size_t i = 0; i < chunk; ++i) w->tx[header + i] = p[offset + i] ^ mask[(offset + i) & 3u];
        if (write_all(w, w->tx, header + chunk, deadline)) return -1;
        offset += chunk;
        header = 0;
    } while (offset < n);
    return 0;
}
static int fail(r1_wss_t *w, unsigned code)
{
    if (!w->dead && code && r1_transport_valid(w->stream)) {
        unsigned char reason[2] = {(unsigned char)(code >> 8), (unsigned char)code};
        (void)send_frame(w, 8, reason, sizeof reason, esp_timer_get_time() + CLOSE_US);
    }
    w->dead = true;
    return -1;
}
esp_err_t r1_wss_send(r1_wss_t *w, const char *text, size_t n)
{
    if (!w || w->dead || !w->upgraded) return ESP_ERR_INVALID_STATE;
    if (!text || !n) return ESP_ERR_INVALID_ARG;
    if (n > R1_WSS_MAX_JSON) return ESP_ERR_INVALID_SIZE;
    if (!json((const unsigned char *)text, n)) return ESP_ERR_INVALID_ARG;
    if (send_frame(w, 1, text, n, esp_timer_get_time() + SEND_US)) {
        (void)fail(w, 0);
        return ESP_FAIL;
    }
    return ESP_OK;
}
static bool close_code(unsigned code)
{
    return (code >= 1000 && code <= 1003) || (code >= 1007 && code <= 1014) || (code >= 3000 && code <= 4999);
}
static bool expired(const r1_wss_t *w, int64_t now)
{
    return (w->frame_deadline && now >= w->frame_deadline) ||
        (w->message_deadline && now >= w->message_deadline);
}

int r1_wss_receive(r1_wss_t *w, char *out, size_t cap)
{
    if (!w || w->dead || !w->upgraded) return -1;
    if (!out || !cap) return fail(w, 0);
    out[0] = 0;
    int64_t deadline = esp_timer_get_time() + RECEIVE_US;
    /* At most one underlying read and 16 completed frames per call; leftover
     * plaintext and partial frame state survive an idle return. No input queue. */
    bool polled = false;
    for (unsigned completed = 0; completed < FRAGMENT_LIMIT;) {
        int64_t now = esp_timer_get_time();
        if (!r1_transport_valid(w->stream)) return fail(w, 0);
        if (expired(w, now)) return fail(w, 1002);
        if (now >= deadline) return 0;
        if (w->rx_pos == w->rx_size) {
            if (polled) return 0;
            polled = true;
            int64_t slice = deadline;
            if (w->frame_deadline && w->frame_deadline < slice) slice = w->frame_deadline;
            if (w->message_deadline && w->message_deadline < slice) slice = w->message_deadline;
            int r = refill(w, slice);
            if (r < 0 || !r1_transport_valid(w->stream)) return fail(w, 0);
            now = esp_timer_get_time();
            if (expired(w, now)) return fail(w, 1002);
            if (!r || now >= deadline) return 0;
        }
        if (!w->frame_deadline) w->frame_deadline = now + FRAME_US;
        if (w->frame_have < w->frame_need) {
            w->frame[w->frame_have++] = w->rx[w->rx_pos++];
            if (w->frame_have == 2) {
                unsigned first = w->frame[0], second = w->frame[1];
                w->fin = (first & 0x80) != 0;
                w->opcode = first & 0x0f;
                if ((first & 0x70) || (second & 0x80) || (w->opcode != 0 && w->opcode != 1 &&
                    w->opcode != 8 && w->opcode != 9 && w->opcode != 10)) return fail(w, 1002);
                if (w->opcode >= 8 && (!w->fin || second > 125)) return fail(w, 1002);
                if ((w->opcode == 0 && !w->fragmented) || (w->opcode == 1 && w->fragmented)) return fail(w, 1002);
                if (second == 127) return fail(w, 1009); /* No legal 64-bit length fits cap. */
                if (second == 126) w->frame_need = 4;
                else w->payload_size = second;
            }
            if (w->frame_have < w->frame_need) continue;
            if (w->frame_need == 4) {
                w->payload_size = ((unsigned)w->frame[2] << 8) | w->frame[3];
                if (w->payload_size < 126) return fail(w, 1002);
            }
            if (w->opcode < 8 && (w->payload_size > sizeof w->message - w->message_size ||
                ++w->fragments > FRAGMENT_LIMIT)) return fail(w, 1009);
            if (w->opcode == 1 && !w->fin) w->message_deadline = now + MESSAGE_US;
        }
        size_t part = w->payload_size - w->payload_have;
        if (part > w->rx_size - w->rx_pos) part = w->rx_size - w->rx_pos;
        unsigned char *dst = w->opcode >= 8 ? w->control : w->message + w->message_size;
        if (part) memcpy(dst + w->payload_have, w->rx + w->rx_pos, part);
        w->rx_pos += part;
        w->payload_have += part;
        if (w->payload_have < w->payload_size) continue;
        ++completed;
        unsigned op = w->opcode;
        size_t len = w->payload_size;
        w->frame_have = w->payload_have = w->payload_size = 0;
        w->frame_need = 2;
        w->frame_deadline = 0;
        if (op == 8) {
            if (len == 1 || (len >= 2 && !close_code(((unsigned)dst[0] << 8) | dst[1]))) return fail(w, 1002);
            if (len >= 2 && !utf8(dst + 2, len - 2)) return fail(w, 1007);
            (void)send_frame(w, 8, dst, len, deadline);
            return fail(w, 0);
        }
        if (op == 9) {
            if (send_frame(w, 10, dst, len, deadline)) return fail(w, 0);
        } else if (op == 10) {
            /* No heartbeat authorization is derived from a WebSocket pong. */
        } else {
            w->message_size += len;
            w->fragmented = !w->fin;
            if (w->fin) {
                len = w->message_size;
                if (!json(w->message, len)) return fail(w, 1007);
                if (len >= cap) return fail(w, 1009);
                if (!r1_transport_valid(w->stream)) return fail(w, 0);
                memcpy(out, w->message, len);
                out[len] = 0;
                w->message_size = w->fragments = 0;
                w->message_deadline = 0;
                return (int)len;
            }
        }
    }
    return 0;
}
void r1_wss_close(r1_wss_t *w)
{
    if (!w) return;
    if (w->upgraded && !w->dead && r1_transport_valid(w->stream)) {
        const unsigned char normal[] = {3, 232}; /* 1000 */
        (void)send_frame(w, 8, normal, sizeof normal, esp_timer_get_time() + CLOSE_US);
    }
    r1_transport_close(w->stream);
    free(w);
}
