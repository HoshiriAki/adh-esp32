#pragma once
#ifdef ESP_PLATFORM
#include "sdkconfig.h"
#endif
#include <stddef.h>
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
/* Diagnostic data never contains credentials or server response text. */
typedef struct {
    bool connected;
    esp_err_t dns_error;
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
#if CONFIG_CAB_R1_WSS
typedef struct {
    const char *origin;        /* authenticated configured HTTPS DNS origin */
    const char *authorization; /* credential for that origin, never manifest input */
    uint32_t generation;      /* accepted WSS announcement's immutable generation */
} https_ota_binding_t;
/* Pure validation, no connection or credential access. Keep it identical at
 * manifest admission and when constructing the actual authenticated GET. */
#include <string.h>
static inline bool https_ota_origin_matches(const char *origin, const char *url)
{
    if (!origin || !url || strncmp(origin, "https://", 8)) return false;
    size_t n = strlen(origin);
    if (n <= 8 || n >= 128 || strncmp(url, origin, n) || url[n] != '/' || url[n + 1] == '/') return false;
    /* Strict configured DNS authority: no userinfo, port, path, IP or query. */
    const char *label = origin + 8;
    bool nonnumeric = false;
    for (const char *p = label; ; ++p) {
        unsigned char c = (unsigned char)*p;
        if (c == '.' || !c) {
            if (p == label || p - label > 63 || *label == '-' || p[-1] == '-') return false;
            if (!c) break;
            label = p + 1;
        } else {
            bool alpha = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
            if (!alpha && (c < '0' || c > '9') && c != '-') return false;
            nonnumeric |= alpha || c == '-';
        }
    }
    if (!nonnumeric) return false;
    for (const unsigned char *p = (const unsigned char *)url + n; *p; ++p)
        if (*p < 0x21 || *p > 0x7e || *p == '#' || *p == '\\' || *p == '@') return false;
    return true;
}
/* Binding and strings must remain alive during the synchronous attempt. No
 * poll, redirect, new generation or control-session permission is acquired. */
ota_transport_t https_ota_transport_announced(const https_ota_binding_t *binding);
#else
ota_transport_t https_ota_transport(void);
#endif

/* Explicit native candidates: never change default route. With W5500 enabled,
 * DNS UDP and TLS TCP are bound to the selected interface and captured epoch.
 * Per-interface IPv4 DNS/A only (bounded CNAME, no TCP/IPv6 DNS fallback).
 * diagnosed is ALWAYS Wi-Fi, including when Ethernet is the default route. */
#if CONFIG_CAB_ETHERNET_W5500
void https_release_idle_connection(void);
esp_err_t https_post_wifi(const char *url, const char *json, const char *authorization,
    char *response, size_t capacity, int *status);
esp_err_t https_post_ethernet(const char *url, const char *json, const char *authorization,
    char *response, size_t capacity, int *status);
#else
#define https_post_wifi https_post
#define https_post_ethernet https_post
#endif
