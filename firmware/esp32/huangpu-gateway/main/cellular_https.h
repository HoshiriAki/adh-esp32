#pragma once
#include "esp_err.h"
#include <stddef.h>

// Validates HTTPS on the ESP32. The caller interprets the HTTP status.
esp_err_t cellular_https_post(const char *url, const char *json, const char *authorization,
                              char *response, size_t capacity, int *status);
