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
#define OTA_MAX_IMAGE_BYTES 0x200000U
#define OTA_MANIFEST_WIRE_SIZE (8 + 4 * 4 + OTA_TARGET_MAX + OTA_VERSION_MAX + OTA_URL_MAX + 32)
typedef enum { OTA_IMAGE_ESP32 = 1 } ota_image_kind_t;
/* Unsigned ESP32 app manifest. Fixed-width strings must be NUL-terminated
 * and zero-filled after the first NUL. */
typedef struct {
    ota_image_kind_t kind;
    uint32_t release_counter;
    uint32_t image_size;
    uint32_t model; /* exact native ESP chip ID for the release profile */
    char target[OTA_TARGET_MAX]; /* exact board+hardware revision */
    char version[OTA_VERSION_MAX];
    char url[OTA_URL_MAX];
    uint8_t sha256[32];
} ota_manifest_t;
typedef struct {
    const char *target;
    uint32_t model;
    uint32_t running_release; /* compiled installed release, never remote supplied */
    const char *running_version; /* native running app description, never remote supplied */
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
/* Structural validation is independent of the selected device policy. */
esp_err_t ota_manifest_check_fields(const ota_manifest_t *m);
/* Canonical encoding for comparison fixtures only; it is not authenticated. */
esp_err_t ota_manifest_encode(const ota_manifest_t *m, uint8_t out[OTA_MANIFEST_WIRE_SIZE]);
esp_err_t ota_manifest_validate(const ota_manifest_t *m, const ota_policy_t *policy);
esp_err_t ota_digest_verify(const void *image, size_t size, const uint8_t expected[32]);
/* Synchronous worker-only call; no reboot. Boot partition changes ONLY after
 * policy, exact length, digest and native ESP image checks.
 * Optional manifest_rejected is true ONLY when entry manifest validation fails;
 * other failures (including downloaded image digest) leave it false. */
esp_err_t ota_manager_install(const ota_manifest_t *m, const ota_policy_t *policy,
                              const ota_transport_t *transport,
                              const ota_maintenance_t *maintenance,
                              bool *manifest_rejected);
#if CONFIG_CAB_R1_WSS
typedef struct {
    uint32_t slot_subtype;
    uint8_t elf_sha256[32]; /* IDF app description from the checked destination */
} ota_boot_image_t;
typedef enum {
    OTA_BOOT_NOT_SELECTED, OTA_BOOT_PENDING_VERIFY, OTA_BOOT_VALID, OTA_BOOT_ROLLED_BACK
} ota_boot_image_state_t;
typedef struct {
    void *ctx;
    esp_err_t (*downloaded)(void *ctx); /* exact length; still awaiting integrity checks */
    /* Exact bytes, digest, native format and app description validated; callback
     * persists attempt metadata and may refuse commit. Currentness is checked
     * again after callback, immediately before changing the boot partition. */
    esp_err_t (*integrity_checked)(void *ctx, const ota_boot_image_t *image);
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
