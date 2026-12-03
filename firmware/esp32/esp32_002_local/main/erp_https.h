#pragma once
#include <stddef.h>
#include "esp_err.h"
#include "ota_manager.h"

// A bounded, certificate-validated HTTPS POST. The caller interprets the HTTP status.
esp_err_t https_post(const char *url, const char *json, const char *authorization,
                     char *response, size_t capacity, int *status);
ota_transport_t https_ota_transport(void);
