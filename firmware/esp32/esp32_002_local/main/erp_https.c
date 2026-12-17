#include "erp_https.h"
#include "esp_log.h"

#include <limits.h>
#include <stdatomic.h>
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
#if CONFIG_CAB_ETHERNET_ONLY
#include "esp_tls_errors.h"
#include <sys/time.h>
#if CONFIG_ESP_TLS_CLIENT_SESSION_TICKETS
#include "erp_tls_resume.h"
#endif
#endif
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lwip/dns.h"
#include "lwip/tcpip.h"

#if !CONFIG_CAB_ETHERNET_W5500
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
#endif

#if CONFIG_CAB_ETHERNET_W5500
#include "wifi_link.h"
#include "ethernet_link.h"
#include "esp_netif.h"
#include "esp_random.h"
#include "lwip/sockets.h"
#include <sys/time.h>

/* Only the two native IPv4/DHCP interfaces use this resolver. lwIP's public
 * gethostbyname selects a GLOBAL DNS/cache, even with per-netif DNS storage.
 * Never change that global state or temporarily promote a candidate route. */
typedef struct {
    network_transport_t route;
    uint32_t epoch;
    esp_netif_t *netif;
    struct ifreq interface;
} native_binding_t;
static bool native_valid(const native_binding_t *b)
{
    return b && b->epoch && b->netif && ((b->route == NETWORK_WIFI && wifi_link_has_ip() && wifi_link_session() == b->epoch && wifi_link_netif() == b->netif) ||
        (b->route == NETWORK_ETHERNET && ethernet_link_has_ip() && ethernet_link_session() == b->epoch && ethernet_link_netif() == b->netif));
}
static esp_err_t native_capture(network_transport_t route, native_binding_t *b)
{
    memset(b, 0, sizeof *b); b->route = route;
    bool ok = false;
    if (route == NETWORK_WIFI) {
        b->epoch = wifi_link_session(); b->netif = wifi_link_netif();
        ok = wifi_link_get_ifname(b->interface.ifr_name, sizeof b->interface.ifr_name) == ESP_OK;
    } else if (route == NETWORK_ETHERNET) {
        b->epoch = ethernet_link_session(); b->netif = ethernet_link_netif();
        ok = ethernet_link_get_ifname(b->interface.ifr_name, sizeof b->interface.ifr_name) == ESP_OK;
    }
    return ok && b->netif && b->interface.ifr_name[0] && native_valid(b) ? ESP_OK : ESP_ERR_INVALID_STATE;
}
static unsigned dns_u16(const unsigned char *p) { return ((unsigned)p[0] << 8) | p[1]; }
/* Bounded DNS name expansion; compression loops and oversized labels fail. */
static bool native_dns_name(const unsigned char *p, size_t n, size_t *offset, char out[128])
{
    size_t at = *offset, used = 0, end = 0;
    for (unsigned steps = 0; steps < 128; ++steps) {
        if (at >= n) return false;
        unsigned len = p[at++];
        if ((len & 0xc0) == 0xc0) {
            if (at >= n) return false;
            if (!end) end = at + 1;
            at = ((len & 0x3f) << 8) | p[at]; continue;
        }
        if (len & 0xc0 || len > 63 || at + len > n) return false;
        if (!len) { out[used] = 0; *offset = end ? end : at; return true; }
        if (used && used < 127) out[used++] = '.';
        if (used + len >= 128) return false;
        for (unsigned i = 0; i < len; ++i) {
            unsigned char c = p[at++];
            if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
            out[used++] = (char)c;
        }
    }
    return false;
}
static esp_err_t native_dns_answer(const unsigned char *p, size_t n, const unsigned char *q, size_t qn, char address[48])
{
    if (n < qn || memcmp(p, q, 2) || !(p[2] & 0x80) || (p[2] & 0x7a) || (p[3] & 0x0f) ||
        dns_u16(p + 4) != 1 || memcmp(p + 12, q + 12, qn - 12)) return ESP_ERR_INVALID_RESPONSE;
    unsigned count = dns_u16(p + 6);
    if (!count || count > 16) return ESP_ERR_INVALID_RESPONSE;
    size_t off = 12; char wanted[128];
    if (!native_dns_name(q, qn, &off, wanted)) return ESP_ERR_INVALID_RESPONSE;
    off = qn;
    /* Accept only records owned by the question or its bounded CNAME chain.
     * No additional-section address, unrelated answer or cached result is used. */
    for (unsigned i = 0; i < count; ++i) {
        char owner[128];
        if (!native_dns_name(p, n, &off, owner) || off + 10 > n) return ESP_ERR_INVALID_RESPONSE;
        unsigned type = dns_u16(p + off), klass = dns_u16(p + off + 2), len = dns_u16(p + off + 8);
        off += 10;
        if (off + len > n) return ESP_ERR_INVALID_RESPONSE;
        if (klass == 1 && !strcmp(owner, wanted)) {
            if (type == 1 && len == 4) {
                if (!p[off] || p[off] >= 224 || p[off] == 127) return ESP_ERR_INVALID_RESPONSE;
                snprintf(address, 48, "%u.%u.%u.%u", p[off], p[off+1], p[off+2], p[off+3]); return ESP_OK;
            }
            if (type == 5) {
                size_t next = off;
                if (!native_dns_name(p, n, &next, wanted) || next != off + len) return ESP_ERR_INVALID_RESPONSE;
            }
        }
        off += len;
    }
    return ESP_ERR_INVALID_RESPONSE;
}
static esp_err_t native_dns_resolve(const native_binding_t *b, const char *host, uint32_t timeout_ms, char address[48], int *dns_ms)
{
    unsigned char query[160] = {0}, reply[512];
    uint32_t id = esp_random(); query[0] = id >> 8; query[1] = id; query[2] = 1; query[5] = 1;
    size_t qn = 12; const char *label = host;
    while (*label) {
        const char *dot = strchr(label, '.'); size_t len = dot ? (size_t)(dot - label) : strlen(label);
        if (!len || len > 63 || qn + len + 6 > sizeof query) return ESP_ERR_INVALID_ARG;
        query[qn++] = (unsigned char)len; memcpy(query + qn, label, len); qn += len;
        if (!dot) break;
        label = dot + 1;
    }
    query[qn++] = 0; query[qn++] = 0; query[qn++] = 1; query[qn++] = 0; query[qn++] = 1;
    int64_t deadline = esp_timer_get_time() + (int64_t)timeout_ms * 1000;
    esp_err_t result = ESP_FAIL;
    for (int server = ESP_NETIF_DNS_MAIN; server <= ESP_NETIF_DNS_BACKUP; ++server) {
        esp_netif_dns_info_t dns;
        if (!native_valid(b)) return ESP_ERR_INVALID_STATE;
        if (esp_timer_get_time() >= deadline) return ESP_ERR_TIMEOUT;
        if (esp_netif_get_dns_info(b->netif, server, &dns) != ESP_OK || dns.ip.type != ESP_IPADDR_TYPE_V4 || !dns.ip.u_addr.ip4.addr) continue;
        int64_t resolver_started = dns_ms ? esp_timer_get_time() : 0;
        int fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (fd < 0) return ESP_FAIL;
        struct sockaddr_in peer = {.sin_family = AF_INET, .sin_port = htons(53), .sin_addr.s_addr = dns.ip.u_addr.ip4.addr};
        int64_t remaining = deadline - esp_timer_get_time();
        if (remaining <= 0) { close(fd); return ESP_ERR_TIMEOUT; }
        struct timeval slice = {.tv_sec = 0, .tv_usec = remaining < 250000 ? (long)remaining : 250000};
        if (setsockopt(fd, SOL_SOCKET, SO_BINDTODEVICE, &b->interface, sizeof b->interface) ||
            setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &slice, sizeof slice) ||
            setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &slice, sizeof slice) ||
            connect(fd, (struct sockaddr *)&peer, sizeof peer) || send(fd, query, qn, 0) != (int)qn) {
            close(fd); return ESP_FAIL;
        }
        /* Connected UDP filters both remote DNS IP and port. One query, bounded
         * response; truncated/TCP-only/IPv6-only DNS fails closed (no fallback). */
        int64_t until = server == ESP_NETIF_DNS_MAIN ? esp_timer_get_time() + (int64_t)timeout_ms * 500 : deadline;
        while (esp_timer_get_time() < until && esp_timer_get_time() < deadline && native_valid(b)) {
            int64_t remain = (until < deadline ? until : deadline) - esp_timer_get_time();
            if (remain <= 0) break;
            slice.tv_usec = remain < 250000 ? (long)remain : 250000;
            if (setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &slice, sizeof slice)) break;
            int got = recv(fd, reply, sizeof reply, 0);
            if (got >= 0) {
                if (got >= 2 && !memcmp(reply, query, 2)) { result = native_dns_answer(reply, (size_t)got, query, qn, address); break; }
            } else if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) break;
        }
        close(fd);
        if (dns_ms) dns_ms[server == ESP_NETIF_DNS_MAIN ? 0 : 1] =
            (int)((esp_timer_get_time() - resolver_started) / 1000);
        if (!native_valid(b)) return ESP_ERR_INVALID_STATE;
        if (esp_timer_get_time() >= deadline) return ESP_ERR_TIMEOUT;
        if (result == ESP_OK) return ESP_OK;
    }
    return esp_timer_get_time() >= deadline ? ESP_ERR_TIMEOUT : result;
}
esp_err_t https_dns_probe(const char *host, uint32_t timeout_ms)
{
    if (!host || !*host || strlen(host) >= 128 || !timeout_ms || timeout_ms > 8000) return ESP_ERR_INVALID_ARG;
    native_binding_t binding;
    esp_err_t e = native_capture(NETWORK_WIFI, &binding);
    char address[48];
    return e == ESP_OK ? native_dns_resolve(&binding, host, timeout_ms, address, NULL) : e;
}
#endif

