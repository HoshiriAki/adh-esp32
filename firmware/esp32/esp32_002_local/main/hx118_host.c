#include "hx118_host.h"
#include "hx118_receive.h"
#include "event_journal.h"
#include "runtime_events.h"

#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#include "esp_intr_alloc.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/stream_buffer.h"
#include "freertos/task.h"
#include "led_status.h"
#include "usb/cdc_acm_host.h"
#include "usb/usb_helpers.h"
#include "usb/usb_host.h"
#include "usb/vcp_ch34x.h"
#include "usb/vcp_cp210x.h"
#include "usb/vcp_ftdi.h"

#ifdef CONFIG_USB_HOST_HUBS_SUPPORTED
#error "ESP32-002 requires the dedicated direct USB port; disable USB hub support"
#endif

static const char *TAG = "HX118";
enum {
    RTU_CAPACITY = 256,
    RECEIVE_SLICE_MS = 10,
    HOST_ERROR_BACKOFF_MS = 200,
    USB_TASK_CORE = 0,
    USB_TX_TIMEOUT_MS = 250,
    UART_SETTLE_MS = 100,
};

typedef esp_err_t (*vcp_open_fn)(uint16_t, uint8_t,
                                const cdc_acm_host_device_config_t *, cdc_acm_dev_hdl_t *);

static StreamBufferHandle_t rx_stream;
static SemaphoreHandle_t session_lock;
static TaskHandle_t connection_task;
static cdc_acm_dev_hdl_t device;
static atomic_uint session_generation;
static atomic_bool disconnected;
static atomic_bool rx_error;
static atomic_bool matching_attach_pending;
static uint16_t allowed_vid;
static uint16_t allowed_pid;
static uint8_t allowed_interface;
static bool probe_only;
static portMUX_TYPE probe_lock = portMUX_INITIALIZER_UNLOCKED;
static hx118_probe_status_t probe_status;
static vcp_open_fn open_driver;

static vcp_open_fn driver_for(uint16_t vid, uint16_t pid)
{
    if (vid == NANJING_QINHENG_MICROE_VID &&
        (pid == CH340_PID || pid == CH340_PID_1 || pid == CH341_PID)) {
        return ch34x_vcp_open;
    }
    if (vid == SILICON_LABS_VID &&
        (pid == CP210X_PID || pid == CP2105_PID || pid == CP2108_PID)) {
        return cp210x_vcp_open;
    }
    if (vid == FTDI_VID && (pid == FT232_PID || pid == FT231_PID)) {
        return ftdi_vcp_open;
    }
    return NULL;
}

/* Called in the CDC driver's event task, never waits on the transaction lock. */
static bool handle_rx(const uint8_t *data, size_t size, void *ctx)
{
    (void)ctx;
    if (xStreamBufferSend(rx_stream, data, size, 0) != size) {
        atomic_store(&rx_error, true);
    }
    return true;
}

static void handle_event(const cdc_acm_host_dev_event_data_t *event, void *ctx)
{
    (void)ctx;
    if (event->type == CDC_ACM_HOST_DEVICE_DISCONNECTED) {
        atomic_store(&disconnected, true);
        atomic_store(&session_generation, 0);
        led_status_post(LED_ERROR);
        xTaskNotifyGive(connection_task);
    } else if (event->type == CDC_ACM_HOST_ERROR) {
        atomic_store(&rx_error, true);
        ESP_LOGW(TAG, "VCP event error %d", event->data.error);
        xTaskNotifyGive(connection_task);
    }
}

static void remember_probe(const usb_device_desc_t *device_desc, const usb_config_desc_t *config)
{
    hx118_probe_status_t report = {
        .expected_vid = allowed_vid, .expected_pid = allowed_pid,
        .last_vid = device_desc->idVendor, .last_pid = device_desc->idProduct,
        .seen = true,
    };
    if (config != NULL) {
        int offset = 0;
        size_t used = 0;
        const usb_standard_desc_t *desc = (const usb_standard_desc_t *)config;
        while ((desc = usb_parse_next_descriptor(desc, config->wTotalLength, &offset)) != NULL) {
            size_t available = sizeof report.interfaces - used;
            int written = 0;
            if (desc->bLength > (size_t)(config->wTotalLength - offset)) {
                break;
            }
            if (desc->bDescriptorType == USB_B_DESCRIPTOR_TYPE_INTERFACE &&
                desc->bLength >= sizeof(usb_intf_desc_t)) {
                const usb_intf_desc_t *interface = (const usb_intf_desc_t *)desc;
                written = snprintf(report.interfaces + used, available, "%sIF %u alt %u:",
                                   used ? " / " : "", interface->bInterfaceNumber, interface->bAlternateSetting);
            } else if (desc->bDescriptorType == USB_B_DESCRIPTOR_TYPE_ENDPOINT &&
                       desc->bLength >= sizeof(usb_ep_desc_t)) {
                const usb_ep_desc_t *ep = (const usb_ep_desc_t *)desc;
                written = snprintf(report.interfaces + used, available, " 0x%02X", ep->bEndpointAddress);
            }
            if (written < 0 || (size_t)written >= available) {
                break;
            }
            used += (size_t)written;
        }
    }

    portENTER_CRITICAL(&probe_lock);
    probe_status = report;
    portEXIT_CRITICAL(&probe_lock);
}

