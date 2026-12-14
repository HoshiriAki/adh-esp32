#pragma once
#ifdef ESP_PLATFORM
#include "sdkconfig.h"
#endif
#include <stddef.h>
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
/* The read timestamp belongs to this completed attempt; no SDK handler or
 * caller-owned pointer is retained. A negative duration means unobserved. */
typedef struct {
    int dns_ms[2], connect_ms, first_ms;
    int64_t read_at_us;
} https_cold_timing_t;
/* Diagnostic data never contains credentials or server response text. */
typedef struct {
    bool connected, reused, tcp_connect_failure, complete_at_edge;
    const char *stage;  /* Last observed native operation; static literals only. */
    uint32_t dns_ms;
    size_t received_bytes;
    esp_err_t dns_error;
#if CONFIG_CAB_ETHERNET_ONLY
    bool cold_measured;
    https_cold_timing_t cold;
#endif
    int tls_error, certificate_flags;
} https_diagnostics_t;
esp_err_t https_dns_probe(const char *host, uint32_t timeout_ms);
/* Candidate only: DNS <=5s, native TLS transport absolute deadline 20s
 * (plus scheduler/native single-step CPU overhead); requires IDF custom transport.
 * Connects to resolved IP but verifies/sends SNI+Host as original DNS authority.
 * No insecure mode, redirects or cross-task cancellation. */
esp_err_t https_post_diagnosed(const char *url, const char *json, const char *authorization,
    char *response, size_t capacity, int *status, https_diagnostics_t *diagnostics);
#include "ota_manager.h"

// A bounded, certificate-validated HTTPS POST. The caller interprets the HTTP status.
esp_err_t https_post(const char *url, const char *json, const char *authorization,
                     char *response, size_t capacity, int *status);
ota_transport_t https_ota_transport(void);

/* Explicit native candidates: never change default route. With W5500 enabled,
 * DNS UDP and TLS TCP are bound to the selected interface and captured epoch.
 * Per-interface IPv4 DNS/A only (bounded CNAME, no TCP/IPv6 DNS fallback).
 * diagnosed is ALWAYS Wi-Fi, including when Ethernet is the default route. */
#if CONFIG_CAB_ETHERNET_W5500
void https_release_idle_connection(void);
esp_err_t https_post_observed(const char *url, const char *json, const char *authorization,
    char *response, size_t capacity, int *status, https_diagnostics_t *diagnostics);
esp_err_t https_post_observed_until(const char *url, const char *json, const char *authorization,
    char *response, size_t capacity, int *status, https_diagnostics_t *diagnostics, int64_t latest_finish);
esp_err_t https_post_wifi(const char *url, const char *json, const char *authorization,
    char *response, size_t capacity, int *status);
esp_err_t https_post_ethernet(const char *url, const char *json, const char *authorization,
    char *response, size_t capacity, int *status);
#else
#define https_post_wifi https_post
#define https_post_ethernet https_post
#endif
