/* Real adh_local.c + modbus_rtu.c, only hardware/RTOS/event boundaries stubbed.
 * ERP guard here is a callback CONTRACT test, not an erp_worker integration test.
 * The background identity task is captured, not run: deterministic operations
 * and actual pthread callers exercise the same runtime bus mutex. */
#include <assert.h>
#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "adh_local.h"
#include "event_journal.h"
#include "hx118_host.h"
#include "led_status.h"
#include "modbus_rtu.h"
#include "runtime_events.h"
#include "wifi_link.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#ifdef ADH_RUNTIME_WHITEBOX
/* Additional saturation-only build includes the exact production source, so we
 * can seed its private counter near MAX without a production-only test hook or
 * four billion operations. The normal build remains separate translation units. */
#include "../main/adh_local.c"
#endif

enum identity_mode { ID_GOOD, ID_FW, ID_MODEL, ID_CAP, ID_CRC, ID_SHORT,
                     ID_TIMEOUT, ID_RECONNECT, ID_DISCONNECT };
enum ack_mode { ACK_GOOD, ACK_LOST_SENT, ACK_FAIL_NOT_SENT, ACK_BAD_CRC,
                ACK_BAD_FIELDS, ACK_SHORT, ACK_EX1, ACK_EX2, ACK_EX3,
                ACK_EX6, ACK_EX4 };
static enum identity_mode identity_mode;
static enum ack_mode ack_mode;
static atomic_uint usb_generation = 1;
static atomic_llong clock_us = 1000000;
static atomic_uint identities, write_attempts, physical_writes, wifi_calls;
static atomic_uint guard_calls, event_calls, op_event_calls;
static bool event_failure, fail_mutex_create, fail_task_create;
static unsigned task_creates, mutex_deletes;
static unsigned bus_wait_ms, release_at_ms, change_usb_at_ms;
static atomic_bool probe_held, release_probe;
static pthread_mutex_t bus = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t usb_lock = PTHREAD_MUTEX_INITIALIZER;
static _Thread_local bool inside_usb_lock;
static bool expire_at_usb_lock, expire_after_submit, authorization_live;
static pthread_mutex_t gate = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t gate_changed = PTHREAD_COND_INITIALIZER;
static bool block_identity, block_write, entered, released;
static char trace[64];
static size_t trace_length;
static char last_operation[EVENT_JOURNAL_PAYLOAD_MAX + 1];

static void mark(char event)
{
    assert(trace_length + 1 < sizeof trace);
    trace[trace_length++] = event;
    trace[trace_length] = '\0';
}
static void crc(uint8_t *frame, size_t size)
{
    uint16_t value = rtu_crc16(frame, size - 2);
    frame[size - 2] = (uint8_t)value;
    frame[size - 1] = (uint8_t)(value >> 8);
}
static void maybe_block(bool enabled)
{
    if (!enabled) return;
    assert(pthread_mutex_lock(&gate) == 0);
    entered = true;
    assert(pthread_cond_broadcast(&gate_changed) == 0);
    while (!released) assert(pthread_cond_wait(&gate_changed, &gate) == 0);
    assert(pthread_mutex_unlock(&gate) == 0);
}
static void setup(void)
{
    atomic_fetch_add(&clock_us, 1000000); /* beyond pulse + cooldown */
    atomic_fetch_add(&usb_generation, 1);
    identity_mode = ID_GOOD;
    ack_mode = ACK_GOOD;
    event_failure = block_identity = block_write = entered = released = false;
    expire_at_usb_lock = expire_after_submit = false;
    authorization_live = true;
    assert(!inside_usb_lock);
    atomic_store(&identities, 0);
    atomic_store(&write_attempts, 0);
    atomic_store(&physical_writes, 0);
    atomic_store(&guard_calls, 0);
    atomic_store(&event_calls, 0);
    atomic_store(&op_event_calls, 0);
    trace_length = 0;
    trace[0] = '\0';
    last_operation[0] = '\0';
}

