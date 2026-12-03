#pragma once

#include "esp_err.h"

/* The token is copied by the server and never logged. */
esp_err_t local_http_start(const char *token);
/* Closes listeners and drains accepted local jobs without interrupting FC10.
 * One idle job worker is retained for bounded-memory reuse on later resumes. */
esp_err_t local_http_stop(void);
