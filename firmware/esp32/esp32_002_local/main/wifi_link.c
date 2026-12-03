#include "wifi_link.h"

#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"
#include "led_status.h"
#include "config_store.h"
#include "network_manager.h"
#include "event_journal.h"
#include "runtime_events.h"
#include "esp_timer.h"

static const char *TAG = "wifi_link";
static esp_netif_t *sta;
static EventGroupHandle_t events;
static const EventBits_t connected_ip = BIT0;
static const EventBits_t retry = BIT1;
static _Atomic uint32_t session;
static atomic_bool http_ready;
static atomic_bool radio_active;
bool wifi_link_radio_active(void) { return atomic_load(&radio_active); }
static uint32_t sequence;
static uint32_t previous_address;

static void wifi_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    if ((base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) ||
        (base == IP_EVENT && (id == IP_EVENT_STA_GOT_IP || id == IP_EVENT_STA_LOST_IP))) {
        char payload[80];
        int n = snprintf(payload, sizeof payload, "{\"ipAvailable\":%s}",
            base == IP_EVENT && id == IP_EVENT_STA_GOT_IP ? "true" : "false");
        esp_err_t event_error = event_journal_submit(RUNTIME_EVENT_WIFI, payload, (size_t)n, esp_timer_get_time()/1000);
        if (event_error != ESP_OK) ESP_LOGW(TAG, "event staging failed: %d", event_error);
    }
    if (base == WIFI_EVENT && (id == WIFI_EVENT_STA_START || id == WIFI_EVENT_STA_DISCONNECTED)) {
#if CONFIG_CAB_ERP_GATEWAY
        if (network_manager_transport() != NETWORK_CELLULAR) network_manager_invalidate();
#endif
        atomic_store(&session, 0);
        xEventGroupClearBits(events, connected_ip);
        if (id == WIFI_EVENT_STA_DISCONNECTED && data) {
            const wifi_event_sta_disconnected_t *disconnected = data;
            ESP_LOGW(TAG, "STA disconnected, reason=%u", (unsigned)disconnected->reason);
        }
        xEventGroupSetBits(events, retry);
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        const ip_event_got_ip_t *acquired = data;
        bool first_ip = (xEventGroupGetBits(events) & connected_ip) == 0;
        xEventGroupClearBits(events, retry);
        if (first_ip || acquired->ip_info.ip.addr != previous_address) {
            if (++sequence == 0) ++sequence;
            previous_address = acquired->ip_info.ip.addr;
#if CONFIG_CAB_ERP_GATEWAY
            if (network_manager_transport() != NETWORK_CELLULAR) network_manager_invalidate();
#endif
            atomic_store(&session, sequence);
        }
        xEventGroupSetBits(events, connected_ip);
        ESP_LOGI(TAG, "WIFI_STA=connected WIFI_IP=" IPSTR, IP2STR(&acquired->ip_info.ip));
        if (atomic_load(&http_ready)) {
            ESP_LOGI(TAG, "LOCAL_HTTP=http://" IPSTR "/", IP2STR(&acquired->ip_info.ip));
        }
        if (first_ip) {
            led_status_post(LED_WIFI_IP);
        }
    } else if (base == IP_EVENT && id == IP_EVENT_STA_LOST_IP) {
#if CONFIG_CAB_ERP_GATEWAY
        if (network_manager_transport() != NETWORK_CELLULAR) network_manager_invalidate();
#endif
        atomic_store(&session, 0);
        xEventGroupClearBits(events, connected_ip);
        ESP_LOGW(TAG, "WIFI_IP=unavailable");
    }
}

static void reconnect_task(void *arg)
{
    while (true) {
        xEventGroupWaitBits(events, retry, pdTRUE, pdFALSE, portMAX_DELAY);
        if ((xEventGroupGetBits(events) & connected_ip) == 0) {
            esp_err_t error = esp_wifi_connect();
            if (error != ESP_OK) {
                ESP_LOGW(TAG, "STA connect: %s", esp_err_to_name(error));
                xEventGroupSetBits(events, retry);
            }
        }
        vTaskDelay(pdMS_TO_TICKS(2500));
    }
}

