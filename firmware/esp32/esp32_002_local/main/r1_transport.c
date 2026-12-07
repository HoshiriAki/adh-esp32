#include "sdkconfig.h"
#include "r1_transport.h"

#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>
#include "esp_crt_bundle.h"
#include "esp_timer.h"
#include "esp_tls.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mbedtls/ssl.h"
#include "ml307_tls.h"

#if !defined(MBEDTLS_HAVE_TIME_DATE)
#error "R1 WSS requires X.509 certificate validity date enforcement"
#endif

struct r1_transport {
    network_transport_t route;
    native_binding_t binding;
    uint64_t cell_epoch;
    esp_tls_t *native;
    int fd;
    ml307_tls_stream_t *cell;
};

static bool cell_valid(void *ctx)
{
    const r1_transport_t *s = ctx;
    return s->cell_epoch && s->cell_epoch == network_manager_cellular_epoch();
}
bool r1_transport_valid(r1_transport_t *s)
{
    if (!s) return false;
    return s->route == NETWORK_CELLULAR ? ml307_tls_valid(s->cell) : s->native && native_valid(&s->binding);
}

static esp_err_t open_native(r1_transport_t *s, const char *hostname)
{
#if CONFIG_ESP_NETIF_SET_DNS_PER_DEFAULT_NETIF
    esp_err_t error = native_capture(s->route, &s->binding);
    char ip[48];
    if (error == ESP_OK) error = native_dns_resolve(&s->binding, hostname, 4000, ip);
    if (error != ESP_OK) return error;
    if (!native_valid(&s->binding)) return ESP_ERR_INVALID_STATE;
    s->native = esp_tls_init();
    if (!s->native) return ESP_ERR_NO_MEM;
    const esp_tls_cfg_t cfg = {
        .common_name = hostname, /* The original DNS name drives SNI + SAN/CN. */
        .crt_bundle_attach = esp_crt_bundle_attach,
        .if_name = &s->binding.interface,
        .non_block = true,
        .timeout_ms = 4000,
    };
    /* IDF 5.5.6 binds SO_BINDTODEVICE before TCP connect. Only the numeric
     * result is passed as the TCP destination; no unbound resolver fallback.
     * esp-tls sets VERIFY_REQUIRED for this bundle-backed mbedTLS client. */
    int64_t deadline = esp_timer_get_time() + 8000000;
    do {
        if (!native_valid(&s->binding)) return ESP_ERR_INVALID_STATE;
        int r = esp_tls_conn_new_async(ip, (int)strlen(ip), 443, &cfg, s->native);
        if (esp_timer_get_time() >= deadline) return ESP_ERR_TIMEOUT;
        if (r < 0) return ESP_ERR_INVALID_RESPONSE;
        if (r == 1) return native_valid(&s->binding) ? esp_tls_get_conn_sockfd(s->native, &s->fd) : ESP_ERR_INVALID_STATE;
        vTaskDelay(1);
    } while (esp_timer_get_time() < deadline);
    return ESP_ERR_TIMEOUT;
#else
    /* Without per-default-netif state IDF returns global DNS even when called
     * with an explicit netif. Never silently query the other route's DNS. */
    (void)s;
    (void)hostname;
    return ESP_ERR_NOT_SUPPORTED;
#endif
}

esp_err_t r1_transport_open(network_transport_t route, const char *hostname, r1_transport_t **out)
{
    if (!out) return ESP_ERR_INVALID_ARG;
    *out = NULL;
    if (!hostname || (route != NETWORK_ETHERNET && route != NETWORK_WIFI && route != NETWORK_CELLULAR)) return ESP_ERR_INVALID_ARG;
    if (time(NULL) < 1735689600) return ESP_ERR_INVALID_STATE;
    r1_transport_t *s = calloc(1, sizeof *s);
    if (!s) return ESP_ERR_NO_MEM;
    s->route = route;
    s->fd = -1;
    esp_err_t error;
    if (route == NETWORK_CELLULAR) {
        s->cell_epoch = network_manager_cellular_epoch();
        error = ml307_tls_stream_open(hostname, cell_valid, s, &s->cell);
    } else error = open_native(s, hostname);
    if (error != ESP_OK) { r1_transport_close(s); return error; }
    *out = s;
    return ESP_OK;
}

static int wait_native(r1_transport_t *s, bool writing, int64_t deadline)
{
    if (s->fd < LWIP_SOCKET_OFFSET || s->fd >= LWIP_SELECT_MAXNFDS) return -1;
    while (r1_transport_valid(s)) {
        int64_t left = deadline - esp_timer_get_time();
        if (left <= 0) return 0;
        /* Check physical epoch at least every 100 ms while backpressured. */
        struct timeval tv = {.tv_sec = 0, .tv_usec = left > 100000 ? 100000 : (long)left};
        fd_set set;
        FD_ZERO(&set);
        FD_SET(s->fd, &set);
        int r = select(s->fd + 1, writing ? NULL : &set, writing ? &set : NULL, NULL, &tv);
        if (r > 0) return r1_transport_valid(s) ? 1 : -1;
        if (r < 0 && errno != EINTR) return -1;
    }
    return -1;
}
int r1_transport_read(r1_transport_t *s, void *data, size_t len, int64_t deadline)
{
    if (!data || !len || len > INT_MAX || !r1_transport_valid(s)) return -1;
    if (s->cell) {
        int r = ml307_tls_stream_read(s->cell, data, len, deadline);
        if (r == 0 && deadline - esp_timer_get_time() > 20000) vTaskDelay(1);
        return r >= 0 && r1_transport_valid(s) ? r : -1;
    }
    int64_t slice = esp_timer_get_time() + 100000;
    if (slice < deadline) deadline = slice;
    while (r1_transport_valid(s)) {
        if (esp_timer_get_time() >= deadline) return 0;
        ssize_t r = esp_tls_conn_read(s->native, data, len);
        if (!r1_transport_valid(s)) return -1;
        if (r > 0) return (int)r;
        if (r != ESP_TLS_ERR_SSL_WANT_READ && r != ESP_TLS_ERR_SSL_WANT_WRITE) return -1;
        int ready = wait_native(s, r == ESP_TLS_ERR_SSL_WANT_WRITE, deadline);
        /* On WANT_WRITE we may have an incomplete TLS protocol write. Failing
         * closed on its timeout avoids mixing an app write into that state. */
        if (ready <= 0) return r == ESP_TLS_ERR_SSL_WANT_WRITE ? -1 : ready;
    }
    return -1;
}
int r1_transport_write(r1_transport_t *s, const void *data, size_t len, int64_t deadline)
{
    if (!data || !len || len > INT_MAX || !r1_transport_valid(s)) return -1;
    if (s->cell) {
        int r = ml307_tls_stream_write(s->cell, data, len, deadline);
        return r > 0 && r1_transport_valid(s) ? r : -1;
    }
    while (r1_transport_valid(s) && esp_timer_get_time() < deadline) {
        ssize_t r = esp_tls_conn_write(s->native, data, len);
        if (!r1_transport_valid(s)) return -1;
        if (r > 0) return (int)r;
        if (r != ESP_TLS_ERR_SSL_WANT_READ && r != ESP_TLS_ERR_SSL_WANT_WRITE) return -1;
        if (wait_native(s, r == ESP_TLS_ERR_SSL_WANT_WRITE, deadline) <= 0) return -1;
    }
    return -1;
}
void r1_transport_close(r1_transport_t *s)
{
    if (!s) return;
    if (s->cell) ml307_tls_close(s->cell);
    if (s->native) esp_tls_conn_destroy(s->native);
    free(s);
}
