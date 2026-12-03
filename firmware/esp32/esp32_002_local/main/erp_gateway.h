#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

typedef struct {
    char id[37];
    unsigned row;
    unsigned column;
    int64_t expires_at_ms;
    uint32_t generation; /* local-only; never trusted from a server body */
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
// UTC lease check ONLY, not session authorization. Worker must additionally
// check session/network generation at the final physical send guard.
bool erp_gateway_command_is_current(const erp_gateway_command_t *command);
// A transient error can be retried with the same command ID and outcome, without replaying hardware.
esp_err_t erp_gateway_report(const char *id, erp_gateway_outcome_t outcome);
// Shared by the HTTPS parser and the persistent receipt journal.
bool erp_gateway_valid_id(const char *id);
/* Device v1 endpoint using the ONLY provisioned ERP origin and credentials. */
esp_err_t erp_gateway_device_post(const char *operation, const char *json, char *response, unsigned capacity);
/* OTA same-origin authenticated stream adapter, supplied by erp_https. */
#include "network_manager.h"
esp_err_t erp_gateway_device_post_via(const char *operation, const char *json, char *response, unsigned capacity, network_post_fn transport);
const char *erp_gateway_origin(void);
const char *erp_gateway_authorization(void);
