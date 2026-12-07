#!/usr/bin/env python3
"""Exercise the real R1 OTA service/manager with RSA and host-only ESP-IDF mocks."""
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

from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import padding, rsa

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

    key = rsa.generate_private_key(public_exponent=65537, key_size=2048)
    pub = key.public_key().public_bytes(serialization.Encoding.PEM, serialization.PublicFormat.SubjectPublicKeyInfo)
    image = bytes(range(128))
    fixture = LEGACY['arr']('test_image', image)
    for counter in [1, 2]:
        (build / f'fixture_policy_{counter}.h').write_text(
            '#define OTA_RELEASE_TARGET "board-rev-a"\n'
            '#define OTA_RELEASE_MODEL 100U\n'
            f'#define OTA_RELEASE_COUNTER {counter}U\n'
            f'#define OTA_RELEASE_PUBLIC_KEY_PEM {json.dumps(pub.decode("ascii"))}\n', encoding='ascii')

    def announcement(counter, tamper=False):
        fields = dict(kind=1, release_counter=counter, image_size=len(image), model=100,
                      target='board-rev-a', version='2.0', url='https://updates.example/image.bin')
        digest = hashlib.sha256(image).digest()
        canonical = b'ADHUPD1\0' + b''.join(fields[k].to_bytes(4, 'big') for k in
            ['kind', 'release_counter', 'image_size', 'model']) + b''.join(fields[k].encode().ljust(n, b'\0')
            for k, n in [('target', 48), ('version', 32), ('url', 256)]) + digest
        signature = key.sign(canonical, padding.PKCS1v15(), hashes.SHA256())
        if tamper:
            signature = bytes([signature[0] ^ 1]) + signature[1:]
        fields.update(sha256=digest.hex(), signature=signature.hex())
        return json.dumps(dict(schema=1, available=True, manifest=fields), separators=(',', ':'))

    for name, payload in [('announcement', announcement(2)), ('bad_signature', announcement(2, True)),
                          ('old_release', announcement(1))]:
        fixture += f'static const char {name}[] = {json.dumps(payload)};\n'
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
        missing = subprocess.run([*base, '-c', service, '-o', str(build/'missing.o')], env=env,
                                 stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        assert missing.returncode != 0 and 'Official R1 OTA requires an approved external' in missing.stderr
        subprocess.run([*base, '-DCONFIG_CAB_R1_OTA_TEST_BUILD=1', '-c', service,
                        '-o', str(build/'unqualified.o')], env=env, check=True)
        print('PASS official policy gate rejects missing inputs; explicit unqualified build compiles', flush=True)
        subprocess.run([*base, '-DOTA_RELEASE_POLICY_HEADER="fixture_policy_1.h"', '-c', service,
                        '-o', str(current)], env=env, check=True)
        renames = [f'-Dota_service_{name}=next_{name}' for name in
                   ['status', 'parse_manifest', 'install_announced', 'persist_boot_commit',
                    'report_boot', 'confirm_boot_health']]
        subprocess.run([*base, '-DOTA_RELEASE_POLICY_HEADER="fixture_policy_2.h"', *renames,
                        '-c', service, '-o', str(next_image)], env=env, check=True)
        nm = Path(gcc).with_name('nm.exe' if os.name == 'nt' else 'nm')
        symbols = subprocess.check_output([str(nm), str(current)], env=env, text=True)
        assert all(word not in symbols for word in ('ota_service_tick', 'server_session_', 'esp_restart'))
        assert b'firmware/manifest' not in current.read_bytes()
        print('PASS R1 service object has no polling, legacy session or implicit restart entry', flush=True)
        exe = build / ('r1_ota.exe' if os.name == 'nt' else 'r1_ota')
        sources = [current, next_image, ROOT/'main/ota_manager.c', build/'cJSON.c', ROOT/'tests/test_r1_ota.c']
        sources += list((mbed / 'library').glob('*.c'))
        subprocess.run([*base, *map(str, sources), '-o', str(exe), *(['-lws2_32'] if os.name == 'nt' else [])],
                       env=env, check=True)
        for case in ('healthy', 'rollback', 'counter'):
            subprocess.run([str(exe), case], env=env, check=True)


if __name__ == '__main__':
    main()
