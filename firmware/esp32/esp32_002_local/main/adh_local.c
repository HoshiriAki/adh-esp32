#include "adh_local.h"
#include "hx118_host.h"
#include "led_status.h"
#include "modbus_rtu.h"
#include "event_journal.h"
#include "runtime_events.h"
#include <stdio.h>
#include <string.h>
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

enum {
    RTU_TIMEOUT_MS = 500,
    PROBE_INTERVAL_US = 10000000,
    PROBE_WAKE_MS = 100,
    ADH_COOLDOWN_MS = 200,
};

static const char *TAG = "adh_e100";
static SemaphoreHandle_t s_bus;
static portMUX_TYPE s_status_lock = portMUX_INITIALIZER_UNLOCKED;
static adh_local_status_t s_status;
static adh_local_operation_status_t s_operation;
static uint32_t s_identity_generation;
static int64_t s_next_open_us;

static void set_transaction_busy(bool busy, bool possibly_sent)
{
    int64_t until = possibly_sent
        ? esp_timer_get_time() + (RTU_E100_HOLD_MS + ADH_COOLDOWN_MS) * 1000
        : 0;
    portENTER_CRITICAL(&s_status_lock);
    s_status.busy = busy;
    if (until) {
        s_next_open_us = until;
    }
    portEXIT_CRITICAL(&s_status_lock);
}

static void record_identity(uint32_t generation, const rtu_identity_t *identity)
{
    bool qualified = identity && rtu_is_e100_identity(identity);
    portENTER_CRITICAL(&s_status_lock);
    bool changed = s_identity_generation != generation ||
                   s_status.online != (identity != NULL) || s_status.qualified != qualified;
    s_identity_generation = generation;
    s_status.online = identity != NULL;
    s_status.qualified = qualified;
    s_status.fw_version = identity ? identity->fw_version : 0;
    s_status.model_code = identity ? identity->model_code : 0;
    s_status.capability = identity ? identity->capability : 0;
    portEXIT_CRITICAL(&s_status_lock);
    if (changed) {
        char payload[96];
        int size = snprintf(payload, sizeof payload, "{\"online\":%s,\"qualified\":%s,\"usb_generation\":%lu}",
                            identity ? "true" : "false", qualified ? "true" : "false",
                            (unsigned long)generation);
        esp_err_t error = event_journal_submit(RUNTIME_EVENT_ADH_IDENTITY, payload,
                                              (size_t)size, esp_timer_get_time() / 1000);
        if (error != ESP_OK) ESP_LOGW(TAG, "Identity event not staged: %s", esp_err_to_name(error));
    }
}

void adh_local_status(adh_local_status_t *out)
{
    const int64_t now = esp_timer_get_time();
    const uint32_t generation = hx118_host_generation();
    portENTER_CRITICAL(&s_status_lock);
    *out = s_status;
    out->busy = s_status.busy || now < s_next_open_us;
    if (!generation || generation != s_identity_generation) {
        *out = (adh_local_status_t){.busy = out->busy};
    }
    portEXIT_CRITICAL(&s_status_lock);
}

void adh_local_operation_status(adh_local_operation_status_t *out)
{
    if (!out) return;
    portENTER_CRITICAL(&s_status_lock);
    *out = s_operation;
    portEXIT_CRITICAL(&s_status_lock);
}

