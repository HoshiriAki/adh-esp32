#include "runtime_random.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "mbedtls/ctr_drbg.h"
#include <assert.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* This tests the real C component + real mbedTLS CTR-DRBG. Only physical
 * entropy, startup faults, and FreeRTOS primitives are deterministic fakes. */
static int sar_enabled, radio_active, enables, disables, entropy_calls;
static int fail_seed, fail_mutex, fail_random_call, random_calls;
static size_t largest_request;
static uint64_t entropy_state = UINT64_C(0x24137e4386429b5f);
static mbedtls_ctr_drbg_context *real_context;

SemaphoreHandle_t xSemaphoreCreateMutex(void)
{
    if (fail_mutex) return NULL;
    pthread_mutex_t *m = malloc(sizeof *m); assert(m);
    assert(pthread_mutex_init(m, NULL) == 0); return m;
}
int xSemaphoreTake(SemaphoreHandle_t m, unsigned timeout)
{ (void)timeout; assert(m); assert(pthread_mutex_lock(m) == 0); return pdTRUE; }
int xSemaphoreGive(SemaphoreHandle_t m)
{ assert(m); assert(pthread_mutex_unlock(m) == 0); return pdTRUE; }
void vSemaphoreDelete(SemaphoreHandle_t m)
{ assert(m); assert(pthread_mutex_destroy(m) == 0); free(m); }
void bootloader_random_enable(void)
{ assert(!sar_enabled && !radio_active); sar_enabled = 1; ++enables; }
void bootloader_random_disable(void)
{ assert(sar_enabled && !radio_active); sar_enabled = 0; ++disables; }
void esp_fill_random(void *out, size_t size)
{
    assert(sar_enabled || radio_active); ++entropy_calls;
    unsigned char *p = out;
    /* Deliberately reproducible, NOT a claim about host/hardware entropy quality. */
    while (size--) {
        entropy_state ^= entropy_state << 13;
        entropy_state ^= entropy_state >> 7;
        entropy_state ^= entropy_state << 17;
        *p++ = (unsigned char)entropy_state;
    }
}
int __real_mbedtls_ctr_drbg_seed(mbedtls_ctr_drbg_context *,
    int (*)(void *, unsigned char *, size_t), void *, const unsigned char *, size_t);
