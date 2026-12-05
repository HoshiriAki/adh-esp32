#include "erp_worker.h"

#include <string.h>
#include <stdatomic.h>
#include <time.h>

#include "adh_local.h"
#include "erp_gateway.h"
#include "erp_journal.h"
#include "esp_log.h"
#include "esp_netif_sntp.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "wifi_link.h"
#include "network_manager.h"
#include "server_session.h"
#include "ml307_at.h"
#include "telemetry.h"
#include "ota_service.h"
#include "nvs.h"

static const char *const TAG = "erp_worker";
static atomic_bool started;
static erp_journal_t journal;
static bool gateway_configured;
static bool session_configured;
static atomic_bool activated;
static atomic_bool quiesce_requested, quiescent;

void erp_worker_request_quiesce(bool requested)
{
    if (!requested) atomic_store(&quiescent, false);
    atomic_store(&quiesce_requested, requested);
}
bool erp_worker_is_quiescent(void)
{
    return !atomic_load(&started) || !atomic_load(&activated) || atomic_load(&quiescent);
}
esp_err_t erp_worker_pending_receipt(bool *pending)
{
    if (!pending || !erp_worker_is_quiescent()) return ESP_ERR_INVALID_STATE;
    if (atomic_load(&started)) { *pending = journal.pending; return ESP_OK; }
    erp_journal_t retained;
    esp_err_t error = erp_journal_load(&retained);
    if (error == ESP_OK) *pending = retained.pending;
    return error;
}
static TaskHandle_t worker_handle;

static bool clock_ready(void)
{
    static bool sntp_started;
    static bool synchronized;
    static int64_t try_start_at;
    if (synchronized) return true;
    /* A modem clock can bootstrap TLS while native SNTP corrects its offset. */
    bool rtc_available = time(NULL) >= 1735689600;
    const int64_t now = esp_timer_get_time();
    if (!sntp_started && (wifi_link_has_ip() || network_manager_transport() == NETWORK_ETHERNET) && now >= try_start_at) {
        const esp_sntp_config_t config = ESP_NETIF_SNTP_DEFAULT_CONFIG("ntp.aliyun.com");
        esp_err_t error = esp_netif_sntp_init(&config);
        sntp_started = error == ESP_OK;
        if (!sntp_started) {
            ESP_LOGW(TAG, "SNTP startup: %s", esp_err_to_name(error));
            try_start_at = now + 15000000;
        }
    }
    if (sntp_started) {
        synchronized = esp_netif_sntp_sync_wait(rtc_available ? 0 : pdMS_TO_TICKS(200)) == ESP_OK;
        if (synchronized) ESP_LOGI(TAG, "Network clock synchronized, UTC epoch %lld", (long long)time(NULL));
    }
    return synchronized || rtc_available;
}

static esp_err_t persist(const erp_journal_t *candidate)
{
    esp_err_t error = erp_journal_save(candidate);
    if (error == ESP_OK) {
        journal = *candidate;
    } else {
        ESP_LOGE(TAG, "Receipt journal: %s", esp_err_to_name(error));
    }
    return error;
}

typedef struct {
    const erp_gateway_command_t *command;
    uint32_t generation;
} claim_guard_t;

static bool may_send(const void *context)
{
    const claim_guard_t *guard = context;
    return !atomic_load(&quiesce_requested) && guard->command && guard->command->generation == guard->generation &&
        network_manager_is_current(guard->generation) &&
        server_session_command_allowed(guard->generation) &&
        erp_gateway_command_is_current(guard->command);
}

static erp_gateway_outcome_t outcome_for(adh_open_result_t outcome)
{
    switch (outcome) {
    case ADH_OPEN_ACCEPTED:
        return ERP_GATEWAY_ACCEPTED;
    case ADH_OPEN_NOT_SENT:
    case ADH_OPEN_BUSY:
    case ADH_OPEN_REJECTED:
        return ERP_GATEWAY_NOT_SENT;
    case ADH_OPEN_UNKNOWN:
        return ERP_GATEWAY_UNKNOWN;
    }
    return ERP_GATEWAY_UNKNOWN;
}

static esp_err_t execute(const erp_gateway_command_t *command, uint32_t wifi_session)
{
    // A completed/unknown UUID stays spent across later claims and reboots.
    // Changed expiry is a protocol violation, never renewed actuation authority.
    erp_journal_t previous;
    if (erp_journal_find(command->id, &previous)) {
        if (command->expires_at_ms != previous.expires_at_ms)
            ESP_LOGW(TAG, "Rejecting changed expiry for retained command UUID");
        (void)erp_gateway_report(previous.id, previous.outcome);
        return ESP_OK;
    }
    // The server leases are assigned in claim order. Retain the watermark after
    // reporting to reject stale older claims after reboot as well.
    if (command->expires_at_ms <= journal.expires_at_ms) {
        (void)erp_gateway_report(command->id, ERP_GATEWAY_UNKNOWN);
        return ESP_OK;
    }
    const claim_guard_t guard = {.command = command, .generation = wifi_session};
    if (!may_send(&guard)) {
        ESP_LOGW(TAG, "Claim withheld: generation=%lu/%lu route=%d session=%d quiesce=%d current=%d expiryMs=%lld utcSec=%lld",
            (unsigned long)command->generation, (unsigned long)wifi_session,
            network_manager_is_current(wifi_session), server_session_command_allowed(wifi_session),
            (int)atomic_load(&quiesce_requested), erp_gateway_command_is_current(command),
            (long long)command->expires_at_ms, (long long)time(NULL));
        (void)erp_gateway_report(command->id, ERP_GATEWAY_NOT_SENT);
        return ESP_OK;
    }

    erp_journal_t claim = {
        .expires_at_ms = command->expires_at_ms,
        .outcome = ERP_GATEWAY_UNKNOWN,
        .pending = true,
    };
    memcpy(claim.id, command->id, sizeof claim.id);
    // Commit the unknown outcome before sending. A reboot now can only report
    // uncertainty. It never resumes this physical operation.
    esp_err_t error = persist(&claim);
    if (error != ESP_OK) {
        (void)erp_gateway_report(command->id, ERP_GATEWAY_NOT_SENT);
        return error;
    }
    claim.outcome = outcome_for(adh_open_e100_if(command->row, command->column, may_send, &guard));
    // On commit failure the prior durable unknown receipt remains pending.
    (void)persist(&claim);
    return ESP_OK;
}

