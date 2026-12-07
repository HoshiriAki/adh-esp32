/* A deliberately small, single-worker, AP-address-bound portal. No server framework. */
#include "provision_portal.h"
#ifdef ESP_PLATFORM
#include "sdkconfig.h"
#if CONFIG_CAB_R1_WSS
#include "wifi_link.h"
#endif
#endif
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdatomic.h>
#ifdef HOST_TEST
#include <arpa/inet.h>
#include <fcntl.h>
#include <pthread.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
#else
#include "lwip/sockets.h"
#include "lwip/inet.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#endif

#define HEADER_MAX 2048
#define BODY_MAX 1024
#define JSON_MAX 4096
#define REQUEST_MS 1800
#define CSRF_MARK "{{CSRF}}"
extern const unsigned char _binary_provisioning_html_start[];
extern const unsigned char _binary_provisioning_html_end[];
static struct {
    bool running;
    atomic_bool stopping;
    int http_fd, dns_fd;
    unsigned http_port, dns_port;
    char ip[16], host_port[32], origin[48], token[65];
    struct in_addr addr;
    provision_portal_ops_t ops;
#ifdef HOST_TEST
    pthread_t thread;
#else
    TaskHandle_t task;
    SemaphoreHandle_t done;
#endif
} p = {.http_fd = -1, .dns_fd = -1,
       .http_port = 80, .dns_port = 53};

static void wipe(void *v, size_t n) { volatile unsigned char *b = v; while (n--) *b++ = 0; }
static int64_t now_ms(void) {
#ifdef HOST_TEST
    struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
#else
    return esp_timer_get_time() / 1000;
#endif
}
static bool wait_fd(int fd, bool writing, int64_t end) {
    while (!atomic_load(&p.stopping)) {
        int64_t left = end - now_ms();
        if (left <= 0) return false;
        fd_set f; FD_ZERO(&f); FD_SET(fd, &f);
        /* Poll stop at <=100ms even with a silent/slow client. */
        if (left > 100) left = 100;
        struct timeval tv = {.tv_sec = 0, .tv_usec = (long)left * 1000};
        int n = select(fd + 1, writing ? NULL : &f, writing ? &f : NULL, NULL, &tv);
        if (n > 0) return true;
        if (n == 0) continue;
        if (errno != EINTR) return false;
    }
    return false;
}
static bool send_all(int fd, const void *v, size_t n, int64_t end) {
    const char *b = v;
    while (n) {
        if (!wait_fd(fd, true, end)) return false;
#ifdef HOST_TEST
        ssize_t k = send(fd, b, n, MSG_NOSIGNAL);
#else
        ssize_t k = send(fd, b, n, 0);
#endif
        if (k < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) continue;
        if (k <= 0) return false;
        b += k; n -= (size_t)k;
    }
    return true;
}
static bool response_head(int fd, int code, const char *type, size_t len, bool redirect, int64_t end) {
    char h[1024];
    const char *reason = code == 200 ? "OK" : code == 202 ? "Accepted" : code == 302 ? "Found" :
        code == 400 ? "Bad Request" : code == 403 ? "Forbidden" : code == 404 ? "Not Found" :
        code == 405 ? "Method Not Allowed" : code == 413 ? "Payload Too Large" :
        code == 415 ? "Unsupported Media Type" : code == 503 ? "Service Unavailable" : "Error";
    int n = snprintf(h, sizeof h,
        "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %u\r\nConnection: close\r\n"
        "Cache-Control: no-store, max-age=0\r\nPragma: no-cache\r\nExpires: 0\r\n"
        "X-Content-Type-Options: nosniff\r\nReferrer-Policy: no-referrer\r\n"
        "X-Frame-Options: DENY\r\nPermissions-Policy: camera=(), microphone=(), geolocation=()\r\n"
        "Content-Security-Policy: default-src 'none'; script-src 'nonce-%s'; style-src 'nonce-%s'; connect-src 'self'; "
        "base-uri 'none'; form-action 'none'; frame-ancestors 'none'\r\n%s\r\n",
        code, reason, type, (unsigned)len, p.token, p.token,
        redirect ? "Location: http://192.168.4.1/\r\n" : "");
    bool ok = n > 0 && (size_t)n < sizeof h && send_all(fd, h, (size_t)n, end);
    wipe(h, sizeof h);
    return ok;
}
static void reply(int fd, int code, const char *body, int64_t end) {
    size_t n = strlen(body);
    if (response_head(fd, code, "application/json", n, code == 302, end)) send_all(fd, body, n, end);
}
static bool token_equal(const char *s) {
    size_t n = strlen(s); unsigned diff = (unsigned)(n ^ 64);
    for (size_t i = 0; i < 64; ++i) diff |= (unsigned char)p.token[i] ^ (i < n ? (unsigned char)s[i] : 0);
    return diff == 0;
}
static bool host_ok(const char *s) { return !strcmp(s, p.ip) || !strcmp(s, p.host_port); }
static bool captive_path(const char *s) {
    static const char *const paths[] = {"/", "/generate_204", "/gen_204", "/hotspot-detect.html",
        "/library/test/success.html", "/ncsi.txt", "/connecttest.txt", "/redirect", "/canonical.html", "/success.txt"};
    for (size_t i = 0; i < sizeof paths / sizeof *paths; ++i) if (!strcmp(s, paths[i])) return true;
    return false;
}

