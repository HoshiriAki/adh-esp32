#include "adh.h"
#include "cabinet_gateway.h"
#include "wifi_link.h"
#include "modem.h"
#include "journal.h"
#include "nvs_flash.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"
#include <stdbool.h>
#ifndef CONFIG_CAB_ERP_GATEWAY
static const char *TAG="cabinet";
#endif

#ifdef CONFIG_CAB_ADH_READCHECK
void app_main(void)
{
    esp_err_t error = adh_init();
    if (error != ESP_OK) {
        ESP_LOGE(TAG, "ADH UART init failed: %s", esp_err_to_name(error));
        return;
    }
    ESP_LOGI(TAG, "ADH RS485 read check, UART1 9600 8N1, slave 1, TX GPIO%d, RX GPIO%d, RTS GPIO%d",
             CONFIG_CAB_ADH_TX, CONFIG_CAB_ADH_RX, CONFIG_CAB_ADH_RTS);
    for (;;) {
        uint16_t version, capabilities;
        error = adh_read_identity(&version, &capabilities);
        if (error == ESP_OK) {
            ESP_LOGI(TAG, "ADH FW_VERSION=0x%04X CAPABILITY=0x%04X", (unsigned)version, (unsigned)capabilities);
        } else {
            ESP_LOGW(TAG, "ADH identity read: %s", esp_err_to_name(error));
        }
        vTaskDelay(pdMS_TO_TICKS(4000));
    }
}
#elif defined(CONFIG_CAB_ERP_GATEWAY)
void app_main(void)
{
    cabinet_gateway_run();
}
#else
void app_main(void){
    esp_err_t e=nvs_flash_init();
    // Do not erase NVS automatically: it may contain credentials and diagnostic data.
    if(e!=ESP_OK){ESP_LOGE(TAG,"NVS unavailable: %s",esp_err_to_name(e));return;}
    bool store=journal_init()==ESP_OK;
    e=wifi_link_start();ESP_LOGI(TAG,"Wi-Fi start: %s",esp_err_to_name(e));
    bool adh=adh_init()==ESP_OK;
    ESP_LOGI(TAG,"ADH polling %s",adh?"enabled":"disabled/unavailable");
    e=modem_probe_start();ESP_LOGI(TAG,"Modem probe: %s",esp_err_to_name(e));
    int last_wifi=-1,last_adh=-1;
    for(;;){
        int ip=wifi_link_has_ip();
        if(ip!=last_wifi){ESP_LOGI(TAG,"Wi-Fi IP acquired=%d (not a server session)",ip);
            if(store&&journal_record(1,ip)!=ESP_OK){
                ESP_LOGW(TAG,"diagnostic write failed");
            }
            last_wifi=ip;
        }
        if(adh){uint16_t regs[3];e=adh_read_status(regs);int online=e==ESP_OK;
            if(online!=last_adh){ESP_LOGI(TAG,"ADH FC03 online=%d",online);
                if(store&&journal_record(2,online)!=ESP_OK){
                    ESP_LOGW(TAG,"diagnostic write failed");
                }
                last_adh=online;
            }
            if(online)ESP_LOGI(TAG,"ADH registers 0000..0002: %04x %04x %04x",regs[0],regs[1],regs[2]);
        }
        vTaskDelay(pdMS_TO_TICKS(2000));
    }
}
#endif
