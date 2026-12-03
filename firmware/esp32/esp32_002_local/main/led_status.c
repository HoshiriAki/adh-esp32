#include "led_status.h"

#include "driver/rmt_tx.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

typedef struct {
    uint8_t red;
    uint8_t green;
    uint8_t blue;
} color_t;

static rmt_channel_handle_t channel;
static rmt_encoder_handle_t encoder;
static rmt_symbol_word_t symbols[25];
static QueueHandle_t events;
static const char *TAG = "led_status";

static esp_err_t set_pixel(color_t pixel)
{
    esp_err_t error = rmt_tx_wait_all_done(channel, 30);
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
    return error == ESP_OK ? rmt_tx_wait_all_done(channel, 30) : error;
}

static void pulse(color_t color, unsigned on_ms, unsigned off_ms)
{
    esp_err_t error = set_pixel(color);
    if (error != ESP_OK) ESP_LOGW(TAG, "GPIO48 color: %s", esp_err_to_name(error));
    vTaskDelay(pdMS_TO_TICKS(on_ms));
    error = set_pixel((color_t){0});
    if (error != ESP_OK) ESP_LOGW(TAG, "GPIO48 off: %s", esp_err_to_name(error));
    vTaskDelay(pdMS_TO_TICKS(off_ms));
}

static void led_task(void *arg)
{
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
    led_status_event_t event;
    while (xQueueReceive(events, &event, portMAX_DELAY) == pdTRUE) {
        if (event == LED_WIFI_IP) {
            for (size_t i = 0; i < sizeof wifi / sizeof wifi[0]; ++i) {
                pulse(wifi[i], 180, 180);
            }
            ESP_LOGI(TAG, "Wi-Fi IP RGB sequence finished");
        } else if (event == LED_MODBUS_ACK) {
            pulse(colors[event], 90, 80);
            pulse(colors[event], 90, 100);
        } else {
            pulse(colors[event], 90, 120);
        }
    }
}

esp_err_t led_status_start(void)
{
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
        return error;
    }
    error = set_pixel((color_t){0});
    if (error == ESP_OK) {
        events = xQueueCreate(16, sizeof(led_status_event_t));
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
    return error;
}

void led_status_post(led_status_event_t event)
{
    if (events && event >= LED_BOOT && event <= LED_ERROR) {
        // A crowded queue may skip indications. Actual events are logged at their sources.
        xQueueSend(events, &event, 0);
    }
}
