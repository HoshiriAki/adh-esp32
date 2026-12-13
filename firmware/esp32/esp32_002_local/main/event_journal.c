#include "event_journal.h"

#include <stdbool.h>
#include <stdatomic.h>
#include <string.h>
#include "runtime_random.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#ifndef EVENT_JOURNAL_HOST_TEST
#include "freertos/task.h"
#endif
#include "nvs.h"
#include "nvs_flash.h"

/* One atomic NVS blob, not the ERP operation/actuation journal. Wire encoding
 * is explicit little-endian, never a persisted C struct or enum. */
#define HEADER_SIZE 64u
#define RECORD_SIZE (20u + EVENT_JOURNAL_PAYLOAD_MAX)
#define SNAPSHOT_SIZE (HEADER_SIZE + EVENT_JOURNAL_CAPACITY * RECORD_SIZE)
#define CRC_OFFSET 40u
static const char *const journal_partition = "event_log";
static const char *const journal_namespace = "evt_journal";
static const char *const journal_key = "snapshot";

typedef struct {
    uint8_t installation[16];
    uint64_t next_sequence;
    size_t count;
    event_journal_record_t records[EVENT_JOURNAL_CAPACITY];
} journal_state_t;

static journal_state_t state, candidate;
static atomic_uint staged_drops;
static uint8_t wire[SNAPSHOT_SIZE]; /* scratch protected by mutex: small stacks */
static QueueHandle_t staging;
static SemaphoreHandle_t mutex;
static bool initialized;
static esp_err_t storage_error = ESP_ERR_INVALID_STATE;
#ifndef EVENT_JOURNAL_HOST_TEST
static TaskHandle_t writer;
#endif

static void put_le(uint8_t *p, uint64_t value, unsigned bytes)
{
    for (unsigned i = 0; i < bytes; ++i) { p[i] = (uint8_t)value; value >>= 8; }
}

static uint64_t get_le(const uint8_t *p, unsigned bytes)
{
    uint64_t value = 0;
    for (unsigned i = 0; i < bytes; ++i) value |= (uint64_t)p[i] << (8 * i);
    return value;
}

