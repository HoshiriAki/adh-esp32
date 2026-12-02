#pragma once
#include "esp_err.h"
#include <stdint.h>
// Small diagnostic ring, NOT the eventual durable business event outbox.
esp_err_t journal_init(void);
esp_err_t journal_record(uint8_t kind,uint8_t value);