const char *esp_err_to_name(esp_err_t error) { (void)error; return "injected"; }
void adh_test_log(const char *tag, const char *format, ...)
{
    (void)tag; (void)format;
}
int64_t esp_timer_get_time(void) { return atomic_load(&clock_us); }
SemaphoreHandle_t xSemaphoreCreateMutex(void)
{
    return fail_mutex_create ? NULL : &bus;
}
BaseType_t xSemaphoreTake(SemaphoreHandle_t mutex, TickType_t ticks)
{
    assert(ticks == 0 || ticks == 20);
    int result = pthread_mutex_trylock(mutex);
    if (result == EBUSY && ticks) {
        bus_wait_ms += ticks;
        atomic_fetch_add(&clock_us, ticks * 1000);
        if (change_usb_at_ms && bus_wait_ms >= change_usb_at_ms) {
            change_usb_at_ms = 0;
            atomic_fetch_add(&usb_generation, 1);
        }
        if (release_at_ms && bus_wait_ms >= release_at_ms) {
            release_at_ms = 0;
            atomic_store(&release_probe, true);
            while (atomic_load(&probe_held)) sched_yield();
        }
        result = pthread_mutex_trylock(mutex);
    }
    assert(result == 0 || result == EBUSY);
    return result == 0 ? pdTRUE : pdFALSE;
}
BaseType_t xSemaphoreGive(SemaphoreHandle_t mutex)
{
    assert(pthread_mutex_unlock(mutex) == 0);
    return pdTRUE;
}
void vSemaphoreDelete(SemaphoreHandle_t mutex)
{
    assert(mutex == &bus);
    ++mutex_deletes;
}
BaseType_t xTaskCreate(void (*entry)(void *), const char *name, uint32_t stack,
                       void *argument, UBaseType_t priority, TaskHandle_t *handle)
{
    assert(entry && !strcmp(name, "adh_identity"));
    assert(stack >= 3072 && !argument && priority == 4 && !handle);
    ++task_creates;
    return fail_task_create ? pdFALSE : pdPASS;
}
void vTaskDelay(TickType_t ticks)
{
    assert(ticks == 20); /* only the pending command sleeps through cooldown */
    atomic_fetch_add(&clock_us, ticks * 1000);
}
void led_status_post(led_status_event_t event) { (void)event; }
/* Wi-Fi is deliberately always offline. Any restored Wi-Fi dependency is also
 * detected by the zero-call assertion at program end. */
bool wifi_link_has_ip(void) { atomic_fetch_add(&wifi_calls, 1); return false; }
uint32_t wifi_link_session(void) { atomic_fetch_add(&wifi_calls, 1); return 0; }
uint32_t hx118_host_generation(void) { return atomic_load(&usb_generation); }
esp_err_t event_journal_submit(uint16_t type, const void *payload, size_t len, uint64_t uptime)
{
    assert(payload && len < sizeof last_operation && uptime > 0);
    atomic_fetch_add(&event_calls, 1);
    if (type == RUNTIME_EVENT_OPERATION) {
        atomic_fetch_add(&op_event_calls, 1);
        memcpy(last_operation, payload, len);
        last_operation[len] = '\0';
    } else assert(type == RUNTIME_EVENT_ADH_IDENTITY);
    return event_failure ? ESP_ERR_NO_MEM : ESP_OK;
}
static esp_err_t finish_usb(esp_err_t error)
{
    assert(inside_usb_lock);
    /* Authorization is a pre-submit gate, not a reason to discard ACK evidence. */
    inside_usb_lock = false;
    assert(pthread_mutex_unlock(&usb_lock) == 0);
    return error;
}

esp_err_t hx118_exchange_at_generation_guarded(const uint8_t *tx, size_t tx_len,
        uint8_t *rx, size_t cap, size_t *len, uint32_t timeout,
        bool *possibly_sent, uint32_t required_generation,
        bool (*may_send)(const void *), const void *context)
{
    assert(tx && rx && len && possibly_sent && timeout == 500);
    assert(rtu_crc16(tx, tx_len) == 0);
    *len = 0;
    *possibly_sent = false;
    if (tx[1] == 3) {
        assert(tx_len == RTU_IDENTITY_REQUEST_SIZE && cap == RTU_IDENTITY_REPLY_SIZE);
        uint8_t expected[RTU_IDENTITY_REQUEST_SIZE];
        rtu_make_identity_request(expected);
        assert(!memcmp(tx, expected, sizeof expected));
        atomic_fetch_add(&identities, 1);
        mark('I');
        maybe_block(block_identity);
        if (!required_generation || required_generation != atomic_load(&usb_generation))
            return ESP_ERR_INVALID_STATE;
        if (identity_mode == ID_TIMEOUT) return ESP_ERR_TIMEOUT;
        memset(rx, 0, RTU_IDENTITY_REPLY_SIZE);
        rx[0] = 1; rx[1] = 3; rx[2] = 26;
        rx[3] = 1; rx[4] = 5;       /* FW 0x0105 */
        rx[5] = 8; rx[6] = 0x14;    /* model 0x0814 */
        rx[27] = 7; rx[28] = 0x9f; /* capabilities 0x079f */
        if (identity_mode == ID_FW) rx[4] ^= 1;
        if (identity_mode == ID_MODEL) rx[6] ^= 1;
        if (identity_mode == ID_CAP) rx[28] ^= 1;
        crc(rx, RTU_IDENTITY_REPLY_SIZE);
        if (identity_mode == ID_CRC) rx[29] ^= 1;
        *len = identity_mode == ID_SHORT ? 5 : RTU_IDENTITY_REPLY_SIZE;
        if (identity_mode == ID_RECONNECT) atomic_fetch_add(&usb_generation, 1);
        if (identity_mode == ID_DISCONNECT) atomic_store(&usb_generation, 0);
        return ESP_OK;
    }
    assert(tx[1] == 0x10 && tx_len == RTU_E100_REQUEST_SIZE && cap == RTU_E100_ACK_SIZE);
    atomic_fetch_add(&write_attempts, 1);
    maybe_block(block_write);
    assert(pthread_mutex_lock(&usb_lock) == 0);
    inside_usb_lock = true;
    mark('L');
    /* Models the actual HX contract: generation+final guard under USB session
     * lock, directly before submit. This fixture is NOT the USB driver itself. */
    if (!required_generation || required_generation != atomic_load(&usb_generation))
        return finish_usb(ESP_ERR_INVALID_STATE);
    if (expire_at_usb_lock) authorization_live = false;
    if (may_send && !may_send(context))
        return finish_usb(ESP_ERR_INVALID_STATE);
    if (ack_mode == ACK_FAIL_NOT_SENT)
        return finish_usb(ESP_ERR_TIMEOUT);
    mark('W');
    atomic_fetch_add(&physical_writes, 1);
    *possibly_sent = true;
    if (expire_after_submit) authorization_live = false;
    if (ack_mode == ACK_LOST_SENT)
        return finish_usb(ESP_ERR_TIMEOUT);
    if (ack_mode >= ACK_EX1) {
        const uint8_t exceptions[] = {1, 2, 3, 6, 4};
        rx[0] = 1; rx[1] = 0x90; rx[2] = exceptions[ack_mode - ACK_EX1];
        *len = 5;
        crc(rx, *len);
        return finish_usb(ESP_OK);
    }
    memcpy(rx, tx, 6);
    if (ack_mode == ACK_BAD_FIELDS) rx[3] ^= 1;
    crc(rx, RTU_E100_ACK_SIZE);
    if (ack_mode == ACK_BAD_CRC) rx[6] ^= 1;
    *len = ack_mode == ACK_SHORT ? 5 : RTU_E100_ACK_SIZE;
    return finish_usb(ESP_OK);
}

