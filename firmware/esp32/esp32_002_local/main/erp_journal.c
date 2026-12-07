#include "erp_journal.h"

#include <stdlib.h>
#include <string.h>
#include "nvs.h"

static const char *const tag = "erp_ops";
static const char *const key = "last_claim";

/* Version 1 layout is retained exactly for non-destructive legacy migration. */
typedef struct {
    int64_t expires_at_ms;
    uint32_t version;
    uint8_t pending;
    uint8_t outcome;
    char id[37];
} journal_record_t;

typedef struct {
    uint32_t version;
    uint32_t count;
    uint32_t next;
    uint32_t last;
    int64_t watermark;
    journal_record_t records[ERP_JOURNAL_HISTORY_CAPACITY];
} journal_store_t;

/* One ERP-task owner. Never advance this cache after an uncertain commit. */
static journal_store_t store;
static bool loaded;

static bool valid_record(const journal_record_t *record)
{
    return record->version == 1 && record->pending <= 1 &&
        record->outcome <= ERP_GATEWAY_UNKNOWN && record->expires_at_ms > 0 &&
        record->id[sizeof record->id - 1] == '\0' && erp_gateway_valid_id(record->id);
}

static void decode(const journal_record_t *record, erp_journal_t *entry)
{
    *entry = (erp_journal_t){.expires_at_ms = record->expires_at_ms,
        .outcome = (erp_gateway_outcome_t)record->outcome, .pending = record->pending == 1};
    memcpy(entry->id, record->id, sizeof entry->id);
}

static bool valid_store(const journal_store_t *s)
{
    if (s->version != 2 || !s->count || s->count > ERP_JOURNAL_HISTORY_CAPACITY ||
        s->next >= ERP_JOURNAL_HISTORY_CAPACITY || s->last >= s->count ||
        (s->count < ERP_JOURNAL_HISTORY_CAPACITY && s->next != s->count) ||
        s->watermark <= 0) return false;
    for (unsigned i = 0; i < s->count; ++i) {
        if (!valid_record(&s->records[i]) || s->records[i].expires_at_ms > s->watermark) return false;
        for (unsigned j = 0; j < i; ++j)
            if (!strcmp(s->records[i].id, s->records[j].id)) return false;
    }
    return s->records[s->last].expires_at_ms == s->watermark;
}

esp_err_t erp_journal_load(erp_journal_t *entry)
{
    if (!entry) return ESP_ERR_INVALID_ARG;
    *entry = (erp_journal_t){0};
    memset(&store, 0, sizeof store);
    loaded = false;
    nvs_handle_t nvs;
    esp_err_t error = nvs_open(tag, NVS_READONLY, &nvs);
    if (error == ESP_ERR_NVS_NOT_FOUND) { loaded = true; return ESP_OK; }
    if (error != ESP_OK) return error;
    size_t size = 0;
    error = nvs_get_blob(nvs, key, NULL, &size);
    if (error == ESP_ERR_NVS_NOT_FOUND) { nvs_close(nvs); loaded = true; return ESP_OK; }
    if (error != ESP_OK) { nvs_close(nvs); return error; }
    if (size == sizeof(journal_record_t)) {
        journal_record_t legacy;
        error = nvs_get_blob(nvs, key, &legacy, &size);
        if (error == ESP_OK && !valid_record(&legacy)) error = ESP_ERR_INVALID_RESPONSE;
        if (error == ESP_OK) {
            store = (journal_store_t){.version = 2, .count = 1, .next = 1,
                .watermark = legacy.expires_at_ms};
            store.records[0] = legacy;
        }
    } else if (size == sizeof store) {
        error = nvs_get_blob(nvs, key, &store, &size);
        if (error == ESP_OK && !valid_store(&store)) error = ESP_ERR_INVALID_RESPONSE;
    } else error = ESP_ERR_INVALID_RESPONSE;
    nvs_close(nvs);
    if (error != ESP_OK) return error;
    decode(&store.records[store.last], entry);
    loaded = true;
    return ESP_OK;
}

bool erp_journal_find(const char *id, erp_journal_t *entry)
{
    if (!loaded || !id || !entry) return false;
    for (unsigned i = 0; i < store.count; ++i) {
        if (!strcmp(id, store.records[i].id)) {
            decode(&store.records[i], entry);
            return true;
        }
    }
    return false;
}

bool erp_journal_has_unknown(void)
{
    if (!loaded) return true;
    for (unsigned i = 0; i < store.count; ++i)
        if (store.records[i].outcome == ERP_GATEWAY_UNKNOWN) return true;
    return false;
}

esp_err_t erp_journal_save(const erp_journal_t *entry)
{
    if (!loaded) return ESP_ERR_INVALID_STATE;
    if (!entry || entry->expires_at_ms <= 0 || (unsigned)entry->outcome > ERP_GATEWAY_UNKNOWN ||
        entry->id[sizeof entry->id - 1] != '\0' || !erp_gateway_valid_id(entry->id)) {
        return ESP_ERR_INVALID_ARG;
    }
    unsigned index = store.count;
    for (unsigned i = 0; i < store.count; ++i)
        if (!strcmp(entry->id, store.records[i].id)) { index = i; break; }
    /* A known UUID cannot mutate its expiry; only the current claim's outcome
     * and pending flag may change. New claims must strictly advance watermark. */
    bool existing = index < store.count;
    if ((existing && (index != store.last || entry->expires_at_ms != store.records[index].expires_at_ms)) ||
        (!existing && entry->expires_at_ms <= store.watermark)) return ESP_ERR_INVALID_STATE;
    journal_store_t *next = malloc(sizeof *next);
    if (!next) return ESP_ERR_NO_MEM;
    *next = store;
    next->version = 2;
    if (!existing) {
        index = next->next;
        next->next = (index + 1) % ERP_JOURNAL_HISTORY_CAPACITY;
        if (next->count < ERP_JOURNAL_HISTORY_CAPACITY) ++next->count;
    }
    journal_record_t *record = &next->records[index];
    memset(record, 0, sizeof *record);
    record->expires_at_ms = entry->expires_at_ms;
    record->version = 1;
    record->pending = entry->pending;
    record->outcome = entry->outcome;
    memcpy(record->id, entry->id, sizeof record->id);
    next->last = index;
    next->watermark = entry->expires_at_ms;

    nvs_handle_t nvs;
    esp_err_t error = nvs_open(tag, NVS_READWRITE, &nvs);
    if (error == ESP_OK) {
        /* History + claim + watermark are one NVS blob, never separate commits. */
        error = nvs_set_blob(nvs, key, next, sizeof *next);
        if (error == ESP_OK) error = nvs_commit(nvs);
        nvs_close(nvs);
    }
    if (error == ESP_OK) store = *next;
    free(next);
    return error;
}
