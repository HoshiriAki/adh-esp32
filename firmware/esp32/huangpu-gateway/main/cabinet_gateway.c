#include "cabinet_gateway.h"
#include "sdkconfig.h"

#ifdef CONFIG_CAB_ERP_GATEWAY
#include "adh.h"
#include "erp_gateway.h"
#include "esp_log.h"
#include "esp_netif_sntp.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "gateway_transport.h"
#include "nvs_flash.h"
#include "wifi_link.h"

static const char *TAG = "cabinet_gateway";
static const TickType_t poll_interval = pdMS_TO_TICKS(2500);

static bool clock_ready(bool has_wifi_ip)
{
    static bool started;
    static bool synchronized;
    if (synchronized) return true;
    if (!has_wifi_ip) return false;
    if (!started) {
        const esp_sntp_config_t config = ESP_NETIF_SNTP_DEFAULT_CONFIG("ntp.aliyun.com");
        esp_err_t error = esp_netif_sntp_init(&config);
        if (error != ESP_OK) {
            ESP_LOGW(TAG, "Clock startup: %s", esp_err_to_name(error));
            return false;
        }
        started = true;
        ESP_LOGI(TAG, "Waiting for network clock");
    }
    synchronized = esp_netif_sntp_sync_wait(pdMS_TO_TICKS(200)) == ESP_OK;
    if (synchronized) ESP_LOGI(TAG, "Network clock synchronized");
    return synchronized;
}

static bool may_send_command(const void *context)
{
    return erp_gateway_command_is_current(context);
}

static erp_gateway_outcome_t execute_command(const erp_gateway_command_t *command)
{
    if (!erp_gateway_command_is_current(command)) return ERP_GATEWAY_NOT_SENT;
    switch (adh_open_e100(command->row, command->column, may_send_command, command)) {
        case ADH_OPEN_ACCEPTED: return ERP_GATEWAY_ACCEPTED;
        case ADH_OPEN_NOT_SENT: return ERP_GATEWAY_NOT_SENT;
        case ADH_OPEN_UNKNOWN: return ERP_GATEWAY_UNKNOWN;
    }
    return ERP_GATEWAY_UNKNOWN;
}

void cabinet_gateway_run(void)
{
    ESP_LOGI(TAG, "Huangpu ERP gateway, cabinet mapping E100");
    esp_err_t error = adh_init();
    if (error != ESP_OK) {
        ESP_LOGE(TAG, "Cabinet UART initialization: %s", esp_err_to_name(error));
        return;
    }

    esp_err_t storage = nvs_flash_init();
    if (storage == ESP_OK) storage = nvs_flash_init_partition("gateway_cfg");
    const esp_err_t wifi = storage == ESP_OK ? wifi_link_start() : storage;
    const esp_err_t erp = storage == ESP_OK ? erp_gateway_init() : storage;
    ESP_LOGI(TAG, "Provisioning status, Wi-Fi: %s, ERP: %s", esp_err_to_name(wifi), esp_err_to_name(erp));
    const bool provisioned = wifi == ESP_OK && erp == ESP_OK;

    esp_err_t last_cabinet = ESP_ERR_NOT_FINISHED;
    esp_err_t last_poll = ESP_ERR_NOT_FINISHED;
    erp_gateway_command_t pending = {0};
    erp_gateway_outcome_t outcome = ERP_GATEWAY_UNKNOWN;
    int64_t report_until = 0;
    int64_t next_health_log = 0;
    for (;;) {
        if (report_until != 0) {
            if (esp_timer_get_time() >= report_until) {
                ESP_LOGW(TAG, "Receipt retry window elapsed; ERP can review the operation");
                report_until = 0;
            } else if (gateway_link_available()) {
                error = erp_gateway_report(pending.id, outcome);
                if (error == ESP_OK) {
                    ESP_LOGI(TAG, "ERP receipt confirmed for row %u column %u", pending.row, pending.column);
                    report_until = 0;
                }
            }
            if (report_until != 0) {
                vTaskDelay(poll_interval);
                continue;
            }
        }

        const esp_err_t cabinet = adh_verify_e100();
        const bool has_ip = wifi_link_has_ip();
        const int64_t now = esp_timer_get_time();
        if (cabinet != last_cabinet || now >= next_health_log) {
            ESP_LOGI(TAG, "Cabinet identity check: %s; Wi-Fi IP: %s",
                     esp_err_to_name(cabinet), has_ip ? "available" : "unavailable");
            last_cabinet = cabinet;
            next_health_log = now + 10000000;
        }
        if (provisioned && clock_ready(has_ip) && gateway_link_available() && cabinet == ESP_OK) {
            bool available = false;
            error = erp_gateway_poll(&pending, &available);
            if (error != last_poll) {
                ESP_LOGI(TAG, "ERP poll: %s", esp_err_to_name(error));
                last_poll = error;
            }
            if (error == ESP_OK && available) {
                outcome = execute_command(&pending);
                report_until = esp_timer_get_time() + 30000000;
                continue;
            }
        }
        vTaskDelay(poll_interval);
    }
}
#endif