esp_err_t hx118_exchange_at_generation(const uint8_t *tx, size_t tx_len,
        uint8_t *rx, size_t cap, size_t *len, uint32_t timeout,
        bool *possibly_sent, uint32_t required_generation)
{
    return hx118_exchange_at_generation_guarded(tx, tx_len, rx, cap, len,
            timeout, possibly_sent, required_generation, NULL, NULL);
}

struct guard_context { bool allowed, expire_on_identity, reconnect, disconnect; unsigned expected_identities; };
static bool server_guard(const void *context)
{
    const struct guard_context *guard = context;
    assert(atomic_load(&identities) == guard->expected_identities);
    unsigned call = atomic_fetch_add(&guard_calls, 1) + 1;
    if (call == 1) {
        assert(!inside_usb_lock && !atomic_load(&write_attempts));
        if (guard->reconnect) atomic_fetch_add(&usb_generation, 1);
        if (guard->disconnect) atomic_store(&usb_generation, 0);
    } else {
        assert(inside_usb_lock && call == 2); /* never recheck after submission */
        assert(!atomic_load(&physical_writes));
    }
    mark('G');
    return guard->allowed && !guard->expire_on_identity && authorization_live;
}

static adh_local_operation_status_t operation_snapshot(void)
{
    unsigned before[] = {atomic_load(&identities), atomic_load(&write_attempts),
        atomic_load(&physical_writes), atomic_load(&event_calls), atomic_load(&guard_calls)};
    char previous_trace[sizeof trace];
    memcpy(previous_trace, trace, sizeof trace);
    adh_local_operation_status_t result;
    for (unsigned i = 0; i < 8; ++i) adh_local_operation_status(&result);
    assert(before[0] == atomic_load(&identities));
    assert(before[1] == atomic_load(&write_attempts));
    assert(before[2] == atomic_load(&physical_writes));
    assert(before[3] == atomic_load(&event_calls));
    assert(before[4] == atomic_load(&guard_calls));
    assert(!memcmp(previous_trace, trace, sizeof trace)); /* getter is observation only */
    return result;
}
static void expect_operation(uint8_t row, uint8_t column, adh_open_result_t result,
                             uint32_t unknown_count)
{
    adh_local_operation_status_t status = operation_snapshot();
    assert(status.available && status.row == row && status.column == column);
    assert(status.result == result && status.unknown_count == unknown_count);
    assert(status.uptime_ms == (uint64_t)esp_timer_get_time() / 1000);
}

