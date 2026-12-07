#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#ifdef ESP_PLATFORM
#include "sdkconfig.h"
#endif

#define OTA_TARGET_MAX 48
#define OTA_VERSION_MAX 32
#define OTA_URL_MAX 256
#define OTA_SIGNATURE_MAX 512
#define OTA_MANIFEST_WIRE_SIZE (8 + 4 * 4 + OTA_TARGET_MAX + OTA_VERSION_MAX + OTA_URL_MAX + 32)
typedef enum { OTA_IMAGE_ESP32 = 1, OTA_IMAGE_ADH = 2 } ota_image_kind_t;
/* Signed canonical v1 manifest. No pointers/padding are included in the signature.
 * All strings must be NUL-terminated and zero-filled after the first NUL. */
typedef struct {
    ota_image_kind_t kind;
    uint32_t release_counter;
    uint32_t image_size;
    uint32_t model; /* ESP chip ID / STC model discriminator chosen by release policy */
    char target[OTA_TARGET_MAX]; /* exact provisioned board+hardware revision */
    char version[OTA_VERSION_MAX];
    char url[OTA_URL_MAX];
    uint8_t sha256[32];
    uint8_t signature[OTA_SIGNATURE_MAX]; /* RSA PKCS#1 v1.5 SHA-256 */
    size_t signature_size;
} ota_manifest_t;
typedef struct {
    const char *target;
    uint32_t model;
    uint32_t running_release; /* trusted installed release, never remote supplied */
    uint32_t max_image_size;
    const char *public_key_pem; /* provisioned pinned RSA >=2048 public key, NOT manifest data */
} ota_policy_t;
/* HTTPS implementation is owned by network_manager. Must authenticate server,
 * verify certificate+hostname, use shared device credentials, bound timeouts,
 * reject redirects, and bind the stream to one immutable network generation.
 * read: >0 bytes, 0 EOF, <0 error. valid must turn false on generation expiry. */
typedef struct {
    void *ctx;
    esp_err_t (*open)(void *ctx, const char *url, void **stream);
    int (*read)(void *stream, void *buffer, size_t size);
    bool (*valid)(void *stream);
    void (*close)(void *stream);
} ota_transport_t;
typedef struct {
    void *ctx;
    esp_err_t (*acquire)(void *ctx); /* exclusive ADH/OTA maintenance lease */
    void (*release)(void *ctx); /* same task; always called on acquired paths */
} ota_maintenance_t;
/* Pure canonical encoding is also used by offline release signing tools. */
esp_err_t ota_manifest_encode(const ota_manifest_t *m, uint8_t out[OTA_MANIFEST_WIRE_SIZE]);
esp_err_t ota_manifest_verify(const ota_manifest_t *m, const ota_policy_t *policy,
                              ota_image_kind_t expected_kind);
esp_err_t ota_digest_verify(const void *image, size_t size, const uint8_t expected[32]);
/* Synchronous worker-only call; no reboot. Boot partition changes ONLY after
 * signature, target, exact length, digest and native ESP image validation.
 * Optional manifest_rejected is true ONLY when entry manifest verification fails;
 * other failures (including downloaded image digest) leave it false. */
esp_err_t ota_manager_install(const ota_manifest_t *m, const ota_policy_t *policy,
                              const ota_transport_t *transport,
                              const ota_maintenance_t *maintenance,
                              bool *manifest_rejected);
#if CONFIG_CAB_R1_WSS
typedef struct {
    uint32_t slot_subtype;
    uint8_t elf_sha256[32]; /* IDF app description from the verified destination */
} ota_boot_image_t;
typedef enum {
    OTA_BOOT_NOT_SELECTED, OTA_BOOT_PENDING_VERIFY, OTA_BOOT_VALID, OTA_BOOT_ROLLED_BACK
} ota_boot_image_state_t;
typedef struct {
    void *ctx;
    esp_err_t (*downloaded)(void *ctx); /* exact length; still awaiting verification */
    /* Exact bytes, digest, native format and app description validated; callback
     * persists attempt metadata and may refuse commit. Currentness is checked
     * again after callback, immediately before changing the boot partition. */
    esp_err_t (*verified)(void *ctx, const ota_boot_image_t *image);
} ota_install_observer_t;
esp_err_t ota_manager_install_observed(const ota_manifest_t *m, const ota_policy_t *policy,
                                       const ota_transport_t *transport,
                                       const ota_maintenance_t *maintenance,
                                       const ota_install_observer_t *observer);
/* Query native boot state for an exact validated slot image, not any old slot. */
esp_err_t ota_manager_observe_boot(const ota_boot_image_t *image, ota_boot_image_state_t *state);
#endif
/* Call at boot before allowing more OTA; true iff pending rollback validation. */
esp_err_t ota_manager_pending(bool *pending);
/* Main must pass a real configuration/storage/task self-test result. No ADH
 * online requirement. A separate bounded boot timer must call this with false
 * on failure/timeout; it rolls back+reboots using ESP-IDF. */
esp_err_t ota_manager_confirm_health(bool healthy);