static bool verify_identity(uint32_t generation)
{
    uint8_t request[RTU_IDENTITY_REQUEST_SIZE];
    uint8_t reply[RTU_IDENTITY_REPLY_SIZE];
    size_t length = 0;
    bool possibly_sent = false;
    rtu_make_identity_request(request);
    esp_err_t error = hx118_exchange_at_generation(request, sizeof request, reply,
                                                   sizeof reply, &length,
                                                   RTU_TIMEOUT_MS,
                                                   &possibly_sent, generation);
    if (error != ESP_OK) {
        record_identity(generation, NULL);
        ESP_LOGW(TAG, "Identity exchange: %s", esp_err_to_name(error));
        return false;
    }
    rtu_identity_t identity;
    rtu_result_t result = rtu_read_identity(reply, length, &identity);
    if (result != RTU_OK) {
        record_identity(generation, NULL);
        ESP_LOGW(TAG, "Invalid identity response: %d", result);
        led_status_post(LED_ERROR);
        return false;
    }
    record_identity(generation, &identity);
    led_status_post(LED_MODBUS_VALID);
    bool qualified = rtu_is_e100_identity(&identity);
    ESP_LOGI(TAG, "FW_VERSION=0x%04X MODEL_CODE=0x%04X CAPABILITY=0x%04X E100=%s",
             (unsigned)identity.fw_version, (unsigned)identity.model_code,
             (unsigned)identity.capability, qualified ? "qualified" : "mismatch");
    if (!qualified) {
        led_status_post(LED_ERROR);
    }
    return qualified;
}

static void identity_task(void *context)
{
    (void)context;
    uint32_t last_generation = 0;
    int64_t next_probe_us = 0;
    for (;;) {
        uint32_t generation = hx118_host_generation();
        if (generation && (generation != last_generation || esp_timer_get_time() >= next_probe_us) &&
            xSemaphoreTake(s_bus, 0) == pdTRUE) {
            set_transaction_busy(true, false);
            verify_identity(generation);
            if (generation != last_generation)
                ESP_LOGI(TAG, "Identity stack minimum free: %u bytes", (unsigned)uxTaskGetStackHighWaterMark(NULL));
            set_transaction_busy(false, false);
            xSemaphoreGive(s_bus);
            last_generation = generation;
            next_probe_us = esp_timer_get_time() + PROBE_INTERVAL_US;
        }
        vTaskDelay(pdMS_TO_TICKS(PROBE_WAKE_MS));
    }
}

