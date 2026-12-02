#include "wifi_link.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_log.h"
#include "nvs.h"
#include "sdkconfig.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"
#include <string.h>
#define IP_READY BIT0
#define CONNECTING BIT1
static EventGroupHandle_t bits;
static const char *TAG = "wifi_link";
static char target_ssid[33];
static void event(void *arg,esp_event_base_t base,int32_t id,void *data){
    (void)arg;
    if(base==WIFI_EVENT && id==WIFI_EVENT_STA_DISCONNECTED){
        const wifi_event_sta_disconnected_t *disconnected = data;
        if (disconnected) ESP_LOGW(TAG, "Station disconnected, reason=%u", (unsigned)disconnected->reason);
        xEventGroupClearBits(bits,IP_READY|CONNECTING);
    }else if(base==IP_EVENT && id==IP_EVENT_STA_GOT_IP){
        xEventGroupSetBits(bits,IP_READY);xEventGroupClearBits(bits,CONNECTING);
    }else if(base==IP_EVENT && id==IP_EVENT_STA_LOST_IP){xEventGroupClearBits(bits,IP_READY|CONNECTING);}
}
static void log_target_network(void)
{
    wifi_scan_config_t scan = { .ssid = (uint8_t *)target_ssid, .show_hidden = true };
    esp_err_t error = esp_wifi_scan_start(&scan, true);
    if (error != ESP_OK) {
        ESP_LOGW(TAG, "Target network scan: %s", esp_err_to_name(error));
        return;
    }
    wifi_ap_record_t access_point;
    uint16_t count = 1;
    error = esp_wifi_scan_get_ap_records(&count, &access_point);
    if (error == ESP_OK && count == 1) {
        ESP_LOGI(TAG, "Target network found: channel=%u rssi=%d auth=%u",
                 (unsigned)access_point.primary, (int)access_point.rssi, (unsigned)access_point.authmode);
    } else {
        ESP_LOGW(TAG, "Target network not found in 2.4 GHz scan");
    }
}

static void connect_loop(void *p){
    (void)p;
    log_target_network();
    unsigned count=0;
    for(;;){
        EventBits_t b=xEventGroupGetBits(bits);
        if(b&IP_READY)count=0;
        else if(!(b&CONNECTING)){
            xEventGroupSetBits(bits,CONNECTING);
            esp_err_t error = esp_wifi_connect();
            if (error != ESP_OK) {
                ESP_LOGW(TAG, "Station connect: %s", esp_err_to_name(error));
                xEventGroupClearBits(bits, CONNECTING);
            }
        }else if(++count>=6){esp_wifi_disconnect();xEventGroupClearBits(bits,CONNECTING);count=0;}
        vTaskDelay(pdMS_TO_TICKS(5000));
    }
}
bool wifi_link_has_ip(void){return bits&&(xEventGroupGetBits(bits)&IP_READY);}
esp_err_t wifi_link_start(void){
    // No default SSID, password, AP or inbound service. Provision via local build/test tools.
    nvs_handle_t h;
#ifdef CONFIG_CAB_ERP_GATEWAY
    esp_err_t e=nvs_open_from_partition("gateway_cfg","wifi_cfg",NVS_READONLY,&h);
#else
    esp_err_t e=nvs_open("wifi_cfg",NVS_READONLY,&h);
#endif
    if(e!=ESP_OK)return e;
    char ssid[33]={0},password[65]={0};size_t sn=sizeof ssid,pn=sizeof password;
    e=nvs_get_str(h,"ssid",ssid,&sn);if(e==ESP_OK)e=nvs_get_str(h,"password",password,&pn);nvs_close(h);
    if(e!=ESP_OK)return e;
    if(!ssid[0]||strlen(password)<8||strlen(password)>63)return ESP_ERR_INVALID_ARG;
    e=esp_netif_init();if(e!=ESP_OK)return e;
    e=esp_event_loop_create_default();if(e!=ESP_OK)return e;
    if(!esp_netif_create_default_wifi_sta())return ESP_ERR_NO_MEM;
    bits=xEventGroupCreate();if(!bits)return ESP_ERR_NO_MEM;
    wifi_init_config_t init=WIFI_INIT_CONFIG_DEFAULT();
    e=esp_wifi_init(&init);if(e!=ESP_OK)return e;
#ifdef CONFIG_CAB_ERP_GATEWAY
    e=esp_wifi_set_country_code("CN",true);if(e!=ESP_OK)return e;
#endif
    e=esp_wifi_set_storage(WIFI_STORAGE_RAM);if(e!=ESP_OK)return e;
    e=esp_event_handler_register(WIFI_EVENT,ESP_EVENT_ANY_ID,event,NULL);if(e!=ESP_OK)return e;
    e=esp_event_handler_register(IP_EVENT,ESP_EVENT_ANY_ID,event,NULL);if(e!=ESP_OK)return e;
    wifi_config_t c={0};memcpy(c.sta.ssid,ssid,strlen(ssid));memcpy(c.sta.password,password,strlen(password));
    memcpy(target_ssid,ssid,sizeof target_ssid);
    c.sta.threshold.authmode=WIFI_AUTH_WPA2_PSK;
    e=esp_wifi_set_mode(WIFI_MODE_STA);if(e!=ESP_OK)return e;
    e=esp_wifi_set_config(WIFI_IF_STA,&c);if(e!=ESP_OK)return e;
    e=esp_wifi_start();if(e!=ESP_OK)return e;
    if(xTaskCreate(connect_loop,"wifi_link",4096,NULL,3,NULL)!=pdPASS)return ESP_ERR_NO_MEM;
    return ESP_OK;
}
