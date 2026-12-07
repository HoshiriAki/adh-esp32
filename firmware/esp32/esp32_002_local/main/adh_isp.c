#include "adh_isp.h"

void adh_isp_init(adh_isp_t *isp)
{
    if (isp) *isp = (adh_isp_t){.status = {.state = ADH_ISP_IDLE, .result = ESP_OK}};
}
void adh_isp_cancel(adh_isp_t *isp) { if (isp) isp->cancel = true; }
static esp_err_t finish(adh_isp_t *isp, adh_isp_state_t state, esp_err_t result)
{
    isp->status.state = state; isp->status.result = result;
    return result;
}
esp_err_t adh_isp_run(adh_isp_t *isp)
{
    if (!isp) return ESP_ERR_INVALID_ARG;
    if (isp->status.state != ADH_ISP_IDLE) return ESP_ERR_INVALID_STATE;
    /* No supported ISP protocol, entry circuit or UART1 harness. */
    return finish(isp, ADH_ISP_REJECTED, ESP_ERR_NOT_SUPPORTED);
}

#ifdef ADH_ISP_HOST_SIM
#include <string.h>
#include "mbedtls/pk.h"
#include "mbedtls/sha256.h"
#include "mbedtls/version.h"
#if MBEDTLS_VERSION_MAJOR >= 3
#define mbedtls_sha256_ret mbedtls_sha256
#endif

static bool canonical_string(const char *s, size_t capacity)
{
    size_t n = 0;
    while (n < capacity && s[n]) {
        if ((unsigned char)s[n] < 0x21 || (unsigned char)s[n] > 0x7e) return false;
        ++n;
    }
    if (!n || n == capacity) return false;
    while (++n < capacity) if (s[n]) return false;
    return true;
}

static esp_err_t check_legacy_kind2(const adh_isp_sim_manifest_t *m,
                                   const adh_isp_sim_policy_t *policy)
{
    if (!policy->target || !policy->public_key_pem || m->kind != ADH_ISP_SIM_KIND ||
        !m->release_counter || !m->model || m->signature_size < 256 ||
        m->signature_size > ADH_ISP_SIM_SIGNATURE_MAX ||
        !canonical_string(m->target, sizeof m->target) ||
        !canonical_string(m->version, sizeof m->version) ||
        !canonical_string(m->url, sizeof m->url) || strncmp(m->url, "https://", 8) ||
        !m->url[8] || strchr(m->url + 8, '@') || strchr(m->url, '#') || strchr(m->url, '\\'))
        return ESP_ERR_INVALID_ARG;
    if (strcmp(m->target, policy->target) || m->model != policy->model ||
        m->release_counter <= policy->running_release || m->image_size > policy->max_image_size)
        return ESP_ERR_INVALID_VERSION;
    uint8_t canonical[OTA_MANIFEST_WIRE_SIZE], digest[32];
    const uint32_t numbers[] = {m->kind, m->release_counter, m->image_size, m->model};
    uint8_t *p = canonical;
    memcpy(p, "ADHUPD1\0", 8); p += 8;
    for (size_t i = 0; i < sizeof numbers / sizeof *numbers; ++i) {
        uint32_t n = numbers[i];
        *p++ = (uint8_t)(n >> 24); *p++ = (uint8_t)(n >> 16);
        *p++ = (uint8_t)(n >> 8); *p++ = (uint8_t)n;
    }
    memcpy(p, m->target, sizeof m->target); p += sizeof m->target;
    memcpy(p, m->version, sizeof m->version); p += sizeof m->version;
    memcpy(p, m->url, sizeof m->url); p += sizeof m->url;
    memcpy(p, m->sha256, sizeof m->sha256);
    if (mbedtls_sha256_ret(canonical, sizeof canonical, digest, 0)) return ESP_FAIL;
    mbedtls_pk_context key;
    mbedtls_pk_init(&key);
    int rc = mbedtls_pk_parse_public_key(&key, (const unsigned char *)policy->public_key_pem,
                                         strlen(policy->public_key_pem) + 1);
    if (!rc && mbedtls_pk_get_type(&key) == MBEDTLS_PK_RSA && mbedtls_pk_get_bitlen(&key) >= 2048)
        rc = mbedtls_pk_verify(&key, MBEDTLS_MD_SHA256, digest, sizeof digest,
                               m->signature, m->signature_size);
    else rc = -1;
    mbedtls_pk_free(&key);
    return rc ? ESP_ERR_INVALID_CRC : ESP_OK;
}

