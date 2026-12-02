#include <cstdlib>
#include <atomic>
#include <memory>
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_intr_alloc.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/stream_buffer.h"
#include "usb/usb_host.h"
#include "usb/cdc_acm_host.h"
#include "usb/vcp.hpp"
#include "usb/vcp_ch34x.hpp"
#include "usb/vcp_cp210x.hpp"
#include "usb/vcp_ftdi.hpp"
#include "probe.hpp"

using namespace esp_usb;
namespace {
constexpr auto TAG = "HX118_PROBE";
StreamBufferHandle_t rx;
std::atomic<bool> disconnected{false}, fault{false};

bool on_rx(const uint8_t* data, size_t n, void*) {
    if (xStreamBufferSend(rx, data, n, 0) != n) fault.store(true);
    return true;
}
void on_event(const cdc_acm_host_dev_event_data_t* e, void*) {
    if (e->type == CDC_ACM_HOST_DEVICE_DISCONNECTED) disconnected.store(true);
    if (e->type == CDC_ACM_HOST_ERROR) fault.store(true);
}
void usb_events(void*) {
    for (;;) {
        uint32_t flags = 0;
        ESP_ERROR_CHECK(usb_host_lib_handle_events(portMAX_DELAY, &flags));
        if (flags & USB_HOST_LIB_EVENT_FLAGS_NO_CLIENTS) usb_host_device_free_all();
    }
}
// A failed transaction ends the session rather than matching a late reply
// to a later identical request.
bool read_identity(CdcAcmDevice& dev, probe::Identity& result) {
    if (disconnected.load() || fault.load() || xStreamBufferBytesAvailable(rx)) return false;
    auto q = probe::request();
    if (dev.tx_blocking(q.data(), q.size()) != ESP_OK) return false;
    uint8_t frame[64]{};
    size_t used = 0, need = probe::response_size;
    const int64_t deadline = esp_timer_get_time() + 500000;
    while (esp_timer_get_time() < deadline && !disconnected.load() && !fault.load()) {
        used += xStreamBufferReceive(rx, frame + used, sizeof(frame) - used, pdMS_TO_TICKS(10));
        if (used >= 2 && frame[1] == 0x83) need = 5;
        if (used >= 2 && (frame[0] != probe::address || (frame[1] != 3 && frame[1] != 0x83))) return false;
        if (used >= need) {
            if (used != need) return false;
            uint8_t extra;
            if (xStreamBufferReceive(rx, &extra, 1, pdMS_TO_TICKS(30)) != 0) return false;
            auto decoded = probe::decode(frame, used, result);
            if (decoded != probe::Result::ok) {
                ESP_LOGW(TAG, "decode=%d", int(decoded));
                return false;
            }
            return !fault.load() && !disconnected.load();
        }
    }
    return false;
}
}
extern "C" void app_main() {
    rx = xStreamBufferCreate(512, 1);
    if (!rx) { ESP_LOGE(TAG, "RX allocation failed"); return; }
    usb_host_config_t hc{};
    hc.skip_phy_setup = false;
    hc.intr_flags = ESP_INTR_FLAG_LEVEL1;
    ESP_ERROR_CHECK(usb_host_install(&hc));
    if (xTaskCreate(usb_events, "usb_events", 4096, nullptr, 10, nullptr) != pdPASS) abort();
    ESP_ERROR_CHECK(cdc_acm_host_install(nullptr));
    VCP::register_driver<FT23x>();
    VCP::register_driver<CP210x>();
    VCP::register_driver<CH34x>();
    for (;;) {
        disconnected.store(false); fault.store(false);
        xStreamBufferReset(rx);
        cdc_acm_host_device_config_t cfg{};
        cfg.connection_timeout_ms = 5000;
        cfg.out_buffer_size = 512; cfg.in_buffer_size = 512;
        cfg.event_cb = on_event; cfg.data_cb = on_rx;
        ESP_LOGI(TAG, "Waiting for sole attached HX118/VCP device");
        std::unique_ptr<CdcAcmDevice> dev(VCP::open(&cfg));
        if (!dev) { vTaskDelay(pdMS_TO_TICKS(1000)); continue; }
        cdc_acm_line_coding_t coding{};
        coding.dwDTERate = 9600; coding.bCharFormat = 0;
        coding.bParityType = 0; coding.bDataBits = 8;
        unsigned passed = 0, matched = 0;
        if (dev->line_coding_set(&coding) == ESP_OK) {
            vTaskDelay(pdMS_TO_TICKS(100));
            for (unsigned i = 0; i < 20; ++i) {
                probe::Identity x;
                if (!read_identity(*dev, x)) { ESP_LOGW(TAG, "Read %u failed", i+1); break; }
                ++passed; if (probe::baseline(x)) ++matched;
                ESP_LOGI(TAG, "Read %u: FW=%04X MODEL=%04X CAP=%04X", i+1, unsigned(x.fw), unsigned(x.model), unsigned(x.capability));
                vTaskDelay(pdMS_TO_TICKS(100));
            }
        } else ESP_LOGE(TAG, "9600 8N1 configuration failed");
        ESP_LOGI(TAG, "LINK=%s (%u/20) BASELINE=%s (%u/20)", passed==20?"PASS":"FAIL", passed, matched==20?"MATCH":"NOT_MATCHED", matched);
        ESP_LOGI(TAG, "Unplug HX118 to start a new test session");
        while (!disconnected.load()) vTaskDelay(pdMS_TO_TICKS(50));
        dev.reset();
        vTaskDelay(pdMS_TO_TICKS(200));
    }
}