static void test_startup(void)
{
    adh_local_operation_status_t initial = operation_snapshot();
    assert(!initial.available && initial.unknown_count == 0);
    assert(adh_open_e100(1, 1) == ADH_OPEN_NOT_SENT);
    expect_operation(1, 1, ADH_OPEN_NOT_SENT, 0); /* before bus initialization */
    assert(adh_local_maintenance_acquire() == ESP_ERR_INVALID_STATE);
    fail_mutex_create = true;
    assert(adh_local_start() == ESP_ERR_NO_MEM);
    fail_mutex_create = false;
    fail_task_create = true;
    assert(adh_local_start() == ESP_ERR_NO_MEM && mutex_deletes == 1);
    fail_task_create = false;
    assert(adh_local_start() == ESP_OK);
    assert(adh_local_start() == ESP_ERR_INVALID_STATE && task_creates == 2);
    puts("PASS start lifecycle: allocation/task failure, retry, duplicate start");
}
static void test_guard_and_wifi_independence(void)
{
    setup();
    struct guard_context guard = {.allowed = false, .expected_identities = 1};
    assert(adh_open_e100_if(1, 1, server_guard, &guard) == ADH_OPEN_NOT_SENT);
    assert(!strcmp(trace, "IG") && !atomic_load(&physical_writes));
    setup();
    guard.allowed = true; guard.expire_on_identity = true;
    assert(adh_open_e100_if(1, 1, server_guard, &guard) == ADH_OPEN_NOT_SENT);
    assert(!strcmp(trace, "IG") && !atomic_load(&physical_writes));
    setup();
    guard.expire_on_identity = false;
    assert(adh_open_e100_command(1, 1, "12345678-0000-0000-0000-000000000001", server_guard, &guard) == ADH_OPEN_ACCEPTED);
    assert(strstr(last_operation, "\"commandId\":\"12345678-0000-0000-0000-000000000001\""));
    assert(strstr(last_operation, "\"fc10Ack\":true") && strstr(last_operation, "\"adhMs\":"));
    assert(!strcmp(trace, "IGLGW") && atomic_load(&guard_calls) == 2);
    setup();
    /* Null guard means explicitly local operation, not a Wi-Fi/session guard. */
    assert(adh_open_e100(10, 4) == ADH_OPEN_ACCEPTED);
    assert(!strcmp(trace, "ILW") && atomic_load(&physical_writes) == 1);
    assert(strstr(last_operation, "\"mechanical_confirmed\":false") && !strstr(last_operation, "commandId"));
    assert(strstr(last_operation, "\"outcome\":\"accepted\""));
    setup();
    event_failure = true;
    assert(adh_open_e100(1, 1) == ADH_OPEN_ACCEPTED); /* logging failure is isolated */
    assert(atomic_load(&event_calls) && atomic_load(&op_event_calls) == 1);
    assert(atomic_load(&wifi_calls) == 0);
    puts("PASS final guard: identity -> ERP callback -> FC10; local works with Wi-Fi offline");
}
static void test_transport_final_guard(void)
{
    setup();
    struct guard_context guard = {.allowed = true, .expected_identities = 1};
    expire_at_usb_lock = true;
    assert(adh_open_e100_if(1, 1, server_guard, &guard) == ADH_OPEN_NOT_SENT);
    assert(!strcmp(trace, "IGLG")); /* precheck true, acquire USB lock, final false */
    assert(atomic_load(&guard_calls) == 2 && atomic_load(&write_attempts) == 1);
    assert(!atomic_load(&physical_writes));
    adh_local_status_t status; adh_local_status(&status);
    assert(!status.busy); /* possibly_sent stayed false, no false cooldown */
    assert(strstr(last_operation, "\"outcome\":\"not_sent\""));

    setup();
    expire_after_submit = true;
    assert(adh_open_e100_if(1, 1, server_guard, &guard) == ADH_OPEN_ACCEPTED);
    assert(!authorization_live); /* network lease expired while FC10 was in flight */
    assert(!strcmp(trace, "IGLGW"));
    assert(atomic_load(&guard_calls) == 2 && atomic_load(&physical_writes) == 1);
    assert(atomic_load(&write_attempts) == 1);
    assert(strstr(last_operation, "\"outcome\":\"accepted\""));
    assert(adh_open_e100_if(1, 1, server_guard, &guard) == ADH_OPEN_BUSY);
    assert(atomic_load(&write_attempts) == 1); /* valid ACK evidence, never replay */

    setup();
    expire_after_submit = true;
    ack_mode = ACK_LOST_SENT;
    assert(adh_open_e100_if(1, 1, server_guard, &guard) == ADH_OPEN_UNKNOWN);
    assert(!authorization_live && !strcmp(trace, "IGLGW"));
    assert(atomic_load(&guard_calls) == 2 && atomic_load(&physical_writes) == 1);
    assert(strstr(last_operation, "\"outcome\":\"unknown\""));
    assert(adh_open_e100_if(1, 1, server_guard, &guard) == ADH_OPEN_BUSY);
    assert(atomic_load(&write_attempts) == 1);
    puts("PASS USB-lock final guard: pre-submit expiry 0TX; in-flight expiry valid ACK ACCEPTED, lost ACK UNKNOWN");
}

