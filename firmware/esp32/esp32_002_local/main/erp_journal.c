#include "erp_journal.h"

#include <string.h>
#include "nvs.h"

static const char *const tag = "erp_ops";
static const char *const key = "last_claim";
static const uint32_t record_version = 1;

// Use byte fields for values loaded from flash, and validate before converting
// to the in-memory bool/enum types.
typedef struct {
    int64_t expires_at_ms;
    uint32_t version;
    uint8_t pending;
    uint8_t outcome;
    char id[37];
} journal_record_t;

esp_err_t erp_journal_load(erp_journal_t *entry)
{
    if (!entry) return ESP_ERR_INVALID_ARG;
    *entry = (erp_journal_t){0};
    nvs_handle_t nvs;
    esp_err_t error = nvs_open(tag, NVS_READONLY, &nvs);
    if (error == ESP_ERR_NVS_NOT_FOUND) return ESP_OK;
    if (error != ESP_OK) return error;

    journal_record_t record;
    size_t size = sizeof record;
    error = nvs_get_blob(nvs, key, &record, &size);
    nvs_close(nvs);
    if (error == ESP_ERR_NVS_NOT_FOUND) return ESP_OK;
    if (error != ESP_OK) return error;
    if (size != sizeof record || record.version != record_version || record.pending > 1 ||
        record.outcome > ERP_GATEWAY_UNKNOWN || record.expires_at_ms <= 0 ||
        record.id[sizeof record.id - 1] != '\0' || !erp_gateway_valid_id(record.id)) {
        return ESP_ERR_INVALID_RESPONSE;
    }

    entry->expires_at_ms = record.expires_at_ms;
    entry->outcome = (erp_gateway_outcome_t)record.outcome;
    entry->pending = record.pending == 1;
    memcpy(entry->id, record.id, sizeof entry->id);
    return ESP_OK;
}

esp_err_t erp_journal_save(const erp_journal_t *entry)
{
    if (!entry || entry->expires_at_ms <= 0 || (unsigned)entry->outcome > ERP_GATEWAY_UNKNOWN ||
        entry->id[sizeof entry->id - 1] != '\0' || !erp_gateway_valid_id(entry->id)) {
        return ESP_ERR_INVALID_ARG;
    }
    journal_record_t record;
    memset(&record, 0, sizeof record);
    record.expires_at_ms = entry->expires_at_ms;
    record.version = record_version;
    record.pending = entry->pending;
    record.outcome = entry->outcome;
    memcpy(record.id, entry->id, sizeof record.id);

    nvs_handle_t nvs;
    esp_err_t error = nvs_open(tag, NVS_READWRITE, &nvs);
    if (error != ESP_OK) return error;
    error = nvs_set_blob(nvs, key, &record, sizeof record);
    if (error == ESP_OK) error = nvs_commit(nvs);
    nvs_close(nvs);
    return error;
}
