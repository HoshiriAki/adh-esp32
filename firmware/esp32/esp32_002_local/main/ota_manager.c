#include "ota_manager.h"
#include "erp_https.h"
#include <string.h>
#include "esp_app_desc.h"
#include "esp_flash.h"
#include "esp_ota_ops.h"
#include "sdkconfig.h"
#include "mbedtls/sha256.h"
#include "mbedtls/version.h"
#if MBEDTLS_VERSION_MAJOR >= 3
#define mbedtls_sha256_ret mbedtls_sha256
#define mbedtls_sha256_starts_ret mbedtls_sha256_starts
#define mbedtls_sha256_update_ret mbedtls_sha256_update
#define mbedtls_sha256_finish_ret mbedtls_sha256_finish
#endif

/* IDF health confirmation can burn secure-version eFuse under this option.
 * This software-only updater deliberately refuses that configuration. */
#if defined(CONFIG_BOOTLOADER_APP_ANTI_ROLLBACK) && CONFIG_BOOTLOADER_APP_ANTI_ROLLBACK
#error "OTA manager does not authorize eFuse anti-rollback operations"
#endif

static size_t bounded_text_length(const char *s, size_t capacity)
{
    if (!s) return 0;
    size_t n = 0;
    while (n < capacity && s[n]) {
        if ((unsigned char)s[n] < 0x21 || (unsigned char)s[n] > 0x7e) return 0;
        ++n;
    }
    return n == capacity ? 0 : n;
}

static bool canonical_string(const char *s, size_t capacity)
{
    size_t n = bounded_text_length(s, capacity);
    if (!n) return false;
    while (++n < capacity) if (s[n]) return false;
    return true;
}

