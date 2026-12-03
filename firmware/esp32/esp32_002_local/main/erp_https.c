#include "erp_https.h"

#include <limits.h>
#include <string.h>
#include <stdlib.h>
#include "erp_gateway.h"
#include "network_manager.h"
#include "server_session.h"
#include "ml307_tls.h"
#include "esp_timer.h"
#include "esp_crt_bundle.h"
#include "esp_http_client.h"

typedef struct {
    char *body;
    size_t capacity;
    size_t used;
    esp_err_t error;
} http_response_t;

static esp_err_t receive(esp_http_client_event_t *event)
{
    if (event->event_id != HTTP_EVENT_ON_DATA) return ESP_OK;
    http_response_t *response = event->user_data;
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
    if (!url || strncmp(url, "https://", 8) != 0 || !json || !response || !capacity || !status) {
        return ESP_ERR_INVALID_ARG;
    }
    const size_t length = strlen(json);
    if (length > INT_MAX) return ESP_ERR_INVALID_SIZE;

    response[0] = '\0';
    *status = 0;
    http_response_t body = {.body = response, .capacity = capacity};
    esp_http_client_config_t config = {
        .url = url,
        .method = HTTP_METHOD_POST,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .timeout_ms = 8000,
        .disable_auto_redirect = true,
        .max_authorization_retries = -1,
        .event_handler = receive,
        .user_data = &body,
    };
    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (!client) return ESP_ERR_NO_MEM;

    esp_err_t error = esp_http_client_set_header(client, "Content-Type", "application/json");
    if (error == ESP_OK && authorization && *authorization) {
        error = esp_http_client_set_header(client, "Authorization", authorization);
    }
    if (error == ESP_OK) error = esp_http_client_set_post_field(client, json, (int)length);
    if (error == ESP_OK) error = esp_http_client_perform(client);
    if (body.error != ESP_OK) {
        error = body.error;
    } else if (error == ESP_OK && !esp_http_client_is_complete_data_received(client)) {
        error = ESP_ERR_INVALID_RESPONSE;
    }
    *status = esp_http_client_get_status_code(client);
    esp_http_client_cleanup(client);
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