int __wrap_mbedtls_ctr_drbg_seed(mbedtls_ctr_drbg_context *ctx,
    int (*entropy)(void *, unsigned char *, size_t), void *p,
    const unsigned char *custom, size_t size)
{
    real_context = ctx;
    if (fail_seed) return MBEDTLS_ERR_CTR_DRBG_ENTROPY_SOURCE_FAILED;
    return __real_mbedtls_ctr_drbg_seed(ctx, entropy, p, custom, size);
}
int __real_mbedtls_ctr_drbg_random(void *, unsigned char *, size_t);
int __wrap_mbedtls_ctr_drbg_random(void *ctx, unsigned char *out, size_t size)
{
    ++random_calls;
    assert(size <= MBEDTLS_CTR_DRBG_MAX_REQUEST);
    if (size > largest_request) largest_request = size;
    if (random_calls == fail_random_call) return MBEDTLS_ERR_CTR_DRBG_ENTROPY_SOURCE_FAILED;
    return __real_mbedtls_ctr_drbg_random(ctx, out, size);
}
static void initialize(void)
{
    unsigned char before[32]; memset(before, 0xa5, sizeof before);
    assert(runtime_random_fill(before, sizeof before) == ESP_ERR_INVALID_STATE);
    assert(runtime_random_init() == ESP_OK);
    assert(enables == 1 && disables == 1 && !sar_enabled && entropy_calls > 0);
    assert(runtime_random_init() == ESP_ERR_INVALID_STATE);
}
static void wifi_started(int rf)
{
    radio_active = rf;
    runtime_random_wifi_started(rf != 0);
}
static void test_seed_failure(void)
{
    unsigned char out[32]; memset(out, 0xa5, sizeof out);
    fail_seed = 1;
    assert(runtime_random_init() == ESP_FAIL);
    assert(enables == 1 && disables == 1 && !sar_enabled);
    assert(runtime_random_fill(out, sizeof out) == ESP_ERR_INVALID_STATE);
    for (size_t i = 0; i < sizeof out; ++i) assert(out[i] == 0xa5);
    /* No usability after failure. Explicit successful retry is permitted. */
    fail_seed = 0;
    assert(runtime_random_init() == ESP_OK);
    assert(enables == 2 && disables == 2 && !sar_enabled);
    wifi_started(0);
    assert(runtime_random_fill(out, sizeof out) == ESP_OK);
    puts("PASS seed failure fails closed, pairs SAR cleanup, permits explicit clean initialization retry");
}
static void test_mutex_failure(void)
{
    fail_mutex = 1;
    assert(runtime_random_init() == ESP_ERR_NO_MEM && !enables && !disables);
    unsigned char out[32]; assert(runtime_random_fill(out, sizeof out) == ESP_ERR_INVALID_STATE);
    puts("PASS mutex allocation failure never enables SAR or exposes DRBG");
}
static void test_before_wifi(void)
{
    initialize();
    mbedtls_ctr_drbg_set_reseed_interval(real_context, 0);
    unsigned char out[32]; memset(out, 0xa5, sizeof out);
    assert(runtime_random_fill(out, sizeof out) == ESP_FAIL);
    assert(enables == 1 && disables == 1 && !sar_enabled);
    for (size_t i = 0; i < sizeof out; ++i) assert(out[i] == 0xa5);
    wifi_started(0);
    assert(runtime_random_fill(out, sizeof out) == ESP_OK);
    assert(enables == 2 && disables == 2);
    puts("PASS reseed before Wi-Fi startup resolution refuses entropy, no unsafe SAR window");
}
static void test_reseed(int rf)
{
    initialize(); wifi_started(rf);
    mbedtls_ctr_drbg_set_reseed_interval(real_context, 0);
    unsigned char a[64], b[64]; int calls = entropy_calls;
    assert(runtime_random_fill(a, sizeof a) == ESP_OK);
    assert(runtime_random_fill(b, sizeof b) == ESP_OK);
    assert(memcmp(a, b, sizeof a) != 0 && entropy_calls > calls);
    assert(!sar_enabled && enables == disables);
    if (rf) assert(enables == 1 && disables == 1);
    else assert(enables == 3 && disables == 3);
    puts(rf ? "PASS RF-active real reseed never enables SAR" :
              "PASS cellular-only real reseed opens and closes exclusive SAR window per reseed");
}
#define THREADS 8
#define EACH 64
static unsigned char outputs[THREADS][EACH][64];
static void *thread_run(void *arg)
{
    size_t thread = (size_t)(uintptr_t)arg;
    for (size_t i = 0; i < EACH; ++i)
        assert(runtime_random_fill(outputs[thread][i], sizeof outputs[thread][i]) == ESP_OK);
    return NULL;
}
static void test_concurrency(void)
{
    initialize(); wifi_started(0);
    mbedtls_ctr_drbg_set_reseed_interval(real_context, 0);
    pthread_t threads[THREADS];
    for (size_t i = 0; i < THREADS; ++i)
        assert(pthread_create(&threads[i], NULL, thread_run, (void *)(uintptr_t)i) == 0);
    for (size_t i = 0; i < THREADS; ++i) assert(pthread_join(threads[i], NULL) == 0);
    for (size_t a = 0; a < THREADS * EACH; ++a)
        for (size_t b = a + 1; b < THREADS * EACH; ++b)
            assert(memcmp(outputs[a / EACH][a % EACH], outputs[b / EACH][b % EACH], 64) != 0);
    assert(!sar_enabled && enables == disables && enables == THREADS * EACH + 1);
    puts("PASS 8 concurrent callers/512 unique outputs, serialized real reseeds and paired SAR windows");
}
static void test_large(void)
{
    initialize(); wifi_started(1);
    const size_t size = MBEDTLS_CTR_DRBG_MAX_REQUEST * 3U + 17U;
    unsigned char *out = malloc(size + 2); assert(out);
    memset(out, 0xa5, size + 2);
    int before = random_calls;
    assert(runtime_random_fill(out + 1, size) == ESP_OK);
    assert(random_calls - before == 4 && largest_request == MBEDTLS_CTR_DRBG_MAX_REQUEST);
    assert(out[0] == 0xa5 && out[size + 1] == 0xa5);
    assert(runtime_random_fill(NULL, 0) == ESP_OK);
    assert(runtime_random_fill(NULL, 1) == ESP_ERR_INVALID_STATE);
    fail_random_call = random_calls + 2;
    assert(runtime_random_fill(out + 1, size) == ESP_FAIL);
    assert(out[0] == 0xa5 && out[size + 1] == 0xa5);
    /* Caller must discard whole output on failure, even if earlier chunks ran. */
    free(out);
    puts("PASS oversized request is bounded/chunked, preserves canaries and reports mid-request failure");
}
int main(int argc, char **argv)
{
    assert(argc == 2);
    if (!strcmp(argv[1], "seed-failure")) test_seed_failure();
    else if (!strcmp(argv[1], "mutex-failure")) test_mutex_failure();
    else if (!strcmp(argv[1], "before-wifi")) test_before_wifi();
    else if (!strcmp(argv[1], "rf-active")) test_reseed(1);
    else if (!strcmp(argv[1], "cell-reseed")) test_reseed(0);
    else if (!strcmp(argv[1], "concurrency")) test_concurrency();
    else if (!strcmp(argv[1], "large")) test_large();
    else assert(!"unknown test case");
    return 0;
}
