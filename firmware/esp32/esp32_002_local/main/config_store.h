#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

/* Blob and console patch layouts stay compatible with v2, including rollback.
 * R1 product policy defaults cellular on only when the authoritative source has
 * no enabled field. A stored v2 zero may be either the old implicit default or
 * an explicit operator choice; preserve it. Changing that policy requires an
 * explicit versioned product migration or authenticated operator configuration. */
#define CONFIG_STORE_SCHEMA 2
#define CONFIG_STORE_PATCH_MAX 4096
#define CONFIG_SETUP_TOKEN_MAX 192
#define CONFIG_SETUP_ORIGIN_MAX 127

typedef enum config_wifi_state_t {
    CONFIG_WIFI_ABSENT, CONFIG_WIFI_CONFIGURED, CONFIG_WIFI_PARTIAL
} config_wifi_state_t;
typedef struct config_setup_candidate_t {
    char ssid[33], password[64], origin[128], site[33], access_key[193];
} config_setup_candidate_t;
typedef struct config_setup_snapshot_t {
    uint32_t revision;
    config_wifi_state_t wifi_state;
    config_setup_candidate_t values;
    char device_id[65], model[33], hw_rev[33];
    bool identity_ready;
    uint8_t protocol;
} config_setup_snapshot_t;

/* One locked, coherent copy; secrets are internal RAM ONLY, never an HTTP DTO.
 * Errors (including uncertain storage) are NOT first-setup/ABSENT evidence. */
esp_err_t config_store_setup_snapshot(config_setup_snapshot_t *out);
/* WPA2 credentials, strict HTTPS DNS origin, site 1..32, device key 32..192
 * visible ASCII bytes (0x21..0x7e). Never truncates. */
esp_err_t config_store_setup_validate(const config_setup_candidate_t *candidate);
/* Internal same-owner RAM lease; not an HTTP/console authorization API.
 * After quiescing consumers, begin MUST use the revision captured immediately
 * after boot config_store_init, before any consumer/console starts. CAS mismatch
 * requires freeze/reboot, never rebase to a newer snapshot. One lease at a time;
 * failures do not clear an existing lease. Ordinary patches are rejected while
 * held; snapshots remain readable. Hold across snapshot/scan/AP/candidate/restore
 * and until reboot after success/uncertain, or complete normal restoration.
 * Only the trusted owner that successfully began may end. End is idempotent;
 * it neither clears uncertain nor reopens a failed store. No durable lease. */
esp_err_t config_store_setup_begin(uint32_t expected_revision);
void config_store_setup_end(void);
/* INTERNAL TRUSTED narrow-domain CAS: requires an active setup lease.
 * Caller MUST establish physical/AP
 * authorization, quiesce maintenance, and perform real two-stage server validation.
 * Does not require/expose local_cfg.token; cannot write identity or protocol.
 * Identity must already be complete/valid and protocol==1. Changes only fields
 * 0/1/8/9/10, using the same atomic storage and uncertain-until-reboot semantics.
 * No live reconfiguration: caller reboots after durable acknowledgement. */
esp_err_t config_store_setup_commit(uint32_t expected_revision,
                                   const config_setup_candidate_t *candidate,
                                   uint32_t *new_revision);
/* Call once after nvs_flash_init_partition("gateway_cfg"), before consumers.
 * Never erases namespaces. Unknown future schemas and corrupt snapshots fail closed.
 * All consumers MUST use these getters, not raw legacy NVS reads. */
esp_err_t config_store_init(void);
esp_err_t config_store_get_str(const char *ns, const char *key, char *out, size_t *size);
esp_err_t config_store_get_u8(const char *ns, const char *key, uint8_t *out);
esp_err_t config_store_get_u16(const char *ns, const char *key, uint16_t *out);
esp_err_t config_store_get_u32(const char *ns, const char *key, uint32_t *out);
esp_err_t config_store_get_i32(const char *ns, const char *key, int32_t *out);
bool config_store_private_lab_enabled(void);
uint32_t config_store_revision(void); /* zero means unavailable */
/* Local authenticated CAS transaction. Patch is CFG2 + count(u8), then entries
 * field-id(u8), type(u8: str=1,u8=2,u16=3,u32=4,i32=5), size(u16 LE), bytes.
 * Numbers are LE. No erase operation. All fields validated before one blob commit.
 * No live reconfiguration: caller reboots AFTER a durable success acknowledgement.
 * A commit error makes this process fail closed until reboot (outcome uncertain).
 * While the internal setup lease is held, patches are rejected without writing.
 * Console keeps CFG_ERROR rejected_or_uncertain (never CFG_OK); operator must
 * finish the setup window or reboot/query config-status, not blindly retry or
 * infer a write succeeded. Setup success/uncertain remains reboot-required.
 * Physical UART possession + existing local_cfg.token authenticates; not remote ERP.
 */
esp_err_t config_store_apply_patch(const char *local_token, uint32_t expected_revision,
                                   const uint8_t *patch, size_t size, uint32_t *new_revision);
/* Registers config-status and config-update TOKEN REV HEX. REPL line limit >=8192.
 * UART console must be local-only, no command history/persistent command logging.
 */
esp_err_t config_store_register_console(void);