/* Public transport decorator: every native TLS operation is bounded even when
 * esp_http_client stays inside its own header/body read loop. No cross-task close,
 * no private HTTP/TLS structures, and no replacement certificate verifier. */
typedef struct {
    esp_transport_handle_t base;
    int64_t deadline;
    bool expired, closed;
#if CONFIG_CAB_ETHERNET_ONLY
    uint32_t cold_reply_us;
    bool measure_cold;
#if CONFIG_ESP_TLS_CLIENT_SESSION_TICKETS
    bool resume_eligible, resume_offered, resume_recorded;
    const char *resume_hostname;
#endif
    int64_t connect_started;
    https_cold_timing_t cold;
#endif
    const char *stage;
#if CONFIG_CAB_ETHERNET_W5500
    native_binding_t binding;
    bool bound, track_route;
    uint32_t generation;
#endif
} deadline_transport_t;
static int deadline_budget(deadline_transport_t *d, int requested)
{
#if CONFIG_CAB_ETHERNET_W5500
    if (d->bound && (!native_valid(&d->binding) || (d->track_route &&
        (!network_manager_is_current(d->generation) || network_manager_transport() != d->binding.route)))) {
        errno = ENETDOWN; return -1;
    }
#endif
    int64_t us = d->deadline - esp_timer_get_time();
    if (us <= 0) { d->expired = true; errno = ETIMEDOUT; return -1; }
    int ms = (int)((us + 999) / 1000);
    return requested < 0 || requested > ms ? ms : requested;
}
/* HTTP headers and their short JSON body are separate writes in IDF. Keep
 * Nagle from holding the body while the previous TLS record is unacknowledged. */
