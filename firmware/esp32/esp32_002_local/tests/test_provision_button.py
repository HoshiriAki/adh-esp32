#!/usr/bin/env python3
"""Compile/run real button FSM, GPIO adapter and sole LED worker with SDK stubs.
No device/serial access. python3 tests/test_provision_button.py (CC defaults cc).
"""
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
STUBS = {
    "esp_err.h": """#pragma once
#include <stddef.h>
#include <stdbool.h>
#include <stdint.h>
typedef int esp_err_t;
#define ESP_OK 0
#define ESP_FAIL -1
#define ESP_ERR_INVALID_ARG 1
#define ESP_ERR_INVALID_STATE 2
#define ESP_ERR_NO_MEM 3
#define ESP_ERR_NOT_SUPPORTED 4
const char *esp_err_to_name(esp_err_t e);
""",
    "sdkconfig.h": "#pragma once\n",
    "esp_timer.h": "#pragma once\n#include <stdint.h>\nint64_t esp_timer_get_time(void);\n",
    "esp_log.h": "#pragma once\n#define ESP_LOGW(...) ((void)0)\n#define ESP_LOGI(...) ((void)0)\n",
    "freertos/FreeRTOS.h": """#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
typedef unsigned TickType_t;
typedef void *QueueHandle_t;
#define pdTRUE 1
#define pdFALSE 0
#define pdPASS 1
#define pdMS_TO_TICKS(ms) (ms)
#define portMAX_DELAY (~0u)
""",
    "freertos/task.h": """#pragma once
#include "FreeRTOS.h"
int xTaskCreate(void (*f)(void *), const char *name, unsigned stack, void *arg, unsigned priority, void *handle);
void vTaskDelay(TickType_t ticks);
""",
    "freertos/queue.h": """#pragma once
#include "FreeRTOS.h"
QueueHandle_t xQueueCreate(unsigned count, unsigned size);
int xQueueReset(QueueHandle_t q);
void vQueueDelete(QueueHandle_t q);
int xQueueSend(QueueHandle_t q, const void *item, TickType_t wait);
int xQueueReceive(QueueHandle_t q, void *item, TickType_t wait);
""",
    "driver/gpio.h": """#pragma once
#include "esp_err.h"
#define GPIO_NUM_0 0
#define GPIO_MODE_INPUT 1
#define GPIO_PULLUP_ENABLE 1
#define GPIO_PULLDOWN_DISABLE 0
#define GPIO_INTR_DISABLE 0
typedef struct { uint64_t pin_bit_mask; int mode, pull_up_en, pull_down_en, intr_type; } gpio_config_t;
esp_err_t gpio_config(const gpio_config_t *config);
int gpio_get_level(int gpio);
""",
    "driver/rmt_tx.h": """#pragma once
#include "esp_err.h"
typedef void *rmt_channel_handle_t;
typedef void *rmt_encoder_handle_t;
typedef struct { unsigned level0, duration0, level1, duration1; } rmt_symbol_word_t;
typedef struct { int gpio_num, clk_src, resolution_hz, mem_block_symbols, trans_queue_depth; } rmt_tx_channel_config_t;
typedef struct { int unused; } rmt_copy_encoder_config_t;
typedef struct { int unused; } rmt_transmit_config_t;
#define RMT_CLK_SRC_DEFAULT 0
esp_err_t rmt_tx_wait_all_done(rmt_channel_handle_t ch, int ms);
esp_err_t rmt_transmit(rmt_channel_handle_t ch, rmt_encoder_handle_t enc, const void *data, size_t size, const rmt_transmit_config_t *cfg);
esp_err_t rmt_new_tx_channel(const rmt_tx_channel_config_t *cfg, rmt_channel_handle_t *ch);
esp_err_t rmt_new_copy_encoder(const rmt_copy_encoder_config_t *cfg, rmt_encoder_handle_t *enc);
esp_err_t rmt_enable(rmt_channel_handle_t ch);
esp_err_t rmt_disable(rmt_channel_handle_t ch);
esp_err_t rmt_del_channel(rmt_channel_handle_t ch);
esp_err_t rmt_del_encoder(rmt_encoder_handle_t enc);
""",
}

def main():
    with tempfile.TemporaryDirectory(prefix="provision-button-") as temp:
        out = Path(temp)
        for name, source in STUBS.items():
            target = out / name
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_text(source)
        base = shlex.split(os.environ.get("CC", "cc")) + shlex.split(os.environ.get("CFLAGS", "")) + [
            "-std=c11", "-Wall", "-Wextra", "-Werror", "-Wno-unused-variable",
            "-I", str(out), "-I", str(ROOT / "main")]
        cases = [
            ("fsm", ["-DPROVISION_BUTTON_HOST_TEST"], [ROOT / "tests/test_provision_button.c", ROOT / "main/provision_button.c"]),
            ("button-enabled", ["-DCONFIG_CAB_SETUP_BUTTON_YN038=1", "-DCONFIG_IDF_TARGET_ESP32S3=1"], [ROOT / "tests/test_provision_button_runtime.c"]),
            ("button-disabled", [], [ROOT / "tests/test_provision_button_runtime.c"]),
            ("button-explicit-disabled", ["-DCONFIG_CAB_SETUP_BUTTON_YN038=0"], [ROOT / "tests/test_provision_button_runtime.c"]),
            ("led", [], [ROOT / "tests/test_provision_button_led.c"]),
        ]
        for name, flags, files in cases:
            exe = out / name
            subprocess.run(base + flags + list(map(str, files)) + ["-o", str(exe)], check=True)
            subprocess.run([str(exe)], check=True)
        # The explicit board mapping must never silently build for another SoC.
        bad = subprocess.run(base + ["-DCONFIG_CAB_SETUP_BUTTON_YN038=1", "-c", str(ROOT / "main/provision_button.c"), "-o", str(out / "bad.o")], capture_output=True, text=True)
        assert bad.returncode != 0 and "requires the ESP32-S3 board target" in bad.stderr
        print("board macro guard: PASS")

if __name__ == "__main__":
    main()
