#pragma once
#include "esp_err.h"
#include <stddef.h>
/* Bounded phase-two snapshot; unknown measurements are JSON null. */
#include "network_manager.h"
esp_err_t telemetry_snapshot(char *json, size_t capacity, network_transport_t transport);
/* Upload at most one durable event, authenticated and generation-bound. Never
 * remove until exact positive EVENT_ACK; no physical command dispatch here. */
esp_err_t telemetry_upload_one(void);
