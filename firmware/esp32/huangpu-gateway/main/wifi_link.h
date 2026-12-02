#pragma once
#include "esp_err.h"
#include <stdbool.h>
esp_err_t wifi_link_start(void);
bool wifi_link_has_ip(void);
