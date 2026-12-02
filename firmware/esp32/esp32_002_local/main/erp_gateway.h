#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

typedef struct {
    char id[37];
    unsigned row;
    unsigned column;
    int64_t expires_at_ms;
} erp_gateway_command_t;

typedef enum {
    ERP_GATEWAY_ACCEPTED,
    ERP_GATEWAY_NOT_SENT,
    ERP_GATEWAY_UNKNOWN,
} erp_gateway_outcome_t;

// Call after initializing the gateway_cfg NVS partition. One task owns this client.
esp_err_t erp_gateway_init(void);
// Call after synchronizing the device clock. A response without a command is successful.
esp_err_t erp_gateway_poll(erp_gateway_command_t *command, bool *available);
// Recheck immediately before sending a hardware command. An expired command can be reported as not_sent.
bool erp_gateway_command_is_current(const erp_gateway_command_t *command);
// A transient error can be retried with the same command ID and outcome, without replaying hardware.
esp_err_t erp_gateway_report(const char *id, erp_gateway_outcome_t outcome);
// Shared by the HTTPS parser and the persistent receipt journal.
bool erp_gateway_valid_id(const char *id);
