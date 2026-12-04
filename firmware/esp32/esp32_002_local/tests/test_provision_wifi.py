#!/usr/bin/env python3
"""Host-build real wifi_link.c; only SDK/project boundary headers are stubbed.
Run normally or with CFLAGS='-fsanitize=address,undefined -fno-omit-frame-pointer'.
For real runtime_random + native mbedTLS forced-reseed tests also set
ML307_MBED_SOURCE (or IDF_PATH) and ML307_MBED_BUILD, as in test_ml307.py.
No radio, serial, SDK modification or firmware flashing.
"""
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
MAIN = HERE.parent / 'main'
with tempfile.TemporaryDirectory(prefix='provision-wifi-') as temp:
    root = Path(temp)
    for name in ('wifi_link.c', 'wifi_link.h'):
        shutil.copy2(MAIN / name, root / name)
    shutil.copy2(HERE / 'test_provision_wifi_stubs.h', root)
    for name in ('esp_err.h', 'esp_event.h', 'esp_log.h', 'esp_netif.h', 'esp_wifi.h',
                 'freertos/FreeRTOS.h', 'freertos/event_groups.h', 'freertos/semphr.h',
                 'freertos/task.h', 'led_status.h', 'config_store.h', 'network_manager.h',
                 'event_journal.h', 'runtime_events.h', 'runtime_random.h', 'esp_timer.h'):
        target = root / name
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_text('#include "test_provision_wifi_stubs.h"\n')
    for gateway in (0, 1):
        output = root / f'test-wifi-{gateway}'
        subprocess.run([os.environ.get('CC', 'cc'), '-D_POSIX_C_SOURCE=200809L', '-std=c11',
                        '-Wall', '-Wextra', '-Werror', '-g', *shlex.split(os.environ.get('CFLAGS', '')),
                        f'-DCONFIG_CAB_ERP_GATEWAY={gateway}',
                        '-I', str(root), str(HERE / 'test_provision_wifi.c'), '-o', str(output)], check=True)
        subprocess.run([str(output)], check=True)
    source = os.environ.get('ML307_MBED_SOURCE')
    if not source and os.environ.get('IDF_PATH'):
        source = str(Path(os.environ['IDF_PATH']) / 'components/mbedtls/mbedtls')
    build = Path(os.environ.get('ML307_MBED_BUILD', str(Path(tempfile.gettempdir()) / 'ml307-mbedtls-native')))
    if source:
        archive = build / 'library/libmbedcrypto.a'
        if not archive.is_file():
            raise SystemExit('Build native mbedTLS first; ML307_MBED_BUILD must contain library/libmbedcrypto.a')
        shutil.copy2(MAIN / 'runtime_random.c', root / 'runtime_random.c')
        (root / 'bootloader_random.h').write_text('#pragma once\nvoid bootloader_random_enable(void);\nvoid bootloader_random_disable(void);\n')
        (root / 'esp_random.h').write_text('#pragma once\n#include <stddef.h>\nvoid esp_fill_random(void *,size_t);\n')
        entropy_output = root / 'test-entropy'
        subprocess.run([os.environ.get('CC', 'cc'), '-D_POSIX_C_SOURCE=200809L', '-std=c11',
                        '-Wall', '-Wextra', '-Werror', '-g', *shlex.split(os.environ.get('CFLAGS', '')),
                        '-I', str(root), '-I', str(Path(source) / 'include'),
                        str(HERE / 'test_provision_wifi_entropy.c'), str(archive), '-o', str(entropy_output)], check=True)
        subprocess.run([str(entropy_output)], check=True)
    else:
        print('SKIP real entropy/mbedTLS test: set ML307_MBED_SOURCE (or IDF_PATH) + ML307_MBED_BUILD')