static esp_err_t validate(adh_isp_t *isp, const adh_isp_sim_manifest_t *m,
                          const adh_isp_sim_policy_t *policy, const void *image, size_t size,
                          const adh_isp_preflight_t *pf, const ota_maintenance_t *lock)
{
    if (!isp) return ESP_ERR_INVALID_ARG;
    if (isp->status.state != ADH_ISP_IDLE) return ESP_ERR_INVALID_STATE;
    isp->status.state = ADH_ISP_VALIDATING;
    if (!m || !policy || !image || !pf || !lock || !lock->acquire || !lock->release)
        return finish(isp, ADH_ISP_REJECTED, ESP_ERR_INVALID_ARG);
    if (isp->cancel) return finish(isp, ADH_ISP_CANCELLED, ESP_ERR_INVALID_STATE);
    if (!size || size > ADH_ISP_MAX_IMAGE || size != m->image_size)
        return finish(isp, ADH_ISP_REJECTED, ESP_ERR_INVALID_SIZE);
    esp_err_t err = check_legacy_kind2(m, policy);
    if (err == ESP_OK) err = ota_digest_verify(image, size, m->sha256);
    if (err != ESP_OK) return finish(isp, ADH_ISP_REJECTED, err);
    if (!pf->supply_safe || !pf->outputs_inhibited || !pf->target_identity_verified ||
        pf->target_model != m->model)
        return finish(isp, ADH_ISP_REJECTED, ESP_ERR_INVALID_STATE);
    isp->status.state = ADH_ISP_READY;
    return ESP_OK;
}
esp_err_t adh_isp_simulate(adh_isp_t *isp, const adh_isp_sim_manifest_t *m,
                           const adh_isp_sim_policy_t *policy, const void *image, size_t size,
                           const adh_isp_preflight_t *pf, const ota_maintenance_t *lock,
                           const adh_isp_sim_device_t *d)
{
    esp_err_t err = validate(isp, m, policy, image, size, pf, lock);
    if (err != ESP_OK) return err;
    if (!d || !d->enter || !d->identify || !d->erase || !d->write || !d->verify || !d->reboot)
        return finish(isp, ADH_ISP_REJECTED, ESP_ERR_INVALID_ARG);
    err = lock->acquire(lock->ctx);
    if (err != ESP_OK) return finish(isp, ADH_ISP_REJECTED, err);
#define STEP(state_, expression_) do { \
    if (isp->cancel) { err = ESP_ERR_INVALID_STATE; goto done; } \
    isp->status.state = state_; err = (expression_); \
    if (err != ESP_OK) goto done; \
} while (0)
    STEP(ADH_ISP_ENTERING, d->enter(d->ctx));
    STEP(ADH_ISP_IDENTIFYING, d->identify(d->ctx, m->model));
    STEP(ADH_ISP_ERASING, d->erase(d->ctx));
    while (isp->status.programmed < size) {
        size_t offset = isp->status.programmed;
        size_t n = size - offset;
        if (n > 128) n = 128;
        STEP(ADH_ISP_PROGRAMMING, d->write(d->ctx, offset, (const uint8_t *)image + offset, n));
        isp->status.programmed += n;
    }
    STEP(ADH_ISP_VERIFYING, d->verify(d->ctx, m->sha256));
    STEP(ADH_ISP_REBOOTING, d->reboot(d->ctx));
#undef STEP
done:
    lock->release(lock->ctx);
    if (isp->cancel && err == ESP_OK) err = ESP_ERR_INVALID_STATE;
    return finish(isp, isp->cancel ? ADH_ISP_CANCELLED :
                  err == ESP_OK ? ADH_ISP_COMPLETE : ADH_ISP_FAILED, err);
}
#endif
