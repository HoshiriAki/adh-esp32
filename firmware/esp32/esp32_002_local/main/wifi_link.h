#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

esp_err_t wifi_link_start(void);
bool wifi_link_get_ip(char *out, size_t size);
bool wifi_link_has_ip(void);
uint32_t wifi_link_session(void);
void wifi_link_publish_http(void);
bool wifi_link_rssi(int *rssi);
/* True after RF start even when disconnected; false if esp_wifi_start never succeeded. */
bool wifi_link_radio_active(void);
