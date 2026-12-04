#include "runtime_random.h"
#include "bootloader_random.h"
#include "esp_random.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "mbedtls/ctr_drbg.h"

static mbedtls_ctr_drbg_context drbg;
static SemaphoreHandle_t mutex;
static bool initialized;
static bool boot_entropy;
static bool wifi_start_finished;
static bool wifi_radio_active;

static int entropy(void *context, unsigned char *output, size_t size)
{
    (void)context;
    // Before Wi-Fi startup SAR is exclusively owned here. After startup, either
    // RF supplies true entropy or this project (which has no ADC user) may use
    // a short SAR window. Never enable SAR concurrently with active Wi-Fi RF.
    if (!boot_entropy && !wifi_start_finished) return -1;
    bool temporary_sar = !boot_entropy && !wifi_radio_active;
    if (temporary_sar) bootloader_random_enable();
    esp_fill_random(output, size);
    if (temporary_sar) bootloader_random_disable();
    return 0;
}

esp_err_t runtime_random_init(void)
{
    if (mutex) return ESP_ERR_INVALID_STATE;
    mutex = xSemaphoreCreateMutex();
    if (!mutex) return ESP_ERR_NO_MEM;
    mbedtls_ctr_drbg_init(&drbg);
    static const unsigned char personalization[] = "adh-esp32-runtime-v1";
    bootloader_random_enable();
    boot_entropy = true;
    int result = mbedtls_ctr_drbg_seed(&drbg, entropy, NULL, personalization,
                                     sizeof personalization - 1);
    boot_entropy = false;
    bootloader_random_disable();
    if (result) {
        mbedtls_ctr_drbg_free(&drbg);
        vSemaphoreDelete(mutex);
        mutex = NULL;
        return ESP_FAIL;
    }
    initialized = true;
    return ESP_OK;
}

void runtime_random_wifi_transition_begin(void)
{
    xSemaphoreTake(mutex, portMAX_DELAY);
    wifi_start_finished = false; /* neither temporary SAR nor unqualified RF */
    wifi_radio_active = true;
    xSemaphoreGive(mutex);
}

void runtime_random_wifi_started(bool radio_active)
{
    xSemaphoreTake(mutex, portMAX_DELAY);
    wifi_radio_active = radio_active;
    wifi_start_finished = true;
    xSemaphoreGive(mutex);
}

esp_err_t runtime_random_fill(void *buffer, size_t size)
{
    if (!initialized || (!buffer && size)) return ESP_ERR_INVALID_STATE;
    if (xSemaphoreTake(mutex, portMAX_DELAY) != pdTRUE) return ESP_ERR_INVALID_STATE;
    unsigned char *next = buffer;
    esp_err_t result = ESP_OK;
    // mbedTLS bounds individual requests; callers may request larger buffers.
    while (size) {
        size_t chunk = size > MBEDTLS_CTR_DRBG_MAX_REQUEST ? MBEDTLS_CTR_DRBG_MAX_REQUEST : size;
        if (mbedtls_ctr_drbg_random(&drbg, next, chunk)) { result = ESP_FAIL; break; }
        next += chunk;
        size -= chunk;
    }
    xSemaphoreGive(mutex);
    return result;
}
