#pragma once

#include "esp_err.h"
#include "erp_gateway.h"

typedef struct {
    int64_t expires_at_ms;
    char id[37];
    erp_gateway_outcome_t outcome;
    bool pending;
} erp_journal_t;

// One owner in the ERP task. A missing entry loads as zero. An unreadable
// entry disables the worker, since it could describe a previous actuation.
esp_err_t erp_journal_load(erp_journal_t *entry);
esp_err_t erp_journal_save(const erp_journal_t *entry);
