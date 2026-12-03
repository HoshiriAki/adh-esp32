#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#define CONFIG_STORE_SCHEMA 2
#define CONFIG_STORE_PATCH_MAX 4096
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
 * Physical UART possession + existing local_cfg.token authenticates; not remote ERP.
 */
esp_err_t config_store_apply_patch(const char *local_token, uint32_t expected_revision,
                                   const uint8_t *patch, size_t size, uint32_t *new_revision);
/* Registers config-status and config-update TOKEN REV HEX. REPL line limit >=8192.
 * UART console must be local-only, no command history/persistent command logging.
 */
esp_err_t config_store_register_console(void);
