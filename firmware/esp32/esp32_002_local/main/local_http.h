#pragma once

#include "esp_err.h"

/* The token is copied by the server and never logged. */
esp_err_t local_http_start(const char *token);
