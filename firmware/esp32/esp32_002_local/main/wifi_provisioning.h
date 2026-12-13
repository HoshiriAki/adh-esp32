#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
/* Called after immutable startup consumers, storage, randomness and Wi-Fi.
 * Invalid/unknown Config Store is never first-use. Does not activate controls. */
esp_err_t wifi_provisioning_start(bool controller_started, uint32_t startup_revision);
/* Only after native OTA health confirmation. Enables physical long-press.
 * No remote API can enter this mode. */
void wifi_provisioning_activate(void);
bool wifi_provisioning_active(void);
bool wifi_provisioning_reboot_required(void);