static uint32_t checksum(const uint8_t *p, size_t size)
{
    uint32_t crc = UINT32_MAX;
    for (size_t i = 0; i < size; ++i) {
        uint8_t byte = i >= CRC_OFFSET && i < CRC_OFFSET + 4 ? 0 : p[i];
        crc ^= byte;
        for (unsigned bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}

static void make_id(event_journal_record_t *record, const uint8_t installation[16])
{
    static const char hex[] = "0123456789abcdef";
    for (size_t i = 0; i < 16; ++i) {
        record->id[i * 2] = hex[installation[i] >> 4];
        record->id[i * 2 + 1] = hex[installation[i] & 15];
    }
    record->id[32] = '-';
    for (unsigned i = 0; i < 16; ++i)
        record->id[33 + i] = hex[(record->sequence >> (60 - 4 * i)) & 15];
    record->id[49] = '\0';
}

static void encode(const journal_state_t *s)
{
    memset(wire, 0, sizeof wire);
    memcpy(wire, "EVTJ", 4);
    put_le(wire + 4, 1, 2);
    put_le(wire + 6, EVENT_JOURNAL_CAPACITY, 2);
    put_le(wire + 8, s->count, 2);
    memcpy(wire + 16, s->installation, 16);
    put_le(wire + 32, s->next_sequence, 8);
    for (size_t i = 0; i < s->count; ++i) {
        const event_journal_record_t *r = &s->records[i];
        uint8_t *p = wire + HEADER_SIZE + i * RECORD_SIZE;
        put_le(p, r->sequence, 8);
        put_le(p + 8, r->uptime_ms, 8);
        put_le(p + 16, r->type, 2);
        put_le(p + 18, r->payload_len, 2);
        memcpy(p + 20, r->payload, r->payload_len);
    }
    put_le(wire + CRC_OFFSET, checksum(wire, sizeof wire), 4);
}

static esp_err_t decode(journal_state_t *s)
{
    if (memcmp(wire, "EVTJ", 4) || get_le(wire + 4, 2) != 1 ||
        get_le(wire + 6, 2) != EVENT_JOURNAL_CAPACITY ||
        get_le(wire + CRC_OFFSET, 4) != checksum(wire, sizeof wire))
        return ESP_ERR_INVALID_RESPONSE;
    memset(s, 0, sizeof *s);
    s->count = (size_t)get_le(wire + 8, 2);
    s->next_sequence = get_le(wire + 32, 8);
    memcpy(s->installation, wire + 16, 16);
    if (s->count > EVENT_JOURNAL_CAPACITY || !s->next_sequence)
        return ESP_ERR_INVALID_RESPONSE;
    uint64_t previous = 0;
    for (size_t i = 0; i < s->count; ++i) {
        event_journal_record_t *r = &s->records[i];
        const uint8_t *p = wire + HEADER_SIZE + i * RECORD_SIZE;
        r->sequence = get_le(p, 8);
        r->uptime_ms = get_le(p + 8, 8);
        r->type = (uint16_t)get_le(p + 16, 2);
        r->payload_len = (uint16_t)get_le(p + 18, 2);
        if (!r->type || r->payload_len > EVENT_JOURNAL_PAYLOAD_MAX ||
            r->sequence <= previous || r->sequence >= s->next_sequence)
            return ESP_ERR_INVALID_RESPONSE;
        previous = r->sequence;
        memcpy(r->payload, p + 20, r->payload_len);
        make_id(r, s->installation);
    }
    return ESP_OK;
}

static esp_err_t persist(const journal_state_t *s)
{
    encode(s);
    nvs_handle_t handle;
    esp_err_t error = nvs_open_from_partition(journal_partition, journal_namespace,
                                               NVS_READWRITE, &handle);
    if (error == ESP_OK) {
        error = nvs_set_blob(handle, journal_key, wire, sizeof wire);
        if (error == ESP_OK) error = nvs_commit(handle);
        nvs_close(handle);
    }
    /* Even set_blob failures can be ambiguous: don't reuse a sequence or write
     * based on stale RAM after ANY storage failure. Reboot reloads atomic NVS. */
    if (error != ESP_OK) storage_error = error;
    return error;
}

static esp_err_t lock(void)
{
    if (!initialized) return ESP_ERR_INVALID_STATE;
    return xSemaphoreTake(mutex, 0) == pdTRUE ? ESP_OK : ESP_ERR_TIMEOUT;
}

static void wake_writer(void)
{
#ifndef EVENT_JOURNAL_HOST_TEST
    if (writer) xTaskNotifyGive(writer);
#endif
}

#ifndef EVENT_JOURNAL_HOST_TEST
static void writer_task(void *argument)
{
    (void)argument;
    for (;;) {
        (void)ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(1000));
        while (event_journal_flush_one() == ESP_OK) { /* bounded by staging */ }
    }
}
#endif

esp_err_t event_journal_init(void)
{
#ifndef EVENT_JOURNAL_HOST_TEST
    if (writer) return ESP_ERR_INVALID_STATE;
#endif
    initialized = false;
    storage_error = nvs_flash_init_partition(journal_partition);
    /* Dedicated storage: never fall back to default NVS or erase on failure.
     * Logging must not consume space reserved for ERP actuation history. */
    if (storage_error != ESP_OK) return storage_error;
    if (!mutex) mutex = xSemaphoreCreateMutex();
    if (!staging) staging = xQueueCreate(EVENT_JOURNAL_STAGING_CAPACITY,
                                         sizeof(event_journal_record_t));
    if (!mutex || !staging) return ESP_ERR_NO_MEM;
    (void)xQueueReset(staging);
    nvs_handle_t handle;
    esp_err_t error = nvs_open_from_partition(journal_partition, journal_namespace,
                                               NVS_READWRITE, &handle);
    if (error != ESP_OK) return error;
    size_t size = sizeof wire;
    error = nvs_get_blob(handle, journal_key, wire, &size);
    nvs_close(handle);
    if (error == ESP_ERR_NVS_NOT_FOUND) {
        memset(&candidate, 0, sizeof candidate);
        error = runtime_random_fill(candidate.installation, sizeof candidate.installation);
        if (error == ESP_OK) {
            candidate.next_sequence = 1;
            error = persist(&candidate); /* identity durable before publishing IDs */
        } /* Unseeded/failed DRBG must never publish or persist a weak identity. */
    } else if (error == ESP_OK) {
        error = size == sizeof wire ? decode(&candidate) : ESP_ERR_INVALID_RESPONSE;
    }
    if (error != ESP_OK) { storage_error = error; return error; }
    state = candidate;
    storage_error = ESP_OK;
    initialized = true;
#ifndef EVENT_JOURNAL_HOST_TEST
    if (xTaskCreate(writer_task, "event_writer", 3072, NULL, 1, &writer) != pdPASS) {
        initialized = false;
        return ESP_ERR_NO_MEM;
    }
#endif
    return ESP_OK;
}

static esp_err_t prepare_record(event_journal_record_t *r, uint16_t type,
                                const void *payload, size_t len, uint64_t uptime)
{
    if (!type || len > EVENT_JOURNAL_PAYLOAD_MAX || (len && !payload))
        return ESP_ERR_INVALID_ARG;
    memset(r, 0, sizeof *r);
    r->type = type;
    r->uptime_ms = uptime;
    r->payload_len = (uint16_t)len;
    if (len) memcpy(r->payload, payload, len);
    return ESP_OK;
}

esp_err_t event_journal_submit(uint16_t type, const void *payload, size_t len, uint64_t uptime)
{
    if (!initialized) return ESP_ERR_INVALID_STATE;
    event_journal_record_t record;
    esp_err_t error = prepare_record(&record, type, payload, len, uptime);
    if (error != ESP_OK) return error;
    if (xQueueSend(staging, &record, 0) != pdTRUE) {
        atomic_fetch_add(&staged_drops, 1);
        return ESP_ERR_NO_MEM;
    }
    wake_writer();
    return ESP_OK;
}

/* Called with mutex held. Output published only after successful commit. */
static esp_err_t append_locked(const event_journal_record_t *input,
                               event_journal_record_t *output)
{
    if (storage_error != ESP_OK) return storage_error;
    if (state.count == EVENT_JOURNAL_CAPACITY) return ESP_ERR_NO_MEM;
    if (state.next_sequence == UINT64_MAX) return ESP_ERR_INVALID_STATE;
    candidate = state;
    event_journal_record_t *r = &candidate.records[candidate.count++];
    *r = *input;
    r->sequence = candidate.next_sequence++;
    make_id(r, candidate.installation);
    esp_err_t error = persist(&candidate);
    if (error == ESP_OK) {
        state = candidate;
        if (output) *output = *r;
    }
    return error;
}

esp_err_t event_journal_append(uint16_t type, const void *payload, size_t len,
                               uint64_t uptime, event_journal_record_t *output)
{
    event_journal_record_t record;
    esp_err_t error = prepare_record(&record, type, payload, len, uptime);
    if (error != ESP_OK) return error;
    error = lock();
    if (error != ESP_OK) return error;
    error = append_locked(&record, output);
    xSemaphoreGive(mutex);
    return error;
}

esp_err_t event_journal_flush_one(void)
{
    esp_err_t error = lock();
    if (error != ESP_OK) return error;
    event_journal_record_t record;
    if (storage_error != ESP_OK) error = storage_error;
    else if (xQueuePeek(staging, &record, 0) != pdTRUE) error = ESP_ERR_NOT_FOUND;
    else {
        error = append_locked(&record, NULL);
        if (error == ESP_OK) (void)xQueueReceive(staging, &record, 0);
    }
    xSemaphoreGive(mutex);
    return error;
}

esp_err_t event_journal_peek(event_journal_record_t *record)
{
    if (!record) return ESP_ERR_INVALID_ARG;
    esp_err_t error = lock();
    if (error != ESP_OK) return error;
    if (storage_error != ESP_OK) error = storage_error;
    else if (!state.count) error = ESP_ERR_NOT_FOUND;
    else *record = state.records[0];
    xSemaphoreGive(mutex);
    return error;
}

esp_err_t event_journal_ack(const char *id)
{
    if (!id) return ESP_ERR_INVALID_ARG;
    esp_err_t error = lock();
    if (error != ESP_OK) return error;
    if (storage_error != ESP_OK) error = storage_error;
    else if (!state.count || strncmp(id, state.records[0].id, EVENT_JOURNAL_ID_SIZE))
        error = ESP_ERR_INVALID_STATE;
    else {
        candidate = state;
        --candidate.count;
        memmove(candidate.records, candidate.records + 1,
                candidate.count * sizeof candidate.records[0]);
        memset(&candidate.records[candidate.count], 0, sizeof candidate.records[0]);
        error = persist(&candidate);
        if (error == ESP_OK) state = candidate;
    }
    xSemaphoreGive(mutex);
    if (error == ESP_OK) wake_writer();
    return error;
}

esp_err_t event_journal_get_stats(event_journal_stats_t *stats)
{
    if (!stats) return ESP_ERR_INVALID_ARG;
    esp_err_t error = lock();
    if (error != ESP_OK) return error;
    stats->durable_count = state.count;
    stats->staged_count = uxQueueMessagesWaiting(staging);
    stats->staged_drops = atomic_load(&staged_drops);
    stats->storage_error = storage_error;
    xSemaphoreGive(mutex);
    return ESP_OK;
}
