#include <stdio.h>
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "sdkconfig.h"
#include "adh_local.h"
#include "config_store.h"
#include "event_journal.h"
#include "hx118_host.h"
#include "led_status.h"
#include "nvs_flash.h"
#include "ota_manager.h"
#if CONFIG_CAB_R1_WSS
#include "ota_service.h"
#endif
#include "runtime_events.h"
#include "runtime_random.h"
#include "serial_console.h"
#include "wifi_link.h"
#include "wifi_provisioning.h"
#if CONFIG_CAB_ETHERNET_W5500
#include "ethernet_link.h"
#include "esp_event.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
static esp_err_t start_ethernet(void)
{
    esp_err_t e = esp_netif_init();
    if (e != ESP_OK && e != ESP_ERR_INVALID_STATE) return e;
    e = esp_event_loop_create_default();
    if (e != ESP_OK && e != ESP_ERR_INVALID_STATE) return e;
    return ethernet_link_start();
}
#endif
#ifdef CONFIG_CAB_LOCAL_CONTROL_LAB
#include "local_http.h"
#endif
#ifdef CONFIG_CAB_ERP_GATEWAY
#include "erp_worker.h"
#endif

static const char *TAG = "adh_runtime";

static esp_err_t start_controller(void)
{
    uint16_t vid = 0, pid = 0;
    uint8_t interface_number = 0, probe = 0;
    bool ids = config_store_get_u16("local_cfg", "usb_vid", &vid) == ESP_OK &&
               config_store_get_u16("local_cfg", "usb_pid", &pid) == ESP_OK && vid && pid;
    esp_err_t probe_error = config_store_get_u8("local_cfg", "usb_probe", &probe);
    esp_err_t interface_error = config_store_get_u8("local_cfg", "usb_if", &interface_number);
    if (ids && probe_error == ESP_OK && probe == 1 && interface_error == ESP_ERR_NVS_NOT_FOUND)
        return hx118_host_probe(vid, pid);
    if (ids && (probe_error == ESP_ERR_NVS_NOT_FOUND || (probe_error == ESP_OK && probe == 0)) &&
        interface_error == ESP_OK) {
        return hx118_host_start(vid, pid, interface_number);
    }
    ESP_LOGW(TAG, "HX118 unprovisioned or invalid tuple; no controller writes");
    return ESP_ERR_NOT_FOUND;
}

