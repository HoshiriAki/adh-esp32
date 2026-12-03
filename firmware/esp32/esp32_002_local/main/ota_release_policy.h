#pragma once
/* RELEASE ENGINEERING INPUT, never remotely writable configuration.
 * Override using controlled compiler definitions or an audited release change.
 * No signing private key belongs on a device or in this repository.
 * Counter must be strictly increased for EVERY signed ESP32 release and match
 * the same counter compiled into the new image. Zero/empty values disable OTA.
 * Target must encode exact board + validated hardware revision, not just S3.
 * This module does not claim to replace secure boot against physical reflashing.
 */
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
