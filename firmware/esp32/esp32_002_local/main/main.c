#include "esp_log.h"
#include "sdkconfig.h"

#if defined(CONFIG_CAB_LOCAL_CONTROL_LAB) || defined(CONFIG_CAB_ERP_GATEWAY)
#include "adh_local.h"
#include "hx118_host.h"
#include "led_status.h"
#ifdef CONFIG_CAB_LOCAL_CONTROL_LAB
#include "local_http.h"
#endif
#ifdef CONFIG_CAB_ERP_GATEWAY
#include "erp_worker.h"
#endif
#include "nvs.h"
#include "nvs_flash.h"
#include "wifi_link.h"

static const char *TAG = "local_control";

#ifdef CONFIG_CAB_LOCAL_CONTROL_LAB
static bool valid_maintenance_token(const char *token)
{
    for (size_t index = 0; index < 64; index++) {
        char digit = token[index];
        if (!((digit >= '0' && digit <= '9') || (digit >= 'a' && digit <= 'f'))) {
            return false;
        }
    }
    return token[64] == '\0';
}

#endif

static void start_cabinet_services(void)
{
    esp_err_t error = nvs_flash_init();
    if (error == ESP_OK) {
        error = nvs_flash_init_partition("gateway_cfg");
    }
    if (error != ESP_OK) {
        ESP_LOGE(TAG, "NVS initialization failed: %s", esp_err_to_name(error));
        return;
    }
    error = wifi_link_start();
    if (error != ESP_OK) {
        ESP_LOGW(TAG, "Wi-Fi STA unavailable: %s", esp_err_to_name(error));
    }

    nvs_handle_t local;
    error = nvs_open_from_partition("gateway_cfg", "local_cfg", NVS_READONLY, &local);
    if (error != ESP_OK) {
        ESP_LOGW(TAG, "Local maintenance config unavailable: %s", esp_err_to_name(error));
        return;
    }
    uint16_t vid = 0, pid = 0;
    uint8_t interface_number = 0, probe_flag = 0;
    bool have_usb_ids = nvs_get_u16(local, "usb_vid", &vid) == ESP_OK &&
                        nvs_get_u16(local, "usb_pid", &pid) == ESP_OK && vid != 0 && pid != 0;
    esp_err_t probe_status = nvs_get_u8(local, "usb_probe", &probe_flag);
    esp_err_t interface_status = nvs_get_u8(local, "usb_if", &interface_number);
#ifdef CONFIG_CAB_LOCAL_CONTROL_LAB
    char token[65] = {0};
    size_t len = sizeof token;
    const esp_err_t token_error = nvs_get_str(local, "token", token, &len);
#endif
    nvs_close(local);

    if (have_usb_ids && probe_status == ESP_OK && probe_flag == 1 &&
        interface_status == ESP_ERR_NVS_NOT_FOUND) {
        esp_err_t usb_error = hx118_host_probe(vid, pid);
        if (usb_error != ESP_OK) {
            ESP_LOGE(TAG, "USB descriptor probe initialization failed: %s", esp_err_to_name(usb_error));
        }
    } else if (have_usb_ids && probe_status == ESP_ERR_NVS_NOT_FOUND && interface_status == ESP_OK) {
        esp_err_t usb_error = hx118_host_start(vid, pid, interface_number);
        if (usb_error == ESP_OK) {
            usb_error = adh_local_start();
        }
        if (usb_error != ESP_OK) {
            ESP_LOGE(TAG, "USB/ADH initialization failed: %s", esp_err_to_name(usb_error));
        }
    } else {
        ESP_LOGW(TAG, "HX118 USB tuple unprovisioned; ADH control unavailable");
    }

#ifdef CONFIG_CAB_LOCAL_CONTROL_LAB
    if (token_error != ESP_OK || len != sizeof token || !valid_maintenance_token(token)) {
        ESP_LOGE(TAG, "Valid local maintenance token absent; HTTP disabled");
    } else {
        error = local_http_start(token);
        if (error != ESP_OK) {
            ESP_LOGE(TAG, "Local HTTP initialization failed: %s", esp_err_to_name(error));
        } else {
            wifi_link_publish_http();
        }
    }
#endif
#ifdef CONFIG_CAB_ERP_GATEWAY
    error = erp_worker_start();
    if (error != ESP_OK) {
        ESP_LOGE(TAG, "ERP gateway initialization failed: %s", esp_err_to_name(error));
    }
#endif
}
#endif

void app_main(void)
{
#if defined(CONFIG_CAB_LOCAL_CONTROL_LAB) || defined(CONFIG_CAB_ERP_GATEWAY)
    ESP_LOGI(TAG, "E100_MAPPING=40_CELLS");
#ifdef CONFIG_CAB_LOCAL_CONTROL_LAB
    ESP_LOGI(TAG, "LOCAL_CONTROL_LAB=enabled");
#endif
#ifdef CONFIG_CAB_ERP_GATEWAY
    ESP_LOGI(TAG, "ERP_GATEWAY=enabled USB_TRANSPORT=HX118");
#endif
    esp_err_t led_error = led_status_start();
    if (led_error != ESP_OK) {
        ESP_LOGW(TAG, "GPIO48 LED unavailable: %s", esp_err_to_name(led_error));
    } else {
        led_status_post(LED_BOOT);
    }
    start_cabinet_services();
#else
    ESP_LOGI("local_control", "LOCAL_CONTROL_LAB=disabled");
#endif
}
