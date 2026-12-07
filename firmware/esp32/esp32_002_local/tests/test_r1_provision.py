#!/usr/bin/env python3
"""Build R1 controller, Wi-Fi, portal and config paths with host SDK/NVS boundaries.
Requires ESP-IDF cJSON via IDF_PATH, e.g. ESP-IDF 5.5.6. No hardware or host sockets.
"""
import os
from pathlib import Path
import runpy
import shutil
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
MAIN = HERE.parent / 'main'
CJSON = Path(os.environ.get('IDF_PATH', '/home/hoshi/esp/esp-idf-v5.5.6')) / 'components/json/cJSON'
CC = os.environ.get('CC', 'cc')
FLAGS = ['-std=c11', '-Wall', '-Wextra', '-Werror', '-D_DEFAULT_SOURCE', '-DCONFIG_CAB_R1_WSS=1',
         '-g', '-fsanitize=address,undefined', '-fno-omit-frame-pointer', '-fno-pie', '-no-pie']
sys.dont_write_bytecode = True
assert (CJSON / 'cJSON.c').is_file(), 'Set IDF_PATH to ESP-IDF with real cJSON'


def write(root, name, data):
    p = root / name
    p.parent.mkdir(parents=True, exist_ok=True)
    p.write_text(data)


def copy(root, *names):
    for name in names:
        shutil.copy2(MAIN / name, root / name)


def run(root, case, *extra):
    out = root / 'run'
    subprocess.run([CC, *FLAGS, '-I', str(root), str(HERE / f'test_r1_provision_{case}.c'),
                    *map(str, extra), '-o', str(out)], check=True)
    subprocess.run([str(out)], check=True)


with tempfile.TemporaryDirectory(prefix='r1-provision-') as path:
    root = Path(path)
    cfg = root / 'cfg'
    for name, content in runpy.run_path(str(HERE / 'test_config_store.py'))['STUBS'].items():
        write(cfg, name, content)
    run(cfg, 'config', '-DCONFIG_STORE_HOST_TEST')

    wifi = root / 'wifi'
    wifi.mkdir()
    copy(wifi, 'wifi_link.c', 'wifi_link.h')
    shutil.copy2(HERE / 'test_provision_wifi_stubs.h', wifi)
    for name in ('esp_err.h', 'esp_event.h', 'esp_log.h', 'esp_netif.h', 'esp_wifi.h',
                 'freertos/FreeRTOS.h', 'freertos/event_groups.h', 'freertos/semphr.h',
                 'freertos/task.h', 'led_status.h', 'config_store.h', 'network_manager.h',
                 'event_journal.h', 'runtime_events.h', 'runtime_random.h', 'esp_timer.h'):
        write(wifi, name, '#include "test_provision_wifi_stubs.h"\n')
    run(wifi, 'wifi', '-DCONFIG_CAB_ERP_GATEWAY=1')

    ctrl = root / 'ctrl'
    ctrl.mkdir()
    copy(ctrl, 'wifi_provisioning.c', 'wifi_provisioning.h', 'config_store.h', 'server_session.h',
         'wifi_link.h', 'provision_portal.h', 'provision_ap_key.h', 'adh_local.h', 'ml307_at.h',
         'ml307_socket.h', 'r1_link.h', 'r1_wire.h', 'r1_wss.h')
    shutil.copy2(HERE / 'provisioning_stubs/controller_boundary.h', ctrl)
    for name in ('esp_err.h', 'erp_worker.h', 'esp_mac.h', 'esp_netif_sntp.h', 'esp_system.h',
                 'esp_timer.h', 'freertos/FreeRTOS.h', 'freertos/queue.h', 'freertos/semphr.h',
                 'freertos/task.h', 'led_status.h', 'provision_button.h', 'runtime_random.h', 'local_http.h'):
        write(ctrl, name, '#include "controller_boundary.h"\n')
    write(ctrl, 'network_manager.h', '#pragma once\n#include "controller_boundary.h"\n'
          'typedef enum { NETWORK_NONE, NETWORK_WIFI, NETWORK_CELLULAR, NETWORK_ETHERNET } network_transport_t;\n')
    write(ctrl, 'esp_netif.h', '#pragma once\ntypedef struct esp_netif_obj esp_netif_t;\n')
    run(ctrl, 'controller', '-I', CJSON, CJSON / 'cJSON.c', '-lm')

    copy(ctrl, 'provision_portal.c')
    write(ctrl, 'sdkconfig.h', '#pragma once\n')
    run(ctrl, 'portal', '-DHOST_TEST=1', '-DESP_PLATFORM=1', '-pthread')
