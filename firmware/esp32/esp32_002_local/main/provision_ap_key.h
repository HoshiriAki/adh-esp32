#pragma once

#include <stddef.h>
#include "esp_err.h"

#define PROVISION_AP_KEY_PASSWORD_CAPACITY 64u

/** Load or durably create this device's fixed provisioning WPA2 passphrase.
 *
 * Success writes 16..63 visible ASCII characters (0x21..0x7e), then NUL.
 * password must point to capacity writable bytes; capacity must be >= 64.
 * Failure clears all capacity bytes when password is non-NULL.
 *
 * The caller initializes default NVS (and runtime_random for default creation).
 * A single provisioning owner must serialize all calls (including across tasks);
 * this helper does not provide a concurrent create transaction or reset API.
 * Existing values are read-only and never call an initializer or require entropy.
 * Only an absent namespace/key permits creation; malformed data and uncertain I/O
 * fail closed. Default builds generate 16 random bytes, encoded as 32 lowercase
 * hex characters. An explicitly enabled external initializer replaces this
 * generation, and its errors NEVER fall back to random generation.
 *
 * setup_ap/password_v1 holds raw ASCII bytes without NUL, via nvs_set_blob.
 * Creation requires commit followed by close/reopen read-only and byte-for-byte
 * verification before returning it. Any failure after attempting nvs_set_blob
 * latches this boot fail-closed; subsequent valid calls return
 * ESP_ERR_INVALID_STATE until reboot. NVS writes are not rolled back by close,
 * even if set/commit reported an error. After reboot the persisted value is read
 * normally; no erase/recovery or migration of the undeployed psk_v1 is attempted.
 *
 * This is persistence, not protection against physical flash extraction: default
 * NVS is NOT encrypted unless flash/NVS encryption is separately configured.
 * Never log, return via HTTP, or otherwise expose the password without an
 * explicitly authorized local onboarding channel. This helper emits no logs.
 */
esp_err_t provision_ap_key_load_or_create(char *password, size_t capacity);

#if defined(PROVISION_AP_KEY_EXTERNAL_INITIALIZER) && PROVISION_AP_KEY_EXTERNAL_INITIALIZER
/* Supplied by a separately managed local build source, not by this module.
 * Write a NUL-terminated 16..63 visible-ASCII initial passphrase or return error.
 * Called only on confirmed absence; capacity is 64. No random fallback exists.
 */
esp_err_t provision_ap_key_initial(char *password, size_t capacity);
#endif
