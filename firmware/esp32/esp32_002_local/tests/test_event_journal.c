/* Compile the REAL main/event_journal.c separately against these NVS/RTOS
 * boundary doubles. This is not a replacement Python queue or ERP model. */
#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "event_journal.h"
#include "runtime_random.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"

#define BLOB_MAX 8192u
static uint8_t durable[BLOB_MAX], pending[BLOB_MAX];
static size_t durable_size, pending_size;
static bool present;
static unsigned writes, opens, commits, random_generation, partition_inits;
static esp_err_t partition_init_error, random_error;
static bool partition_ready;
enum fault { NONE, OPEN_FAIL, READ_FAIL, SET_FAIL_OLD, SET_FAIL_NEW,
             COMMIT_FAIL_OLD, COMMIT_FAIL_NEW };
static enum fault fault;

struct host_queue { size_t item, capacity, count; uint8_t data[4096]; };
struct host_mutex { bool taken; };
static struct host_queue queue_instance;
static struct host_mutex mutex_instance;

QueueHandle_t xQueueCreate(UBaseType_t capacity, UBaseType_t item)
{
    assert(capacity * item <= sizeof queue_instance.data);
    queue_instance = (struct host_queue){ .item = item, .capacity = capacity };
    return &queue_instance;
}
BaseType_t xQueueReset(QueueHandle_t q) { q->count = 0; return pdTRUE; }
BaseType_t xQueueSend(QueueHandle_t q, const void *item, TickType_t ticks)
{
    assert(ticks == 0);
    if (q->count == q->capacity) return pdFALSE;
    memcpy(q->data + q->count++ * q->item, item, q->item);
    return pdTRUE;
}
BaseType_t xQueuePeek(QueueHandle_t q, void *item, TickType_t ticks)
{
    assert(ticks == 0);
    if (!q->count) return pdFALSE;
    memcpy(item, q->data, q->item);
    return pdTRUE;
}
BaseType_t xQueueReceive(QueueHandle_t q, void *item, TickType_t ticks)
{
    if (!xQueuePeek(q, item, ticks)) return pdFALSE;
    --q->count;
    memmove(q->data, q->data + q->item, q->count * q->item);
    return pdTRUE;
}
UBaseType_t uxQueueMessagesWaiting(QueueHandle_t q) { return (UBaseType_t)q->count; }
SemaphoreHandle_t xSemaphoreCreateMutex(void) { return &mutex_instance; }
BaseType_t xSemaphoreTake(SemaphoreHandle_t m, TickType_t ticks)
{
    assert(ticks == 0);
    if (m->taken) return pdFALSE;
    m->taken = true;
    return pdTRUE;
}
BaseType_t xSemaphoreGive(SemaphoreHandle_t m)
{
    assert(m->taken);
    m->taken = false;
    return pdTRUE;
}
esp_err_t runtime_random_fill(void *buffer, size_t size)
{
    ++random_generation;
    /* Even a partial output on failure must never reach NVS. */
    memset(buffer, 0xa5, size);
    if (random_error != ESP_OK) return random_error;
    for (size_t i = 0; i < size; ++i)
        ((uint8_t *)buffer)[i] = (uint8_t)(i + random_generation);
    return ESP_OK;
}
esp_err_t nvs_flash_init_partition(const char *partition)
{
    assert(!strcmp(partition, "event_log"));
    ++partition_inits;
    partition_ready = partition_init_error == ESP_OK;
    return partition_init_error;
}
esp_err_t nvs_open(const char *name, int mode, nvs_handle_t *handle)
{
    (void)name; (void)mode; (void)handle;
    assert(!"default NVS access forbidden: must not compete with ERP history");
    return ESP_FAIL;
}
esp_err_t nvs_open_from_partition(const char *partition, const char *name,
                                   int mode, nvs_handle_t *handle)
{
    assert(partition_ready && !strcmp(partition, "event_log"));
    assert(!strcmp(name, "evt_journal")); /* explicitly NOT ERP journal */
    assert(mode == NVS_READWRITE);
    ++opens;
    if (fault == OPEN_FAIL) return ESP_FAIL;
    *handle = 1;
    pending_size = 0;
    return ESP_OK;
}
esp_err_t nvs_get_blob(nvs_handle_t h, const char *key, void *out, size_t *size)
{
    assert(h == 1 && !strcmp(key, "snapshot"));
    if (fault == READ_FAIL) return ESP_FAIL;
    if (!present) return ESP_ERR_NVS_NOT_FOUND;
    if (*size < durable_size) { *size = durable_size; return ESP_ERR_NVS_INVALID_LENGTH; }
    memcpy(out, durable, durable_size);
    *size = durable_size;
    return ESP_OK;
}
static void apply_pending(void)
{
    assert(pending_size);
    memcpy(durable, pending, pending_size);
    durable_size = pending_size;
    present = true;
}
esp_err_t nvs_set_blob(nvs_handle_t h, const char *key, const void *data, size_t size)
{
    assert(h == 1 && !strcmp(key, "snapshot") && size <= BLOB_MAX);
    ++writes;
    if (fault == SET_FAIL_OLD) return ESP_FAIL;
    memcpy(pending, data, size);
    pending_size = size;
    if (fault == SET_FAIL_NEW) { apply_pending(); return ESP_FAIL; }
    return ESP_OK;
}
esp_err_t nvs_commit(nvs_handle_t h)
{
    assert(h == 1);
    ++commits;
    if (fault == COMMIT_FAIL_OLD) return ESP_FAIL;
    apply_pending();
    return fault == COMMIT_FAIL_NEW ? ESP_FAIL : ESP_OK;
}
void nvs_close(nvs_handle_t h) { assert(h == 1); pending_size = 0; }

