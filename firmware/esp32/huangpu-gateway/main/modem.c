#include "modem.h"
#include "driver/uart.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"
#include <string.h>
#ifdef CONFIG_CAB_MODEM_ENABLE
static const char *TAG="ML307R";
static void probe(void *arg){
    (void)arg;char buf[256];
    const char *cmds[]={"AT\r\n","AT+CSQ\r\n","AT+CEREG?\r\n"};
    for(unsigned i=0;i<3;i++){
        uart_flush_input(UART_NUM_2);
        uart_write_bytes(UART_NUM_2,cmds[i],strlen(cmds[i]));
        size_t total=0;
        for(unsigned j=0;j<10 && total<sizeof(buf)-1;j++){
            int n=uart_read_bytes(UART_NUM_2,buf+total,sizeof(buf)-1-total,pdMS_TO_TICKS(100));
            if(n>0){total+=(size_t)n;buf[total]=0;if(strstr(buf,"\r\nOK\r\n")||strstr(buf,"\r\nERROR\r\n"))break;}
        }
        buf[total]=0;ESP_LOGI(TAG,"%s response (%u bytes): %s",cmds[i],(unsigned)total,buf);
    }
    vTaskDelete(NULL);
}
#endif
esp_err_t modem_probe_start(void){
#ifndef CONFIG_CAB_MODEM_ENABLE
    return ESP_ERR_NOT_SUPPORTED;
#else
    uart_config_t c={.baud_rate=115200,.data_bits=UART_DATA_8_BITS,.parity=UART_PARITY_DISABLE,
        .stop_bits=UART_STOP_BITS_1,.flow_ctrl=UART_HW_FLOWCTRL_DISABLE,.source_clk=UART_SCLK_DEFAULT};
    esp_err_t e=uart_param_config(UART_NUM_2,&c);if(e!=ESP_OK)return e;
    e=uart_set_pin(UART_NUM_2,CONFIG_CAB_MODEM_TX,CONFIG_CAB_MODEM_RX,UART_PIN_NO_CHANGE,UART_PIN_NO_CHANGE);if(e!=ESP_OK)return e;
    e=uart_driver_install(UART_NUM_2,1024,0,0,NULL,0);if(e!=ESP_OK)return e;
    return xTaskCreate(probe,"modem_probe",4096,NULL,3,NULL)==pdPASS?ESP_OK:ESP_ERR_NO_MEM;
#endif
}
