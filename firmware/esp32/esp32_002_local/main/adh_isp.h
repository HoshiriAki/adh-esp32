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
/* No verified STC protocol/entry circuit exists. The production entry does
 * not accept a package, acquire maintenance, or touch erase/reset/UART. */
esp_err_t adh_isp_run(adh_isp_t *isp);
#ifdef ADH_ISP_HOST_SIM
#ifdef ESP_PLATFORM
#error "ADH ISP simulator must never be compiled into device firmware"
#endif
/* Legacy kind=2 envelope, separately modeled for host simulation only. */
#define ADH_ISP_SIM_KIND 2U
#define ADH_ISP_SIM_SIGNATURE_MAX 512U
typedef struct {
    uint32_t kind, release_counter, image_size, model;
    char target[OTA_TARGET_MAX], version[OTA_VERSION_MAX], url[OTA_URL_MAX];
    uint8_t sha256[32];
    uint8_t signature[ADH_ISP_SIM_SIGNATURE_MAX];
    size_t signature_size;
} adh_isp_sim_manifest_t;
typedef struct {
    const char *target;
    uint32_t model, running_release, max_image_size;
    const char *public_key_pem;
} adh_isp_sim_policy_t;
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
esp_err_t adh_isp_simulate(adh_isp_t *isp, const adh_isp_sim_manifest_t *manifest,
                           const adh_isp_sim_policy_t *policy, const void *image, size_t size,
                           const adh_isp_preflight_t *preflight,
                           const ota_maintenance_t *maintenance,
                           const adh_isp_sim_device_t *device);
#endif