static void report_pending(void)
{
    const int64_t start = esp_timer_get_time();
    esp_err_t error = erp_gateway_report(journal.id, journal.outcome);
    if (error != ESP_OK) return;
    erp_journal_t reported = journal;
    reported.pending = false;
    if (persist(&reported) == ESP_OK)
        ESP_LOGI(TAG, "ERP receipt confirmed in %lld ms", (long long)((esp_timer_get_time() - start) / 1000));
}

static void worker(void *arg)
{
    (void)arg;
    /* Task allocation can be health-tested, but no remote/physical workflow
     * begins until main confirms this boot and explicitly activates us. */
    while (ulTaskNotifyTake(pdTRUE, portMAX_DELAY) == 0) {}
    esp_err_t previous_poll = ESP_ERR_NOT_FINISHED;
    for (;;) {
        if (atomic_load(&quiesce_requested)) {
            /* Release/acquire publishes the final durable receipt, never an
             * intermediate unknown/FC10 state. The owner must still take bus. */
            atomic_store(&quiescent, true);
            vTaskDelay(pdMS_TO_TICKS(50));
            continue;
        }
        atomic_store(&quiescent, false);
        if (!gateway_configured) { vTaskDelay(pdMS_TO_TICKS(100)); continue; }
        unsigned delay_ms = 2500;
        network_manager_refresh();
        const uint32_t wifi_session = network_manager_generation();
        if (network_manager_is_current(wifi_session) && clock_ready()) {
            adh_local_status_t cabinet;
            adh_local_status(&cabinet);
            /* A server session never depends on ADH availability. Phase one runs
             * early and phase two honestly reports even an absent cabinet. */
            if (session_configured) (void)server_session_tick(cabinet.online, cabinet.qualified, cabinet.busy);
            if (journal.pending) {
                // Receipt delivery must survive cabinet disappearance, including after reboot.
                report_pending();
            } else {
                if (!atomic_load(&quiesce_requested) && session_configured && (server_session_ready() || server_session_legacy_mode()) &&
                    cabinet.online && cabinet.qualified && !cabinet.busy && network_manager_is_current(wifi_session)) {
                    erp_gateway_command_t command;
                    bool available;
                    esp_err_t error = erp_gateway_poll(&command, &available);
                    if (error != previous_poll) {
                        ESP_LOGI(TAG, "ERP poll: %s", esp_err_to_name(error));
                        previous_poll = error;
                    }
                    if (error == ESP_OK) server_session_legacy_response(wifi_session);
                    if (error == ESP_OK && network_manager_transport() != NETWORK_CELLULAR)
                        delay_ms = 500;
                    if (error == ESP_OK && available) {
                        if (execute(&command, wifi_session) != ESP_OK) {
                            ESP_LOGE(TAG, "ERP worker stopped after an uncommitted claim");
                            vTaskDelete(NULL);
                            return;
                        }
                        /* Deliver the durable outcome before a busy-state heartbeat
                         * or telemetry can occupy the link. Retry receipts only. */
                        if (journal.pending && network_manager_is_current(wifi_session))
                            report_pending();
                        if (!journal.pending) continue;
                    }
                }
            }
        }
        if (!atomic_load(&quiesce_requested) && server_session_ready() && !journal.pending) {
            (void)telemetry_upload_one();
            ota_service_tick();
        }
        vTaskDelay(pdMS_TO_TICKS(delay_ms));
    }
}

esp_err_t erp_worker_start(void)
{
    if (started) return ESP_ERR_INVALID_STATE;
    /* Empty-but-valid configuration is an onboarding state, not corrupt flash.
     * Keep a parked worker and verify receipt storage without network traffic.
     * Other configuration errors still fail closed. */
    esp_err_t error = erp_gateway_init();
    gateway_configured = error == ESP_OK;
    if (error != ESP_OK && error != ESP_ERR_NVS_NOT_FOUND) return error;
    error = erp_journal_load(&journal);
    if (error != ESP_OK) return error;
    error = server_session_init();
    session_configured = error == ESP_OK;
    if (!session_configured) ESP_LOGE(TAG, "Session configuration blocked (receipts only): %s", esp_err_to_name(error));
    error = ml307_at_start();
    if (error != ESP_OK) ESP_LOGE(TAG, "Cellular start blocked: %s", esp_err_to_name(error));
    if (xTaskCreate(worker, "erp_worker", 12288, NULL, 3, &worker_handle) != pdPASS) return ESP_ERR_NO_MEM;
    started = true;
    return ESP_OK;
}

esp_err_t erp_worker_activate(void)
{
    if (!started || !worker_handle || activated) return ESP_ERR_INVALID_STATE;
    activated = true;
    xTaskNotifyGive(worker_handle);
    return ESP_OK;
}
