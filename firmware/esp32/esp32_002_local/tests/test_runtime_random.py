#!/usr/bin/env python3
"""Host tests for real runtime_random.c + real mbedTLS CTR-DRBG.
Mocks only hardware entropy/SAR/RF and FreeRTOS mutexes (backed by pthreads).
No production edits, ADC, serial, network configuration, eFuse, or device access.
Downloads hash-pinned mbedTLS 2.28.9 into a temporary directory unless
MBEDTLS_SOURCE points to an existing compatible source tree. Requires gcc.
"""
import hashlib
import io
import os
from pathlib import Path
import shutil
import subprocess
import tarfile
import tempfile
import urllib.request

ROOT = Path(__file__).resolve().parents[1]
CASES = ['seed-failure', 'mutex-failure', 'before-wifi', 'rf-active',
         'cell-reseed', 'concurrency', 'large']
MBEDTLS_SHA256 = 'e4dbcf86a4fb31506482888560f02b161e0ecfb82fee0643abcfc86abee5817e'

def main():
    gcc = os.environ.get('CC') or shutil.which('gcc')
    if not gcc and Path('C:/msys64/ucrt64/bin/gcc.exe').is_file():
        gcc = 'C:/msys64/ucrt64/bin/gcc.exe'
    if not gcc:
        raise SystemExit('gcc not found; set CC')
    env = dict(os.environ)
    env['PATH'] = str(Path(gcc).resolve().parent) + os.pathsep + env.get('PATH', '')
    with tempfile.TemporaryDirectory(prefix='runtime-random-test-') as temp:
        build = Path(temp)
        if os.environ.get('MBEDTLS_SOURCE'):
            mbed = Path(os.environ['MBEDTLS_SOURCE'])
        else:
            archive = urllib.request.urlopen(
                'https://codeload.github.com/Mbed-TLS/mbedtls/tar.gz/refs/tags/v2.28.9',
                timeout=90).read()
            if hashlib.sha256(archive).hexdigest() != MBEDTLS_SHA256:
                raise RuntimeError('mbedTLS archive SHA256 mismatch')
            with tarfile.open(fileobj=io.BytesIO(archive)) as tf:
                for item in tf.getmembers():
                    path = Path(item.name)
                    if path.is_absolute() or '..' in path.parts or item.issym() or item.islnk():
                        raise RuntimeError('unsafe mbedTLS archive entry')
                tf.extractall(build)
            mbed = build / 'mbedtls-2.28.9'
        exe = build / ('runtime_random.exe' if os.name == 'nt' else 'runtime_random')
        sources = [ROOT / 'main/runtime_random.c', ROOT / 'tests/test_runtime_random.c']
        sources += [mbed / 'library' / name for name in
                    ['aes.c', 'aesni.c', 'ctr_drbg.c', 'platform.c', 'platform_util.c', 'padlock.c']]
        cmd = [gcc, '-std=c11', '-Wall', '-Wextra', '-Werror', '-pthread',
               '-I' + str(ROOT / 'tests/runtime_random_stubs'),
               '-I' + str(ROOT / 'main'), '-I' + str(mbed / 'include'),
               *map(str, sources), '-Wl,--wrap=mbedtls_ctr_drbg_seed',
               '-Wl,--wrap=mbedtls_ctr_drbg_random', '-o', str(exe)]
        subprocess.run(cmd, env=env, check=True)
        for case in CASES:
            # Fresh process isolates the intentionally process-wide production state.
            subprocess.run([str(exe), case], env=env, check=True, timeout=60)
    print('ALL RUNTIME RANDOM HOST TESTS PASSED (real mbedTLS, 7 isolated scenarios)', flush=True)

if __name__ == '__main__':
    main()
