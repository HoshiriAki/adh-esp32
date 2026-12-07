#pragma once
#include <stddef.h>
#include <stdbool.h>
#include "ota_manager.h"
typedef struct {
    bool enabled; /* trusted build policy is provisioned, not a remote switch */
    const char *phase; /* immutable static literal; never free */
    esp_err_t last_result; /* last actual service transition/check, not throttle */
    uint64_t last_check_ms; /* monotonic attempt time; zero before first attempt */
    uint32_t running_release; /* trusted compiled counter, zero means unprovisioned */
    uint32_t counter; /* announced/reconciled release counter, 0 if unknown */
    char version[OTA_VERSION_MAX]; /* announced/reconciled version; JSON-escape on wire */
} ota_service_status_t;
/* Same network-worker owner as installation; boot owner may use this before
 * activation. No cross-task snapshot synchronization or download percentage. */
void ota_service_status(ota_service_status_t *out);
/* Bounded strict parser: schema=1, available bool, exact unsigned kind=1
 * manifest when available. Device policy validation happens before install. */
esp_err_t ota_service_parse_manifest(const char *json, size_t size,
                                     bool *available, ota_manifest_t *manifest);
#if CONFIG_CAB_R1_WSS
/* Sole worker, only after WSS session/target/expiry/generation authorization.
 * json is the strict unsigned-manifest response envelope with available=true.
 * origin and authorization come from authenticated local configuration, NOT
 * the frame. They must remain immutable for the call. No manifest polling.
 * The caller quiesces new business admission through the attempt and reboot.
 * maintenance_safe is mandatory, nonblocking, called UNDER the ADH lease;
 * do not check that lease's own busy flag, reacquire it, or use WSS liveness
 * as command permission. It must reject unresolved UNKNOWN/critical results.
 * ESP_OK = native boot committed, NOT healthy, and never restarts implicitly. */
esp_err_t ota_service_install_announced(const char *json, size_t len, const char *origin,
                                        const char *authorization, uint32_t generation,
                                        bool (*maintenance_safe)(void *), void *ctx);
/* On boot commit keep admission closed; retry this from the same worker if
 * the journal is busy/full. Explicitly restart only after ESP_OK. Idempotent
 * within the current boot; never installs or changes the boot partition. */
esp_err_t ota_service_persist_boot_commit(void);
/* Boot owner only, before worker activation. Call report after event journal
 * init. Reconciliation never changes boot health. Use confirm only with the
 * real bounded startup self-test result; it calls native rollback on failure. */
esp_err_t ota_service_report_boot(void);
esp_err_t ota_service_confirm_boot_health(bool healthy);
#else
/* Legacy regression fixture only; inactive on non-R1 firmware and not linked in R1. */
esp_err_t ota_service_tick(void);
#endif
