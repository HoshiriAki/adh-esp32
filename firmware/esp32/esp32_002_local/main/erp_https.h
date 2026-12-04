#pragma once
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
ota_transport_t https_ota_transport(void);