/* Strict five-field JSON decoder, bounded at every write, no heap or permissive
 * object merging. Escapes are decoded before key comparison, so escaped duplicate
 * and identity keys cannot bypass policy. UTF-8 is validated, NUL is forbidden. */
static void ws(const char **s) { while (**s == ' ' || **s == '\t' || **s == '\r' || **s == '\n') ++*s; }
static int hex(unsigned char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}
static bool utf8(const unsigned char *s) {
    while (*s) {
        uint32_t cp; unsigned n;
        if (*s < 0x80) { if (*s < 0x20) return false; ++s; continue; }
        if (*s >= 0xc2 && *s <= 0xdf) { cp = *s & 31; n = 1; }
        else if (*s >= 0xe0 && *s <= 0xef) { cp = *s & 15; n = 2; }
        else if (*s >= 0xf0 && *s <= 0xf4) { cp = *s & 7; n = 3; }
        else return false;
        ++s;
        for (unsigned i = 0; i < n; ++i) { if ((*s & 0xc0) != 0x80) return false; cp = (cp << 6) | (*s++ & 63); }
        if ((n == 1 && cp < 0x80) || (n == 2 && cp < 0x800) || (n == 3 && cp < 0x10000) ||
            cp > 0x10ffff || (cp >= 0xd800 && cp <= 0xdfff)) return false;
    }
    return true;
}
static bool json_string(const char **in, char *out, size_t cap) {
    const char *s = *in; size_t n = 0;
    if (*s++ != '"') return false;
    while (*s && *s != '"') {
        unsigned char c = (unsigned char)*s++;
        if (c < 32) return false;
        if (c == '\\') {
            c = (unsigned char)*s++;
            if (c == 'u') {
                uint32_t cp = 0;
                for (unsigned i = 0; i < 4; ++i) { if (!*s || hex((unsigned char)*s) < 0) return false; cp = (cp << 4) | (unsigned)hex((unsigned char)*s++); }
                /* Surrogates deliberately rejected; direct UTF-8 covers SSIDs. */
                if (cp < 32 || (cp >= 0xd800 && cp <= 0xdfff)) return false;
                if (cp < 128) c = (unsigned char)cp;
                else {
                    if (n + (cp < 2048 ? 2 : 3) >= cap) return false;
                    if (cp >= 2048) out[n++] = (char)(0xe0 | (cp >> 12));
                    out[n++] = (char)((cp < 2048 ? 0xc0 : 0x80) | ((cp >> 6) & (cp < 2048 ? 31 : 63)));
                    out[n++] = (char)(0x80 | (cp & 63)); continue;
                }
            } else if (c != '"' && c != '\\' && c != '/') return false;
        }
        if (!c || n + 1 >= cap) return false;
        out[n++] = (char)c;
    }
    if (*s != '"') return false;
    out[n] = 0; *in = s + 1;
    return utf8((const unsigned char *)out);
}
static bool candidate_parse(const char *body, config_setup_candidate_t *c) {
    char key[32]; unsigned seen = 0; const char *s = body;
    ws(&s); if (*s++ != '{') return false; ws(&s);
    for (unsigned k = 0; k < 5; ++k) {
        if (!json_string(&s, key, sizeof key)) return false;
        ws(&s); if (*s++ != ':') return false; ws(&s);
        char *out; size_t cap; unsigned bit;
#define FIELD(name, id) if (!strcmp(key, #name)) { out = c->name; cap = sizeof c->name; bit = 1u << id; }
        FIELD(ssid, 0) else FIELD(password, 1) else FIELD(origin, 2) else FIELD(site, 3) else FIELD(access_key, 4)
        else return false;
#undef FIELD
        if ((seen & bit) || !json_string(&s, out, cap)) return false;
        seen |= bit; ws(&s);
        if (k < 4) { if (*s++ != ',') return false; ws(&s); }
    }
    if (*s++ != '}') return false;
    ws(&s);
    return !*s && seen == 31 && config_store_setup_validate(c) == ESP_OK;
}

