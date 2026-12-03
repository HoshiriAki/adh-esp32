#pragma once

#include "esp_err.h"

// Start after initializing both NVS partitions and the shared Wi-Fi/HX118/ADH services.
esp_err_t erp_worker_start(void);
// Activate ONCE only after OTA boot health is confirmed. Until this call the
// task exists but cannot poll ERP, report receipts, run OTA, or dispatch FC10.
esp_err_t erp_worker_activate(void);