#if CONFIG_CAB_ETHERNET_ONLY
static void set_ethernet_nodelay(deadline_transport_t *d)
{
    if (!d->bound || d->binding.route != NETWORK_ETHERNET) return;
    int fd = esp_transport_get_socket(d->base);
    int enabled = 1;
    if (fd < 0 || setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &enabled, sizeof enabled) < 0)
        ESP_LOGW("erp_https", "TCP_NODELAY unavailable on Ethernet TLS socket");
}
#endif
static int deadline_connect(esp_transport_handle_t t, const char *host, int port, int timeout)
{
    deadline_transport_t *d = esp_transport_get_context_data(t); d->stage = "connect_tls";
    int ms = deadline_budget(d, timeout);
#if CONFIG_CAB_ETHERNET_ONLY
    if (d->measure_cold && d->connect_started < 0) d->connect_started = esp_timer_get_time();
#endif
    int ret = ms < 0 ? -1 : esp_transport_connect(d->base, host, port, ms);
#if CONFIG_CAB_ETHERNET_ONLY
    if (ret == 0) {
#if CONFIG_ESP_TLS_CLIENT_SESSION_TICKETS
        if (d->resume_offered && !erp_tls_resume_check(d->resume_hostname, 443, d->generation, d->binding.epoch)) return -1;
#endif
        if (d->measure_cold) d->cold.connect_ms = (int)((esp_timer_get_time() - d->connect_started) / 1000);
        set_ethernet_nodelay(d);
    }
#endif
    return ret;
}
static int deadline_async(esp_transport_handle_t t, const char *host, int port, int timeout)
{
    deadline_transport_t *d = esp_transport_get_context_data(t); d->stage = "connect_tls";
    int ms = deadline_budget(d, timeout);
#if CONFIG_CAB_ETHERNET_ONLY
    if (d->measure_cold && d->connect_started < 0) d->connect_started = esp_timer_get_time();
#endif
    int ret = ms < 0 ? -1 : esp_transport_connect_async(d->base, host, port, ms);
#if CONFIG_CAB_ETHERNET_ONLY
    if (ret == 1) {
#if CONFIG_ESP_TLS_CLIENT_SESSION_TICKETS
        if (d->resume_offered && !erp_tls_resume_check(d->resume_hostname, 443, d->generation, d->binding.epoch)) return -1;
#endif
        if (d->measure_cold) d->cold.connect_ms = (int)((esp_timer_get_time() - d->connect_started) / 1000);
        set_ethernet_nodelay(d);
    }
#endif
    return ret;
}
/* The native TLS handshake reads internally. These decorators first see
 * application response reads after esp_http_client has written the request. */