static void inspect_device(usb_device_handle_t usb_device)
{
    const usb_device_desc_t *desc;
    if (usb_host_get_device_descriptor(usb_device, &desc) != ESP_OK) {
        return;
    }
    const usb_config_desc_t *config = NULL;
    if (usb_host_get_active_config_descriptor(usb_device, &config) != ESP_OK) {
        config = NULL;
    }
    if (probe_only) {
        remember_probe(desc, config);
    }
    if (desc->idVendor != allowed_vid || desc->idProduct != allowed_pid) {
        ESP_LOGW(TAG, "Ignoring USB %04X:%04X outside the HX118 allowlist",
                 desc->idVendor, desc->idProduct);
        return;
    }
    if (config == NULL) {
        ESP_LOGW(TAG, "USB %04X:%04X configuration descriptor unavailable", allowed_vid, allowed_pid);
        return;
    }
    if (probe_only) {
        ESP_LOGI(TAG, "HX118 enumerated %04X:%04X; descriptors follow (probe only)", allowed_vid, allowed_pid);
        usb_print_device_descriptor(desc);
        usb_device_info_t info;
        if (usb_host_device_info(usb_device, &info) == ESP_OK) {
            if (info.str_desc_manufacturer) {
                ESP_LOGI(TAG, "Manufacturer string:");
                usb_print_string_descriptor(info.str_desc_manufacturer);
            }
            if (info.str_desc_product) {
                ESP_LOGI(TAG, "Product string:");
                usb_print_string_descriptor(info.str_desc_product);
            }
        }
        usb_print_config_descriptor(config, NULL);
        return;
    }
    if (usb_parse_interface_descriptor(config, allowed_interface, 0, NULL) == NULL) {
        ESP_LOGW(TAG, "USB %04X:%04X missing allowlisted interface %u",
                 allowed_vid, allowed_pid, allowed_interface);
        return;
    }
    atomic_store(&matching_attach_pending, true);
    if (connection_task != NULL) {
        xTaskNotifyGive(connection_task);
    }
}

static void usb_events(void *ctx)
{
    (void)ctx;
    for (;;) {
        uint32_t flags = 0;
        esp_err_t err = usb_host_lib_handle_events(portMAX_DELAY, &flags);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "USB Host events: %s", esp_err_to_name(err));
            vTaskDelay(pdMS_TO_TICKS(HOST_ERROR_BACKOFF_MS));
        }
        if (flags & USB_HOST_LIB_EVENT_FLAGS_NO_CLIENTS) {
            usb_host_device_free_all();
        }
    }
}

