#include "led_status.h"

#include <stdatomic.h>
#include <stdint.h>
#include "driver/rmt_tx.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

typedef struct {
    uint8_t red;
    uint8_t green;
    uint8_t blue;
} color_t;

typedef struct {
    led_status_event_t event;
    unsigned epoch;
} queued_event_t;

static rmt_channel_handle_t channel;
static rmt_encoder_handle_t encoder;
static rmt_symbol_word_t symbols[25];
static QueueHandle_t events;
/* State in low 3 bits; generation tags prevent events crossing an override,
 * including OFF->WAIT->OFF transitions that occur between worker polls.
 * A mailbox, not another worker/driver or a queue of stale states. */
static atomic_uint provisioning_mailbox;
static const char *TAG = "led_status";

static TickType_t poll_ticks(void)
{
    return pdMS_TO_TICKS(10) ? pdMS_TO_TICKS(10) : 1;
}

static esp_err_t set_pixel(color_t pixel)
{
    /* A WS2812 frame takes <1 ms. Both waits are capped at 10 ms to keep the
     * override responsive even if a previous transfer timed out. Never change
     * the backing symbols until the channel is idle. */
    esp_err_t error = rmt_tx_wait_all_done(channel, 10);
    if (error != ESP_OK) return error;
    // The YN038 driver sends WS2812 data in GRB order at 100 ns/tick.
    const uint8_t colors[] = {pixel.green, pixel.red, pixel.blue};
    for (unsigned index = 0; index < 24; ++index) {
        bool high = (colors[index / 8] & (0x80 >> (index % 8))) != 0;
        symbols[index] = (rmt_symbol_word_t){
            .level0 = 1, .duration0 = high ? 9 : 3,
            .level1 = 0, .duration1 = high ? 3 : 9,
        };
    }
    symbols[24] = (rmt_symbol_word_t){.duration0 = 1500, .duration1 = 1500};
    const rmt_transmit_config_t config = {0};
    error = rmt_transmit(channel, encoder, symbols, sizeof symbols, &config);
    return error == ESP_OK ? rmt_tx_wait_all_done(channel, 10) : error;
}

static void show(color_t color)
{
    esp_err_t error = set_pixel(color);
    if (error != ESP_OK) ESP_LOGW(TAG, "GPIO48 color: %s", esp_err_to_name(error));
}

static bool still_current(unsigned epoch)
{
    return atomic_load(&provisioning_mailbox) == epoch;
}

static bool interruptible_delay(unsigned ms, unsigned epoch)
{
    const int64_t until = esp_timer_get_time() + (int64_t)ms * 1000;
    while (still_current(epoch)) {
        if (esp_timer_get_time() >= until) return true;
        vTaskDelay(poll_ticks());
    }
    return false;
}

static bool pulse(color_t color, unsigned on_ms, unsigned off_ms, unsigned epoch)
{
    if (!still_current(epoch)) return false;
    show(color);
    if (!interruptible_delay(on_ms, epoch)) return false;
    show((color_t){0});
    return interruptible_delay(off_ms, epoch);
}

static color_t provisioning_color(led_provisioning_state_t state, uint64_t elapsed_ms)
{
    const color_t amber = {96, 40, 0};
    switch (state) {
    case LED_PROVISION_WAIT:
        return elapsed_ms % 1600 < 800 ? amber : (color_t){0};
    case LED_PROVISION_TEST:
        return elapsed_ms % 300 < 150 ? amber : (color_t){0};
    case LED_PROVISION_SUCCESS:
        return elapsed_ms < 2000 ? (color_t){0, 96, 0} : (color_t){0};
    case LED_PROVISION_FAIL:
        return elapsed_ms < 1500 && elapsed_ms % 500 < 200
            ? (color_t){96, 0, 0} : (color_t){0};
    default:
        return (color_t){0};
    }
}

