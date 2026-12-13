"""Run the actual supervisor task against deterministic clock, storage and bus adapters."""
import os
from pathlib import Path
import subprocess
import tempfile

tests = Path(__file__).resolve().parent
headers = {
    "sdkconfig.h": "#pragma once\n",
    "esp_err.h": """#pragma once
typedef int esp_err_t;
enum { ESP_OK, ESP_ERR_INVALID_SIZE, ESP_ERR_NO_MEM, ESP_ERR_NVS_NOT_FOUND };
""",
    "esp_log.h": "#define ESP_LOGE(tag,...) ((void)(tag))\n#define ESP_LOGW(tag,...) ((void)(tag))\n",
    "esp_system.h": "void esp_restart(void);\n",
    "esp_timer.h": "#include <stdint.h>\nint64_t esp_timer_get_time(void);\n",
    "nvs.h": """#include <stddef.h>
typedef int nvs_handle_t;
enum {NVS_READONLY,NVS_READWRITE};
int nvs_open(const char*,int,nvs_handle_t*);
void nvs_close(nvs_handle_t);
int nvs_get_blob(nvs_handle_t,const char*,void*,size_t*);
int nvs_set_blob(nvs_handle_t,const char*,const void*,size_t);
int nvs_commit(nvs_handle_t);
""",
    "freertos/FreeRTOS.h": "#define pdMS_TO_TICKS(x) (x)\n#define pdPASS 1\n",
    "freertos/task.h": """void vTaskDelay(unsigned);
int xTaskCreate(void (*)(void*),const char*,int,void*,int,void*);
""",
}
with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    for name, body in headers.items():
        header = root / name
        header.parent.mkdir(exist_ok=True, parents=True)
        header.write_text(body)
    exe = root / "test"
    for wired in (0, 1):
        subprocess.run([os.environ.get("CC", "cc"), "-std=c11", "-Wall", "-Wextra", "-Werror",
                        "-fsanitize=address,undefined", f"-DCONFIG_CAB_ETHERNET_ONLY={wired}",
                        "-I", str(root), str(tests/"test_erp_recovery.c"), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)
