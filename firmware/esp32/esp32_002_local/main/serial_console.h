#pragma once
#include "esp_err.h"
// One boot-only banner. No network, device identifiers, or control side effects.
void engineering_signature_print(void);
esp_err_t serial_console_start(void);