static void maintain_connection(void *ctx)
{
    (void)ctx;
    uint32_t next_generation = 0;
    const cdc_acm_host_device_config_t config = {
        .connection_timeout_ms = 250,
        .out_buffer_size = RTU_CAPACITY,
        .in_buffer_size = RTU_CAPACITY,
        .event_cb = handle_event,
        .data_cb = handle_rx,
    };
    cdc_acm_line_coding_t line_coding = {
        .dwDTERate = 9600,
        .bDataBits = 8,
    };

    for (;;) {
        if (!atomic_exchange(&matching_attach_pending, false)) {
            ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
            continue;
        }
        /* A disconnected handle is closed under the same lock as TX/RX. */
        xSemaphoreTake(session_lock, portMAX_DELAY);
        atomic_store(&disconnected, false);
        atomic_store(&rx_error, false);
        xStreamBufferReset(rx_stream);
        cdc_acm_dev_hdl_t opened = NULL;
        esp_err_t err = open_driver(allowed_pid, allowed_interface, &config, &opened);
        if (err == ESP_OK) {
            err = cdc_acm_host_line_coding_set(opened, &line_coding);
            if (err == ESP_OK) {
                vTaskDelay(pdMS_TO_TICKS(UART_SETTLE_MS));
            }
        }

        if (err != ESP_OK || atomic_load(&disconnected) || atomic_load(&rx_error)) {
            if (opened != NULL) {
                cdc_acm_host_close(opened);
            }
            /* A fresh enumeration is required if configuration failed. */
            ESP_LOGW(TAG, "HX118 %04X:%04X interface %u, VCP/9600 8N1 failed: %s",
                     allowed_vid, allowed_pid, allowed_interface,
                     esp_err_to_name(err != ESP_OK ? err : ESP_ERR_INVALID_STATE));
            xSemaphoreGive(session_lock);
            led_status_post(LED_ERROR);
            continue;
        }

        device = opened;
        if (++next_generation == 0) {
            ++next_generation;
        }
        cdc_acm_host_desc_print(device);
        ESP_LOGI(TAG, "HX118 USB open %04X:%04X interface %u, 9600 8N1, generation %lu",
                 allowed_vid, allowed_pid, allowed_interface, (unsigned long)next_generation);
        led_status_post(LED_USB_CONNECTED);
        xSemaphoreGive(session_lock);
        // Publish only after the transport lock is available to the first identity read.
        atomic_store(&session_generation, next_generation);
        const char attached[] = "{\"connected\":true}";
        esp_err_t event_error = event_journal_submit(RUNTIME_EVENT_ADH_LINK, attached,
                                                    sizeof attached - 1, esp_timer_get_time() / 1000);
        if (event_error != ESP_OK) ESP_LOGW(TAG, "USB event not staged: %s", esp_err_to_name(event_error));

        while (!atomic_load(&disconnected)) {
            ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        }

        xSemaphoreTake(session_lock, portMAX_DELAY);
        cdc_acm_host_close(device);
        device = NULL;
        xSemaphoreGive(session_lock);
        ESP_LOGW(TAG, "HX118 USB disconnected");
        const char detached[] = "{\"connected\":false}";
        event_error = event_journal_submit(RUNTIME_EVENT_ADH_LINK, detached,
                                           sizeof detached - 1, esp_timer_get_time() / 1000);
        if (event_error != ESP_OK) ESP_LOGW(TAG, "USB event not staged: %s", esp_err_to_name(event_error));
    }
}

