#include "adh.h"
#include "modbus.h"
#include "driver/uart.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"
#include <stdbool.h>
#include <string.h>

static const uart_port_t port=UART_NUM_1;
static TaskHandle_t owner;
enum {
    ADH_ADDRESS = 1,
    ADH_MAX_READ_REGISTERS = 3,
    ADH_FW_VERSION = 0x0004,
    ADH_CAPABILITY = 0x0010,
    E100_FW_VERSION = 0x0105,
    E100_CAPABILITY = 0x079f,
    E100_IDLE_MASK = 0x7c00,
    E100_HOLD_MS = 200,
    ADH_RAW24_APPLY = 0x0109,
    MODBUS_WRITE_MULTIPLE = 0x10,
};

esp_err_t adh_init(void) {
#ifndef CONFIG_CAB_ADH_ENABLE
    return ESP_ERR_NOT_SUPPORTED;
#else
    TaskHandle_t task = xTaskGetCurrentTaskHandle();
    if (owner) return owner == task ? ESP_OK : ESP_ERR_INVALID_STATE;
    uart_config_t c={.baud_rate=9600,.data_bits=UART_DATA_8_BITS,.parity=UART_PARITY_DISABLE,
        .stop_bits=UART_STOP_BITS_1,.flow_ctrl=UART_HW_FLOWCTRL_DISABLE,.source_clk=UART_SCLK_DEFAULT};
    esp_err_t e=uart_param_config(port,&c); if(e!=ESP_OK)return e;
    e=uart_set_pin(port,CONFIG_CAB_ADH_TX,CONFIG_CAB_ADH_RX,
#ifdef CONFIG_CAB_ADH_RS485
        CONFIG_CAB_ADH_RTS,
#else
        UART_PIN_NO_CHANGE,
#endif
        UART_PIN_NO_CHANGE); if(e!=ESP_OK)return e;
    e=uart_driver_install(port,512,0,0,NULL,0); if(e!=ESP_OK)return e;
#ifdef CONFIG_CAB_ADH_RS485
    e=uart_set_mode(port,UART_MODE_RS485_HALF_DUPLEX); if(e!=ESP_OK){uart_driver_delete(port);return e;}
#endif
    owner = task;
    return ESP_OK;
#endif
}
static bool read_exact(uint8_t *p,size_t n,int64_t deadline){
    while(n){ int64_t left=deadline-esp_timer_get_time(); if(left<=0)return false;
        TickType_t ticks=pdMS_TO_TICKS((left+999)/1000); if(!ticks)ticks=1;
        int got=uart_read_bytes(port,p,n,ticks); if(got<0)return false;
        if(got){p+=got;n-=got;}
    }return true;
}

static esp_err_t prepare_bus(void)
{
    // Keep one complete RTU idle interval between frames.
    vTaskDelay(pdMS_TO_TICKS(10) + 1);
    return uart_flush_input(port);
}

static esp_err_t adh_read_registers(uint16_t start, uint16_t count, uint16_t *values)
{
    if (!owner || owner != xTaskGetCurrentTaskHandle()) return ESP_ERR_INVALID_STATE;
    uint8_t request[8], reply[5 + 2 * ADH_MAX_READ_REGISTERS], exception;
    if (!values || count > ADH_MAX_READ_REGISTERS ||
        mb_read_request(ADH_ADDRESS, start, count, request) != MB_OK) {
        return ESP_ERR_INVALID_ARG;
    }
    esp_err_t error = prepare_bus();
    if (error != ESP_OK) return error;
#ifdef CONFIG_CAB_ADH_READCHECK
    ESP_LOG_BUFFER_HEX_LEVEL("ADH TX", request, sizeof request, ESP_LOG_INFO);
#endif
    if (uart_write_bytes(port, request, sizeof request) != sizeof request) return ESP_FAIL;
    error = uart_wait_tx_done(port, pdMS_TO_TICKS(200));
    if (error != ESP_OK) return error;
    int64_t deadline = esp_timer_get_time() + 500000;
    if (!read_exact(reply, 3, deadline)) return ESP_ERR_TIMEOUT;
    size_t length;
    if (reply[1] == 0x83) {
        length = 5;
    } else if (reply[1] == 3 && reply[2] == 2 * count) {
        length = 5u + 2u * count;
    } else {
        return ESP_ERR_INVALID_RESPONSE;
    }
    if (!read_exact(reply + 3, length - 3, deadline)) return ESP_ERR_TIMEOUT;
#ifdef CONFIG_CAB_ADH_READCHECK
    ESP_LOG_BUFFER_HEX_LEVEL("ADH RX", reply, length, ESP_LOG_INFO);
#endif
    return mb_read_response(ADH_ADDRESS, count, reply, length, values, &exception) == MB_OK
        ? ESP_OK : ESP_ERR_INVALID_RESPONSE;
}

