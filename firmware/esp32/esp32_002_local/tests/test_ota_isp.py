#!/usr/bin/env python3
"""Compile the real OTA/ISP C sources against real mbedTLS and mocked ESP-IDF.
Requires gcc, Python cryptography. Downloads mbedTLS 2.28.9 into a temporary
build directory (or use MBEDTLS_SOURCE); never accesses serial/device/eFuse.
"""
import hashlib
import io
import os
import runpy
from pathlib import Path
import shutil
import subprocess
import tarfile
import tempfile
import urllib.request

ROOT = Path(__file__).resolve().parents[1]
STUBS = {
    'esp_err.h': '''#pragma once
typedef int esp_err_t;
#define ESP_OK 0
#define ESP_FAIL -1
#define ESP_ERR_INVALID_ARG 1
#define ESP_ERR_INVALID_STATE 2
#define ESP_ERR_INVALID_SIZE 3
#define ESP_ERR_INVALID_VERSION 4
#define ESP_ERR_INVALID_CRC 5
#define ESP_ERR_NOT_FOUND 6
#define ESP_ERR_NOT_SUPPORTED 7
#define ESP_ERR_TIMEOUT 8
#define ESP_ERR_NO_MEM 9
''',
    'sdkconfig.h': '#define CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE 1\n',
    'esp_system.h': '#pragma once\nvoid esp_restart(void);\n',
    'esp_timer.h': '#pragma once\n#include <stdint.h>\nint64_t esp_timer_get_time(void);\n',
    'esp_app_desc.h': '''#pragma once
#include <stdint.h>
typedef struct { char project_name[32]; char version[32]; } esp_app_desc_t;
const esp_app_desc_t *esp_app_get_description(void);
''',
    'esp_flash.h': '''#pragma once
#include "esp_err.h"
#include <stdint.h>
esp_err_t esp_flash_get_size(void *, uint32_t *);
''',
    'esp_ota_ops.h': '''#pragma once
#include "esp_app_desc.h"
#include "esp_err.h"
#include <stddef.h>
#include <stdint.h>
typedef struct { uint32_t address, size; int subtype; } esp_partition_t;
typedef unsigned esp_ota_handle_t;
typedef int esp_ota_img_states_t;
#define ESP_PARTITION_TYPE_APP 0
#define ESP_PARTITION_SUBTYPE_APP_FACTORY 0
#define ESP_PARTITION_SUBTYPE_APP_OTA_0 16
#define ESP_PARTITION_SUBTYPE_APP_OTA_1 17
#define ESP_OTA_IMG_PENDING_VERIFY 1
#define ESP_OTA_IMG_VALID 2
const esp_partition_t *esp_ota_get_running_partition(void);
const esp_partition_t *esp_ota_get_next_update_partition(const esp_partition_t *);
const esp_partition_t *esp_partition_find_first(int, int, const char *);
esp_err_t esp_ota_get_state_partition(const esp_partition_t *, esp_ota_img_states_t *);
esp_err_t esp_ota_mark_app_valid_cancel_rollback(void);
esp_err_t esp_ota_mark_app_invalid_rollback_and_reboot(void);
esp_err_t esp_ota_begin(const esp_partition_t *, size_t, esp_ota_handle_t *);
esp_err_t esp_ota_write(esp_ota_handle_t, const void *, size_t);
esp_err_t esp_ota_end(esp_ota_handle_t);
esp_err_t esp_ota_abort(esp_ota_handle_t);
esp_err_t esp_ota_get_partition_description(const esp_partition_t *, esp_app_desc_t *);
esp_err_t esp_ota_set_boot_partition(const esp_partition_t *);
''',
}

def arr(name, data):
    return 'static const unsigned char ' + name + '[] = {' + ','.join(map(str, data)) + '};\n'

def test_app_only_plan():
    create = runpy.run_path(str(ROOT / 'tests/ota_flash_manifest.py'))['create_manifest']
    class FakeImage:
        def read_bytes(self):
            return bytes([0xe9, 1]) + bytes(510)
        def resolve(self):
            return 'TEST-ONLY-NOT-A-REAL-IMAGE.bin'
    table = hashlib.sha256((ROOT / 'partitions.ota.csv').read_bytes()).hexdigest()
    plan = create(FakeImage(), 'ota_1', 'ota_0', table, '1' * 64)
    assert plan['writes'][0]['offset'] == '0x320000'
    assert plan['default_idf_py_flash_forbidden']
    assert len(plan['writes']) == 1 and 'factory' in plan['never_write']
    for slot, running, digest, recovery in [
            ('ota_0', 'ota_0', table, '1' * 64),
            ('factory', 'ota_0', table, '1' * 64),
            ('ota_1', 'ota_0', '0' * 64, '1' * 64),
            ('ota_1', 'ota_0', table, '')]:
        try:
            create(FakeImage(), slot, running, digest, recovery)
        except ValueError:
            pass
        else:
            raise AssertionError('unsafe app-only plan accepted')
    print('PASS app-only plan excludes factory/active slot and requires layout+recovery evidence', flush=True)

