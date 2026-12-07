#!/usr/bin/env python3
"""Actual ESP32 application session code; fake transport/clock and real HMAC."""
from pathlib import Path
import os
import subprocess
import tempfile

APP=Path(__file__).resolve().parents[1]
CJSON=Path(os.environ['CJSON_DIR'])
TLS=Path(os.environ['ML307_MBED_BUILD'])
IDF=Path(os.environ['IDF_PATH'])


def main():
    headers=IDF/'components/mbedtls/mbedtls/include'
    with tempfile.TemporaryDirectory(prefix='r1-link-') as work:
        temp=Path(work)
        (temp/'esp_err.h').write_text('#pragma once\ntypedef int esp_err_t;\n#define ESP_OK 0\n#define ESP_FAIL -1\n#define ESP_ERR_INVALID_ARG 1\n#define ESP_ERR_NO_MEM 2\n#define ESP_ERR_INVALID_SIZE 3\n#define ESP_ERR_INVALID_STATE 4\n#define ESP_ERR_INVALID_RESPONSE 5\n',encoding='utf-8')
        (temp/'esp_timer.h').write_text('#pragma once\n#include <stdint.h>\nint64_t esp_timer_get_time(void);\n',encoding='utf-8')
        for sanitize in (False,True):
            exe=temp/f'session-{int(sanitize)}'
            command=[os.environ.get('CC','cc'),'-std=c11','-Wall','-Wextra','-Werror','-pedantic',
                     *(['-fsanitize=address,undefined','-fno-pie','-no-pie'] if sanitize else []),
                     '-I',str(temp),'-I',str(APP/'main'),'-I',str(CJSON),'-I',str(headers),
                     str(APP/'tests/test_r1_link.c'),str(APP/'main/r1_link.c'),str(APP/'main/r1_wire.c'),
                     str(CJSON/'cJSON.c'),str(TLS/'library/libmbedcrypto.a'),'-o',str(exe)]
            subprocess.run(command,check=True)
            subprocess.run([str(exe)],check=True)


if __name__=='__main__': main()