static void begin_http_read(deadline_transport_t *d)
{
#if CONFIG_CAB_ETHERNET_ONLY
    if (d->cold_reply_us) {
        if (d->measure_cold) d->cold.read_at_us = esp_timer_get_time();
        const int64_t reply = esp_timer_get_time() + d->cold_reply_us;
        if (reply < d->deadline) d->deadline = reply;
        d->cold_reply_us = 0;
    }
#else
    (void)d;
#endif
}
static int deadline_read(esp_transport_handle_t t, char *buf, int len, int timeout)
{
    deadline_transport_t *d = esp_transport_get_context_data(t); d->stage = "read";
    begin_http_read(d);
    int ms = deadline_budget(d, timeout);
    int ret = ms < 0 ? -1 : esp_transport_read(d->base, buf, len, ms);
#if CONFIG_CAB_ETHERNET_ONLY
    if (ret > 0 && d->measure_cold && d->cold.first_ms < 0 && d->cold.read_at_us >= 0)
        d->cold.first_ms = (int)((esp_timer_get_time() - d->cold.read_at_us) / 1000);
#endif
    return ret;
}
static int deadline_write(esp_transport_handle_t t, const char *buf, int len, int timeout)
{
    deadline_transport_t *d = esp_transport_get_context_data(t); d->stage = "write";
    int ms = deadline_budget(d, timeout);
    return ms < 0 ? -1 : esp_transport_write(d->base, buf, len, ms);
}
static int deadline_poll_read(esp_transport_handle_t t, int timeout)
{
    deadline_transport_t *d = esp_transport_get_context_data(t); d->stage = "wait_read";
    begin_http_read(d);
    int ms = deadline_budget(d, timeout);
    return ms < 0 ? -1 : esp_transport_poll_read(d->base, ms);
}
static int deadline_poll_write(esp_transport_handle_t t, int timeout)
{
    deadline_transport_t *d = esp_transport_get_context_data(t); d->stage = "wait_write";
    int ms = deadline_budget(d, timeout);
    return ms < 0 ? -1 : esp_transport_poll_write(d->base, ms);
}
static int deadline_close(esp_transport_handle_t t)
{
    deadline_transport_t *d = esp_transport_get_context_data(t);
    d->closed = true;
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
#if CONFIG_CAB_ETHERNET_W5500
    if (d->bound) esp_transport_ssl_set_interface_name(d->base, &d->binding.interface);
#endif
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

typedef struct {
    esp_http_client_handle_t client;
    esp_transport_handle_t custom;
    deadline_transport_t bounded;
    http_response_t response;
    char hostname[128];
    int64_t last_use;
} post_connection_t;

static void close_post_connection(post_connection_t *connection)
{
    if (connection->client) esp_http_client_cleanup(connection->client);
    /* ESP-IDF closes the custom transport but leaves destruction to its caller. */
    if (connection->custom) esp_transport_destroy(connection->custom);
    *connection = (post_connection_t){0};
}

static esp_err_t post_native(const char *url, const char *json, const char *authorization,
                     char *response, size_t capacity, int *status, https_diagnostics_t *diagnostics,
                     int selected_route, post_connection_t *connection, bool retain, int64_t latest_finish)
{
    if (diagnostics) *diagnostics = (https_diagnostics_t){.stage = "setup"};
#if !CONFIG_ESP_HTTP_CLIENT_ENABLE_CUSTOM_TRANSPORT
    if (diagnostics) return ESP_ERR_NOT_SUPPORTED; /* Never silently lose deadline. */
#if CONFIG_CAB_ETHERNET_W5500
    return ESP_ERR_NOT_SUPPORTED;
#endif
#endif
    if (!url || strncmp(url, "https://", 8) != 0 || !json || !response || !capacity || !status) {
        return ESP_ERR_INVALID_ARG;
    }
    const size_t length = strlen(json);
    if (length > INT_MAX) return ESP_ERR_INVALID_SIZE;

    response[0] = '\0';
    *status = 0;
    bool pin = diagnostics != NULL;
    int64_t request_deadline = 0;
#if CONFIG_CAB_ETHERNET_ONLY
    /* Share one deadline across DNS and HTTP for normal ERP posts. Firmware
     * image streaming and local provisioning have independent deadlines. */
    if (selected_route == NETWORK_ETHERNET && (retain || latest_finish)) {
        request_deadline = esp_timer_get_time() + 8000000;
        if (latest_finish && latest_finish < request_deadline) request_deadline = latest_finish;
    }
#else
    (void)latest_finish;
#endif
#if CONFIG_CAB_ETHERNET_W5500
    pin = true;
#endif
    const char *path = strchr(url + 8, '/');
    const size_t name_len = path ? (size_t)(path - (url + 8)) : strlen(url + 8);
    if (!name_len || name_len >= sizeof connection->hostname) return ESP_ERR_INVALID_ARG;
#if CONFIG_CAB_ETHERNET_W5500
#if CONFIG_CAB_ETHERNET_ONLY && CONFIG_ESP_TLS_CLIENT_SESSION_TICKETS
    if (retain && connection->client)
        erp_tls_resume_check(connection->hostname, 443, network_manager_generation(), ethernet_link_session());
#endif
    if (connection->client && (strncmp(connection->hostname, url + 8, name_len) ||
        connection->hostname[name_len] || !native_valid(&connection->bounded.binding) ||
        !network_manager_is_current(connection->bounded.generation) ||
        connection->bounded.binding.route != (network_transport_t)selected_route ||
        esp_timer_get_time() - connection->last_use >= 15000000)) {
        close_post_connection(connection);
    }
#else
    (void)selected_route;
#endif
    deadline_transport_t *bounded = &connection->bounded;
    http_response_t *body = &connection->response;
    *body = (http_response_t){.body = response, .capacity = capacity, .diagnostics = diagnostics};
    esp_err_t error = ESP_OK;
    bounded->stage = "setup";
#if CONFIG_CAB_ETHERNET_ONLY
    const int64_t exchange_deadline = request_deadline;
    const char *leaf = path ? strrchr(path, '/') : NULL;
    uint32_t reply_us = 0;
    if (request_deadline && leaf) {
        if (!strcmp(leaf, "/result")) reply_us = 2000000;
        if (!strcmp(leaf, "/poll") && strcmp(json, "{}")) reply_us = 1500000;
    }
    bool optional = request_deadline && leaf &&
        (!strcmp(leaf, "/events") || !strcmp(leaf, "/manifest"));
    if (connection->client && (reply_us || optional)) {
        int64_t warm_deadline = esp_timer_get_time() + (reply_us ? reply_us : 2500000);
        if (warm_deadline < request_deadline) request_deadline = warm_deadline;
    }
    bounded->cold_reply_us = connection->client ? 0 : reply_us;
    bounded->measure_cold = !connection->client && reply_us && diagnostics && retain;
    if (bounded->measure_cold) {
        bounded->connect_started = -1;
        bounded->cold = (https_cold_timing_t){.dns_ms={-1,-1}, .connect_ms=-1, .first_ms=-1, .read_at_us=-1};
    }
#endif
    if (connection->client) {
        if (diagnostics) diagnostics->reused = true;
#if CONFIG_CAB_ETHERNET_W5500
        /* Keep the same HTTP/1.1 connection, pinned peer, Host and TLS authority.
         * Only update the path. On a stale socket the POST fails without replay. */
        error = esp_http_client_set_url(connection->client, path ? path : "/");
#endif
    } else {
        char address[48], pinned_url[256];
        const char *connect_url = url;
        memcpy(connection->hostname, url + 8, name_len);
        connection->hostname[name_len] = 0;
        char *hostname = connection->hostname;
#if CONFIG_CAB_ETHERNET_W5500
        if (diagnostics) diagnostics->stage = "bind";
        error = native_capture((network_transport_t)selected_route, &bounded->binding);
        if (error != ESP_OK) return error;
        bounded->bound = true;
        bounded->track_route = retain;
        if (retain) bounded->generation = network_manager_generation();
#endif
        if (pin) {
            /* Pin the bounded DNS result. Connecting to a numeric IP
             * prevents esp-tls from entering another unbounded getaddrinfo. TLS SNI
             * and verification name, and HTTP Host, remain the ORIGINAL authority. */
            for (const char *c = hostname; *c; ++c) if (!((*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') ||
                (*c >= '0' && *c <= '9') || *c == '.' || *c == '-')) return ESP_ERR_INVALID_ARG;
            int64_t dns_started = esp_timer_get_time();
            if (diagnostics) diagnostics->stage = "dns";
#if CONFIG_CAB_ETHERNET_W5500
            uint32_t dns_budget = 5000;
            if (request_deadline) {
                int64_t remaining = request_deadline - dns_started;
                if (remaining <= 0) return ESP_ERR_TIMEOUT;
                if (remaining < 5000000) dns_budget = (uint32_t)((remaining + 999) / 1000);
            }
            int *dns_ms = NULL;
#if CONFIG_CAB_ETHERNET_ONLY
            if (bounded->measure_cold) dns_ms = bounded->cold.dns_ms;
#endif
            esp_err_t e = native_dns_resolve(&bounded->binding, hostname, dns_budget, address, dns_ms);
#else
            esp_err_t e = dns_resolve(hostname, 5000, address);
#endif
            if (diagnostics) {
                diagnostics->dns_ms = (uint32_t)((esp_timer_get_time() - dns_started) / 1000);
                diagnostics->dns_error = e;
            }
            if (e != ESP_OK) return e;
            if (diagnostics) diagnostics->stage = "setup";
            bool v6 = strchr(address, ':') != NULL;
            int written = snprintf(pinned_url, sizeof pinned_url, "https://%s%s%s%s", v6 ? "[" : "", address, v6 ? "]" : "", path ? path : "/");
            if (written < 0 || written >= (int)sizeof pinned_url) return ESP_ERR_INVALID_SIZE;
            connect_url = pinned_url;
        }
        /* Preserve the existing 20s TLS budget, separate from <=5s DNS. */
        bounded->deadline = request_deadline ? request_deadline : esp_timer_get_time() + 20000000;
        connection->custom = pin ? deadline_create(bounded, hostname) : NULL;
        if (pin && !connection->custom) return ESP_ERR_NO_MEM;
#if CONFIG_CAB_ETHERNET_ONLY && CONFIG_ESP_TLS_CLIENT_SESSION_TICKETS
        bounded->resume_eligible = retain && selected_route == NETWORK_ETHERNET && pin;
        if (bounded->resume_eligible) {
            bounded->resume_hostname = hostname;
            erp_tls_resume_check(hostname, 443, bounded->generation, bounded->binding.epoch);
            bounded->resume_offered = erp_tls_resume_offer(bounded->base);
        }
#endif
        esp_http_client_config_t config = {
#if CONFIG_ESP_HTTP_CLIENT_ENABLE_CUSTOM_TRANSPORT
            .transport = connection->custom,
#endif
            .url = connect_url,
            .common_name = pin ? hostname : NULL,
            .method = HTTP_METHOD_POST,
            .crt_bundle_attach = esp_crt_bundle_attach,
            .timeout_ms = 8000,
            .is_async = pin,
            .disable_auto_redirect = true,
            .max_authorization_retries = -1,
            .event_handler = receive,
            .user_data = body,
        };
        connection->client = esp_http_client_init(&config);
        if (!connection->client) { close_post_connection(connection); return ESP_ERR_NO_MEM; }
    }
    esp_http_client_handle_t client = connection->client;
    bounded->deadline = request_deadline ? request_deadline : esp_timer_get_time() + 20000000;
    if (pin) body->deadline = bounded->deadline;

    if (error == ESP_OK) error = esp_http_client_set_header(client, "Content-Type", "application/json");
    if (error == ESP_OK && pin) error = esp_http_client_set_header(client, "Host", connection->hostname);
    if (error == ESP_OK && authorization && *authorization) {
        error = esp_http_client_set_header(client, "Authorization", authorization);
    }
    if (error == ESP_OK) error = esp_http_client_set_post_field(client, json, (int)length);
#if CONFIG_CAB_ETHERNET_ONLY
    /* Stamp each ticketed business poll once. Include a cold TLS handshake in
     * the measured age so the server can fall back when the deadline is near. */
    static const char sent_at_key[] = "X-ADH-Poll-Sent-At-Ms";
    bool poll_stamped = false;
    if (error == ESP_OK && retain && selected_route == NETWORK_ETHERNET && path &&
        strncmp(path, "/api/lockers/gateway/", sizeof("/api/lockers/gateway/") - 1) == 0 &&
        leaf && !strcmp(leaf, "/poll") && strcmp(json, "{}")) {
        struct timeval tv;
        if (gettimeofday(&tv, NULL) == 0 && tv.tv_sec >= 1735689600 && tv.tv_sec < 10000000000LL) {
            char stamp[24];
            if (snprintf(stamp, sizeof stamp, "%lld", (long long)tv.tv_sec * 1000 + tv.tv_usec / 1000) == 13)
                poll_stamped = esp_http_client_set_header(client, sent_at_key, stamp) == ESP_OK;
        }
    }
#endif
    bounded->stage = "http_sdk";
    if (error == ESP_OK && !pin) error = esp_http_client_perform(client);
    else if (error == ESP_OK) {
        do {
            if (esp_timer_get_time() >= bounded->deadline) { error = ESP_ERR_TIMEOUT; break; }
            error = esp_http_client_perform(client);
            if (body->error != ESP_OK) { error = body->error; break; }
            int64_t finished = esp_timer_get_time();
            if (finished >= bounded->deadline) {
#if CONFIG_CAB_ETHERNET_ONLY
                /* A bounded socket read can finish at the edge of its budget.
                 * Keep a verified reply already delivered by this perform call.
                 * Never issue another read, relax the outer retry deadline, or
                 * override an incomplete message or an actual transport failure. */
                if (reply_us && !bounded->expired && error == ESP_OK && body->used &&
                    finished < exchange_deadline && finished - bounded->deadline <= 20000 &&
                    esp_http_client_get_status_code(client) == 200 &&
                    esp_http_client_is_complete_data_received(client)) {
                    if (diagnostics) diagnostics->complete_at_edge = true;
                    break;
                }
#endif
                error = ESP_ERR_TIMEOUT;
                break;
            }
            if (error == ESP_ERR_HTTP_EAGAIN) vTaskDelay(1);
        } while (error == ESP_ERR_HTTP_EAGAIN);
    }
    if (body->error != ESP_OK) {
        error = body->error;
    } else if (error == ESP_OK && !esp_http_client_is_complete_data_received(client)) {
        error = ESP_ERR_INVALID_RESPONSE;
    }
#if CONFIG_CAB_ETHERNET_ONLY
    /* IDF retains headers on this handle for the next result or telemetry POST. */
    if (poll_stamped && esp_http_client_delete_header(client, sent_at_key) != ESP_OK) retain = false;
#endif
    *status = esp_http_client_get_status_code(client);
    if (diagnostics) {
#if CONFIG_CAB_ETHERNET_ONLY
        if (bounded->measure_cold) {
            diagnostics->cold = bounded->cold;
            diagnostics->cold_measured = true;
        }
#endif
        diagnostics->received_bytes = body->used;
        diagnostics->stage = error == ESP_OK && !bounded->expired ? "http_complete" : bounded->stage;
    }
    if (diagnostics && (error != ESP_OK || bounded->expired)) {
        /* Read before cleanup destroys the TLS error handle. Hostname and time
         * verification remain enabled (no insecure/skip_common_name options). */
        esp_http_client_get_and_clear_last_tls_error(client, &diagnostics->tls_error, &diagnostics->certificate_flags);
        /* Custom wrapper has its own error storage. Actual certificate errors
         * belong to native TLS base; read them before destroying either handle. */
        int tls_error = 0, flags = 0;
        esp_err_t native_error = esp_tls_get_and_clear_last_error(esp_transport_get_error_handle(bounded->base), &tls_error, &flags);
#if CONFIG_CAB_ETHERNET_ONLY
        /* These SDK reasons are socket-level connect/timeout errors. A generic
         * failure during TLS handshake is not enough to preserve the lease. */
        diagnostics->tcp_connect_failure = error == ESP_ERR_HTTP_CONNECT &&
            !strcmp(bounded->stage, "connect_tls") &&
            (native_error == ESP_ERR_ESP_TLS_FAILED_CONNECT_TO_HOST ||
             native_error == ESP_ERR_ESP_TLS_CONNECTION_TIMEOUT);
#else
        (void)native_error;
#endif
        if (tls_error) diagnostics->tls_error = tls_error;
        if (flags) diagnostics->certificate_flags = flags;
        if (bounded->expired) error = ESP_ERR_TIMEOUT;
    }
    if (bounded->expired) error = ESP_ERR_TIMEOUT;
#if CONFIG_CAB_ETHERNET_W5500
    if (!native_valid(&bounded->binding)) {
        if (diagnostics) diagnostics->stage = "link_changed";
        error = ESP_ERR_INVALID_STATE;
    }
#endif
#if CONFIG_CAB_ETHERNET_ONLY && CONFIG_ESP_TLS_CLIENT_SESSION_TICKETS
    if (bounded->resume_eligible) {
        /* IDF copied the imported session in TLS setup. Drop the borrower
         * before any cache invalidation/replacement while retaining this socket. */
        if (bounded->base) erp_tls_resume_detach(bounded->base);
        if (*status == 401 || *status == 403 || !native_valid(&bounded->binding) ||
            !network_manager_is_current(bounded->generation) ||
            (diagnostics && (diagnostics->certificate_flags || diagnostics->tls_error)) ||
            (error != ESP_OK && bounded->stage && !strcmp(bounded->stage, "connect_tls") &&
             !(diagnostics && diagnostics->tcp_connect_failure))) {
            erp_tls_resume_forget();
        } else if (!bounded->resume_recorded && error == ESP_OK && *status == 200 && !bounded->closed) {
            bounded->resume_recorded = true; /* Mbed TLS exports a session once. */
            erp_tls_resume_record(bounded->base, bounded->resume_offered, connection->hostname, 443,
                                  bounded->generation, bounded->binding.epoch);
        }
    }
#endif
    if (retain && error == ESP_OK && *status == 200 && !bounded->closed) {
        /* The IDF borrows the POST field; release the caller's pointer when idle. */
        (void)esp_http_client_set_post_field(client, "", 0);
        *body = (http_response_t){0};
        connection->last_use = esp_timer_get_time();
    } else {
        close_post_connection(connection);
    }
    return error;
}

#if CONFIG_CAB_ETHERNET_W5500
static post_connection_t erp_connection;
static atomic_flag erp_post_in_use = ATOMIC_FLAG_INIT;

void https_release_idle_connection(void)
{
    if (!atomic_flag_test_and_set(&erp_post_in_use)) {
        close_post_connection(&erp_connection);
        atomic_flag_clear(&erp_post_in_use);
    }
}

esp_err_t https_post_wifi(const char *url, const char *json, const char *authorization,
                     char *response, size_t capacity, int *status)
{ return post_native(url, json, authorization, response, capacity, status, NULL, NETWORK_WIFI, &(post_connection_t){0}, false, 0); }
esp_err_t https_post_ethernet(const char *url, const char *json, const char *authorization,
                     char *response, size_t capacity, int *status)
{
    return post_native(url, json, authorization, response, capacity, status, NULL, NETWORK_ETHERNET, &(post_connection_t){0}, false, 0);
}
esp_err_t https_post_observed_until(const char *url, const char *json, const char *authorization,
                     char *response, size_t capacity, int *status, https_diagnostics_t *diagnostics, int64_t latest_finish)
{
    network_transport_t route = network_manager_transport();
    if (route != NETWORK_ETHERNET && route != NETWORK_WIFI) return ESP_ERR_INVALID_STATE;
    /* Worker traffic is sequential. Independent concurrent callers still get an
     * isolated connection; no candidate, diagnostics or OTA stream shares it. */
    const char *origin = erp_gateway_origin();
    const size_t n = origin ? strlen(origin) : 0;
    if (authorization && *authorization && n && url && !strncmp(origin, url, n) && url[n] == '/' &&
        !atomic_flag_test_and_set(&erp_post_in_use)) {
        esp_err_t e = post_native(url, json, authorization, response, capacity, status, diagnostics,
                                  route, &erp_connection, true, latest_finish);
        atomic_flag_clear(&erp_post_in_use);
        return e;
    }
    return post_native(url, json, authorization, response, capacity, status, diagnostics, route, &(post_connection_t){0}, false, latest_finish);
}
esp_err_t https_post_observed(const char *url, const char *json, const char *authorization,
                     char *response, size_t capacity, int *status, https_diagnostics_t *diagnostics)
{ return https_post_observed_until(url,json,authorization,response,capacity,status,diagnostics,0); }
#endif
esp_err_t https_post(const char *url, const char *json, const char *authorization,
                     char *response, size_t capacity, int *status)
{
#if CONFIG_CAB_ETHERNET_W5500
    return https_post_observed(url, json, authorization, response, capacity, status, NULL);
#else
    return post_native(url, json, authorization, response, capacity, status, NULL, NETWORK_WIFI, &(post_connection_t){0}, false, 0);
#endif
}
esp_err_t https_post_diagnosed(const char *url, const char *json, const char *authorization,
                     char *response, size_t capacity, int *status, https_diagnostics_t *diagnostics)
{ return post_native(url, json, authorization, response, capacity, status, diagnostics, NETWORK_WIFI, &(post_connection_t){0}, false, 0); }

typedef struct {
    esp_http_client_handle_t client;
    ml307_tls_stream_t *cell;
    network_transport_t route;
    uint32_t generation;
    uint32_t received;
    int64_t deadline;
#if CONFIG_CAB_ETHERNET_W5500
    deadline_transport_t bounded;
    esp_transport_handle_t custom;
    char hostname[128], pinned_url[256];
#endif
} ota_stream_t;
static bool stream_valid(void *opaque)
{
    ota_stream_t *s = opaque;
    /* The signed, prevalidated manifest grants this bounded download, not a
     * physical-operation lease. A long transfer must not extend command rights. */
#if CONFIG_CAB_ETHERNET_W5500
    if (s && s->route != NETWORK_CELLULAR && (s->bounded.expired || !native_valid(&s->bounded.binding))) return false;
#endif
    return s && esp_timer_get_time() < s->deadline && network_manager_is_current(s->generation) && network_manager_transport() == s->route &&
        (s->route == NETWORK_WIFI ||
#if CONFIG_CAB_ETHERNET_W5500
        s->route == NETWORK_ETHERNET ||
#endif
        (s->route == NETWORK_CELLULAR && ml307_tls_valid(s->cell)));
}
static void stream_close(void *opaque)
{
    ota_stream_t *s = opaque;
    if (s) {
#if CONFIG_CAB_ETHERNET_W5500
        if (s->route == NETWORK_ETHERNET)
            ESP_LOGI("ota_http", "close bytes=%lu deadline=%d gen=%lu/%lu current=%d eth=%lu/%lu",
                (unsigned long)s->received, s->bounded.expired,
                (unsigned long)s->generation, (unsigned long)network_manager_generation(),
                network_manager_is_current(s->generation), (unsigned long)s->bounded.binding.epoch,
                (unsigned long)ethernet_link_session());
#endif
        if (s->cell) ml307_tls_close(s->cell);
        if (s->client) { esp_http_client_close(s->client); esp_http_client_cleanup(s->client); }
#if CONFIG_CAB_ETHERNET_W5500
        if (s->custom) esp_transport_destroy(s->custom);
#endif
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
    const char *connect_url = url;
#if CONFIG_CAB_ETHERNET_W5500
#if !CONFIG_ESP_HTTP_CLIENT_ENABLE_CUSTOM_TRANSPORT
    free(s); return ESP_ERR_NOT_SUPPORTED;
#endif
    esp_err_t capture = native_capture(s->route, &s->bounded.binding);
    if (capture != ESP_OK) { free(s); return capture; }
    s->bounded.bound = true; s->bounded.track_route = true; s->bounded.generation = s->generation;
    s->bounded.deadline = s->deadline;
    size_t host_len = n - 8;
    if (host_len >= sizeof s->hostname) { free(s); return ESP_ERR_INVALID_ARG; }
    memcpy(s->hostname, origin + 8, host_len); s->hostname[host_len] = 0;
    char address[48];
    esp_err_t resolved = native_dns_resolve(&s->bounded.binding, s->hostname, 5000, address, NULL);
    if (resolved != ESP_OK) { free(s); return resolved; }
    int written = snprintf(s->pinned_url, sizeof s->pinned_url, "https://%s%s", address, url + n);
    if (written < 0 || written >= (int)sizeof s->pinned_url) { free(s); return ESP_ERR_INVALID_SIZE; }
    connect_url = s->pinned_url;
    s->custom = deadline_create(&s->bounded, s->hostname);
    if (!s->custom) { free(s); return ESP_ERR_NO_MEM; }
#else
    if (s->route != NETWORK_WIFI) { free(s); return ESP_ERR_INVALID_STATE; }
#endif
    esp_http_client_config_t cfg = {.url=connect_url,
#if CONFIG_CAB_ETHERNET_W5500 && CONFIG_ESP_HTTP_CLIENT_ENABLE_CUSTOM_TRANSPORT
        .transport=s->custom, .common_name=s->hostname,
#endif
        .method=HTTP_METHOD_GET, .crt_bundle_attach=esp_crt_bundle_attach,
        .timeout_ms=8000, .disable_auto_redirect=true, .max_authorization_retries=-1};
    s->client = esp_http_client_init(&cfg);
    if (!s->client) { stream_close(s); return ESP_ERR_NO_MEM; }
    esp_err_t e = esp_http_client_set_header(s->client, "Authorization", auth);
#if CONFIG_CAB_ETHERNET_W5500
    if (e == ESP_OK) e = esp_http_client_set_header(s->client, "Host", s->hostname);
#endif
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
    int n;
    if (s->route == NETWORK_CELLULAR) {
        n = ml307_tls_read(s->cell, buffer, size);
    } else {
        /* A slow TLS record may need several socket waits. Keep the same GET
         * and byte offset; abort on route changes, sustained stalls or expiry. */
        const int64_t idle_deadline = esp_timer_get_time() + 30000000;
#if CONFIG_CAB_ETHERNET_W5500
        s->bounded.deadline = idle_deadline < s->deadline ? idle_deadline : s->deadline;
#endif
        do {
            n = esp_http_client_read(s->client, buffer, (int)size);
        } while (n == -ESP_ERR_HTTP_EAGAIN && stream_valid(s) && esp_timer_get_time() < idle_deadline);
    }
    if (!stream_valid(s) || n < 0 || (n == 0 && s->route != NETWORK_CELLULAR &&
        !esp_http_client_is_complete_data_received(s->client))) {
        ESP_LOGW("ota_http", "read stopped at %lu bytes, ret=%d errno=%d", (unsigned long)s->received, n, errno);
        return -1;
    }
    s->received += (uint32_t)n;
    return n;
}
ota_transport_t https_ota_transport(void)
{
    return (ota_transport_t){.open=stream_open, .read=stream_read, .valid=stream_valid, .close=stream_close};
}
