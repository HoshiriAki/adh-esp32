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

typedef enum {
    LED_PROVISION_OFF,
    LED_PROVISION_WAIT,
    LED_PROVISION_TEST,
    LED_PROVISION_SUCCESS,
    LED_PROVISION_FAIL,
} led_provisioning_state_t;

/* Latest-value override of ordinary events, handled by the sole RMT worker.
 * WAIT: slow amber; TEST: fast amber; SUCCESS: green 2 s; FAIL: red 3 pulses.
 * Terminal patterns then remain dark until a new state is supplied. The
 * controller alone decides success/failure (Wi-Fi GOT_IP is not server-ready).
 * OFF discards stale events and restores normal event semantics. Task context
 * only; no GPIO/RMT access here. May be set before led_status_start(). */
void led_status_set_provisioning_state(led_provisioning_state_t state);

esp_err_t led_status_start(void);
void led_status_post(led_status_event_t event);
