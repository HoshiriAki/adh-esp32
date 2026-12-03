#pragma once
#include "esp_err.h"
esp_err_t nvs_flash_init_partition(const char *partition);
/* Deliberately no erase declaration/implementation: code must never erase. */
