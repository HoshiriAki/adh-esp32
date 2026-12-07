#!/usr/bin/env python3
"""Exercise the real R1 OTA service/manager with unsigned fixtures and host-only ESP-IDF mocks."""
import hashlib
import io
import json
import os
from pathlib import Path
import runpy
import shutil
import subprocess
import tarfile
import tempfile
import urllib.request

ROOT = Path(__file__).resolve().parents[1]
LEGACY = runpy.run_path(str(ROOT / 'tests/test_ota_isp.py'))
NVS = '''#pragma once
#include <stddef.h>
#include "esp_err.h"
#define ESP_ERR_NVS_NOT_FOUND 11
typedef unsigned nvs_handle_t;
typedef enum {NVS_READONLY, NVS_READWRITE} nvs_open_mode_t;
esp_err_t nvs_open_from_partition(const char *,const char *,nvs_open_mode_t,nvs_handle_t *);
esp_err_t nvs_get_blob(nvs_handle_t,const char *,void *,size_t *);
esp_err_t nvs_set_blob(nvs_handle_t,const char *,const void *,size_t);
esp_err_t nvs_erase_key(nvs_handle_t,const char *);
esp_err_t nvs_commit(nvs_handle_t);
void nvs_close(nvs_handle_t);
'''


def dependencies(build):
    if 'MBEDTLS_SOURCE' in os.environ:
        mbed = Path(os.environ['MBEDTLS_SOURCE'])
    else:
        url = 'https://codeload.github.com/Mbed-TLS/mbedtls/tar.gz/refs/tags/v2.28.9'
        data = urllib.request.urlopen(url, timeout=90).read()
        assert hashlib.sha256(data).hexdigest() == 'e4dbcf86a4fb31506482888560f02b161e0ecfb82fee0643abcfc86abee5817e'
        with tarfile.open(fileobj=io.BytesIO(data)) as archive:
            for item in archive.getmembers():
                path = Path(item.name)
                if path.is_absolute() or '..' in path.parts or not (item.isfile() or item.isdir()):
                    raise RuntimeError('unsafe archive entry')
            archive.extractall(build)
        mbed = build / 'mbedtls-2.28.9'
    for name in ['cJSON.h', 'cJSON.c']:
        if 'CJSON_SOURCE' in os.environ:
            data = (Path(os.environ['CJSON_SOURCE']) / name).read_bytes()
        else:
            url = 'https://raw.githubusercontent.com/DaveGamble/cJSON/v1.7.19/' + name
            data = urllib.request.urlopen(url, timeout=60).read()
        (build / name).write_bytes(data)
    return mbed


def fixtures(build):
    stubs = dict(LEGACY['STUBS'])
    stubs['nvs.h'] = NVS
    stubs['esp_app_desc.h'] = stubs['esp_app_desc.h'].replace('char version[32];',
                                                          'char version[32]; uint8_t app_elf_sha256[32];')
    stubs['esp_ota_ops.h'] += '#define ESP_OTA_IMG_INVALID 3\n#define ESP_OTA_IMG_ABORTED 4\n'
    for name, content in stubs.items():
        (build / name).write_text(content, encoding='ascii')

    image = bytes(range(128))
    fixture = LEGACY['arr']('test_image', image)
    fields = dict(kind=1, release_counter=2, image_size=len(image), model=100,
                  target='board-rev-a', version='2.0', url='https://updates.example/image.bin',
                  sha256=hashlib.sha256(image).hexdigest())

    def announcement(manifest):
        return json.dumps(dict(schema=1, available=True, manifest=manifest), separators=(',', ':'))

    good = announcement(fields)
    for name, payload in [('announcement', good), ('old_release', announcement(dict(fields, release_counter=1))),
                          ('same_version', announcement(dict(fields, version='1.0'))),
                          ('wrong_target', announcement(dict(fields, target='board-rev-b'))),
                          ('wrong_model', announcement(dict(fields, model=101))),
                          ('oversized', announcement(dict(fields, image_size=0x200001))),
                          ('wrong_origin_path', announcement(dict(fields, url='https://updates.example.evil/image.bin')))]:
        fixture += f'static const char {name}[] = {json.dumps(payload)};\n'

    malformed = [announcement(dict(fields, signature='obsolete')), announcement(dict(fields, unexpected=True)),
                 announcement({k: v for k, v in fields.items() if k != 'sha256'}),
                 announcement(dict(fields, kind=2)), announcement(dict(fields, model=0)),
                 announcement(dict(fields, release_counter=0)), announcement(dict(fields, image_size=0)),
                 announcement(dict(fields, model=4294967296)), announcement(dict(fields, model=-1)),
                 announcement(dict(fields, model=1.5)), announcement(dict(fields, sha256='F' * 64)),
                 announcement(dict(fields, version='bad label')), announcement(dict(fields, version='x' * 32)),
                 announcement(dict(fields, target='board-rev-a\0suffix')),
                 good.replace('"model":100', '"model":100,"m\\u006fdel":100'),
                 good.replace('"model":100', '"model":0100'), good.replace('"model":100', '"model":100.'),
                 good.replace('"version":"2.0"', '"version":"2.0\\uZZZZsuffix"'),
                 good.replace('"version":"2.0"', '"version":"2.0\nsuffix"'),
                 good.replace('"model":100', '"model":' + '1e400'),
                 good.replace('"model":100', '"model":' + '[' * 10 + '1' + ']' * 10),
                 good[:-1], good + 'trailing']
    fixture += 'static const char *const malformed[] = {\n' + ''.join(
        f'    {json.dumps(payload)},\n' for payload in malformed) + '};\n'
    (build / 'r1_ota_fixture.h').write_text(fixture, encoding='ascii')


