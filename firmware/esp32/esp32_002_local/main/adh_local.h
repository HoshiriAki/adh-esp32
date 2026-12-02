#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

typedef struct {
    bool online;
    bool qualified;
    bool busy;
    uint16_t fw_version;
    uint16_t model_code;
    uint16_t capability;
} adh_local_status_t;

typedef enum {
    ADH_OPEN_ACCEPTED,
    ADH_OPEN_NOT_SENT,
    ADH_OPEN_UNKNOWN,
    ADH_OPEN_BUSY,
    ADH_OPEN_REJECTED,
} adh_open_result_t;

esp_err_t adh_local_start(void);
void adh_local_status(adh_local_status_t *out);
adh_open_result_t adh_open_e100(uint8_t row, uint8_t column);

// The guard is evaluated after the identity check and before the only FC10.
adh_open_result_t adh_open_e100_if(uint8_t row, uint8_t column,
                                 bool (*may_send)(const void *), const void *context);