static void reboot(void)
{
    fault = NONE;
    partition_init_error = ESP_OK;
    random_error = ESP_OK;
    partition_ready = false;
    assert(!mutex_instance.taken);
    assert(event_journal_init() == ESP_OK);
}
static void fresh(void)
{
    present = false;
    durable_size = 0;
    reboot();
}
static event_journal_stats_t stats(void)
{
    event_journal_stats_t result;
    assert(event_journal_get_stats(&result) == ESP_OK);
    return result;
}
static event_journal_record_t append(unsigned n)
{
    event_journal_record_t result;
    uint8_t payload[] = { (uint8_t)n, 0, 0xff };
    assert(event_journal_append(7, payload, sizeof payload, n, &result) == ESP_OK);
    assert(result.payload_len == 3 && !memcmp(payload, result.payload, 3));
    assert(result.type == 7 && result.uptime_ms == n && strlen(result.id) == 49);
    return result;
}
static event_journal_record_t peek(void)
{
    event_journal_record_t result;
    assert(event_journal_peek(&result) == ESP_OK);
    return result;
}
static void poisoned(void)
{
    event_journal_record_t r;
    unsigned before = writes;
    assert(event_journal_append(1, NULL, 0, 0, NULL) == ESP_FAIL);
    assert(event_journal_flush_one() == ESP_FAIL);
    assert(event_journal_peek(&r) == ESP_FAIL);
    assert(event_journal_ack("anything") == ESP_FAIL);
    assert(stats().storage_error == ESP_FAIL);
    assert(writes == before); /* no sequence reuse on uncertain commit */
}

static void test_partition_isolation(void)
{
    fresh();
    event_journal_record_t original = append(1);
    const esp_err_t errors[] = {ESP_FAIL, ESP_ERR_NOT_FOUND, ESP_ERR_NVS_NO_FREE_PAGES};
    for (size_t i = 0; i < sizeof errors / sizeof errors[0]; ++i) {
        unsigned before_writes = writes, before_opens = opens, before_inits = partition_inits;
        partition_init_error = errors[i];
        assert(event_journal_init() == errors[i]);
        assert(partition_inits == before_inits + 1);
        assert(writes == before_writes && opens == before_opens);
        assert(event_journal_submit(1, NULL, 0, 0) == ESP_ERR_INVALID_STATE);
        event_journal_record_t record;
        assert(event_journal_peek(&record) == ESP_ERR_INVALID_STATE);
        reboot();
        record = peek();
        assert(!strcmp(record.id, original.id)); /* failed init never erased data */
    }
    puts("PASS dedicated partition: event_log only, missing/full/init errors no erase or default fallback");
}