static esp_err_t start_host(uint16_t vid, uint16_t pid, uint8_t interface_number, bool probe)
{
    if (session_lock != NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    if (vid == 0 || pid == 0) {
        ESP_LOGW(TAG, "HX118 disabled until its measured USB ID/interface are provisioned");
        return ESP_ERR_NOT_FOUND;
    }
    vcp_open_fn driver = driver_for(vid, pid);
    if (!probe && driver == NULL) {
        ESP_LOGE(TAG, "Unsupported HX118 %04X:%04X interface %u", vid, pid, interface_number);
        return ESP_ERR_NOT_SUPPORTED;
    }

    session_lock = xSemaphoreCreateMutex();
    rx_stream = xStreamBufferCreate(RTU_CAPACITY * 2, 1);
    esp_err_t err = ESP_ERR_NO_MEM;
    bool host_installed = false;
    bool cdc_installed = false;
    if (session_lock == NULL || rx_stream == NULL) {
        goto fail;
    }
    const usb_host_config_t host_config = {
        .skip_phy_setup = false,
        .intr_flags = ESP_INTR_FLAG_LEVEL1,
    };
    err = usb_host_install(&host_config);
    if (err != ESP_OK) {
        goto fail;
    }
    host_installed = true;
    allowed_vid = vid;
    allowed_pid = pid;
    allowed_interface = interface_number;
    probe_only = probe;
    if (probe) {
        portENTER_CRITICAL(&probe_lock);
        probe_status = (hx118_probe_status_t){.expected_vid = vid, .expected_pid = pid};
        portEXIT_CRITICAL(&probe_lock);
    }
    open_driver = driver;
    const cdc_acm_host_driver_config_t cdc_config = {
        .driver_task_stack_size = 4096,
        .driver_task_priority = 11,
        .xCoreID = USB_TASK_CORE,
        .new_dev_cb = inspect_device,
    };
    err = cdc_acm_host_install(&cdc_config);
    if (err != ESP_OK) {
        goto fail;
    }
    cdc_installed = true;
    /* The CDC callback still holds a temporary device handle until it returns.
     * A lower-priority owner on the same core only opens it after that callback.
     */
    if (!probe && xTaskCreatePinnedToCore(maintain_connection, "hx118", 4096, NULL, 8,
                               &connection_task, USB_TASK_CORE) != pdPASS) {
        err = ESP_ERR_NO_MEM;
        goto fail;
    }
    /* Register the CDC client before processing events for an already attached device. */
    if (xTaskCreate(usb_events, "usb_host", 4096, NULL, 10, NULL) != pdPASS) {
        err = ESP_ERR_NO_MEM;
        goto fail;
    }
    if (probe) {
        ESP_LOGI(TAG, "USB Host ready in descriptor probe mode; waiting for %04X:%04X", vid, pid);
    } else {
        ESP_LOGI(TAG, "USB Host ready; waiting for HX118 allowlist %04X:%04X interface %u",
                 vid, pid, interface_number);
    }
    return ESP_OK;

fail:
    portENTER_CRITICAL(&probe_lock);
    probe_status = (hx118_probe_status_t){0};
    portEXIT_CRITICAL(&probe_lock);
    if (connection_task != NULL) {
        vTaskDelete(connection_task);
        connection_task = NULL;
    }
    if (cdc_installed) {
        cdc_acm_host_uninstall();
    }
    if (host_installed) {
        usb_host_uninstall();
    }
    if (rx_stream != NULL) {
        vStreamBufferDelete(rx_stream);
        rx_stream = NULL;
    }
    if (session_lock != NULL) {
        vSemaphoreDelete(session_lock);
        session_lock = NULL;
    }
    return err;
}

esp_err_t hx118_host_start(uint16_t vid, uint16_t pid, uint8_t interface_number)
{
    return start_host(vid, pid, interface_number, false);
}

esp_err_t hx118_host_probe(uint16_t vid, uint16_t pid)
{
    return start_host(vid, pid, 0, true);
}

bool hx118_host_probe_status(hx118_probe_status_t *out)
{
    portENTER_CRITICAL(&probe_lock);
    *out = probe_status;
    portEXIT_CRITICAL(&probe_lock);
    return out->expected_vid != 0;
}

uint32_t hx118_host_generation(void)
{
    return atomic_load(&disconnected) ? 0 : atomic_load(&session_generation);
}

bool hx118_host_connected(void)
{
    return hx118_host_generation() != 0;
}

static esp_err_t receive_frame(const uint8_t *tx, uint8_t *frame,
                               size_t *used, size_t normal_length, int64_t deadline)
{
    hx118_rx_frame_t response = {
        .function = tx[1],
        .normal_length = normal_length,
        .deadline_us = deadline,
    };

    for (;;) {
        hx118_rx_status_t status = hx118_rx_status(
            &response, esp_timer_get_time(), !xStreamBufferIsEmpty(rx_stream),
            !atomic_load(&disconnected) && !atomic_load(&rx_error));
        switch (status) {
        case HX118_RX_COMPLETE:
            return ESP_OK;
        case HX118_RX_TIMED_OUT:
            return ESP_ERR_TIMEOUT;
        case HX118_RX_LINK_LOST:
            return ESP_ERR_INVALID_STATE;
        case HX118_RX_WAITING:
            break;
        }

        size_t received = xStreamBufferReceive(rx_stream, frame + response.length,
                                              RTU_CAPACITY - response.length,
                                              pdMS_TO_TICKS(RECEIVE_SLICE_MS));
        if (received != 0) {
            bool fits = hx118_rx_append(&response, frame, received, esp_timer_get_time());
            *used = response.length;
            if (!fits) {
                return ESP_ERR_INVALID_SIZE;
            }
        }
    }
}

esp_err_t hx118_exchange_at_generation_guarded(const uint8_t *tx, size_t tx_len,
                                       uint8_t *rx, size_t rx_cap, size_t *rx_len,
                                       uint32_t timeout_ms, bool *possibly_sent,
                                       uint32_t required_generation,
                                       bool (*may_send)(const void *), const void *context)
{
    if (rx_len != NULL) {
        *rx_len = 0;
    }
    if (possibly_sent != NULL) {
        *possibly_sent = false;
    }
    if (tx == NULL || tx_len < 2 || tx_len > RTU_CAPACITY ||
        rx == NULL || rx_cap < HX118_EXCEPTION_LENGTH || rx_cap >= RTU_CAPACITY ||
        rx_len == NULL || possibly_sent == NULL || (int64_t)timeout_ms * 1000 <= HX118_QUIET_US) {
        return ESP_ERR_INVALID_ARG;
    }
    if (session_lock == NULL || xSemaphoreTake(session_lock, 0) != pdTRUE) {
        return ESP_ERR_INVALID_STATE;
    }

    esp_err_t err = ESP_ERR_INVALID_STATE;
    uint32_t current_generation = hx118_host_generation();
    if (current_generation == 0 ||
        (required_generation != 0 && required_generation != current_generation)) {
        goto done;
    }
    if (atomic_load(&rx_error) || !xStreamBufferIsEmpty(rx_stream)) {
        /* A stale response must not be matched to today's request. Drain the
         * queued bytes without transmitting and let the caller requalify ADH. */
        uint8_t stale[RTU_CAPACITY];
        size_t n = xStreamBufferReceive(rx_stream, stale, sizeof(stale), 0);
        if (n != 0) {
            ESP_LOGW(TAG, "Discarding %u byte(s) received outside an RTU transaction", (unsigned)n);
            ESP_LOG_BUFFER_HEX_LEVEL(TAG, stale, n, ESP_LOG_WARN);
        }
        atomic_store(&rx_error, false);
        led_status_post(LED_ERROR);
        goto done;
    }

    int64_t deadline = esp_timer_get_time() + (int64_t)timeout_ms * 1000;
    uint32_t tx_timeout = timeout_ms < USB_TX_TIMEOUT_MS ? timeout_ms : USB_TX_TIMEOUT_MS;
    /* Submission authorization linearizes here, while owning the transport.
     * No waiting/logging between the final guard and this single USB submission.
     * Later invalidation cannot retract a physical transfer; never retry it. */
    if (hx118_host_generation() != current_generation ||
        (may_send && !may_send(context))) goto done;
    *possibly_sent = true;
    err = cdc_acm_host_data_tx_blocking(device, tx, tx_len, tx_timeout);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Modbus TX attempted, USB OUT returned %s", esp_err_to_name(err));
        ESP_LOG_BUFFER_HEX_LEVEL(TAG, tx, tx_len, ESP_LOG_WARN);
        led_status_post(LED_ERROR);
        goto done;
    }
    ESP_LOGI(TAG, "Modbus TX, %u byte(s), USB OUT completed", (unsigned)tx_len);
    ESP_LOG_BUFFER_HEX_LEVEL(TAG, tx, tx_len, ESP_LOG_INFO);
    led_status_post(LED_MODBUS_TX);

    uint8_t frame[RTU_CAPACITY];
    size_t used = 0;
    err = receive_frame(tx, frame, &used, rx_cap, deadline);
    if (used != 0) {
        ESP_LOGI(TAG, "Modbus RX, %u byte(s)", (unsigned)used);
        ESP_LOG_BUFFER_HEX_LEVEL(TAG, frame, used, ESP_LOG_INFO);
        *rx_len = used < rx_cap ? used : rx_cap;
        memcpy(rx, frame, *rx_len);
    }
    /* Authorization was consumed at submission. A later network/lease change
     * does not erase ACK evidence; only USB-session continuity is checked here. */
    if (err == ESP_OK && hx118_host_generation() != current_generation) {
        err = ESP_ERR_INVALID_STATE;
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Modbus RX: %s", esp_err_to_name(err));
        if (!atomic_load(&disconnected)) {
            led_status_post(LED_ERROR);
        }
    }

done:
    xSemaphoreGive(session_lock);
    return err;
}

esp_err_t hx118_exchange_at_generation(const uint8_t *tx, size_t tx_len,
                                       uint8_t *rx, size_t rx_cap, size_t *rx_len,
                                       uint32_t timeout_ms, bool *possibly_sent,
                                       uint32_t required_generation)
{
    return hx118_exchange_at_generation_guarded(tx, tx_len, rx, rx_cap, rx_len,
                                               timeout_ms, possibly_sent,
                                               required_generation, NULL, NULL);
}

esp_err_t hx118_exchange(const uint8_t *tx, size_t tx_len, uint8_t *rx,
                         size_t rx_cap, size_t *rx_len, uint32_t timeout_ms,
                         bool *possibly_sent)
{
    return hx118_exchange_at_generation(tx, tx_len, rx, rx_cap, rx_len, timeout_ms,
                                        possibly_sent, 0);
}
