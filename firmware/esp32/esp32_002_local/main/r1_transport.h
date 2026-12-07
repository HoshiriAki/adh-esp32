#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "network_manager.h"

/* Private authenticated byte stream, exclusive to one task. No redirects or
 * HTTP headers at this layer. Deadlines are absolute esp_timer microseconds. */
typedef struct r1_transport r1_transport_t;
esp_err_t r1_transport_open(network_transport_t route, const char *hostname, r1_transport_t **out);
bool r1_transport_valid(r1_transport_t *);
/* 0 = no data by deadline (connection still usable); -1 = terminal/EOF. */
int r1_transport_read(r1_transport_t *, void *, size_t, int64_t deadline);
/* Returns positive partial/full write; timeout/ambiguous write is terminal. */
int r1_transport_write(r1_transport_t *, const void *, size_t, int64_t deadline);
void r1_transport_close(r1_transport_t *);

/* Shared with erp_https.c; this is the existing pinned IPv4/DHCP resolver.
 * Keep it available for Wi-Fi on builds which do not enable W5500. */
#if defined(ESP_PLATFORM) || CONFIG_CAB_ETHERNET_W5500
#include "esp_netif.h"
#include "lwip/sockets.h"
typedef struct {
    network_transport_t route;
    uint32_t epoch;
    esp_netif_t *netif;
    struct ifreq interface;
} native_binding_t;
bool native_valid(const native_binding_t *);
esp_err_t native_capture(network_transport_t, native_binding_t *);
esp_err_t native_dns_resolve(const native_binding_t *, const char *, uint32_t, char address[48]);
#endif
