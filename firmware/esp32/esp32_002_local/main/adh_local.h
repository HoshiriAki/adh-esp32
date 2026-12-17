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

// Last completed ADH API attempt, shared by ERP and local callers, including
// preflight refusals. RAM-only/boot-local; accepted never means door confirmed.
typedef struct {
    char refusal_id[37];
    const char *refusal_reason; /* Static literal, retained across later successes. */
    uint64_t refusal_ms;
    bool available;
    uint8_t row;
    uint8_t column;
    adh_open_result_t result;
    uint64_t uptime_ms;
    uint32_t fc10_ack_count; /* Validated E100 FC10 ACKs on this boot; saturates. */
    uint32_t unknown_count; // Saturates at UINT32_MAX; never wraps.
} adh_local_operation_status_t;

void adh_local_note_refusal(const char *command_id, const char *reason);
void adh_local_operation_status(adh_local_operation_status_t *out);
esp_err_t adh_local_start(void);
// Nonblocking exclusive ownership; acquire/release must run in the same task.
// Release invalidates identity so normal operation must requalify the controller.
esp_err_t adh_local_maintenance_acquire(void);
/* Only the task holding maintenance may issue this read-only identity probe. */
void adh_local_maintenance_probe(void);
void adh_local_maintenance_release(void);
void adh_local_status(adh_local_status_t *out);
adh_open_result_t adh_open_e100(uint8_t row, uint8_t column);

/* Same guarded operation, with the ERP-validated command UUID for its event. */
adh_open_result_t adh_open_e100_command(uint8_t row, uint8_t column, const char *command_id,
                                 bool (*may_send)(const void *), const void *context);
// The guard is evaluated after the identity check and before the only FC10.
adh_open_result_t adh_open_e100_if(uint8_t row, uint8_t column,
                                 bool (*may_send)(const void *), const void *context);
