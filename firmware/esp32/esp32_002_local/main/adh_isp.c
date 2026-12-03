#include "adh_isp.h"
#include <string.h>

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
static esp_err_t validate(adh_isp_t *isp, const ota_manifest_t *m,
                          const ota_policy_t *policy, const void *image, size_t size,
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
    esp_err_t err = ota_manifest_verify(m, policy, OTA_IMAGE_ADH);
    if (err == ESP_OK) err = ota_digest_verify(image, size, m->sha256);
    if (err != ESP_OK) return finish(isp, ADH_ISP_REJECTED, err);
    if (!pf->supply_safe || !pf->outputs_inhibited || !pf->target_identity_verified ||
        pf->target_model != m->model)
        return finish(isp, ADH_ISP_REJECTED, ESP_ERR_INVALID_STATE);
    isp->status.state = ADH_ISP_READY;
    return ESP_OK;
}
esp_err_t adh_isp_run(adh_isp_t *isp, const ota_manifest_t *m,
                      const ota_policy_t *policy, const void *image, size_t size,
                      const adh_isp_preflight_t *pf, const ota_maintenance_t *lock)
{
    esp_err_t err = validate(isp, m, policy, image, size, pf, lock);
    if (err != ESP_OK) return err;
    /* No protocol descriptor, ISP entry circuit or UART1 harness is verified.
     * Deliberately do not acquire hardware, reset the MCU, or send Modbus. */
    return finish(isp, ADH_ISP_REJECTED, ESP_ERR_NOT_SUPPORTED);
}
#ifdef ADH_ISP_HOST_SIM
esp_err_t adh_isp_simulate(adh_isp_t *isp, const ota_manifest_t *m,
                           const ota_policy_t *policy, const void *image, size_t size,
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
