#pragma once
#include "sdkconfig.h"
#include "ota_manager.h"
/* RELEASE ENGINEERING INPUT, never remotely writable configuration.
 * R1 official builds require an approved external header. Pass its quoted
 * absolute path as OTA_RELEASE_POLICY_HEADER. That header must define the four
 * OTA_RELEASE_* constants below; never put signing private keys on a device.
 * Counter must strictly increase for EVERY signed application release and
 * equal the counter in that application's signed manifest. The target is the
 * exact hardware target/revision approved by release engineering, not just S3.
 * Legacy host fixtures may still provide the individual compiler definitions.
 * This module does not replace secure boot against physical reflashing.
 */
#ifdef OTA_RELEASE_POLICY_HEADER
#include OTA_RELEASE_POLICY_HEADER
#endif

#if CONFIG_CAB_R1_WSS && !CONFIG_CAB_R1_OTA_TEST_BUILD
#if !defined(OTA_RELEASE_POLICY_HEADER) || !defined(OTA_RELEASE_TARGET) || \
    !defined(OTA_RELEASE_MODEL) || !defined(OTA_RELEASE_COUNTER) || \
    !defined(OTA_RELEASE_PUBLIC_KEY_PEM)
#error "Official R1 OTA requires an approved external target, RSA public key, model and release counter"
#else
_Static_assert(sizeof(OTA_RELEASE_TARGET "") > 1 && sizeof(OTA_RELEASE_TARGET "") <= OTA_TARGET_MAX,
               "Official R1 OTA requires a nonempty, bounded literal target");
_Static_assert(sizeof(OTA_RELEASE_PUBLIC_KEY_PEM "") > sizeof("-----BEGIN PUBLIC KEY-----"),
               "Official R1 OTA requires a nonempty RSA public key PEM literal");
_Static_assert(OTA_RELEASE_MODEL > 0 && OTA_RELEASE_MODEL <= UINT32_MAX,
               "Official R1 OTA model must be a positive uint32");
_Static_assert(OTA_RELEASE_COUNTER > 0 && OTA_RELEASE_COUNTER <= UINT32_MAX,
               "Official R1 OTA release counter must be a positive uint32");
#endif
#if !CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE
#error "Official R1 OTA requires native ESP-IDF rollback support"
#endif
#endif

#ifndef OTA_RELEASE_TARGET
#define OTA_RELEASE_TARGET ""
#endif
#ifndef OTA_RELEASE_MODEL
#define OTA_RELEASE_MODEL 0U
#endif
#ifndef OTA_RELEASE_COUNTER
#define OTA_RELEASE_COUNTER 0U
#endif
#ifndef OTA_RELEASE_PUBLIC_KEY_PEM
#define OTA_RELEASE_PUBLIC_KEY_PEM ""
#endif
