#pragma once
#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"
// Call before Wi-Fi/ADC initialization. Seeds a process-wide cryptographic DRBG
// using the ESP32-S3 SAR entropy source, then disables SAR before returning.
esp_err_t runtime_random_init(void);
// Requires successful init. Main calls once after the only Wi-Fi startup attempt
// and before network tasks. An active radio must have WIFI_PS_NONE configured.
// No runtime Wi-Fi reinitialization or other ADC consumer is supported.
void runtime_random_wifi_started(bool radio_active);
esp_err_t runtime_random_fill(void *buffer, size_t size);