static void led_task(void *arg)
{
    (void)arg;
    static const color_t wifi[] = {{96, 0, 0}, {0, 96, 0}, {0, 0, 96}, {75, 0, 75}};
    static const color_t colors[] = {
        [LED_BOOT] = {32, 32, 32},
        [LED_HTTP_ACCESS] = {0, 64, 64},
        [LED_USB_CONNECTED] = {0, 0, 96},
        [LED_MODBUS_TX] = {75, 0, 75},
        [LED_MODBUS_VALID] = {0, 96, 0},
        [LED_MODBUS_ACK] = {0, 96, 0},
        [LED_ERROR] = {96, 0, 0},
    };
    unsigned observed = atomic_load(&provisioning_mailbox);
    int64_t pattern_start = esp_timer_get_time();
    color_t previous = {255, 255, 255};
    for (;;) {
        unsigned current = atomic_load(&provisioning_mailbox);
        if (current != observed) {
            observed = current;
            pattern_start = esp_timer_get_time();
            previous = (color_t){255, 255, 255};
            /* Remove accumulated ordinary events on both entry and exit. The
             * generation check also rejects producers racing this reset. */
            xQueueReset(events);
        }
        led_provisioning_state_t state = (led_provisioning_state_t)(observed & 7u);
        if (state != LED_PROVISION_OFF) {
            int64_t elapsed = esp_timer_get_time() - pattern_start;
            color_t color = provisioning_color(state, elapsed > 0 ? (uint64_t)elapsed / 1000 : 0);
            if (color.red != previous.red || color.green != previous.green || color.blue != previous.blue) {
                show(color);
                previous = color;
            }
            vTaskDelay(poll_ticks());
            continue;
        }
        /* Clear any interrupted ordinary/provisioning color when exiting. */
        if (previous.red == 255) {
            show((color_t){0});
            previous = (color_t){0};
        }
        queued_event_t queued;
        if (xQueueReceive(events, &queued, poll_ticks()) != pdTRUE) continue;
        if (queued.epoch != observed || !still_current(observed)) continue;
        led_status_event_t event = queued.event;
        if (event == LED_WIFI_IP) {
            bool finished = true;
            for (size_t i = 0; i < sizeof wifi / sizeof wifi[0]; ++i) {
                if (!pulse(wifi[i], 180, 180, observed)) { finished = false; break; }
            }
            if (finished) ESP_LOGI(TAG, "Wi-Fi IP RGB sequence finished");
        } else if (event == LED_MODBUS_ACK) {
            if (pulse(colors[event], 90, 80, observed)) pulse(colors[event], 90, 100, observed);
        } else {
            pulse(colors[event], 90, 120, observed);
        }
    }
}

esp_err_t led_status_start(void)
{
    if (events) return ESP_ERR_INVALID_STATE;
    const rmt_tx_channel_config_t tx = {
        .gpio_num = 48,
        .clk_src = RMT_CLK_SRC_DEFAULT,
        .resolution_hz = 10000000,
        .mem_block_symbols = 64,
        .trans_queue_depth = 1,
    };
    esp_err_t error = rmt_new_tx_channel(&tx, &channel);
    if (error != ESP_OK) return error;
    const rmt_copy_encoder_config_t copy = {};
    error = rmt_new_copy_encoder(&copy, &encoder);
    if (error == ESP_OK) error = rmt_enable(channel);
    if (error != ESP_OK) {
        if (encoder) rmt_del_encoder(encoder);
        rmt_del_channel(channel);
        channel = NULL;
        encoder = NULL;
        return error;
    }
    error = set_pixel((color_t){0});
    if (error == ESP_OK) {
        events = xQueueCreate(16, sizeof(queued_event_t));
        if (events && xTaskCreate(led_task, "led_status", 3072, NULL, 2, NULL) == pdPASS) {
            ESP_LOGI(TAG, "GPIO48 RGB event indicator ready");
            return ESP_OK;
        }
        if (events) {
            vQueueDelete(events);
            events = NULL;
        }
        error = ESP_ERR_NO_MEM;
    }
    rmt_disable(channel);
    rmt_del_encoder(encoder);
    rmt_del_channel(channel);
    channel = NULL;
    encoder = NULL;
    return error;
}

void led_status_post(led_status_event_t event)
{
    unsigned epoch = atomic_load(&provisioning_mailbox);
    if (events && (epoch & 7u) == LED_PROVISION_OFF && event >= LED_BOOT && event <= LED_ERROR) {
        // Crowded queues may skip indications; source events are logged separately.
        queued_event_t queued = {.event = event, .epoch = epoch};
        xQueueSend(events, &queued, 0);
    }
}

void led_status_set_provisioning_state(led_provisioning_state_t state)
{
    if (state < LED_PROVISION_OFF || state > LED_PROVISION_FAIL) return;
    unsigned old = atomic_load(&provisioning_mailbox);
    do {
        if ((old & 7u) == (unsigned)state) return;
    } while (!atomic_compare_exchange_weak(&provisioning_mailbox, &old,
                ((old + 8u) & ~7u) | (unsigned)state));
}