static void test_fresh_identity(void)
{
    const enum identity_mode failures[] = {ID_FW, ID_MODEL, ID_CAP, ID_CRC, ID_SHORT, ID_TIMEOUT};
    for (size_t i = 0; i < sizeof failures / sizeof failures[0]; ++i) {
        setup();
        assert(adh_open_e100(1, 1) == ADH_OPEN_ACCEPTED);
        adh_local_status_t status;
        adh_local_status(&status);
        assert(status.online && status.qualified && status.busy);
        atomic_fetch_add(&clock_us, 1000000);
        identity_mode = failures[i];
        assert(adh_open_e100(1, 1) == ADH_OPEN_NOT_SENT);
        assert(atomic_load(&identities) == 2 && atomic_load(&physical_writes) == 1);
        adh_local_status(&status);
        assert(!status.qualified); /* cached good identity cannot authorize next send */
        atomic_fetch_add(&clock_us, 1000000);
        identity_mode = ID_GOOD;
        assert(adh_open_e100(1, 1) == ADH_OPEN_ACCEPTED);
        assert(atomic_load(&identities) == 3 && atomic_load(&physical_writes) == 2);
    }
    setup();
    struct guard_context guard = {.allowed = true, .expected_identities = 1};
    identity_mode = ID_MODEL;
    assert(adh_open_e100_if(1, 1, server_guard, &guard) == ADH_OPEN_NOT_SENT);
    assert(!atomic_load(&guard_calls) && !atomic_load(&write_attempts));
    puts("PASS fresh identity: every call rereads FW/model/capability, malformed/stale identity denies");
}
static void test_unknown_no_retry_and_cooldown(void)
{
    const enum ack_mode modes[] = { ACK_LOST_SENT, ACK_BAD_CRC, ACK_BAD_FIELDS, ACK_SHORT, ACK_EX4 };
    for (size_t i = 0; i < sizeof modes / sizeof modes[0]; ++i) {
        setup(); ack_mode = modes[i];
        assert(adh_open_e100(1, 1) == ADH_OPEN_UNKNOWN);
        assert(atomic_load(&identities) == 1 && atomic_load(&physical_writes) == 1);
        assert(atomic_load(&write_attempts) == 1); /* no automatic FC10 resend */
        assert(strstr(last_operation, "\"outcome\":\"unknown\""));
        assert(adh_open_e100(1, 1) == ADH_OPEN_BUSY);
        assert(adh_local_maintenance_acquire() == ESP_ERR_INVALID_STATE);
        assert(atomic_load(&write_attempts) == 1);
        atomic_fetch_add(&clock_us, 399999);
        assert(adh_open_e100(1, 1) == ADH_OPEN_BUSY);
        assert(atomic_load(&write_attempts) == 1);
        atomic_fetch_add(&clock_us, 1);
        adh_local_status_t status; adh_local_status(&status);
        assert(!status.busy);
    }
    setup(); ack_mode = ACK_FAIL_NOT_SENT;
    assert(adh_open_e100(1, 1) == ADH_OPEN_NOT_SENT && !atomic_load(&physical_writes));
    const enum ack_mode rejected[] = { ACK_EX1, ACK_EX2, ACK_EX3, ACK_EX6 };
    for (size_t i = 0; i < sizeof rejected / sizeof rejected[0]; ++i) {
        setup(); ack_mode = rejected[i];
        assert(adh_open_e100(1, 1) == ADH_OPEN_REJECTED);
        assert(atomic_load(&write_attempts) == 1 && atomic_load(&physical_writes) == 1);
    }
    puts("PASS UNKNOWN: one physical FC10 only, no internal resend, pulse/cooldown busy, exceptions");
}
static void test_generation_and_input(void)
{
    setup();
    assert(adh_open_e100(0, 1) == ADH_OPEN_NOT_SENT);
    assert(adh_open_e100(11, 1) == ADH_OPEN_NOT_SENT);
    assert(adh_open_e100(1, 0) == ADH_OPEN_NOT_SENT);
    assert(adh_open_e100(1, 5) == ADH_OPEN_NOT_SENT);
    atomic_store(&usb_generation, 0);
    assert(adh_open_e100(1, 1) == ADH_OPEN_NOT_SENT);
    assert(!atomic_load(&identities) && !atomic_load(&write_attempts));
    const enum identity_mode changes[] = {ID_RECONNECT, ID_DISCONNECT};
    for (size_t i = 0; i < sizeof changes / sizeof changes[0]; ++i) {
        setup(); identity_mode = changes[i];
        assert(adh_open_e100(1, 1) == ADH_OPEN_NOT_SENT);
        assert(atomic_load(&write_attempts) == 1 && !atomic_load(&physical_writes));
        adh_local_status_t status; adh_local_status(&status);
        assert(!status.online && !status.qualified);
    }
    for (unsigned disconnect = 0; disconnect < 2; ++disconnect) {
        setup();
        struct guard_context guard = {.allowed = true, .reconnect = !disconnect,
            .disconnect = disconnect, .expected_identities = 1};
        assert(adh_open_e100_if(1, 1, server_guard, &guard) == ADH_OPEN_NOT_SENT);
        assert(!strcmp(trace, "IGL") && !atomic_load(&physical_writes));
    }
    setup();
    assert(adh_open_e100(1, 1) == ADH_OPEN_ACCEPTED);
    atomic_fetch_add(&usb_generation, 1);
    adh_local_status_t status; adh_local_status(&status);
    assert(!status.online && !status.qualified && status.busy);
    puts("PASS USB generation: offline/replug during identity/final guard rejects physical send");
}

