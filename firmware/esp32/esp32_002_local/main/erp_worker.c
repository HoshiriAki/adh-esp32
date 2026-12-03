#include "erp_worker.h"

#include <string.h>

#include "adh_local.h"
#include "erp_gateway.h"
#include "erp_journal.h"
#include "esp_log.h"
#include "esp_netif_sntp.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "wifi_link.h"

static const char *const TAG = "erp_worker";
static bool started;
static erp_journal_t journal;

static bool clock_ready(void)
{
    static bool sntp_started;
    static bool synchronized;
    static int64_t try_start_at;
    if (synchronized) return true;
    const int64_t now = esp_timer_get_time();
    if (!sntp_started && now >= try_start_at) {
        const esp_sntp_config_t config = ESP_NETIF_SNTP_DEFAULT_CONFIG("ntp.aliyun.com");
        esp_err_t error = esp_netif_sntp_init(&config);
        sntp_started = error == ESP_OK;
        if (!sntp_started) {
            ESP_LOGW(TAG, "SNTP startup: %s", esp_err_to_name(error));
            try_start_at = now + 15000000;
        }
    }
    if (!sntp_started) return false;
    synchronized = esp_netif_sntp_sync_wait(pdMS_TO_TICKS(200)) == ESP_OK;
    if (synchronized) ESP_LOGI(TAG, "Network clock synchronized");
    return synchronized;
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
    uint32_t wifi_session;
} claim_guard_t;

static bool may_send(const void *context)
{
    const claim_guard_t *guard = context;
    return guard->wifi_session == wifi_link_session() &&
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
    // Settle a repeated UUID from the journal, even if its lease changed.
    if (strcmp(command->id, journal.id) == 0) {
        (void)erp_gateway_report(journal.id, journal.outcome);
        return ESP_OK;
    }
    // The server leases are assigned in claim order. Retain the watermark after
    // reporting to reject stale older claims after reboot as well.
    if (command->expires_at_ms <= journal.expires_at_ms) {
        (void)erp_gateway_report(command->id, ERP_GATEWAY_UNKNOWN);
        return ESP_OK;
    }
    const claim_guard_t guard = {.command = command, .wifi_session = wifi_session};
    if (!may_send(&guard)) {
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
    esp_err_t error = erp_gateway_report(journal.id, journal.outcome);
    if (error != ESP_OK) return;
    erp_journal_t reported = journal;
    reported.pending = false;
    if (persist(&reported) == ESP_OK) ESP_LOGI(TAG, "ERP receipt confirmed");
}

static void worker(void *arg)
{
    (void)arg;
    esp_err_t previous_poll = ESP_ERR_NOT_FINISHED;
    for (;;) {
        const uint32_t wifi_session = wifi_link_session();
        if (wifi_session && clock_ready()) {
            if (journal.pending) {
                // Receipt delivery must survive cabinet disappearance, including after reboot.
                report_pending();
            } else {
                adh_local_status_t cabinet;
                adh_local_status(&cabinet);
                if (cabinet.online && cabinet.qualified && !cabinet.busy &&
                    wifi_session == wifi_link_session()) {
                    erp_gateway_command_t command;
                    bool available;
                    esp_err_t error = erp_gateway_poll(&command, &available);
                    if (error != previous_poll) {
                        ESP_LOGI(TAG, "ERP poll: %s", esp_err_to_name(error));
                        previous_poll = error;
                    }
                    if (error == ESP_OK && available) {
                        if (execute(&command, wifi_session) != ESP_OK) {
                            ESP_LOGE(TAG, "ERP worker stopped after an uncommitted claim");
                            vTaskDelete(NULL);
                            return;
                        }
                        continue;
                    }
                }
            }
        }
        vTaskDelay(pdMS_TO_TICKS(2500));
    }
}

esp_err_t erp_worker_start(void)
{
    if (started) return ESP_ERR_INVALID_STATE;
    esp_err_t error = erp_gateway_init();
    if (error == ESP_OK) error = erp_journal_load(&journal);
    if (error != ESP_OK) return error;
    if (xTaskCreate(worker, "erp_worker", 8192, NULL, 3, NULL) != pdPASS) return ESP_ERR_NO_MEM;
    started = true;
    return ESP_OK;
}
