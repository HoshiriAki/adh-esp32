#pragma once

#include "esp_err.h"

// Start after initializing both NVS partitions and the shared Wi-Fi/HX118/ADH services.
esp_err_t erp_worker_start(void);