def main():
    test_app_only_plan()
    gcc = os.environ.get('CC') or shutil.which('gcc')
    if not gcc and Path('C:/msys64/ucrt64/bin/gcc.exe').is_file():
        gcc = 'C:/msys64/ucrt64/bin/gcc.exe'
    if not gcc:
        raise SystemExit('gcc not found; set CC')
    env = dict(os.environ)
    env['PATH'] = str(Path(gcc).resolve().parent) + os.pathsep + env.get('PATH', '')
    with tempfile.TemporaryDirectory(prefix='ota-isp-test-') as tmp:
        build = Path(tmp)
        source = os.environ.get('MBEDTLS_SOURCE')
        if source:
            mbed = Path(source)
        else:
            url = 'https://codeload.github.com/Mbed-TLS/mbedtls/tar.gz/refs/tags/v2.28.9'
            archive = urllib.request.urlopen(url, timeout=90).read()
            archive_hash = hashlib.sha256(archive).hexdigest()
            assert archive_hash == 'e4dbcf86a4fb31506482888560f02b161e0ecfb82fee0643abcfc86abee5817e'
            print('mbedTLS 2.28.9 archive SHA256:', archive_hash, flush=True)
            with tarfile.open(fileobj=io.BytesIO(archive)) as tf:
                # Reject traversal and links, even though this is a versioned upstream source.
                for item in tf.getmembers():
                    p = Path(item.name)
                    if p.is_absolute() or '..' in p.parts or item.issym() or item.islnk():
                        raise RuntimeError('unsafe archive entry')
                tf.extractall(build)
            mbed = build / 'mbedtls-2.28.9'
        for name in ['cJSON.h', 'cJSON.c']:
            if 'CJSON_SOURCE' in os.environ:
                data = (Path(os.environ['CJSON_SOURCE']) / name).read_bytes()
            else:
                data = urllib.request.urlopen('https://raw.githubusercontent.com/DaveGamble/cJSON/v1.7.19/' + name, timeout=60).read()
            (build / name).write_bytes(data)
        for name, text in STUBS.items():
            (build / name).write_text(text, encoding='utf-8')
        # RSA fixture is for the separate host-only kind=2 simulator, never ESP32 OTA.
        from cryptography.hazmat.primitives.asymmetric import rsa, padding
        from cryptography.hazmat.primitives import hashes, serialization

        image = bytes(range(256)) * 3
        key = rsa.generate_private_key(public_exponent=65537, key_size=2048)
        pub = key.public_key().public_bytes(serialization.Encoding.PEM,
                                            serialization.PublicFormat.SubjectPublicKeyInfo)
        def field(text, size):
            return text.encode().ljust(size, b'\0')
        fixtures = arr('test_image', image) + arr('test_public_key', pub + b'\0')
        for kind, name in [(1, 'esp'), (2, 'adh')]:
            data = (b'ADHUPD1\0' + kind.to_bytes(4, 'big') + (2).to_bytes(4, 'big') +
                    len(image).to_bytes(4, 'big') + (100).to_bytes(4, 'big') +
                    field('board-rev-a', 48) + field('2.0', 32) +
                    field('https://updates.example/image.bin', 256) + hashlib.sha256(image).digest())
            fixtures += arr(name + '_canonical', data)
            if kind == 2:
                fixtures += arr('adh_signature', key.sign(data, padding.PKCS1v15(), hashes.SHA256()))
        (build / 'ota_fixtures.h').write_text(fixtures, encoding='ascii')
        exe = build / ('ota_isp.exe' if os.name == 'nt' else 'ota_isp')
        sources = [ROOT / 'main/ota_manager.c', ROOT / 'main/adh_isp.c',
                   ROOT / 'main/ota_service.c', build / 'cJSON.c',
                   ROOT / 'tests/test_ota_isp.c'] + list((mbed / 'library').glob('*.c'))
        cmd = [gcc, '-std=c11', '-Wall', '-Wextra', '-Werror', '-DADH_ISP_HOST_SIM',
               '-DOTA_LEGACY_HOST_FIXTURE', '-DOTA_RELEASE_TARGET="board-rev-a"',
               '-DOTA_RELEASE_MODEL=100U', '-DOTA_RELEASE_COUNTER=1U',
               '-I' + str(build), '-I' + str(ROOT / 'main'), '-I' + str(mbed / 'include'),
               *map(str, sources), '-Wl,--wrap=mbedtls_pk_verify', '-o', str(exe)]
        if os.name == 'nt':
            cmd += ['-lws2_32']
        subprocess.run(cmd, env=env, check=True)
        subprocess.run([str(exe)], env=env, check=True)
        # Compile production ISP separately: simulator symbols must not exist.
        obj = build / 'isp-production.o'
        subprocess.run([gcc, '-std=c11', '-Wall', '-Wextra', '-Werror',
                        '-I' + str(build), '-I' + str(ROOT / 'main'), '-c',
                        str(ROOT / 'main/adh_isp.c'), '-o', str(obj)], env=env, check=True)
        nm = Path(gcc).with_name('nm.exe' if os.name == 'nt' else 'nm')
        symbols = subprocess.check_output([str(nm), str(obj)], env=env, text=True)
        assert all(word not in symbols for word in ('adh_isp_simulate', 'mbedtls_', 'ota_digest_verify'))
        print('PASS production ISP has no simulator or crypto dependency', flush=True)

if __name__ == '__main__':
    main()
