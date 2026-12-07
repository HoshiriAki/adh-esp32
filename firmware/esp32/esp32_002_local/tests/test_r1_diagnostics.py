#!/usr/bin/env python3
"""Actual R1 diagnostic dispatcher and bounded ring with fake host platform only."""
from pathlib import Path
import os
import subprocess
import tempfile

APP = Path(__file__).resolve().parents[1]
HEADERS = {
    'esp_err.h':'typedef int esp_err_t;\n#define ESP_OK 0\n#define ESP_ERR_NO_MEM 1\n#define ESP_FAIL (-1)\n',
    'esp_timer.h':'#pragma once\n#include <stdint.h>\nint64_t esp_timer_get_time(void);\n',
    'esp_system.h':'#pragma once\nunsigned esp_get_minimum_free_heap_size(void);\nvoid esp_restart(void);\n',
    'esp_log.h':'#pragma once\ntypedef int esp_log_level_t;\n#define ESP_LOG_INFO 3\nvoid esp_log_level_set(const char*,int);\n',
    'freertos/FreeRTOS.h':'#pragma once\n',
    'freertos/task.h':'#pragma once\nunsigned uxTaskGetStackHighWaterMark(void*);\n',
}


def main():
    cjson=Path(os.environ['CJSON_DIR'])
    with tempfile.TemporaryDirectory(prefix='r1-diagnostics-') as tmp:
        folder=Path(tmp)
        for name,text in HEADERS.items():
            p=folder/name; p.parent.mkdir(parents=True,exist_ok=True); p.write_text(text,encoding='utf-8')
        for asan in (False,True):
            flags=['-fsanitize=address,undefined','-fno-pie','-no-pie'] if asan else []
            binary=folder/('sanitizers' if asan else 'normal')
            actual=[os.environ.get('CC','cc'),'-std=c11','-Wall','-Wextra','-Werror','-pedantic',*flags,
                    '-I',str(folder),'-I',str(APP/'main'),'-I',str(cjson),
                    str(APP/'main/r1_diagnostics.c'),str(APP/'main/r1_wire.c'),str(cjson/'cJSON.c'),
                    str(APP/'tests/test_r1_diagnostics.c'),'-o',str(binary)]
            subprocess.run(actual,check=True)
            subprocess.run([str(binary)],check=True)


if __name__=='__main__': main()
