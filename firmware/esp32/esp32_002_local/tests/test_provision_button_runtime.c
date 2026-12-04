#include <assert.h>
#include <setjmp.h>
#include <stdio.h>
#include "../main/provision_button.c"

static unsigned callbacks;
static void callback(void *context) { assert(context == &callbacks); ++callbacks; }

#if defined(CONFIG_CAB_SETUP_BUTTON_YN038) && CONFIG_CAB_SETUP_BUTTON_YN038
static uint64_t now_ms;
static bool task_ok = true;
static esp_err_t config_result;
static unsigned config_calls;
static jmp_buf exit_task;
static void (*created_task)(void *);
static bool boot_held;

esp_err_t gpio_config(const gpio_config_t *c)
{
    ++config_calls;
    assert(c->pin_bit_mask == 1 && c->mode == GPIO_MODE_INPUT);
    assert(c->pull_up_en == GPIO_PULLUP_ENABLE);
    assert(c->pull_down_en == GPIO_PULLDOWN_DISABLE);
    assert(c->intr_type == GPIO_INTR_DISABLE);
    return config_result;
}
int gpio_get_level(int gpio)
{
    assert(gpio == 0);
    return boot_held || now_ms >= 200 ? 0 : 1;
}
int64_t esp_timer_get_time(void) { return (int64_t)now_ms * 1000; }
void vTaskDelay(TickType_t ticks)
{
    assert(ticks == 10);
    now_ms += ticks;
    if (now_ms >= 12000) longjmp(exit_task, 1);
}
int xTaskCreate(void (*f)(void *), const char *name, unsigned stack, void *arg, unsigned priority, void *handle)
{
    (void)name; (void)stack; (void)arg; (void)priority; (void)handle;
    created_task = f;
    return task_ok ? pdPASS : pdFALSE;
}
#endif

int main(void)
{
    assert(provision_button_start(NULL, NULL) == ESP_ERR_INVALID_ARG);
#if defined(CONFIG_CAB_SETUP_BUTTON_YN038) && CONFIG_CAB_SETUP_BUTTON_YN038
    config_result = ESP_FAIL;
    assert(provision_button_start(callback, &callbacks) == ESP_FAIL);
    config_result = ESP_OK;
    task_ok = false;
    assert(provision_button_start(callback, &callbacks) == ESP_ERR_NO_MEM);
    task_ok = true;
    assert(provision_button_start(callback, &callbacks) == ESP_OK);
    assert(config_calls == 3);
    assert(provision_button_start(callback, &callbacks) == ESP_ERR_INVALID_STATE);
    if (!setjmp(exit_task)) created_task(NULL);
    assert(callbacks == 1); /* held: notify exactly once, do not open AP/write */
    boot_held = true;
    now_ms = 0;
    callbacks = 0;
    if (!setjmp(exit_task)) created_task(NULL);
    assert(callbacks == 0);
    puts("button GPIO adapter/notification/boot-held: PASS");
#else
    assert(provision_button_start(callback, &callbacks) == ESP_ERR_NOT_SUPPORTED);
    assert(callbacks == 0); /* Builds/links without any GPIO/FreeRTOS symbols. */
    puts("button disabled no-hardware path: PASS");
#endif
    return 0;
}