static void test_secure_identity_random_failure(void)
{
    const esp_err_t errors[] = {ESP_ERR_INVALID_STATE, ESP_FAIL, ESP_ERR_TIMEOUT};
    for (size_t i = 0; i < sizeof errors / sizeof errors[0]; ++i) {
        present = false;
        fault = NONE;
        random_error = errors[i];
        unsigned before_writes = writes, before_random = random_generation;
        assert(event_journal_init() == errors[i]);
        assert(random_generation == before_random + 1);
        assert(writes == before_writes && !present); /* not even partial identity written */
        assert(event_journal_submit(1, NULL, 0, 0) == ESP_ERR_INVALID_STATE);
        assert(event_journal_append(1, NULL, 0, 0, NULL) == ESP_ERR_INVALID_STATE);
        reboot();
        event_journal_record_t original = append(1);
        before_random = random_generation;
        random_error = errors[i];
        assert(event_journal_init() == ESP_OK); /* existing identity needs no new entropy */
        assert(random_generation == before_random);
        event_journal_record_t loaded = peek();
        assert(!strcmp(original.id, loaded.id));
    }
    random_error = ESP_OK;
    puts("PASS secure identity RNG: entropy/DRBG errors propagated, no snapshot write, durable ID unchanged");
}

static void test_basic(void)
{
    fresh();
    assert(durable_size == 4480 && stats().durable_count == 0);
    event_journal_record_t r;
    assert(event_journal_peek(&r) == ESP_ERR_NOT_FOUND);
    assert(event_journal_flush_one() == ESP_ERR_NOT_FOUND);
    unsigned before = writes;
    assert(event_journal_submit(3, "hello", 5, 42) == ESP_OK);
    assert(writes == before && stats().staged_count == 1);
    assert(event_journal_peek(&r) == ESP_ERR_NOT_FOUND);
    reboot(); /* accepted RAM-only event is deliberately NOT durable */
    assert(stats().staged_count == 0 && stats().durable_count == 0);
    assert(event_journal_submit(3, "hello", 5, 42) == ESP_OK);
    assert(event_journal_flush_one() == ESP_OK);
    r = peek();
    assert(r.sequence == 1 && r.uptime_ms == 42 && r.type == 3);
    assert(r.payload_len == 5 && !memcmp(r.payload, "hello", 5));
    reboot();
    event_journal_record_t loaded = peek();
    assert(!strcmp(loaded.id, r.id));
    event_journal_record_t second = append(2);
    assert(second.sequence == 2 && strcmp(second.id, r.id));
    before = writes;
    assert(event_journal_ack(second.id) == ESP_ERR_INVALID_STATE);
    assert(event_journal_ack("wrong") == ESP_ERR_INVALID_STATE);
    assert(writes == before && stats().durable_count == 2);
    assert(event_journal_ack(r.id) == ESP_OK);
    assert(event_journal_ack(r.id) == ESP_ERR_INVALID_STATE);
    loaded = peek();
    assert(!strcmp(loaded.id, second.id));
    assert(event_journal_ack(second.id) == ESP_OK);
    reboot();
    assert(stats().durable_count == 0);
    event_journal_record_t third = append(3);
    assert(third.sequence == 3); /* sequence persists even across empty queue */
    char previous[EVENT_JOURNAL_ID_SIZE];
    memcpy(previous, third.id, sizeof previous);
    fresh();
    third = append(1);
    assert(strcmp(previous, third.id)); /* factory reset has a new incarnation */
    puts("PASS basic: durable reboot, staging window, exact ACK, persistent IDs");
}

static void test_full_and_nonblocking(void)
{
    fresh();
    event_journal_record_t oldest = {0};
    for (unsigned i = 0; i < EVENT_JOURNAL_CAPACITY; ++i) {
        event_journal_record_t r = append(i);
        if (!i) oldest = r;
    }
    unsigned before = writes;
    assert(event_journal_append(1, NULL, 0, 0, NULL) == ESP_ERR_NO_MEM);
    for (unsigned i = 0; i < EVENT_JOURNAL_STAGING_CAPACITY; ++i)
        assert(event_journal_submit(1, NULL, 0, i) == ESP_OK);
    uint32_t before_drops=stats().staged_drops;
    assert(event_journal_submit(1, NULL, 0, 0) == ESP_ERR_NO_MEM);
    assert(stats().staged_drops==before_drops+1);
    assert(event_journal_flush_one() == ESP_ERR_NO_MEM);
    assert(stats().staged_count == EVENT_JOURNAL_STAGING_CAPACITY);
    assert(writes == before);
    event_journal_record_t head = peek();
    assert(!strcmp(head.id, oldest.id));
    assert(event_journal_ack(oldest.id) == ESP_OK);
    assert(event_journal_flush_one() == ESP_OK);
    assert(stats().durable_count == EVENT_JOURNAL_CAPACITY);
    assert(stats().staged_count == EVENT_JOURNAL_STAGING_CAPACITY - 1);
    mutex_instance.taken = true; /* emulate writer blocked inside flash */
    unsigned calls = opens;
    assert(event_journal_submit(1, NULL, 0, 0) == ESP_OK);
    assert(event_journal_peek(&head) == ESP_ERR_TIMEOUT);
    assert(event_journal_ack(oldest.id) == ESP_ERR_TIMEOUT);
    assert(event_journal_flush_one() == ESP_ERR_TIMEOUT);
    assert(opens == calls);
    mutex_instance.taken = false;
    reboot();
    assert(stats().durable_count == EVENT_JOURNAL_CAPACITY);
    puts("PASS full/backpressure: preserve unACKed, zero-wait control, bounded RAM");
}

