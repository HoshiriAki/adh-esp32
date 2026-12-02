#pragma once

#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"

bool gateway_link_available(void);
esp_err_t gateway_post(const char *url, const char *json, const char *authorization,
                       char *response, size_t capacity, int *status);