esp_err_t ota_manifest_check_fields(const ota_manifest_t *m)
{
    if (!m || m->kind != OTA_IMAGE_ESP32 || !m->release_counter || !m->model ||
        !m->image_size || !canonical_string(m->target, sizeof m->target) ||
        !canonical_string(m->version, sizeof m->version) ||
        !canonical_string(m->url, sizeof m->url) || strncmp(m->url, "https://", 8))
        return ESP_ERR_INVALID_ARG;
    if (m->image_size > OTA_MAX_IMAGE_BYTES) return ESP_ERR_INVALID_SIZE;
    const char *path = strchr(m->url + 8, '/');
    char origin[128];
    if (!path || (size_t)(path - m->url) >= sizeof origin) return ESP_ERR_INVALID_ARG;
    size_t n = (size_t)(path - m->url);
    memcpy(origin, m->url, n);
    origin[n] = '\0';
    return https_ota_origin_matches(origin, m->url) ? ESP_OK : ESP_ERR_INVALID_ARG;
}
static void put32(uint8_t **p, uint32_t n)
{
    *(*p)++ = (uint8_t)(n >> 24); *(*p)++ = (uint8_t)(n >> 16);
    *(*p)++ = (uint8_t)(n >> 8); *(*p)++ = (uint8_t)n;
}
esp_err_t ota_manifest_encode(const ota_manifest_t *m, uint8_t out[OTA_MANIFEST_WIRE_SIZE])
{
    if (!out) return ESP_ERR_INVALID_ARG;
    esp_err_t err = ota_manifest_check_fields(m);
    if (err != ESP_OK) return err;
    uint8_t *p = out;
    memcpy(p, "ADHUPD1\0", 8); p += 8;
    put32(&p, (uint32_t)m->kind); put32(&p, m->release_counter);
    put32(&p, m->image_size); put32(&p, m->model);
    memcpy(p, m->target, sizeof m->target); p += sizeof m->target;
    memcpy(p, m->version, sizeof m->version); p += sizeof m->version;
    memcpy(p, m->url, sizeof m->url); p += sizeof m->url;
    memcpy(p, m->sha256, sizeof m->sha256);
    return ESP_OK;
}
esp_err_t ota_manifest_validate(const ota_manifest_t *m, const ota_policy_t *policy)
{
    if (!policy || !policy->model || !policy->running_release ||
        !bounded_text_length(policy->target, OTA_TARGET_MAX) ||
        !bounded_text_length(policy->running_version, OTA_VERSION_MAX)) return ESP_ERR_INVALID_ARG;
    esp_err_t err = ota_manifest_check_fields(m);
    if (err != ESP_OK) return err;
    /* Versions are opaque native image labels, never semver-ordered. Only
     * the compiled release counter orders distinct releases. */
    if (strcmp(m->target, policy->target) || m->model != policy->model ||
        m->release_counter <= policy->running_release || !strcmp(m->version, policy->running_version))
        return ESP_ERR_INVALID_VERSION;
    return ESP_OK;
}
esp_err_t ota_digest_verify(const void *image, size_t size, const uint8_t expected[32])
{
    uint8_t hash[32], diff = 0;
    if (!image || !size || !expected) return ESP_ERR_INVALID_ARG;
    if (mbedtls_sha256_ret(image, size, hash, 0)) return ESP_FAIL;
    for (size_t i = 0; i < sizeof hash; ++i) diff |= hash[i] ^ expected[i];
    return diff ? ESP_ERR_INVALID_CRC : ESP_OK;
}
esp_err_t ota_manager_pending(bool *pending)
{
    if (!pending) return ESP_ERR_INVALID_ARG;
    *pending = false;
    const esp_partition_t *running = esp_ota_get_running_partition();
    if (!running) return ESP_ERR_INVALID_STATE;
    esp_ota_img_states_t state;
    esp_err_t err = esp_ota_get_state_partition(running, &state);
    if (err == ESP_ERR_NOT_SUPPORTED && running->subtype == ESP_PARTITION_SUBTYPE_APP_FACTORY)
        return ESP_OK;
    if (err == ESP_OK) *pending = state == ESP_OTA_IMG_PENDING_VERIFY;
    return err;
}
esp_err_t ota_manager_confirm_health(bool healthy)
{
    bool pending;
    esp_err_t err = ota_manager_pending(&pending);
    if (err != ESP_OK || !pending) return err;
    return healthy ? esp_ota_mark_app_valid_cancel_rollback()
                   : esp_ota_mark_app_invalid_rollback_and_reboot();
}
#if CONFIG_CAB_R1_WSS
esp_err_t ota_manager_observe_boot(const ota_boot_image_t *image, ota_boot_image_state_t *state)
{
    if (!image || !state || (image->slot_subtype != ESP_PARTITION_SUBTYPE_APP_OTA_0 &&
                             image->slot_subtype != ESP_PARTITION_SUBTYPE_APP_OTA_1))
        return ESP_ERR_INVALID_ARG;
    *state = OTA_BOOT_NOT_SELECTED;
    const esp_partition_t *slot = esp_partition_find_first(ESP_PARTITION_TYPE_APP, image->slot_subtype, NULL);
    const esp_partition_t *running = esp_ota_get_running_partition();
    if (!slot || !running) return ESP_ERR_INVALID_STATE;
    const bool active = slot->address == running->address;
    esp_ota_img_states_t native;
    esp_err_t err = esp_ota_get_state_partition(slot, &native);
    if (err == ESP_ERR_NOT_FOUND && !active) return ESP_OK;
    if (err != ESP_OK) return err;
    if (!active && native != ESP_OTA_IMG_INVALID && native != ESP_OTA_IMG_ABORTED) return ESP_OK;
    const esp_app_desc_t *desc;
    esp_app_desc_t offline;
    if (active) desc = esp_app_get_description();
    else {
        err = esp_ota_get_partition_description(slot, &offline);
        if (err != ESP_OK) return err;
        desc = &offline;
    }
    if (!desc || memcmp(image->elf_sha256, desc->app_elf_sha256, sizeof image->elf_sha256))
        return ESP_ERR_INVALID_VERSION;
    if (!active) *state = OTA_BOOT_ROLLED_BACK;
    else if (native == ESP_OTA_IMG_PENDING_VERIFY) *state = OTA_BOOT_PENDING_VERIFY;
    else if (native == ESP_OTA_IMG_VALID) *state = OTA_BOOT_VALID;
    else return ESP_ERR_INVALID_STATE;
    return ESP_OK;
}
#endif