static void test_faults(void)
{
    const enum fault faults[] = { OPEN_FAIL, SET_FAIL_OLD, SET_FAIL_NEW,
                                 COMMIT_FAIL_OLD, COMMIT_FAIL_NEW };
    for (size_t f = 0; f < sizeof faults / sizeof faults[0]; ++f) {
        fresh();
        event_journal_record_t first = append(1);
        fault = faults[f];
        event_journal_record_t output;
        memset(&output, 0xa5, sizeof output);
        assert(event_journal_append(2, "new", 3, 2, &output) == ESP_FAIL);
        assert((unsigned char)output.id[0] == 0xa5);
        poisoned();
        reboot();
        bool applied = faults[f] == SET_FAIL_NEW || faults[f] == COMMIT_FAIL_NEW;
        assert(stats().durable_count == (applied ? 2u : 1u));
        event_journal_record_t loaded = peek();
        assert(!strcmp(first.id, loaded.id));
        event_journal_record_t next = append(3);
        assert(next.sequence == (applied ? 3u : 2u));

        fresh();
        first = append(1);
        event_journal_record_t second = append(2);
        fault = faults[f];
        assert(event_journal_ack(first.id) == ESP_FAIL);
        poisoned();
        reboot();
        assert(stats().durable_count == (applied ? 1u : 2u));
        loaded = peek();
        assert(!strcmp(loaded.id, applied ? second.id : first.id));
        /* A failed ACK may replay its event, never delete an unrelated one. */
        if (applied) assert(event_journal_ack(first.id) == ESP_ERR_INVALID_STATE);
    }
    /* Initial identity creation also has old/new cut outcomes. */
    for (size_t f = 0; f < sizeof faults / sizeof faults[0]; ++f) {
        present = false;
        fault = faults[f];
        assert(event_journal_init() == ESP_FAIL);
        assert(event_journal_submit(1, NULL, 0, 0) == ESP_ERR_INVALID_STATE);
        reboot();
        assert(append(1).sequence == 1);
    }
    fresh();
    fault = READ_FAIL;
    assert(event_journal_init() == ESP_FAIL);
    assert(event_journal_submit(1, NULL, 0, 0) == ESP_ERR_INVALID_STATE);
    reboot();
    puts("PASS fault matrix: open/set/commit old-or-new, append/ACK/init, fail-closed");
}

static void test_staged_faults(void)
{
    const enum fault faults[] = { OPEN_FAIL, SET_FAIL_OLD, SET_FAIL_NEW,
                                 COMMIT_FAIL_OLD, COMMIT_FAIL_NEW };
    for (size_t i = 0; i < sizeof faults / sizeof faults[0]; ++i) {
        fresh();
        assert(event_journal_submit(9, "pending", 7, 123) == ESP_OK);
        fault = faults[i];
        assert(event_journal_flush_one() == ESP_FAIL);
        assert(stats().staged_count == 1); /* never dequeue on failed write */
        poisoned();
        reboot();
        bool applied = faults[i] == SET_FAIL_NEW || faults[i] == COMMIT_FAIL_NEW;
        assert(stats().staged_count == 0);
        assert(stats().durable_count == (applied ? 1u : 0u));
        if (applied) {
            event_journal_record_t r = peek();
            assert(r.sequence == 1 && r.payload_len == 7);
            assert(!memcmp(r.payload, "pending", 7));
        }
    }
    puts("PASS async write faults: failed flush retains staging, reboot old-or-new");
}