static void page(int fd, int64_t end) {
    const char *s = (const char *)_binary_provisioning_html_start;
    size_t n = (size_t)(_binary_provisioning_html_end - _binary_provisioning_html_start);
    if (n && !s[n - 1]) --n; /* EMBED_TXTFILES includes a terminator. */
    size_t count = 0;
    for (size_t i = 0; i + sizeof(CSRF_MARK) - 1 <= n; ++i)
        if (!memcmp(s + i, CSRF_MARK, sizeof(CSRF_MARK) - 1)) { ++count; i += sizeof(CSRF_MARK) - 2; }
    size_t total = n + count * (64 - (sizeof(CSRF_MARK) - 1));
    if (!response_head(fd, 200, "text/html; charset=utf-8", total, false, end)) return;
    size_t start = 0;
    for (size_t i = 0; i + sizeof(CSRF_MARK) - 1 <= n; ++i) {
        if (memcmp(s + i, CSRF_MARK, sizeof(CSRF_MARK) - 1)) continue;
        if (!send_all(fd, s + start, i - start, end) || !send_all(fd, p.token, 64, end)) return;
        i += sizeof(CSRF_MARK) - 2; start = i + 1;
    }
    send_all(fd, s + start, n - start, end);
}
static void http_client(int fd) {
    /* All request-containing RAM is wiped on every exit, including malformed input. */
    char header[HEADER_MAX + 1] = {0}, body[BODY_MAX + 1] = {0}, json[JSON_MAX] = {0};
    config_setup_candidate_t candidate = {0};
    int64_t end = now_ms() + REQUEST_MS;
    size_t used = 0, content_length = 0;
    int code = 400; const char *result = "{\"error\":\"request_rejected\"}";
    bool complete = false;
    /* Byte-wise bounded header avoids consuming body before policy validation.
     * Absolute monotonic deadline covers headers AND body, never resets per byte. */
    while (used < HEADER_MAX && wait_fd(fd, false, end)) {
        ssize_t n = recv(fd, header + used, 1, 0);
        if (n < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)) continue;
        if (n <= 0) goto done;
        if (!header[used]) goto done;
        ++used;
        if (used >= 4 && !memcmp(header + used - 4, "\r\n\r\n", 4)) { complete = true; break; }
    }
    if (!complete) { code = used == HEADER_MAX ? 413 : 400; goto done; }
    char *line = strstr(header, "\r\n"); if (!line) goto done; *line = 0;
    char *method = header, *path = strchr(method, ' '); if (!path) goto done; *path++ = 0;
    char *version = strchr(path, ' '); if (!version) goto done; *version++ = 0;
    if (strcmp(version, "HTTP/1.1") || path[0] != '/' || strchr(path, ' ') || strlen(path) > 160) goto done;
    for (const unsigned char *t = (const unsigned char *)path; *t; ++t) if (*t < 33 || *t > 126) goto done;
    char *host = NULL, *origin = NULL, *token = NULL, *ctype = NULL;
    bool has_cl = false;
    for (line += 2; *line;) {
        char *next = strstr(line, "\r\n"); if (!next) goto done; *next = 0;
        if (!*line) break;
        char *value = strchr(line, ':'); if (!value || value == line) goto done;
        *value++ = 0;
        for (const unsigned char *t = (const unsigned char *)line; *t; ++t)
            if (!( (*t >= 'a' && *t <= 'z') || (*t >= 'A' && *t <= 'Z') || (*t >= '0' && *t <= '9') || *t == '-')) goto done;
        while (*value == ' ' || *value == '\t') ++value;
        char *tail = value + strlen(value); while (tail > value && (tail[-1] == ' ' || tail[-1] == '\t')) *--tail = 0;
        for (const unsigned char *t = (const unsigned char *)value; *t; ++t) if (*t < 32 || *t > 126) goto done;
        if (!strcasecmp(line, "Host")) { if (host) goto done; host = value; }
        else if (!strcasecmp(line, "Origin")) { if (origin) goto done; origin = value; }
        else if (!strcasecmp(line, "X-Setup-Token")) { if (token) goto done; token = value; }
        else if (!strcasecmp(line, "Content-Type")) { if (ctype) goto done; ctype = value; }
        else if (!strcasecmp(line, "Transfer-Encoding")) goto done;
        else if (!strcasecmp(line, "Content-Length")) {
            if (has_cl || !*value) goto done;
            has_cl = true;
            for (const unsigned char *t = (const unsigned char *)value; *t; ++t) {
                if (*t < '0' || *t > '9') goto done;
                if (content_length > BODY_MAX / 10u) { code = 413; goto done; }
                content_length = content_length * 10 + *t - '0';
                if (content_length > BODY_MAX) { code = 413; goto done; }
            }
        }
        line = next + 2;
    }
    if (!host || !*host) goto done;
    if (strcmp(method, "GET") && strcmp(method, "POST")) { code = 405; goto done; }
    if (!host_ok(host)) {
        if (!strcmp(method, "GET") && !content_length && captive_path(path)) { code = 302; result = "{}"; }
        else code = 403;
        goto done;
    }
    if (!strcmp(method, "GET")) {
        if (content_length) goto done;
        if (origin && strcmp(origin, p.origin)) { code = 403; goto done; }
        if (!strcmp(path, "/")) { page(fd, end); goto cleanup; }
        if (captive_path(path)) { code = 302; result = "{}"; goto done; }
        if (!token || !token_equal(token)) { code = 403; goto done; }
        esp_err_t rc;
        if (!strcmp(path, "/api/status")) rc = p.ops.status(p.ops.context, json, sizeof json);
        else if (!strcmp(path, "/api/scan")) rc = p.ops.scan(p.ops.context, json, sizeof json);
        else { code = 404; goto done; }
        if (rc != ESP_OK || !memchr(json, 0, sizeof json)) { code = 503; goto done; }
        code = 200; result = json; goto done;
    }
    if (!origin || strcmp(origin, p.origin) || !token || !token_equal(token)) { code = 403; goto done; }
    if (!has_cl) goto done;
    if (!ctype || strcasecmp(ctype, "application/json")) { code = 415; goto done; }
    used = 0;
    while (used < content_length && wait_fd(fd, false, end)) {
        ssize_t n = recv(fd, body + used, content_length - used, 0);
        if (n < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)) continue;
        if (n <= 0) goto done;
        used += (size_t)n;
    }
    if (used != content_length || memchr(body, 0, content_length)) goto done;
    esp_err_t rc;
    if (!strcmp(path, "/api/verify") || !strcmp(path, "/api/preverify")) {
        if (!candidate_parse(body, &candidate)) goto done;
        if (!strcmp(path, "/api/preverify")) {
            if (!p.ops.preverify) { code = 404; goto done; }
            rc = p.ops.preverify(p.ops.context, &candidate);
        } else rc = p.ops.submit(p.ops.context, &candidate);
    } else if (!strcmp(path, "/api/cancel") || !strcmp(path, "/api/rescan")) {
        const char *s = body; ws(&s); if (*s++ != '{') goto done; ws(&s); if (*s++ != '}') goto done; ws(&s); if (*s) goto done;
        rc = !strcmp(path, "/api/cancel") ? p.ops.cancel(p.ops.context) : p.ops.rescan(p.ops.context);
    } else { code = 404; goto done; }
    code = rc == ESP_OK ? 202 : 503;
    result = rc == ESP_OK ? "{\"queued\":true}" : "{\"error\":\"busy\"}";
 done:
    reply(fd, code, result, end);
 cleanup:
    wipe(&candidate, sizeof candidate); wipe(body, sizeof body); wipe(header, sizeof header); wipe(json, sizeof json);
}

