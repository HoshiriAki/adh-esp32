#pragma once

#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define EVENT_JOURNAL_CAPACITY 16u
#define EVENT_JOURNAL_STAGING_CAPACITY 8u
#define EVENT_JOURNAL_PAYLOAD_MAX 256u
#define EVENT_JOURNAL_ID_SIZE 50u

typedef struct {
    char id[EVENT_JOURNAL_ID_SIZE]; /* 32 lowercase hex + '-' + 16 hex + NUL */
    uint64_t sequence;
    uint64_t uptime_ms; /* monotonic at capture; not wall clock */
    uint16_t type;      /* application-defined, nonzero */
    uint16_t payload_len;
    uint8_t payload[EVENT_JOURNAL_PAYLOAD_MAX]; /* arbitrary bytes, not a string */
} event_journal_record_t;

typedef struct {
    size_t durable_count;
    size_t staged_count;
    uint32_t staged_drops; /* Boot-local RAM queue overflow counter. */
    esp_err_t storage_error; /* non-OK means durable operations fail-closed */
} event_journal_stats_t;

/* Call ONCE after runtime_random_init(), before starting producers. A new
 * installation requires secure randomness; errors propagate without writing it.
 * Initializes dedicated NVS partition
 * "event_log" itself; never opens/falls back to default NVS. Starts a priority-1
 * writer task (host tests drive flush_one themselves). Missing/corrupt/full
 * storage fails closed; recovery needs reboot or service, never automatic erase.
 * A missing partition disables events only; local control must remain available. */
esp_err_t event_journal_init(void);

/* Task-context, zero-wait RAM copy only: no flash, mutex wait, or network.
 * ESP_OK means STAGED, NOT DURABLE. A reset may lose staged data. Queue full
 * returns ESP_ERR_NO_MEM; the caller must not retry in a control/ISR loop.
 * Not ISR-safe. Existing accepted durable events are never overwritten. */
esp_err_t event_journal_submit(uint16_t type, const void *payload,
                               size_t payload_len, uint64_t uptime_ms);

/* Low-priority worker only. Persist at most one staged event per call.
 * May block on flash, but never waits for the journal mutex. NOT_FOUND means
 * no staged event; NO_MEM means durable queue full (staging is retained).
 * On uncertain write/commit failure, all durable operations fail closed until
 * a reboot reloads the old-or-new atomic NVS snapshot. Never use from control. */
esp_err_t event_journal_flush_one(void);

/* Synchronous durable append for boot/critical events in NON-control tasks.
 * On ESP_OK, optional output receives the durable ID. May overtake RAM-staged
 * events; sequence orders persistence, uptime_ms orders capture. On error the
 * output is untouched; a failed commit may nevertheless have persisted. */
esp_err_t event_journal_append(uint16_t type, const void *payload,
                               size_t payload_len, uint64_t uptime_ms,
                               event_journal_record_t *durable_record);

/* Network/worker task only. Snapshot the oldest DURABLE event; NOT_FOUND if
 * empty. Uploads must retain this exact ID across retries/transport switches. */
esp_err_t event_journal_peek(event_journal_record_t *record);

/* Delete exactly the current head only after authenticated server ACK of its
 * full ID. Wrong/stale/out-of-order ACK -> INVALID_STATE; never range-ACK.
 * May write flash. Retrying an already removed ACK does not remove another. */
esp_err_t event_journal_ack(const char *exact_id);
esp_err_t event_journal_get_stats(event_journal_stats_t *stats);

#ifdef __cplusplus
}
#endif
