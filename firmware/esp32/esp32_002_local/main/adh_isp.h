#pragma once
#include "ota_manager.h"
#define ADH_ISP_MAX_IMAGE (48U * 1024U)
typedef enum {
    ADH_ISP_IDLE, ADH_ISP_VALIDATING, ADH_ISP_READY, ADH_ISP_ENTERING,
    ADH_ISP_IDENTIFYING, ADH_ISP_ERASING, ADH_ISP_PROGRAMMING,
    ADH_ISP_VERIFYING, ADH_ISP_REBOOTING, ADH_ISP_COMPLETE,
    ADH_ISP_REJECTED, ADH_ISP_FAILED, ADH_ISP_CANCELLED
} adh_isp_state_t;
typedef struct {
    bool supply_safe;
    bool outputs_inhibited; /* verified physical isolation, not guessed GPIO */
    bool target_identity_verified;
    uint32_t target_model;
} adh_isp_preflight_t;
typedef struct {
    adh_isp_state_t state;
    esp_err_t result;
    size_t programmed;
} adh_isp_status_t;
/* Caller-owned state, single-worker access. Initialization does not touch HW. */
typedef struct { adh_isp_status_t status; bool cancel; } adh_isp_t;
void adh_isp_init(adh_isp_t *isp);
void adh_isp_cancel(adh_isp_t *isp); /* same worker; no asynchronous data race */
/* Validates signed raw binary package and electrical/identity preflight.
 * Unknown STC ISP framing/entry/wiring makes production ALWAYS NOT_SUPPORTED,
 * including a fully authentic package. No erase/reset/UART actions are linked. */
esp_err_t adh_isp_run(adh_isp_t *isp, const ota_manifest_t *manifest,
                      const ota_policy_t *policy, const void *image, size_t size,
                      const adh_isp_preflight_t *preflight,
                      const ota_maintenance_t *maintenance);
#ifdef ADH_ISP_HOST_SIM
#ifdef ESP_PLATFORM
#error "ADH ISP simulator must never be compiled into device firmware"
#endif
/* Simulation only; these are semantic operations, NOT a fabricated STC wire protocol. */
typedef struct {
    void *ctx;
    esp_err_t (*enter)(void *);
    esp_err_t (*identify)(void *, uint32_t expected_model);
    esp_err_t (*erase)(void *);
    esp_err_t (*write)(void *, size_t offset, const void *, size_t);
    esp_err_t (*verify)(void *, const uint8_t digest[32]);
    esp_err_t (*reboot)(void *);
} adh_isp_sim_device_t;
esp_err_t adh_isp_simulate(adh_isp_t *isp, const ota_manifest_t *manifest,
                           const ota_policy_t *policy, const void *image, size_t size,
                           const adh_isp_preflight_t *preflight,
                           const ota_maintenance_t *maintenance,
                           const adh_isp_sim_device_t *device);
#endif