/* DNS: one uncompressed question, bounded labels, A local answer / AAAA NODATA.
 * No recursion, compression traversal, arbitrary query reflection, or outside bind. */
static void dns_request(void) {
    unsigned char q[513], out[528]; struct sockaddr_in peer; socklen_t plen = sizeof peer;
    ssize_t got = recvfrom(p.dns_fd, q, sizeof q, 0, (struct sockaddr *)&peer, &plen);
    if (got < 12 || got > 512) return;
    size_t n = (size_t)got;
    if ((q[2] & 0xfe) || (q[3] & 0xcf) || q[4] || q[5] != 1 || q[6] || q[7] || q[8] || q[9] || q[10] || q[11] > 1) return;
    size_t i = 12, name_len = 0;
    while (i < n && q[i]) {
        size_t label = q[i++];
        if (label > 63 || i + label >= n || (name_len += label + 1) > 253) return;
        i += label;
    }
    if (i >= n || i + 5 > n) return;
    ++i;
    unsigned type = (unsigned)q[i] * 256 + q[i + 1], cls = (unsigned)q[i + 2] * 256 + q[i + 3];
    size_t question_end = i + 4;
    if (q[11]) {
        /* Optional single EDNS0 OPT: validate length, never reflect its options.
         * No compression, additional questions, resource records or EDNS versions. */
        size_t at = question_end;
        if (n - at < 11 || q[at] || q[at + 1] || q[at + 2] != 41 || q[at + 5] || q[at + 6]) return;
        size_t opt_len = (size_t)q[at + 9] * 256 + q[at + 10];
        if (at + 11 + opt_len != n) return;
    } else if (question_end != n) return;
    memcpy(out, q, question_end); out[2] = (unsigned char)(0x84 | (q[2] & 1)); out[3] = 0;
    out[10] = out[11] = 0;
    bool answer = cls == 1 && type == 1;
    out[6] = 0; out[7] = answer ? 1 : 0;
    size_t len = question_end;
    if (answer) {
        const unsigned char rr[] = {0xc0,0x0c,0,1,0,1,0,0,0,0,0,4};
        memcpy(out + len, rr, sizeof rr); len += sizeof rr;
        memcpy(out + len, &p.addr.s_addr, 4); len += 4;
    }
    sendto(p.dns_fd, out, len, 0, (struct sockaddr *)&peer, plen);
}
static void worker(void) {
    while (!atomic_load(&p.stopping)) {
        fd_set r; FD_ZERO(&r); FD_SET(p.http_fd, &r); FD_SET(p.dns_fd, &r);
        int maxfd = p.http_fd > p.dns_fd ? p.http_fd : p.dns_fd;
        struct timeval tv = {.tv_sec = 0, .tv_usec = 100000};
        int n = select(maxfd + 1, &r, NULL, NULL, &tv);
        if (atomic_load(&p.stopping)) break;
        if (n < 0) { if (errno == EINTR) continue; break; }
        if (!n) continue;
        if (FD_ISSET(p.dns_fd, &r)) dns_request();
        if (FD_ISSET(p.http_fd, &r)) {
            int fd = accept(p.http_fd, NULL, NULL);
            if (fd < 0) continue;
            if (fd >= FD_SETSIZE) { close(fd); continue; }
            if (fcntl(fd, F_SETFL, O_NONBLOCK) < 0) { close(fd); continue; }
            if (!atomic_load(&p.stopping)) http_client(fd);
            /* stop only signals/shuts down, worker owns close. No fd-reuse race. */
            shutdown(fd, SHUT_RDWR); close(fd);
        }
    }
}
#ifdef HOST_TEST
static void *entry(void *arg) { (void)arg; worker(); return NULL; }
esp_err_t provision_portal_test_ports(unsigned http_port, unsigned dns_port) {
    if (p.running || http_port < 1024 || http_port > 65535 || dns_port < 1024 || dns_port > 65535 || http_port == dns_port) return ESP_ERR_INVALID_ARG;
    p.http_port = http_port; p.dns_port = dns_port; return ESP_OK;
}
#else
static void entry(void *arg) { (void)arg; worker(); xSemaphoreGive(p.done); vTaskDelete(NULL); }
#endif
static int bind_socket(int type, unsigned port) {
    int fd = socket(AF_INET, type, 0);
    if (fd < 0) return -1;
    if (fd >= FD_SETSIZE) { close(fd); return -1; }
#if defined(ESP_PLATFORM) && CONFIG_CAB_R1_WSS
    /* lwIP can accept a local-address packet arriving on another netif. Bind
     * both TCP and UDP PCBs to the AP's actual input/output interface before any
     * address bind/listen, and fail closed if physical confinement fails. */
    struct ifreq interface = {0};
    if (wifi_link_provision_ap_ifname(interface.ifr_name, sizeof interface.ifr_name) != ESP_OK ||
        !interface.ifr_name[0] || !memchr(interface.ifr_name, 0, sizeof interface.ifr_name) ||
        setsockopt(fd, SOL_SOCKET, SO_BINDTODEVICE, &interface, sizeof interface) != 0) {
        close(fd);
        return -1;
    }
#endif
    int yes = 1; setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof yes);
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons((uint16_t)port), .sin_addr = p.addr};
    if (bind(fd, (struct sockaddr *)&a, sizeof a) || fcntl(fd, F_SETFL, O_NONBLOCK) < 0 ||
        (type == SOCK_STREAM && listen(fd, 3))) { close(fd); return -1; }
    return fd;
}
esp_err_t provision_portal_start(const char *ap_ip, const char *csrf_hex, const provision_portal_ops_t *ops) {
    if (p.running) return ESP_ERR_INVALID_STATE;
    if (!ap_ip || !csrf_hex || !ops || !ops->status || !ops->scan || !ops->submit || !ops->cancel || !ops->rescan || strlen(csrf_hex) != 64) return ESP_ERR_INVALID_ARG;
#ifdef HOST_TEST
    if (strcmp(ap_ip, "127.0.0.1") && strcmp(ap_ip, "192.168.4.1")) return ESP_ERR_INVALID_ARG;
#else
    if (strcmp(ap_ip, "192.168.4.1")) return ESP_ERR_INVALID_ARG;
#endif
    for (size_t i = 0; i < 64; ++i) if (!((csrf_hex[i] >= '0' && csrf_hex[i] <= '9') || (csrf_hex[i] >= 'a' && csrf_hex[i] <= 'f'))) return ESP_ERR_INVALID_ARG;
    if (inet_pton(AF_INET, ap_ip, &p.addr) != 1) return ESP_ERR_INVALID_ARG;
    strcpy(p.ip, ap_ip); strcpy(p.token, csrf_hex); p.ops = *ops;
    snprintf(p.host_port, sizeof p.host_port, "%s:%u", ap_ip, p.http_port);
    snprintf(p.origin, sizeof p.origin, "http://%s", ap_ip);
    /* Test browser origin includes high port; production origin is EXACT http://APIP. */
#ifdef HOST_TEST
    if (p.http_port != 80) snprintf(p.origin, sizeof p.origin, "http://%s:%u", ap_ip, p.http_port);
#endif
    atomic_store(&p.stopping, false);
    p.http_fd = bind_socket(SOCK_STREAM, p.http_port);
    if (p.http_fd < 0) goto fail;
    p.dns_fd = bind_socket(SOCK_DGRAM, p.dns_port);
    if (p.dns_fd < 0) goto fail;
#ifdef HOST_TEST
    if (pthread_create(&p.thread, NULL, entry, NULL)) goto fail;
#else
    p.done = xSemaphoreCreateBinary(); if (!p.done) goto fail;
    /* Request buffers are ~8KiB; reserve headroom for libc and callback snapshots. */
    if (xTaskCreate(entry, "setup_portal", 14336, NULL, 4, &p.task) != pdPASS) { vSemaphoreDelete(p.done); p.done = NULL; goto fail; }
#endif
    p.running = true; return ESP_OK;
 fail:
    if (p.http_fd >= 0) close(p.http_fd);
    if (p.dns_fd >= 0) close(p.dns_fd);
    p.http_fd = p.dns_fd = -1; wipe(p.token, sizeof p.token); wipe(&p.ops, sizeof p.ops);
    return ESP_FAIL;
}
esp_err_t provision_portal_stop(void) {
    if (!p.running) return ESP_OK;
#ifdef HOST_TEST
    if (pthread_equal(pthread_self(), p.thread)) return ESP_ERR_INVALID_STATE;
#else
    if (xTaskGetCurrentTaskHandle() == p.task) return ESP_ERR_INVALID_STATE;
#endif
    atomic_store(&p.stopping, true);
    shutdown(p.http_fd, SHUT_RDWR); shutdown(p.dns_fd, SHUT_RDWR);
    /* Active client is worker-owned; wait_fd polls stopping within 100ms.
     * Never shut down a copied descriptor that the worker may already close/reuse. */
#ifdef HOST_TEST
    pthread_join(p.thread, NULL);
#else
    xSemaphoreTake(p.done, portMAX_DELAY); vSemaphoreDelete(p.done); p.done = NULL; p.task = NULL;
#endif
    close(p.http_fd); close(p.dns_fd); p.http_fd = p.dns_fd = -1;
    p.running = false; wipe(p.token, sizeof p.token); wipe(&p.ops, sizeof p.ops);
    return ESP_OK;
}