struct open_thread_result { adh_open_result_t result; };
static void *open_thread(void *argument)
{
    struct open_thread_result *result = argument;
    result->result = adh_open_e100(1, 1);
    return NULL;
}
static void await_blocked(void)
{
    assert(pthread_mutex_lock(&gate) == 0);
    while (!entered) assert(pthread_cond_wait(&gate_changed, &gate) == 0);
    assert(pthread_mutex_unlock(&gate) == 0);
}
static void release_blocked(void)
{
    assert(pthread_mutex_lock(&gate) == 0);
    released = true;
    assert(pthread_cond_broadcast(&gate_changed) == 0);
    assert(pthread_mutex_unlock(&gate) == 0);
}
static void test_exclusive_bus_and_maintenance(void)
{
    for (unsigned in_write = 0; in_write < 2; ++in_write) {
        setup(); block_identity = !in_write; block_write = in_write;
        pthread_t thread;
        struct open_thread_result result;
        assert(pthread_create(&thread, NULL, open_thread, &result) == 0);
        await_blocked();
        unsigned previous_identity = atomic_load(&identities);
        unsigned previous_attempts = atomic_load(&write_attempts);
        assert(adh_open_e100(2, 2) == ADH_OPEN_BUSY);
        struct guard_context guard = {.allowed = true};
        assert(adh_open_e100_if(3, 3, server_guard, &guard) == ADH_OPEN_BUSY);
        assert(!atomic_load(&guard_calls));
        assert(adh_local_maintenance_acquire() == ESP_ERR_INVALID_STATE);
        assert(atomic_load(&identities) == previous_identity);
        assert(atomic_load(&write_attempts) == previous_attempts);
        adh_local_status_t status; adh_local_status(&status);
        assert(status.busy);
        release_blocked();
        assert(pthread_join(thread, NULL) == 0);
        assert(result.result == ADH_OPEN_ACCEPTED && atomic_load(&physical_writes) == 1);
    }
    setup();
    assert(adh_local_maintenance_acquire() == ESP_OK);
    assert(adh_local_maintenance_acquire() == ESP_ERR_INVALID_STATE);
    pthread_t thread;
    struct open_thread_result result;
    assert(pthread_create(&thread, NULL, open_thread, &result) == 0);
    assert(pthread_join(thread, NULL) == 0 && result.result == ADH_OPEN_BUSY);
    struct guard_context guard = {.allowed = true};
    assert(adh_open_e100_if(1, 1, server_guard, &guard) == ADH_OPEN_BUSY);
    assert(!atomic_load(&identities) && !atomic_load(&physical_writes));
    adh_local_maintenance_release();
    adh_local_status_t status; adh_local_status(&status);
    assert(!status.online && !status.qualified && !status.busy);
    assert(adh_open_e100(1, 1) == ADH_OPEN_ACCEPTED);
    assert(atomic_load(&identities) == 1 && atomic_load(&physical_writes) == 1);
    puts("PASS pthread exclusivity: identity/FC10 bus owner and maintenance deny local+ERP callers");
}

/* Real ADH exclusion, real FC03/FC10 framing. The host advances an artificial
 * tick clock on contention so thread scheduling cannot change the scenarios. */
