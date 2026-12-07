#pragma once

#include "esp_err.h"
#include "erp_gateway.h"

typedef struct {
    int64_t expires_at_ms;
    char id[37];
    erp_gateway_outcome_t outcome;
    bool pending;
} erp_journal_t;

enum { ERP_JOURNAL_HISTORY_CAPACITY = 64 };

// One owner in the ERP task. A missing entry loads as zero. An unreadable
// entry disables the worker, since it could describe a previous actuation.
// Latest claim, expiry watermark and the 64 most recent UUIDs commit together.
// Beyond this bounded window, deduplication requires immutable server expiry.
esp_err_t erp_journal_load(erp_journal_t *entry);
bool erp_journal_find(const char *id, erp_journal_t *entry);
/* Owner task only. Unreadable/unloaded history is conservatively unresolved. */
bool erp_journal_has_unknown(void);
esp_err_t erp_journal_save(const erp_journal_t *entry);
