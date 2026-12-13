/* Wired-only image. Keep the shared status and OTA stream contracts without
 * linking the modem driver, UART, socket commands or cellular TLS transport. */
#include "ml307_at.h"
#include "ml307_tls.h"

void ml307_at_status(ml307_status_t *out)
{
    if (out) *out = (ml307_status_t){.state = ML307_DISABLED, .rssi = 99};
}

bool ml307_at_try_status(ml307_status_t *out)
{
    ml307_at_status(out);
    return false;
}

bool ml307_at_https_available(void) { return false; }

esp_err_t ml307_tls_open(const char *url, const char *auth, const char *json,
                         ml307_tls_stream_t **out, int *status)
{
    (void)url;
    (void)auth;
    (void)json;
    if (out) *out = NULL;
    if (status) *status = 0;
    return ESP_ERR_NOT_SUPPORTED;
}

bool ml307_tls_valid(ml307_tls_stream_t *stream) { (void)stream; return false; }
int ml307_tls_read(ml307_tls_stream_t *stream, void *buf, size_t n)
{
    (void)stream;
    (void)buf;
    (void)n;
    return -1;
}
void ml307_tls_close(ml307_tls_stream_t *stream) { (void)stream; }
