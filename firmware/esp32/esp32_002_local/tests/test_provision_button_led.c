#include <assert.h>
#include <setjmp.h>
#include <stdio.h>
#include <string.h>
#include "../main/led_status.c"

static queued_event_t queue_data[16];
static unsigned queue_count, queue_size, channels, tasks;
static int64_t clock_ms, stop_ms, change_ms = -1, shown_ms = -1;
static led_provisioning_state_t change_state;
static color_t pixel;
static jmp_buf exit_worker;
static void (*worker)(void *);
static bool inject_off_event;

const char *esp_err_to_name(esp_err_t e) { (void)e; return "stub"; }
int64_t esp_timer_get_time(void) { return clock_ms * 1000; }

void vTaskDelay(TickType_t ticks)
{
    assert(ticks <= 10); /* No uninterruptible animation sleeps. */
    clock_ms += ticks;
    if (change_ms >= 0 && clock_ms >= change_ms) {
        change_ms = -1;
        led_status_set_provisioning_state(change_state);
        /* Bursty updates exercise latest-value overwrite, not a FIFO. */
        if (change_state == LED_PROVISION_TEST) {
            led_status_set_provisioning_state(LED_PROVISION_FAIL);
            led_status_set_provisioning_state(LED_PROVISION_SUCCESS);
        }
        if (inject_off_event) {
            led_status_post(LED_WIFI_IP); /* intentionally stale on exit */
        }
    }
    if (clock_ms >= stop_ms) longjmp(exit_worker, 1);
}
QueueHandle_t xQueueCreate(unsigned n, unsigned size)
{
    assert(n == 16 && size == sizeof(queued_event_t));
    queue_size = size;
    return queue_data;
}
int xQueueReset(QueueHandle_t q) { assert(q == queue_data); queue_count = 0; return pdTRUE; }
void vQueueDelete(QueueHandle_t q) { assert(q == queue_data); }
int xQueueSend(QueueHandle_t q, const void *item, TickType_t wait)
{
    assert(q == queue_data && wait == 0);
    if (queue_count == 16) return pdFALSE;
    memcpy(&queue_data[queue_count++], item, queue_size);
    return pdTRUE;
}
int xQueueReceive(QueueHandle_t q, void *item, TickType_t wait)
{
    assert(q == queue_data);
    if (!queue_count) { vTaskDelay(wait); return pdFALSE; }
    memcpy(item, queue_data, queue_size);
    memmove(queue_data, queue_data + 1, --queue_count * queue_size);
    return pdTRUE;
}
int xTaskCreate(void (*f)(void *), const char *name, unsigned stack, void *arg, unsigned priority, void *handle)
{
    (void)name; (void)stack; (void)arg; (void)priority; (void)handle;
    ++tasks; worker = f; return pdPASS;
}
esp_err_t rmt_tx_wait_all_done(rmt_channel_handle_t ch, int ms)
{
    assert(ch && ms <= 10);
    clock_ms += ms; /* pessimistic full timeout budget, without failing */
    return ESP_OK;
}
esp_err_t rmt_transmit(rmt_channel_handle_t ch, rmt_encoder_handle_t enc, const void *data, size_t size, const rmt_transmit_config_t *cfg)
{
    assert(ch && enc && cfg && size == sizeof symbols);
    const rmt_symbol_word_t *s = data;
    unsigned bytes[3] = {0};
    for (unsigned i = 0; i < 24; ++i) bytes[i / 8] = bytes[i / 8] * 2 + (s[i].duration0 == 9);
    assert(s[24].duration0 == 1500 && s[24].duration1 == 1500);
    pixel = (color_t){bytes[1], bytes[0], bytes[2]}; /* GRB decode */
    if (pixel.green == 96 && pixel.red == 0 && pixel.blue == 0 && shown_ms < 0)
        shown_ms = clock_ms;
    return ESP_OK;
}
esp_err_t rmt_new_tx_channel(const rmt_tx_channel_config_t *cfg, rmt_channel_handle_t *ch)
{
    assert(cfg->gpio_num == 48 && cfg->resolution_hz == 10000000 && cfg->trans_queue_depth == 1);
    ++channels; *ch = (void *)1; return ESP_OK;
}
esp_err_t rmt_new_copy_encoder(const rmt_copy_encoder_config_t *cfg, rmt_encoder_handle_t *enc)
{ (void)cfg; *enc = (void *)2; return ESP_OK; }
esp_err_t rmt_enable(rmt_channel_handle_t ch) { assert(ch); return ESP_OK; }
esp_err_t rmt_disable(rmt_channel_handle_t ch) { assert(ch); return ESP_OK; }
esp_err_t rmt_del_channel(rmt_channel_handle_t ch) { assert(ch); return ESP_OK; }
esp_err_t rmt_del_encoder(rmt_encoder_handle_t enc) { assert(enc); return ESP_OK; }