void app_main(void)
{
    engineering_signature_print();
    // Seed cryptographic randomness before any Wi-Fi/ADC user or persistent ID.
    esp_err_t error = runtime_random_init();
    if (error != ESP_OK) {
        ESP_LOGE(TAG, "Entropy initialization failed: %s", esp_err_to_name(error));
        ota_manager_confirm_health(false);
        return;
    }
    error = led_status_start();
    if (error == ESP_OK) led_status_post(LED_BOOT);
    else ESP_LOGW(TAG, "GPIO48: %s", esp_err_to_name(error));

    // Never erase on init error: both transaction journals and credentials survive upgrades.
    esp_err_t storage = nvs_flash_init();
    esp_err_t configuration = nvs_flash_init_partition("gateway_cfg");
    if (configuration == ESP_OK) configuration = config_store_init();
    esp_err_t events = storage == ESP_OK ? event_journal_init() : storage;
    if (events == ESP_OK) {
        char boot[96];
        int size = snprintf(boot, sizeof boot, "{\"reset_reason\":%d,\"config_schema\":%u,\"config_revision\":%lu}",
                            (int)esp_reset_reason(), CONFIG_STORE_SCHEMA,
                            (unsigned long)config_store_revision());
        error = event_journal_append(RUNTIME_EVENT_BOOT, boot, (size_t)size,
                                     esp_timer_get_time() / 1000, NULL);
        if (error != ESP_OK) ESP_LOGW(TAG, "Boot event not durable: %s", esp_err_to_name(error));
    } else ESP_LOGE(TAG, "Event storage unavailable: %s", esp_err_to_name(events));
#if CONFIG_CAB_R1_WSS
    if (events == ESP_OK) {
        esp_err_t boot_report=ota_service_report_boot();
        if (boot_report!=ESP_OK) ESP_LOGW(TAG,"OTA boot report deferred: %s",esp_err_to_name(boot_report));
    }
#endif

    // A corrupt config is not replaced by guessed identities or default credentials.
    if (configuration != ESP_OK) {
        ESP_LOGE(TAG, "Configuration unavailable: %s", esp_err_to_name(configuration));
        ota_manager_confirm_health(false);
        return;
    }
    // Capture before any consumer or writable console can observe/change config.
    const uint32_t startup_revision = config_store_revision();
    // The shared maintenance/bus owner exists even when no USB device is attached.
    esp_err_t controller_runtime = adh_local_start();
    if (controller_runtime != ESP_OK) ESP_LOGE(TAG, "ADH runtime: %s", esp_err_to_name(controller_runtime));
    error = start_controller();
    if (error != ESP_OK) ESP_LOGW(TAG, "Controller unavailable: %s", esp_err_to_name(error));
    // Missing/disconnected peripherals and server are not failed software boot health.
#if CONFIG_CAB_ETHERNET_W5500
    esp_err_t ethernet = start_ethernet();
    if (ethernet != ESP_OK) ESP_LOGW(TAG, "Ethernet unavailable: %s", esp_err_to_name(ethernet));
#endif
#if !CONFIG_CAB_ETHERNET_CELLULAR_ONLY
    esp_err_t wifi = wifi_link_start();
    if (wifi != ESP_OK) ESP_LOGW(TAG, "Wi-Fi STA unavailable: %s", esp_err_to_name(wifi));
    if (wifi != ESP_OK && wifi_link_radio_active()) {
        // A partially initialized active radio must not be misclassified as safe
        // for SAR entropy or treated as a healthy boot (e.g. PS/task failure).
        ESP_LOGE(TAG, "Active Wi-Fi initialization incomplete; network startup stopped");
        ota_manager_confirm_health(false);
        return;
    }
#endif
    runtime_random_wifi_started(wifi_link_radio_active());
#if CONFIG_CAB_ETHERNET_W5500 && CONFIG_CAB_ERP_GATEWAY && !CONFIG_CAB_ETHERNET_CELLULAR_ONLY
    if (ethernet == ESP_OK && wifi == ESP_ERR_NVS_NOT_FOUND) {
        config_setup_snapshot_t wired;
        if (config_store_setup_snapshot(&wired) == ESP_OK && wired.revision == startup_revision &&
            wired.wifi_state == CONFIG_WIFI_ABSENT && wired.identity_ready &&
            wired.values.origin[0] && wired.values.site[0] && wired.values.access_key[0]) {
            /* A configured wired-only boot gets a finite DHCP opportunity before
             * the existing missing-WiFi portal admission. No wait on init error. */
            int64_t until = esp_timer_get_time() + 5000000;
            while (!ethernet_link_has_ip() && esp_timer_get_time() < until)
                vTaskDelay(pdMS_TO_TICKS(50));
        }
    }
#endif

#ifdef CONFIG_CAB_LOCAL_CONTROL_LAB
    const bool private_lab = config_store_private_lab_enabled();
    char lab_token[65] = {0};
    size_t token_size = sizeof lab_token;
    const esp_err_t lab_config = private_lab
        ? config_store_get_str("local_cfg", "token", lab_token, &token_size) : ESP_ERR_INVALID_STATE;
#endif
#ifdef CONFIG_CAB_ERP_GATEWAY
    // The allocated worker waits for activation: pending-verify boot cannot
    // claim commands before rollback health has been committed.
    esp_err_t server = erp_worker_start();
    if (server != ESP_OK) ESP_LOGE(TAG, "Server worker unavailable: %s", esp_err_to_name(server));
#endif
    // Start authenticated configuration writes only after startup consumers have
    // loaded one immutable configuration revision. Changes require a reboot.
    error = serial_console_start();
    if (error != ESP_OK) ESP_LOGW(TAG, "Serial console: %s", esp_err_to_name(error));
    esp_err_t console = error;
    /* Valid but absent Wi-Fi starts the bounded local portal, never corrupt or
     * partial credentials. Physical admission remains disabled until health. */
    esp_err_t provisioning = wifi_provisioning_start(controller_runtime == ESP_OK, startup_revision);
    if (provisioning != ESP_OK) ESP_LOGE(TAG, "Provisioning unavailable: %s", esp_err_to_name(provisioning));
    bool pending = false;
    error = ota_manager_pending(&pending);
    if (error == ESP_OK && pending) {
        // Synchronous bounded local self-test. No waiting forever for ADH/server.
        bool healthy = storage == ESP_OK && events == ESP_OK && console == ESP_OK &&
                       controller_runtime == ESP_OK && provisioning == ESP_OK;
#ifdef CONFIG_CAB_ERP_GATEWAY
        healthy = healthy && server == ESP_OK;
#endif
#if CONFIG_CAB_R1_WSS
        error = ota_service_confirm_boot_health(healthy);
#else
        error = ota_manager_confirm_health(healthy);
#endif
        if (error != ESP_OK) ESP_LOGE(TAG, "OTA health confirmation: %s", esp_err_to_name(error));
        if (!healthy || error != ESP_OK) return;
    } else if (error != ESP_OK) {
        ESP_LOGE(TAG, "OTA state unavailable: %s", esp_err_to_name(error));
        return;
    }
    if (provisioning != ESP_OK) return; /* No partial onboarding/control lifecycle. */
    wifi_provisioning_activate();
#ifdef CONFIG_CAB_ERP_GATEWAY
    if (server == ESP_OK) {
        error = erp_worker_activate();
        if (error != ESP_OK) ESP_LOGE(TAG, "Server activation failed: %s", esp_err_to_name(error));
    }
#endif
#ifdef CONFIG_CAB_LOCAL_CONTROL_LAB
    // No HTTP physical-operation entry point exists during pending-verify boot.
    if (private_lab && lab_config == ESP_OK && !wifi_provisioning_active()) {
        error = local_http_start(lab_token);
        if (error == ESP_OK) wifi_link_publish_http();
        else ESP_LOGE(TAG, "Local HTTP disabled: %s", esp_err_to_name(error));
    } else ESP_LOGW(TAG, "HTTP disabled: explicit private lab Wi-Fi without cellular required");
#endif
}
