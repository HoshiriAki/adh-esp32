#pragma once
#include <stdbool.h>
#include "esp_err.h"

/* Network worker only updates the progress timestamp. The monitor runs even
 * when that worker is blocked. Never block while acquiring the claim guard. */
void erp_recovery_worker_progress(void);
void erp_recovery_note_storage_fault(void);
bool erp_recovery_storage_fault(void);
bool erp_recovery_claim_begin(void);
void erp_recovery_claim_end(void);
esp_err_t erp_recovery_start(void);