static uint32_t crc32(const uint8_t *p, size_t size)
{
    uint32_t crc = UINT32_MAX;
    for (size_t i = 0; i < size; ++i) {
        crc ^= i >= 40 && i < 44 ? 0 : p[i];
        for (unsigned b = 0; b < 8; ++b)
            crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}
static void repair_crc(void)
{
    uint32_t c = crc32(durable, durable_size);
    for (unsigned i = 0; i < 4; ++i) durable[40 + i] = (uint8_t)(c >> (8 * i));
}
static void test_corruption(void)
{
    /* Byte-flip EVERY byte, not just payload: corrupt snapshot never reinit'd
     * as empty and never silently overwrites the last acknowledged state. */
    fresh();
    (void)append(1);
    uint8_t good[BLOB_MAX];
    memcpy(good, durable, durable_size);
    unsigned before = writes;
    for (size_t i = 0; i < durable_size; ++i) {
        memcpy(durable, good, durable_size);
        durable[i] ^= 0x40;
        assert(event_journal_init() == ESP_ERR_INVALID_RESPONSE);
        assert(event_journal_submit(1, NULL, 0, 0) == ESP_ERR_INVALID_STATE);
    }
    assert(writes == before);
    memcpy(durable, good, durable_size);
    --durable_size;
    assert(event_journal_init() == ESP_ERR_INVALID_RESPONSE);
    ++durable_size;
    memcpy(durable, good, durable_size);
    durable[4] = 2; repair_crc();
    assert(event_journal_init() == ESP_ERR_INVALID_RESPONSE);
    memcpy(durable, good, durable_size);
    durable[8] = 17; repair_crc();
    assert(event_journal_init() == ESP_ERR_INVALID_RESPONSE);
    memcpy(durable, good, durable_size);
    durable[64 + 18] = 1; durable[64 + 19] = 1; repair_crc(); /* 257 */
    assert(event_journal_init() == ESP_ERR_INVALID_RESPONSE);
    memcpy(durable, good, durable_size);
    durable[64] = 2; repair_crc(); /* sequence >= next_sequence */
    assert(event_journal_init() == ESP_ERR_INVALID_RESPONSE);
    memcpy(durable, good, durable_size);
    memset(durable + 32, 0xff, 8); repair_crc();
    reboot();
    before = writes;
    assert(event_journal_append(1, NULL, 0, 0, NULL) == ESP_ERR_INVALID_STATE);
    assert(writes == before); /* never wrap and reuse sequence */
    puts("PASS corruption: 4480 byte-flip reboot cases, schema/length/sequence checks");
}

static void test_validation(void)
{
    fresh();
    unsigned before = writes;
    assert(event_journal_submit(0, NULL, 0, 0) == ESP_ERR_INVALID_ARG);
    assert(event_journal_submit(1, NULL, 1, 0) == ESP_ERR_INVALID_ARG);
    assert(event_journal_submit(1, "x", 257, 0) == ESP_ERR_INVALID_ARG);
    assert(event_journal_append(0, NULL, 0, 0, NULL) == ESP_ERR_INVALID_ARG);
    assert(event_journal_peek(NULL) == ESP_ERR_INVALID_ARG);
    assert(event_journal_ack(NULL) == ESP_ERR_INVALID_ARG);
    assert(event_journal_get_stats(NULL) == ESP_ERR_INVALID_ARG);
    assert(writes == before);
    uint8_t maximum[EVENT_JOURNAL_PAYLOAD_MAX];
    for (size_t i = 0; i < sizeof maximum; ++i) maximum[i] = (uint8_t)i;
    event_journal_record_t r;
    assert(event_journal_append(UINT16_MAX, maximum, sizeof maximum,
                                UINT64_MAX, &r) == ESP_OK);
    reboot();
    r = peek();
    assert(r.type == UINT16_MAX && r.uptime_ms == UINT64_MAX);
    assert(r.payload_len == sizeof maximum && !memcmp(r.payload, maximum, sizeof maximum));
    puts("PASS validation: binary max payload, integer bounds, invalid arguments");
}

int main(void)
{
    test_partition_isolation();
    test_secure_identity_random_failure();
    test_basic();
    test_full_and_nonblocking();
    test_faults();
    test_staged_faults();
    test_corruption();
    test_validation();
    printf("event_journal: all tests passed (%u NVS set calls, %u commits)\n", writes, commits);
    return 0;
}
