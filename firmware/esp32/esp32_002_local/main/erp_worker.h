#pragma once

#include <stdbool.h>
#include "esp_err.h"

// Start after initializing both NVS partitions and the shared Wi-Fi/HX118/ADH services.
esp_err_t erp_worker_start(void);
// Activate ONCE only after OTA boot health is confirmed. Until this call the
// task exists but cannot poll ERP, report receipts, run OTA, or dispatch FC10.
esp_err_t erp_worker_activate(void);
/* Internal local-maintenance boundary: request immediately denies the final
 * pre-FC10 guard; quiescent acknowledges only after any in-flight operation,
 * receipt persistence and HTTP exchange finish. Never abort or replay a claim. */
void erp_worker_request_quiesce(bool requested);
bool erp_worker_is_quiescent(void);
/* Only after quiescence (or when the worker was never started). Unknown/corrupt
 * receipt storage is an error, not an empty journal. */
esp_err_t erp_worker_pending_receipt(bool *pending);
