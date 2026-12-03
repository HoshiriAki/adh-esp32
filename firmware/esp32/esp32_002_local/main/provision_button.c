#include "provision_button.h"
#include <string.h>

void provision_button_fsm_init(provision_button_fsm_t *fsm)
{
    if (fsm) memset(fsm, 0, sizeof(*fsm));
}

bool provision_button_fsm_sample(provision_button_fsm_t *fsm,
                                 bool pressed, uint64_t now_ms)
{
    if (!fsm) return false;
    if (!fsm->initialized || now_ms < fsm->last_ms) {
        /* Clock discontinuities (including uint64 wrap) fail closed, even if
         * the button is currently held. Never subtract an unordered time. */
        provision_button_fsm_init(fsm);
        fsm->initialized = true;
        fsm->raw_pressed = pressed;
        fsm->stable_pressed = pressed;
        fsm->last_ms = fsm->raw_since_ms = now_ms;
        return false;
    }
    fsm->last_ms = now_ms;
    if (pressed != fsm->raw_pressed) {
        fsm->raw_pressed = pressed;
        fsm->raw_since_ms = now_ms;
    }
    uint64_t stable_ms = now_ms - fsm->raw_since_ms;
    if (pressed != fsm->stable_pressed && stable_ms >= PROVISION_BUTTON_DEBOUNCE_MS) {
        fsm->stable_pressed = pressed;
        if (pressed) {
            if (fsm->armed) fsm->press_since_ms = now_ms;
        } else {
            fsm->armed = false;
            fsm->fired = false;
        }
    }
    /* Also require 100 ms release for subsequent rearming. A short release
     * cannot turn a stuck/boot-held input into an authorized long press. */
    if (!pressed && !fsm->stable_pressed && stable_ms >= PROVISION_BUTTON_RELEASE_MS) {
        fsm->armed = true;
        fsm->fired = false;
    }
    if (pressed && fsm->stable_pressed && fsm->armed && !fsm->fired &&
        now_ms - fsm->press_since_ms >= PROVISION_BUTTON_HOLD_MS) {
        fsm->fired = true;
        return true;
    }
    return false;
}

#ifndef PROVISION_BUTTON_HOST_TEST
#include "sdkconfig.h"
#if defined(CONFIG_CAB_SETUP_BUTTON_YN038) && CONFIG_CAB_SETUP_BUTTON_YN038
#if !defined(CONFIG_IDF_TARGET_ESP32S3) || !CONFIG_IDF_TARGET_ESP32S3
#error "YN038 setup button mapping requires the ESP32-S3 board target"
#endif
#include "driver/gpio.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

/* Fixed schematic mapping, not an arbitrary GPIO default. Do not configure
 * until the normal application has booted; ROM reset straps are untouched. */
#define YN038_SETUP_GPIO GPIO_NUM_0
static void (*notify_controller)(void *);
static void *notify_context;
static bool started;

static void button_task(void *arg)
{
    (void)arg;
    provision_button_fsm_t fsm;
    provision_button_fsm_init(&fsm);
    const TickType_t period = pdMS_TO_TICKS(10) ? pdMS_TO_TICKS(10) : 1;
    for (;;) {
        const int64_t us = esp_timer_get_time();
        if (us >= 0 && provision_button_fsm_sample(&fsm,
                gpio_get_level(YN038_SETUP_GPIO) == 0, (uint64_t)us / 1000)) {
            notify_controller(notify_context);
        }
        vTaskDelay(period);
    }
}

esp_err_t provision_button_start(void (*callback)(void *), void *context)
{
    if (!callback) return ESP_ERR_INVALID_ARG;
    if (started) return ESP_ERR_INVALID_STATE;
    const gpio_config_t config = {
        .pin_bit_mask = 1ULL << YN038_SETUP_GPIO,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    esp_err_t error = gpio_config(&config);
    if (error != ESP_OK) return error;
    notify_controller = callback;
    notify_context = context;
    if (xTaskCreate(button_task, "setup_button", 2048, NULL, 2, NULL) != pdPASS) {
        notify_controller = NULL;
        notify_context = NULL;
        return ESP_ERR_NO_MEM;
    }
    started = true;
    return ESP_OK;
}
#else
esp_err_t provision_button_start(void (*callback)(void *), void *context)
{
    (void)context;
    return callback ? ESP_ERR_NOT_SUPPORTED : ESP_ERR_INVALID_ARG;
}
#endif
#endif