static void *probe_owner(void *context)
{
    (void)context;
    assert(adh_local_maintenance_acquire() == ESP_OK);
    adh_local_maintenance_probe();
    atomic_store(&probe_held, true);
    while (!atomic_load(&release_probe)) sched_yield();
    adh_local_maintenance_release();
    atomic_store(&probe_held, false);
    return NULL;
}
static bool valid_until(const void *context)
{
    return authorization_live && esp_timer_get_time() < *(const int64_t *)context;
}
static void test_erp_contention(void)
{
    const char *id = "62215372-24f1-4355-8ad8-b9917156bfe4";
    enum scenario { SHORT, LONG, EXPIRED, REPLUG, LOST_ACK, BAD_IDENTITY };
    for (enum scenario mode = SHORT; mode <= BAD_IDENTITY; ++mode) {
        setup();
        atomic_store(&release_probe, false);
        atomic_store(&probe_held, false);
        bus_wait_ms = 0;
        release_at_ms = (mode == SHORT || mode == LOST_ACK || mode == BAD_IDENTITY) ? 60 : 0;
        change_usb_at_ms = mode == REPLUG ? 40 : 0;
        int64_t until = esp_timer_get_time() + (mode == EXPIRED ? 40000 : 15000000);
        if (mode == LOST_ACK) ack_mode = ACK_LOST_SENT;
        pthread_t owner;
        assert(pthread_create(&owner, NULL, probe_owner, NULL) == 0);
        while (!atomic_load(&probe_held)) sched_yield();
        if (mode == BAD_IDENTITY) identity_mode = ID_MODEL;
        const uint32_t accepted = operation_snapshot().fc10_ack_count;
        adh_open_result_t result = adh_open_e100_command(10, 4, id, valid_until, &until);
        atomic_store(&release_probe, true);
        assert(pthread_join(owner, NULL) == 0);
        if (mode == SHORT || mode == LOST_ACK || mode == BAD_IDENTITY) {
            assert(bus_wait_ms == 60 && atomic_load(&identities) == 2);
            assert(atomic_load(&write_attempts) == (unsigned)(mode != BAD_IDENTITY));
            assert(atomic_load(&physical_writes) == (unsigned)(mode != BAD_IDENTITY));
            assert(result == (mode == SHORT ? ADH_OPEN_ACCEPTED :
                              mode == LOST_ACK ? ADH_OPEN_UNKNOWN : ADH_OPEN_NOT_SENT));
        } else {
            assert(bus_wait_ms == (mode == LONG ? 600u : 40u));
            assert(atomic_load(&identities) == 1);
            assert(!atomic_load(&write_attempts) && !atomic_load(&physical_writes));
            assert(result == (mode == LONG ? ADH_OPEN_BUSY : ADH_OPEN_NOT_SENT));
            assert(strstr(last_operation, mode == LONG ? "bus_occupied" : "bus_wait_invalidated"));
        }
        assert(operation_snapshot().fc10_ack_count == accepted + (mode == SHORT));
    }
    setup();
    assert(adh_open_e100(1, 1) == ADH_OPEN_ACCEPTED);
    int64_t start = esp_timer_get_time(), until = start + 15000000;
    assert(adh_open_e100_command(10, 4, id, valid_until, &until) == ADH_OPEN_ACCEPTED);
    assert(esp_timer_get_time() - start == 400000 && atomic_load(&physical_writes) == 2);
    puts("PASS FC03 contention: short 60ms -> 1 FC10; 600ms busy/lease expiry/USB replug -> 0; lost ACK -> 1 then UNKNOWN; fresh identity and full 400ms cooldown respected");
}

static void test_shared_operation_telemetry(void)
{
    uint32_t unknowns = operation_snapshot().unknown_count;
    setup();
    assert(adh_open_e100(4, 2) == ADH_OPEN_ACCEPTED);
    expect_operation(4, 2, ADH_OPEN_ACCEPTED, unknowns);
    assert(atomic_load(&op_event_calls) == 1);
    /* Cooldown refusal is a completed attempt too, and must replace prior data. */
    assert(adh_open_e100(3, 4) == ADH_OPEN_BUSY);
    expect_operation(3, 4, ADH_OPEN_BUSY, unknowns);
    assert(atomic_load(&op_event_calls) == 2);

    setup();
    event_failure = true;
    assert(adh_open_e100(0, 255) == ADH_OPEN_NOT_SENT);
    expect_operation(0, 255, ADH_OPEN_NOT_SENT, unknowns);
    assert(atomic_load(&op_event_calls) == 1 && !atomic_load(&identities));

    setup();
    atomic_store(&usb_generation, 0);
    assert(adh_open_e100(2, 3) == ADH_OPEN_NOT_SENT);
    expect_operation(2, 3, ADH_OPEN_NOT_SENT, unknowns);
    assert(atomic_load(&op_event_calls) == 1 && !atomic_load(&write_attempts));

    setup();
    assert(pthread_mutex_lock(&bus) == 0);
    assert(adh_open_e100(8, 1) == ADH_OPEN_BUSY);
    expect_operation(8, 1, ADH_OPEN_BUSY, unknowns);
    assert(pthread_mutex_unlock(&bus) == 0);
    assert(atomic_load(&op_event_calls) == 1 && !atomic_load(&identities));

    setup();
    identity_mode = ID_MODEL;
    assert(adh_open_e100(9, 1) == ADH_OPEN_NOT_SENT);
    expect_operation(9, 1, ADH_OPEN_NOT_SENT, unknowns);
    assert(atomic_load(&op_event_calls) == 1);

    setup();
    struct guard_context guard = {.allowed = false, .expected_identities = 1};
    assert(adh_open_e100_if(7, 3, server_guard, &guard) == ADH_OPEN_NOT_SENT);
    expect_operation(7, 3, ADH_OPEN_NOT_SENT, unknowns);
    assert(atomic_load(&op_event_calls) == 1 && !strcmp(trace, "IG"));

    setup();
    ack_mode = ACK_EX6;
    const char *declined_id="00000000-0000-4000-8000-000000000042";
    assert(adh_open_e100_command(10,2,declined_id,NULL,NULL)==ADH_OPEN_REJECTED);
    adh_local_operation_status_t refused=operation_snapshot();
    assert(!strcmp(refused.refusal_id,declined_id) && !strcmp(refused.refusal_reason,"fc10_exception_06"));
    assert(strstr(last_operation,"fc10_exception_06"));
    expect_operation(10, 2, ADH_OPEN_REJECTED, unknowns);
    assert(atomic_load(&op_event_calls) == 1);

    setup(); ack_mode = ACK_LOST_SENT;
    assert(adh_open_e100(5, 1) == ADH_OPEN_UNKNOWN);
    expect_operation(5, 1, ADH_OPEN_UNKNOWN, ++unknowns);
    assert(atomic_load(&op_event_calls) == 1);
    setup(); ack_mode = ACK_LOST_SENT;
    guard.allowed = true;
    assert(adh_open_e100_if(6, 4, server_guard, &guard) == ADH_OPEN_UNKNOWN);
    expect_operation(6, 4, ADH_OPEN_UNKNOWN, ++unknowns);
    assert(atomic_load(&op_event_calls) == 1);
    assert(!strcmp(trace, "IGLGW")); /* telemetry/getter do not perturb guard/TX trace */
    puts("PASS shared operation telemetry: local/ERP shared latest attempt, early returns, one event, UNKNOWN cumulative");
}