esp_err_t adh_read_status(uint16_t values[3])
{
    return adh_read_registers(0, 3, values);
}

esp_err_t adh_read_identity(uint16_t *firmware_version, uint16_t *capabilities)
{
    if (!firmware_version || !capabilities) return ESP_ERR_INVALID_ARG;
    esp_err_t error = adh_read_registers(ADH_FW_VERSION, 1, firmware_version);
    return error == ESP_OK ? adh_read_registers(ADH_CAPABILITY, 1, capabilities) : error;
}

esp_err_t adh_verify_e100(void)
{
    uint16_t version, capabilities;
    esp_err_t error = adh_read_identity(&version, &capabilities);
    if (error != ESP_OK) return error;
    return version == E100_FW_VERSION && capabilities == E100_CAPABILITY
        ? ESP_OK : ESP_ERR_NOT_SUPPORTED;
}

adh_open_result_t adh_open_e100(unsigned row, unsigned column,
                              bool (*may_send)(const void *), const void *context)
{
    if (row < 1 || row > 10 || column < 1 || column > 4 ||
        adh_verify_e100() != ESP_OK || prepare_bus() != ESP_OK) {
        return ADH_OPEN_NOT_SENT;
    }

    // E100 live validation maps each W5 output to one adjacent row pair.
    // Odd rows use W8-01 to W8-04, and even rows use W8-05 to W8-08.
    unsigned w5 = 10 + (row - 1) / 2;
    unsigned w8 = (row % 2 == 0 ? 4 : 0) + column - 1;
    uint16_t mask = (E100_IDLE_MASK & ~(1u << w5)) | (1u << w8);
    uint8_t request[] = {
        ADH_ADDRESS, MODBUS_WRITE_MULTIPLE, ADH_RAW24_APPLY >> 8, ADH_RAW24_APPLY & 0xff,
        0, 3, 6, 0, 0, mask >> 8, mask & 0xff, E100_HOLD_MS >> 8, E100_HOLD_MS & 0xff, 0, 0,
    };
    uint16_t crc = mb_crc16(request, sizeof request - 2);
    request[sizeof request - 2] = crc & 0xff;
    request[sizeof request - 1] = crc >> 8;

    if (!may_send || !may_send(context)) return ADH_OPEN_NOT_SENT;
    // A corrupt or missing response cannot establish whether the pulse ran.
    if (uart_write_bytes(port, request, sizeof request) != sizeof request ||
        uart_wait_tx_done(port, pdMS_TO_TICKS(200)) != ESP_OK) {
        return ADH_OPEN_UNKNOWN;
    }
    int64_t deadline = esp_timer_get_time() + 500000;
    uint8_t reply[8];
    if (!read_exact(reply, 2, deadline) || reply[0] != ADH_ADDRESS) return ADH_OPEN_UNKNOWN;
    if (reply[1] == (MODBUS_WRITE_MULTIPLE | 0x80)) {
        if (!read_exact(reply + 2, 3, deadline) || mb_crc16(reply, 5) != 0) return ADH_OPEN_UNKNOWN;
        switch (reply[2]) {
        case 1: // Illegal function
        case 2: // Illegal address
        case 3: // Illegal value
        case 6: // Busy
            return ADH_OPEN_NOT_SENT;
        default:
            return ADH_OPEN_UNKNOWN;
        }
    }
    if (reply[1] != MODBUS_WRITE_MULTIPLE || !read_exact(reply + 2, sizeof reply - 2, deadline) ||
        mb_crc16(reply, sizeof reply) != 0 || memcmp(request, reply, 6) != 0) {
        return ADH_OPEN_UNKNOWN;
    }
    return ADH_OPEN_ACCEPTED;
}
