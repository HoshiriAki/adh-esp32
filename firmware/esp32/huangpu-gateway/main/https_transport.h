#pragma once
#include <stddef.h>
#include "esp_err.h"

// A bounded, certificate-validated HTTPS POST. The caller interprets the HTTP status.
esp_err_t https_post(const char *url, const char *json, const char *authorization,
                     char *response, size_t capacity, int *status);
