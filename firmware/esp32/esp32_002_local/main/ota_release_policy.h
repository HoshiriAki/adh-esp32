#pragma once
#include "sdkconfig.h"

/* Ordinary application metadata: no release key, publisher authentication or
 * hardware anti-rollback input. YN038 V1.1 / ESP32-S3 is the actual PR #23
 * Huangpu target; the model is the native ESP-IDF image chip discriminator. */
#if defined(ESP_PLATFORM) && CONFIG_CAB_R1_OTA_YN038_V11
#include "esp_app_format.h"
#define OTA_RELEASE_TARGET "YN038-V1.1"
#define OTA_RELEASE_MODEL ESP_CHIP_ID_ESP32S3
#define OTA_RELEASE_COUNTER CONFIG_CAB_R1_OTA_RELEASE_COUNTER
#if !CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE
#error "YN038 application OTA requires native ESP-IDF rollback support"
#endif
#endif

/* Unknown board profiles never get guessed identity; host OTA fixtures can
 * inject nonsensitive metadata for their simulated target. */
#ifndef OTA_RELEASE_TARGET
#define OTA_RELEASE_TARGET ""
#endif
#ifndef OTA_RELEASE_MODEL
#define OTA_RELEASE_MODEL 0U
#endif
#ifndef OTA_RELEASE_COUNTER
#define OTA_RELEASE_COUNTER 0U
#endif
