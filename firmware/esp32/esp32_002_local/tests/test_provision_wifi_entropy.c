/* Real runtime_random.c + real native mbedTLS CTR_DRBG. Only hardware/RTOS
 * boundaries are mocked. Prediction resistance forces EVERY fill to reseed,
 * so transition rejection cannot pass using already-buffered DRBG output. */
#include "test_provision_wifi_stubs.h"
#include "runtime_random.c"
#include <stdio.h>

static int mutex_locked, entropy_calls, sar_windows;
static bool sar_enabled, rf_on, awake;
static unsigned seed_counter;
SemaphoreHandle_t xSemaphoreCreateMutex(void) { return &mutex_locked; }
int xSemaphoreTake(SemaphoreHandle_t m, TickType_t ticks)
{ (void)ticks; assert(m==&mutex_locked && !mutex_locked); mutex_locked=1; return pdTRUE; }
int xSemaphoreGive(SemaphoreHandle_t m)
{ assert(m==&mutex_locked && mutex_locked); mutex_locked=0; return pdTRUE; }
void vSemaphoreDelete(SemaphoreHandle_t m) { assert(m==&mutex_locked && !mutex_locked); }
void bootloader_random_enable(void)
{ assert(!rf_on && !sar_enabled); sar_enabled=true; ++sar_windows; }
void bootloader_random_disable(void)
{ assert(sar_enabled && !rf_on); sar_enabled=false; }
void esp_fill_random(void *output, size_t size)
{
    assert(sar_enabled || (rf_on && awake));
    assert(!(sar_enabled && rf_on));
    ++entropy_calls;
    unsigned char *p=output;
    for(size_t i=0;i<size;++i) p[i]=(unsigned char)++seed_counter;
}
static void rejected_reseed(void)
{
    unsigned char output[32];
    int before=entropy_calls, windows=sar_windows;
    assert(runtime_random_fill(output,sizeof output)==ESP_FAIL);
    assert(entropy_calls==before && sar_windows==windows && !sar_enabled && !mutex_locked);
}
static void accepted_reseed(bool sar)
{
    unsigned char output[32];
    int before=entropy_calls, windows=sar_windows;
    assert(runtime_random_fill(output,sizeof output)==ESP_OK);
    assert(entropy_calls>before && sar_windows==windows+(sar ? 1 : 0));
    assert(!sar_enabled && !mutex_locked);
}
int main(void)
{
    unsigned char output[32];
    assert(runtime_random_fill(output,sizeof output)==ESP_ERR_INVALID_STATE);
    assert(runtime_random_init()==ESP_OK && entropy_calls>0 && !sar_enabled);
    mbedtls_ctr_drbg_set_prediction_resistance(&drbg,MBEDTLS_CTR_DRBG_PR_ON);
    rejected_reseed(); /* Initial WiFi startup has not completed. */
    runtime_random_wifi_started(false);
    accepted_reseed(true); /* Confirm temporary SAR is usable with known RF off. */
    runtime_random_wifi_transition_begin();
    rejected_reseed(); /* Start not called yet: neither SAR nor RF qualifies. */
    rf_on=true;
    rejected_reseed(); /* RF started but power-save is not qualified. */
    rejected_reseed(); /* PS_NONE failure leaves transition closed. */
    awake=true;
    rejected_reseed(); /* Even awake RF requires explicit successful completion. */
    runtime_random_wifi_started(true);
    accepted_reseed(false);
    accepted_reseed(false); /* Failed stop retains qualified awake RF, never SAR. */
    rf_on=false;
    awake=false;
    runtime_random_wifi_started(false);
    accepted_reseed(true);
    runtime_random_wifi_transition_begin();
    rf_on=true; /* Failed start plus failed cleanup: RF state unknown/unqualified. */
    rejected_reseed();
    rf_on=false;
    runtime_random_wifi_started(false); /* Confirmed rollback permits SAR again. */
    accepted_reseed(true);
    mbedtls_ctr_drbg_free(&drbg);
    puts("provision WiFi entropy: REAL runtime_random + mbedTLS forced reseed transition/PS-failure/SAR exclusion passed");
    return 0;
}
