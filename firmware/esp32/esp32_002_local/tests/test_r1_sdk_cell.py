#!/usr/bin/env python3
"""Compile production device components; invoke compiled SDK with an isolated TLS server."""
from pathlib import Path
import os
import subprocess
import tempfile

APP = Path(__file__).resolve().parents[1]
SDK = APP.parents[2] / 'sdk/server'


def main():
    assert (SDK/'dist/src/index.js').is_file(), 'first build the locked SDK from this checkout'
    idf = Path(os.environ['IDF_PATH'])
    cjson = Path(os.environ.get('CJSON_DIR', idf/'components/json/cJSON'))
    archive = Path(os.environ['ML307_MBED_BUILD'])/'library'
    headers = Path(os.environ.get('ML307_MBED_SOURCE', idf/'components/mbedtls/mbedtls'))/'include'
    with tempfile.TemporaryDirectory(prefix='r1-sdk-cell-') as tmp:
        out = Path(tmp)
        (out/'esp_err.h').write_text('#pragma once\ntypedef int esp_err_t;\n#define ESP_OK 0\n#define ESP_FAIL -1\n'
            '#define ESP_ERR_INVALID_ARG 1\n#define ESP_ERR_INVALID_STATE 2\n#define ESP_ERR_INVALID_RESPONSE 3\n'
            '#define ESP_ERR_INVALID_SIZE 4\n#define ESP_ERR_NO_MEM 5\n#define ESP_ERR_NOT_SUPPORTED 6\n', encoding='utf-8')
        (out/'esp_timer.h').write_text('#pragma once\n#include <stdint.h>\nint64_t esp_timer_get_time(void);\n', encoding='utf-8')
        (out/'esp_crt_bundle.h').write_text('#pragma once\n#include "mbedtls/ssl.h"\n'
            'int esp_crt_bundle_attach(mbedtls_ssl_config*);\nvoid esp_crt_bundle_detach(mbedtls_ssl_config*);\n', encoding='utf-8')
        emulator, main_marker, _ = (APP/'tests/test_ml307_tls_host.c').read_text(encoding='utf-8').partition('\nint main(')
        assert main_marker and 'ml307_at_acquire' in emulator
        (out/'r1_wss_cell_emulator.h').write_text(emulator+'\n', encoding='utf-8')
        executable = out/'device'
        cmd = [os.environ.get('CC','cc'),'-std=c11','-Wall','-Wextra','-Werror','-g',
               '-fsanitize=address,undefined','-fno-omit-frame-pointer','-fno-pie','-no-pie','-D_POSIX_C_SOURCE=200809L',
               f'-I{out}',f'-I{headers}',f'-I{APP/"main"}',f'-I{cjson}',APP/'tests/test_r1_sdk_cell.c',
               *(APP/'main'/p for p in ('r1_link.c','r1_wire.c','r1_wss.c','ml307_tls.c','ml307_socket.c')),
               cjson/'cJSON.c',*(archive/p for p in ('libmbedtls.a','libmbedx509.a','libmbedcrypto.a')),
               '-lcrypto','-o',executable]
        print('Compile:', *(str(a) for a in cmd), flush=True)
        subprocess.run(cmd,check=True,timeout=60)
        invoke = [os.environ.get('NODE','node'),'test/r1-cell-e2e.mjs',str(executable)]
        print('Execute:', *invoke, flush=True)
        subprocess.run(invoke,cwd=SDK,check=True,timeout=40)


if __name__=='__main__': main()