def main():
    gcc = os.environ.get('CC') or shutil.which('gcc')
    if not gcc and Path('C:/msys64/ucrt64/bin/gcc.exe').is_file():
        gcc = 'C:/msys64/ucrt64/bin/gcc.exe'
    if not gcc:
        raise SystemExit('gcc not found; set CC')
    env = dict(os.environ)
    env['PATH'] = str(Path(gcc).resolve().parent) + os.pathsep + env.get('PATH', '')
    with tempfile.TemporaryDirectory(prefix='r1-ota-host-') as tmp:
        build = Path(tmp)
        mbed = dependencies(build)
        fixtures(build)
        base = [gcc, '-std=c11', '-Wall', '-Wextra', '-Werror', '-DCONFIG_CAB_R1_WSS=1',
                '-I' + str(build), '-I' + str(ROOT / 'main'), '-I' + str(mbed / 'include')]
        service = str(ROOT / 'main/ota_service.c')
        current, next_image = build / 'ota_current.o', build / 'ota_next.o'
        unqualified = build / 'ota_unqualified.o'
        subprocess.run([*base, '-c', service, '-o', str(unqualified)], env=env, check=True)
        policy = ['-DOTA_RELEASE_TARGET="board-rev-a"', '-DOTA_RELEASE_MODEL=100U']
        subprocess.run([*base, *policy, '-DOTA_RELEASE_COUNTER=1U', '-c', service,
                        '-o', str(current)], env=env, check=True)
        renames = [f'-Dota_service_{name}=next_{name}' for name in
                   ['status', 'parse_manifest', 'install_announced', 'persist_boot_commit',
                    'report_boot', 'confirm_boot_health']]
        subprocess.run([*base, *policy, '-DOTA_RELEASE_COUNTER=2U', *renames,
                        '-c', service, '-o', str(next_image)], env=env, check=True)
        nm = Path(gcc).with_name('nm.exe' if os.name == 'nt' else 'nm')
        symbols = subprocess.check_output([str(nm), str(current)], env=env, text=True)
        assert all(word not in symbols for word in ('ota_service_tick', 'server_session_', 'esp_restart'))
        assert b'firmware/manifest' not in current.read_bytes()
        print('PASS R1 service object has no polling, legacy session or implicit restart entry', flush=True)
        inactive = build / 'ota_legacy_inactive.o'
        non_r1 = [arg for arg in base if arg != '-DCONFIG_CAB_R1_WSS=1']
        subprocess.run([*non_r1, *policy, '-DOTA_RELEASE_COUNTER=1U', '-c', service,
                        '-o', str(inactive)], env=env, check=True)
        symbols = subprocess.check_output([str(nm), str(inactive)], env=env, text=True)
        assert 'ota_service_tick' in symbols and 'server_session_' not in symbols
        assert b'firmware/manifest' not in inactive.read_bytes()
        print('PASS default non-R1 object has only an inactive poll stub', flush=True)
        exe = build / ('r1_ota.exe' if os.name == 'nt' else 'r1_ota')
        sources = [current, next_image, ROOT/'main/ota_manager.c', build/'cJSON.c', ROOT/'tests/test_r1_ota.c']
        sources += [mbed/'library/sha256.c', mbed/'library/platform_util.c']
        subprocess.run([*base, *map(str, sources), '-o', str(exe), *(['-lws2_32'] if os.name == 'nt' else [])],
                       env=env, check=True)
        symbols = subprocess.check_output([str(nm), str(exe)], env=env, text=True)
        assert all(word not in symbols for word in ('mbedtls_pk_', 'mbedtls_rsa_'))
        print('PASS linked kind=1 OTA manager/service use SHA-256 without release crypto', flush=True)
        for case in ('healthy', 'rollback', 'counter'):
            subprocess.run([str(exe), case], env=env, check=True)


if __name__ == '__main__':
    main()
