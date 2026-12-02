#include "https_transport.h"

#include <limits.h>
#include <string.h>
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
