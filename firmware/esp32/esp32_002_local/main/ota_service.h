#pragma once
#include <stddef.h>
#include <stdbool.h>
#include "ota_manager.h"
typedef struct {
    bool enabled; /* trusted build policy is provisioned, not a remote switch */
    const char *phase; /* immutable static literal; never free */
    esp_err_t last_result; /* last actual service transition/check, not throttle */
    uint64_t last_check_ms; /* monotonic query-attempt time; zero before first query */
    uint32_t running_release; /* trusted compiled counter, zero means unprovisioned */
} ota_service_status_t;
/* Same network-worker owner as tick; no cross-task snapshot synchronization.
 * Reports service facts only, not download percentage or successful new boot. */
void ota_service_status(ota_service_status_t *out);
/* Bounded strict parser: schema=1, available bool, optional signed manifest.
 * Caller must still verify its signature against trusted release policy. */
esp_err_t ota_service_parse_manifest(const char *json, size_t size,
                                     bool *available, ota_manifest_t *manifest);
/* Single network-worker owner only. Uses server_session_post and the shared
 * HTTPS stream identity. No-op when unprovisioned/legacy; after no update poll every 5min on
 * Ethernet, hourly on other links; failed attempts retry after 5min. An authenticated accepted update reboots only AFTER boot commit. */
esp_err_t ota_service_tick(void);