esp_err_t adh_local_start(void)
{
    if (s_bus) {
        return ESP_ERR_INVALID_STATE;
    }
    s_bus = xSemaphoreCreateMutex();
    if (!s_bus) {
        return ESP_ERR_NO_MEM;
    }
    if (xTaskCreate(identity_task, "adh_identity", 8192, NULL, 4, NULL) != pdPASS) {
        vSemaphoreDelete(s_bus);
        s_bus = NULL;
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

esp_err_t adh_local_maintenance_acquire(void)
{
    if (!s_bus || xSemaphoreTake(s_bus, 0) != pdTRUE) return ESP_ERR_INVALID_STATE;
    adh_local_status_t status;
    adh_local_status(&status);
    if (status.busy) {
        xSemaphoreGive(s_bus);
        return ESP_ERR_INVALID_STATE;
    }
    set_transaction_busy(true, false);
    return ESP_OK;
}

void adh_local_maintenance_probe(void)
{
    /* Maintenance owner holds s_bus. No reacquisition and no FC10. */
    uint32_t generation = hx118_host_generation();
    if(generation) (void)verify_identity(generation);
    else record_identity(0,NULL);
}

void adh_local_maintenance_release(void)
{
    record_identity(0, NULL);
    set_transaction_busy(false, false);
    xSemaphoreGive(s_bus);
}

static adh_open_result_t send_e100(const uint8_t request[RTU_E100_REQUEST_SIZE],
                                 uint32_t generation, bool *possibly_sent,
                                 bool (*may_send)(const void *), const void *context)
{
    uint8_t reply[RTU_E100_ACK_SIZE];
    size_t length = 0;
    // Once this call starts submitting FC10, a transport failure is ambiguous.
    // In particular, loss of its ACK must never cause another FC10.
    esp_err_t error = hx118_exchange_at_generation_guarded(request, RTU_E100_REQUEST_SIZE,
                                                   reply, sizeof reply, &length,
                                                   RTU_TIMEOUT_MS,
                                                   possibly_sent, generation,
                                                   may_send, context);
    if (error != ESP_OK) {
        ESP_LOGW(TAG, "FC10 exchange: %s", esp_err_to_name(error));
        return *possibly_sent ? ADH_OPEN_UNKNOWN : ADH_OPEN_NOT_SENT;
    }
    uint8_t exception;
    rtu_result_t result = rtu_read_e100_ack(reply, length, request, &exception);
    if (result == RTU_OK) {
        led_status_post(LED_MODBUS_VALID);
        led_status_post(LED_MODBUS_ACK);
        return ADH_OPEN_ACCEPTED;
    }
    led_status_post(LED_ERROR);
    if (result == RTU_EXCEPTION) {
        ESP_LOGW(TAG, "FC10 controller exception: 0x%02X", (unsigned)exception);
        switch (exception) {
        case 1: // Illegal function
        case 2: // Illegal data address
        case 3: // Illegal data value
        case 6: // ADH output already busy
            return ADH_OPEN_REJECTED;
        }
    } else {
        ESP_LOGW(TAG, "Invalid FC10 response: %d", result);
    }
    return ADH_OPEN_UNKNOWN;
}

static adh_open_result_t adh_open_e100_impl(uint8_t row, uint8_t column,
                                  bool (*may_send)(const void *), const void *context)
{
    uint8_t request[RTU_E100_REQUEST_SIZE];
    uint32_t generation = hx118_host_generation();
    if (!rtu_make_e100_request(row, column, request) || !s_bus ||
        !generation) {
        return ADH_OPEN_NOT_SENT;
    }
    if (xSemaphoreTake(s_bus, 0) != pdTRUE) {
        return ADH_OPEN_BUSY;
    }

    // Leave time for the physical pulse and ADH cooldown after any possible write.
    adh_local_status_t status;
    adh_local_status(&status);
    if (status.busy) {
        xSemaphoreGive(s_bus);
        return ADH_OPEN_BUSY;
    }

    set_transaction_busy(true, false);
    bool possibly_sent = false;
    adh_open_result_t result = ADH_OPEN_NOT_SENT;
    if (verify_identity(generation) && (!may_send || may_send(context))) {
        result = send_e100(request, generation, &possibly_sent, may_send, context);
    }
    set_transaction_busy(false, possibly_sent);
    xSemaphoreGive(s_bus);
    return result;
}

adh_open_result_t adh_open_e100_if(uint8_t row, uint8_t column,
                                 bool (*may_send)(const void *), const void *context)
{
    adh_open_result_t result = adh_open_e100_impl(row, column, may_send, context);
    // Record every completed attempt, including preflight/early refusals. This
    // observation never retries control and never synchronously writes flash.
    portENTER_CRITICAL(&s_status_lock);
    uint32_t unknown_count = s_operation.unknown_count;
    if (result == ADH_OPEN_UNKNOWN && unknown_count != UINT32_MAX) ++unknown_count;
    uint64_t uptime_ms = (uint64_t)(esp_timer_get_time() / 1000);
    s_operation = (adh_local_operation_status_t){.available = true,
        .row = row, .column = column, .result = result,
        .uptime_ms = uptime_ms, .unknown_count = unknown_count};
    portEXIT_CRITICAL(&s_status_lock);
    static const char *const outcomes[] = {"accepted", "not_sent", "unknown", "busy", "rejected"};
    char payload[96];
    int size = snprintf(payload, sizeof payload, "{\"row\":%u,\"column\":%u,\"outcome\":\"%s\",\"mechanical_confirmed\":false}",
                        row, column, outcomes[result]);
    esp_err_t error = event_journal_submit(RUNTIME_EVENT_OPERATION, payload, (size_t)size,
                                          uptime_ms);
    if (error != ESP_OK) ESP_LOGW(TAG, "Operation event not staged: %s", esp_err_to_name(error));
    return result;
}

adh_open_result_t adh_open_e100(uint8_t row, uint8_t column)
{
    return adh_open_e100_if(row, column, NULL, NULL);
}