static void test_valid_fc10_ack_counter(void)
{
    uint32_t before=operation_snapshot().fc10_ack_count;
    setup(); event_failure=true;
    assert(adh_open_e100(2,1)==ADH_OPEN_ACCEPTED);
    assert(operation_snapshot().fc10_ack_count==before+1);
    /* Includes cooldown, explicit exception, bad CRC and lost ACK. */
    assert(adh_open_e100(2,1)==ADH_OPEN_BUSY);
    for(unsigned i=0;i<3;i++) {
        setup();ack_mode=i==0?ACK_EX6:i==1?ACK_BAD_CRC:ACK_LOST_SENT;
        assert(adh_open_e100(2,1)!=ADH_OPEN_ACCEPTED);
    }
    assert(operation_snapshot().fc10_ack_count==before+1);
    setup(); identity_mode=ID_FW;
    assert(adh_open_e100(2,1)==ADH_OPEN_NOT_SENT);
    assert(operation_snapshot().fc10_ack_count==before+1);
    puts("PASS FC10 ACK counter increments only on valid Modbus ACK even when the event queue is full");
}

#ifdef ADH_RUNTIME_WHITEBOX
static void test_unknown_counter_saturation(void)
{
    /* Test-only private-state seed; both increments execute the real API body. */
    portENTER_CRITICAL(&s_status_lock);
    s_operation.unknown_count = UINT32_MAX - 1;
    s_operation.fc10_ack_count = UINT32_MAX - 1;
    portEXIT_CRITICAL(&s_status_lock);
    setup(); ack_mode = ACK_LOST_SENT;
    assert(adh_open_e100(1, 2) == ADH_OPEN_UNKNOWN);
    expect_operation(1, 2, ADH_OPEN_UNKNOWN, UINT32_MAX);
    setup(); ack_mode = ACK_LOST_SENT;
    struct guard_context guard = {.allowed = true, .expected_identities = 1};
    assert(adh_open_e100_if(2, 3, server_guard, &guard) == ADH_OPEN_UNKNOWN);
    expect_operation(2, 3, ADH_OPEN_UNKNOWN, UINT32_MAX);
    setup();
    assert(adh_open_e100(3, 4) == ADH_OPEN_ACCEPTED);
    expect_operation(3, 4, ADH_OPEN_ACCEPTED, UINT32_MAX);
    assert(operation_snapshot().fc10_ack_count==UINT32_MAX);
    setup();assert(adh_open_e100(3,4)==ADH_OPEN_ACCEPTED);
    assert(operation_snapshot().fc10_ack_count==UINT32_MAX);
    puts("PASS white-box actual-source saturation: UINT32_MAX-1 -> MAX -> MAX, never wraps or resets");
}
#endif

int main(void)
{
    alarm(20); /* fail rather than hang on a broken synchronization contract */
    test_startup();
    test_guard_and_wifi_independence();
    test_transport_final_guard();
    test_fresh_identity();
    test_unknown_no_retry_and_cooldown();
    test_generation_and_input();
    test_exclusive_bus_and_maintenance();
    test_erp_contention();
    test_shared_operation_telemetry();
    test_valid_fc10_ack_counter();
#ifdef ADH_RUNTIME_WHITEBOX
    test_unknown_counter_saturation();
#endif
    assert(atomic_load(&wifi_calls) == 0);
    puts("adh runtime: all tests passed (real adh_local.c/modbus_rtu.c, Wi-Fi calls=0)");
    return 0;
}
