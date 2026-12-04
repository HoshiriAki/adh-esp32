#pragma once
#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"
// Call before Wi-Fi/ADC initialization. Seeds a process-wide cryptographic DRBG
// using the ESP32-S3 SAR entropy source, then disables SAR before returning.
esp_err_t runtime_random_init(void);
// Serialized SAR-off barrier BEFORE any RF start. Until completion is reported,
// entropy reseeds fail closed (RF is not yet a qualified entropy source).
void runtime_random_wifi_transition_begin(void);
// After known RF-off or successfully awake (WIFI_PS_NONE) RF-on. Supports the
// single Wi-Fi owner's controlled provisioning transitions; no other ADC user.
void runtime_random_wifi_started(bool radio_active);
esp_err_t runtime_random_fill(void *buffer, size_t size);
