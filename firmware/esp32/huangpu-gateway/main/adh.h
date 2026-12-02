#pragma once
#include "esp_err.h"
#include <stdbool.h>
#include <stdint.h>

typedef enum {
    ADH_OPEN_ACCEPTED,
    ADH_OPEN_NOT_SENT,
    ADH_OPEN_UNKNOWN,
} adh_open_result_t;

// Initialize and access UART1 from the same task. No operation retries a write.
esp_err_t adh_init(void);
esp_err_t adh_read_status(uint16_t values[3]);
esp_err_t adh_read_identity(uint16_t *firmware_version, uint16_t *capabilities);
esp_err_t adh_verify_e100(void);
// ACCEPTED confirms controller acknowledgment, not the physical door position.
adh_open_result_t adh_open_e100(unsigned row, unsigned column,
                              bool (*may_send)(const void *), const void *context);
