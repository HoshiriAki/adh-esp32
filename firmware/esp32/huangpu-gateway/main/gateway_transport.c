#include "gateway_transport.h"
#include "https_transport.h"
#include "sdkconfig.h"
#include "wifi_link.h"

#ifdef CONFIG_CAB_CELLULAR_FALLBACK
#include "cellular_https.h"
#include "modem_tcp.h"
#include "esp_log.h"
#include "esp_timer.h"

static const char *TAG = "gateway_transport";
static bool using_cellular;
static bool modem_started;
static int64_t retry_wifi_at;
#endif

bool gateway_link_available(void)
{
#ifdef CONFIG_CAB_CELLULAR_FALLBACK
    return true; // The caller has already synchronized the clock before using either link.
#else
    return wifi_link_has_ip();
#endif
}

esp_err_t gateway_post(const char *url, const char *json, const char *authorization,
                       char *response, size_t capacity, int *status)
{
#ifdef CONFIG_CAB_CELLULAR_FALLBACK
    const int64_t now = esp_timer_get_time();
    if (wifi_link_has_ip() && (!using_cellular || now >= retry_wifi_at)) {
        esp_err_t result = https_post(url, json, authorization, response, capacity, status);
        if (result == ESP_OK) {
            if (using_cellular) ESP_LOGI(TAG, "ERP traffic returned to Wi-Fi");
            using_cellular = false;
            return ESP_OK;
        }
    }

    if (!modem_started) {
        esp_err_t result = modem_tcp_init();
        if (result != ESP_OK) return result;
        modem_started = true;
    }
    esp_err_t result = cellular_https_post(url, json, authorization, response, capacity, status);
    if (result == ESP_OK) {
        if (!using_cellular) ESP_LOGI(TAG, "ERP traffic switched to cellular");
        using_cellular = true;
        if (now >= retry_wifi_at) retry_wifi_at = esp_timer_get_time() + 30000000;
    } else {
        // If neither path succeeded, allow a fresh Wi-Fi attempt next time.
        retry_wifi_at = 0;
    }
    return result;
#else
    return https_post(url, json, authorization, response, capacity, status);
#endif
}
