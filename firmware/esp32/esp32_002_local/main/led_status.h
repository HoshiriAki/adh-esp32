#pragma once

#include "esp_err.h"

typedef enum {
    LED_BOOT,
    LED_WIFI_IP,
    LED_HTTP_ACCESS,
    LED_USB_CONNECTED,
    LED_MODBUS_TX,
    LED_MODBUS_VALID,
    LED_MODBUS_ACK,
    LED_ERROR,
} led_status_event_t;

esp_err_t led_status_start(void);
void led_status_post(led_status_event_t event);