uint32_t wifi_link_session(void)
{
    return atomic_load(&session);
}

bool wifi_link_rssi(int *rssi)
{
    wifi_ap_record_t ap;
    if (!rssi || !wifi_link_session() || esp_wifi_sta_get_ap_info(&ap) != ESP_OK) return false;
    *rssi = ap.rssi; return true;
}

bool wifi_link_has_ip(void)
{
    return wifi_link_session() != 0;
}

bool wifi_link_get_ip(char *out, size_t size)
{
    uint32_t session_id = wifi_link_session();
    if (!out || !size || session_id == 0) {
        return false;
    }
    esp_netif_ip_info_t info;
    if (esp_netif_get_ip_info(sta, &info) != ESP_OK || info.ip.addr == 0 ||
        session_id != wifi_link_session()) {
        return false;
    }
    int len = snprintf(out, size, IPSTR, IP2STR(&info.ip));
    return len > 0 && (size_t)len < size;
}

void wifi_link_publish_http(void)
{
    atomic_store(&http_ready, true);
    char address[sizeof("255.255.255.255")];
    if (wifi_link_get_ip(address, sizeof address)) {
        ESP_LOGI(TAG, "LOCAL_HTTP=http://%s/", address);
    }
}

esp_err_t wifi_link_start(void)
{
    char ssid[33] = {0};
    char password[65] = {0};
    size_t ssid_len = sizeof ssid;
    size_t password_len = sizeof password;
    esp_err_t error = config_store_get_str("wifi_cfg", "ssid", ssid, &ssid_len);
    if (error == ESP_OK) error = config_store_get_str("wifi_cfg", "password", password, &password_len);
    if (error != ESP_OK) return error;
    if (ssid_len < 2 || ssid_len > 33 || password_len < 9 || password_len > 64) {
        return ESP_ERR_INVALID_ARG;
    }

    error = esp_netif_init();
    if (error != ESP_OK) return error;
    error = esp_event_loop_create_default();
    if (error != ESP_OK) return error;
    sta = esp_netif_create_default_wifi_sta();
    events = xEventGroupCreate();
    if (!sta || !events) return ESP_ERR_NO_MEM;

    wifi_init_config_t attributes = WIFI_INIT_CONFIG_DEFAULT();
    error = esp_wifi_init(&attributes);
    if (error != ESP_OK) return error;
    error = esp_wifi_set_country_code("CN", true);
    if (error != ESP_OK) return error;
    error = esp_wifi_set_storage(WIFI_STORAGE_RAM);
    if (error != ESP_OK) return error;
    error = esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_event, NULL);
    if (error != ESP_OK) return error;
    error = esp_event_handler_register(IP_EVENT, ESP_EVENT_ANY_ID, wifi_event, NULL);
    if (error != ESP_OK) return error;

    wifi_config_t station = {0};
    memcpy(station.sta.ssid, ssid, ssid_len - 1);
    memcpy(station.sta.password, password, password_len - 1);
    station.sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;
    error = esp_wifi_set_mode(WIFI_MODE_STA);
    if (error != ESP_OK) return error;
    error = esp_wifi_set_config(WIFI_IF_STA, &station);
    if (error != ESP_OK) return error;
    error = esp_wifi_start();
    if (error != ESP_OK) return error;
    atomic_store(&radio_active, true);
    /* The shared DRBG may reseed from WiFi RF entropy only with modem sleep
     * explicitly disabled. Merely having called start() is not sufficient. */
    error = esp_wifi_set_ps(WIFI_PS_NONE);
    if (error != ESP_OK) {
        ESP_LOGE(TAG, "Cannot guarantee awake WiFi entropy (power-save=%d)", error);
        /* RF really started: keep true. Main MUST abort network startup on this
         * error+active combination, never relabel RF-off or enable SAR entropy. */
        return error;
    }
    return xTaskCreate(reconnect_task, "wifi_reconnect", 3072, NULL, 3, NULL) == pdPASS
        ? ESP_OK : ESP_ERR_NO_MEM;
}