static esp_err_t ota_install(const ota_manifest_t *m, const ota_policy_t *policy,
                             const ota_transport_t *t, const ota_maintenance_t *lock,
#if CONFIG_CAB_R1_WSS
                             const ota_install_observer_t *observer,
#endif
                             bool *manifest_rejected)
{
    if (manifest_rejected) *manifest_rejected = false;
#if !defined(CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE) || !CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE
    (void)m; (void)policy; (void)t; (void)lock;
#if CONFIG_CAB_R1_WSS
    (void)observer;
#endif
    return ESP_ERR_NOT_SUPPORTED;
#else
    if (!t || !t->open || !t->read || !t->valid || !t->close ||
        !lock || !lock->acquire || !lock->release) return ESP_ERR_INVALID_ARG;
    esp_err_t err = ota_manifest_validate(m, policy);
    if (err != ESP_OK) {
        if (manifest_rejected) *manifest_rejected = true;
        return err;
    }
    bool pending;
    err = ota_manager_pending(&pending);
    if (err != ESP_OK || pending) return err == ESP_OK ? ESP_ERR_INVALID_STATE : err;
    uint32_t flash_size = 0;
    err = esp_flash_get_size(NULL, &flash_size);
    if (err != ESP_OK) return err;
    /* Supplied migration layout preserves legacy NVS and factory addresses. */
    if (flash_size < 8U * 1024 * 1024) return ESP_ERR_INVALID_SIZE;
    const esp_partition_t *running = esp_ota_get_running_partition();
    const esp_partition_t *dest = esp_ota_get_next_update_partition(NULL);
    const esp_partition_t *slot0 = esp_partition_find_first(ESP_PARTITION_TYPE_APP,
                                             ESP_PARTITION_SUBTYPE_APP_OTA_0, NULL);
    const esp_partition_t *slot1 = esp_partition_find_first(ESP_PARTITION_TYPE_APP,
                                             ESP_PARTITION_SUBTYPE_APP_OTA_1, NULL);
    if (!running || !dest || !slot0 || !slot1 || dest->address == running->address ||
        dest->size < m->image_size || dest->address > flash_size ||
        dest->size > flash_size - dest->address) return ESP_ERR_INVALID_SIZE;
    const esp_partition_t *approved_dest = dest->subtype == ESP_PARTITION_SUBTYPE_APP_OTA_0 ? slot0 :
                                           dest->subtype == ESP_PARTITION_SUBTYPE_APP_OTA_1 ? slot1 : NULL;
    if (!approved_dest || dest->address != approved_dest->address || dest->size != approved_dest->size)
        return ESP_ERR_INVALID_SIZE;
#if CONFIG_CAB_R1_WSS
    if (observer) {
        /* The approved R1 layout is app-only OTA and preserves the exact
         * factory bounds. This does not validate the factory recovery image. */
        const esp_partition_t *factory = esp_partition_find_first(ESP_PARTITION_TYPE_APP,
                                                ESP_PARTITION_SUBTYPE_APP_FACTORY, NULL);
        if (!factory || factory->address != 0x10000 || factory->size != 0x100000 ||
            slot0->address != 0x120000 || slot0->size != OTA_MAX_IMAGE_BYTES ||
            slot1->address != 0x320000 || slot1->size != OTA_MAX_IMAGE_BYTES)
            return ESP_ERR_INVALID_SIZE;
    }
#endif
    err = lock->acquire(lock->ctx);
    if (err != ESP_OK) return err;
    void *stream = NULL;
    esp_ota_handle_t handle = 0;
    bool begun = false;
    mbedtls_sha256_context sha;
    mbedtls_sha256_init(&sha);
    err = t->open(t->ctx, m->url, &stream);
    if (err != ESP_OK) goto cleanup;
    if (!stream || !t->valid(stream)) { err = ESP_ERR_INVALID_STATE; goto cleanup; }
    err = esp_ota_begin(dest, m->image_size, &handle);
    if (err != ESP_OK) {
        /* IDF may allocate an out handle before a partition erase fails. */
        if (handle) esp_ota_abort(handle);
        goto cleanup;
    }
    begun = true;
    if (mbedtls_sha256_starts_ret(&sha, 0)) { err = ESP_FAIL; goto cleanup; }
    uint8_t buffer[1024], digest[32];
    uint32_t received = 0;
    for (;;) {
        int n = t->read(stream, buffer, sizeof buffer);
        if (!t->valid(stream)) { err = ESP_ERR_INVALID_STATE; goto cleanup; }
        if (n < 0) { err = ESP_FAIL; goto cleanup; }
        if (n == 0) break;
        if ((size_t)n > sizeof buffer || (uint32_t)n > m->image_size - received) {
            err = ESP_ERR_INVALID_SIZE; goto cleanup;
        }
        if (mbedtls_sha256_update_ret(&sha, buffer, (size_t)n)) { err = ESP_FAIL; goto cleanup; }
        err = esp_ota_write(handle, buffer, (size_t)n);
        if (err != ESP_OK) goto cleanup;
        received += (uint32_t)n;
    }
    if (received != m->image_size) { err = ESP_ERR_INVALID_SIZE; goto cleanup; }
#if CONFIG_CAB_R1_WSS
    if (observer && (err = observer->downloaded(observer->ctx)) != ESP_OK) goto cleanup;
#endif
    if (mbedtls_sha256_finish_ret(&sha, digest)) { err = ESP_FAIL; goto cleanup; }
    if (memcmp(digest, m->sha256, 32)) { err = ESP_ERR_INVALID_CRC; goto cleanup; }
    err = esp_ota_end(handle); /* consumes handle even on failure */
    begun = false;
    if (err != ESP_OK) goto cleanup;
    esp_app_desc_t desc;
    err = esp_ota_get_partition_description(dest, &desc);
    if (err != ESP_OK) goto cleanup;
    const esp_app_desc_t *current = esp_app_get_description();
    if (!current || strncmp(desc.project_name, current->project_name, sizeof desc.project_name) ||
        strncmp(desc.version, m->version, sizeof desc.version)) {
        err = ESP_ERR_INVALID_VERSION; goto cleanup;
    }
#if CONFIG_CAB_R1_WSS
    if (observer) {
        if (!t->valid(stream)) { err = ESP_ERR_INVALID_STATE; goto cleanup; }
        if (dest->subtype != ESP_PARTITION_SUBTYPE_APP_OTA_0 &&
            dest->subtype != ESP_PARTITION_SUBTYPE_APP_OTA_1) { err = ESP_ERR_INVALID_STATE; goto cleanup; }
        ota_boot_image_t image = {.slot_subtype = dest->subtype};
        memcpy(image.elf_sha256, desc.app_elf_sha256, sizeof image.elf_sha256);
        err = observer->integrity_checked(observer->ctx, &image);
        if (err != ESP_OK) goto cleanup;
    }
#endif
    if (!t->valid(stream)) { err = ESP_ERR_INVALID_STATE; goto cleanup; }
    err = esp_ota_set_boot_partition(dest);
cleanup:
    if (begun) esp_ota_abort(handle);
    if (stream) t->close(stream);
    mbedtls_sha256_free(&sha);
    lock->release(lock->ctx);
    return err;
#endif
}

esp_err_t ota_manager_install(const ota_manifest_t *m, const ota_policy_t *policy,
                              const ota_transport_t *t, const ota_maintenance_t *lock,
                              bool *manifest_rejected)
{
    return ota_install(m, policy, t, lock,
#if CONFIG_CAB_R1_WSS
                       NULL,
#endif
                       manifest_rejected);
}

#if CONFIG_CAB_R1_WSS
esp_err_t ota_manager_install_observed(const ota_manifest_t *m, const ota_policy_t *policy,
                                       const ota_transport_t *t, const ota_maintenance_t *lock,
                                       const ota_install_observer_t *observer)
{
    if (!observer || !observer->downloaded || !observer->integrity_checked) return ESP_ERR_INVALID_ARG;
    return ota_install(m, policy, t, lock, observer, NULL);
}
#endif
