#!/usr/bin/env python3
"""Compile unchanged real controller C, real IDF cJSON; fake SDK/RTOS boundaries only.
No hardware, radio, serial, firmware or real network servers. Runs ASan+UBSan.
"""
import os
from pathlib import Path
import sys
import shutil
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
MAIN = HERE.parent / 'main'
IDF = Path(os.environ.get('IDF_PATH', '/home/hoshi/esp/esp-idf-v5.5.6'))
CJSON = IDF / 'components/json/cJSON'
assert (CJSON / 'cJSON.c').is_file(), 'Set IDF_PATH to ESP-IDF with real cJSON'
with tempfile.TemporaryDirectory(prefix='provision-controller-') as tmp:
    root = Path(tmp)
    for name in ('wifi_provisioning.c', 'wifi_provisioning.h', 'config_store.h',
                 'server_session.h', 'wifi_link.h', 'ethernet_link.h', 'provision_portal.h', 'provision_ap_key.h', 'adh_local.h', 'ml307_at.h', 'ml307_socket.h'):
        shutil.copy2(MAIN / name, root / name)
    shutil.copy2(HERE / 'provisioning_stubs/controller_boundary.h', root)
    for name in ('esp_err.h', 'erp_worker.h', 'esp_mac.h',
                 'esp_netif_sntp.h', 'esp_system.h', 'esp_timer.h',
                 'freertos/FreeRTOS.h', 'freertos/queue.h', 'freertos/semphr.h',
                 'freertos/task.h', 'led_status.h', 'network_manager.h',
                 'provision_button.h', 'runtime_random.h', 'local_http.h'):
        path = root / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text('#include "controller_boundary.h"\n')
    (root / 'esp_netif.h').write_text('typedef struct esp_netif_obj esp_netif_t;\n')
    for ethernet, gateway, field in ((0, 0, 0), (1, 1, 0), (1, 0, 0), (1, 1, 1), (1, 1, 2)):
        output = root / f'controller-{ethernet}-{gateway}-{field}'
        subprocess.run([os.environ.get('CC', 'cc'), '-std=c11', '-Wall', '-Wextra', '-Werror',
                        '-g', '-fsanitize=address,undefined', '-fno-omit-frame-pointer', *(['-Wno-deprecated-declarations'] if sys.platform == 'darwin' else ['-fno-pie', '-no-pie']),
                        f'-DCONFIG_CAB_ETHERNET_W5500={ethernet}', f'-DCONFIG_CAB_ERP_GATEWAY={gateway}',
                        f'-DCONFIG_CAB_ETHERNET_CELLULAR_ONLY={int(field == 1)}',
                        f'-DCONFIG_CAB_ETHERNET_ONLY={int(field == 2)}',
                        '-I', str(root), '-I', str(CJSON), str(HERE / 'test_provisioning_controller.c'),
                        str(CJSON / 'cJSON.c'), '-lm', '-o', str(output)], check=True)
        subprocess.run([str(output)], check=True)