static void run_until(int64_t end)
{
    stop_ms = end;
    if (!setjmp(exit_worker)) worker(NULL);
}
static bool black(color_t c) { return c.red == 0 && c.green == 0 && c.blue == 0; }

int main(void)
{
    assert(provisioning_color(LED_PROVISION_WAIT, 0).red == 96);
    assert(!black(provisioning_color(LED_PROVISION_WAIT, 799)));
    assert(black(provisioning_color(LED_PROVISION_WAIT, 800)));
    assert(!black(provisioning_color(LED_PROVISION_WAIT, 1600)));
    assert(!black(provisioning_color(LED_PROVISION_TEST, 149)));
    assert(black(provisioning_color(LED_PROVISION_TEST, 150)));
    assert(provisioning_color(LED_PROVISION_SUCCESS, 1999).green == 96);
    assert(black(provisioning_color(LED_PROVISION_SUCCESS, 2000)));
    for (unsigned i = 0; i < 3; ++i) {
        assert(provisioning_color(LED_PROVISION_FAIL, i * 500).red == 96);
        assert(!black(provisioning_color(LED_PROVISION_FAIL, i * 500 + 199)));
        assert(black(provisioning_color(LED_PROVISION_FAIL, i * 500 + 200)));
    }
    assert(black(provisioning_color(LED_PROVISION_FAIL, 1500)));
    assert(black(provisioning_color(LED_PROVISION_FAIL, 99999)));
    assert(led_status_start() == ESP_OK);
    assert(led_status_start() == ESP_ERR_INVALID_STATE);
    assert(channels == 1 && tasks == 1);
    /* WIFI_IP formerly blocked the worker for ~1.4 s; interrupt it now. */
    led_status_post(LED_WIFI_IP);
    led_status_post(LED_HTTP_ACCESS);
    led_status_post(LED_MODBUS_ACK);
    change_state = LED_PROVISION_TEST;
    int64_t request_at = clock_ms + 50;
    change_ms = request_at;
    run_until(clock_ms + 250);
    assert(shown_ms >= request_at && shown_ms - request_at <= 100);
    assert(pixel.green == 96 && pixel.red == 0); /* latest SUCCESS wins */
    assert(queue_count == 0);
    for (int event = LED_BOOT; event <= LED_ERROR; ++event) led_status_post(event);
    assert(queue_count == 0); /* all ordinary activity suppressed */
    unsigned mailbox = atomic_load(&provisioning_mailbox);
    led_status_set_provisioning_state(LED_PROVISION_SUCCESS);
    assert(atomic_load(&provisioning_mailbox) == mailbox); /* idempotent */
    led_status_set_provisioning_state((led_provisioning_state_t)999);
    assert(atomic_load(&provisioning_mailbox) == mailbox);
    /* Exit while active; even an event queued at OFF transition is purged. */
    change_state = LED_PROVISION_OFF;
    change_ms = clock_ms + 20;
    inject_off_event = true;
    run_until(clock_ms + 120);
    assert(black(pixel) && queue_count == 0);
    inject_off_event = false;
    /* No stale epoch can replay even if a producer races queue reset. */
    queued_event_t stale = {.event = LED_ERROR, .epoch = mailbox};
    xQueueSend(events, &stale, 0);
    led_status_post(LED_HTTP_ACCESS);
    run_until(clock_ms + 60);
    assert(pixel.red == 0 && pixel.green == 64 && pixel.blue == 64);
    /* OFF->WAIT->OFF between worker polls must interrupt ordinary animation. */
    led_status_set_provisioning_state(LED_PROVISION_WAIT);
    led_status_set_provisioning_state(LED_PROVISION_OFF);
    run_until(clock_ms + 100);
    assert(black(pixel));
    assert(channels == 1 && tasks == 1);
    puts("LED sole-worker/mailbox/latency/GRB/queue/pattern real-C: PASS");
    return 0;
}
