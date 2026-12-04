#!/usr/bin/env python3
"""Verbatim production lifecycle, fd admission and request guards with fake SDK.
Compile W5500 off/on, real policy C, ASan/UBSan. Not a real listener/parser test.
"""
import os
from pathlib import Path
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
SOURCE = HERE.parent / 'main/local_http.c'

def function(source, signature):
    start = source.index(signature)
    opening = source.index('{', start)
    depth = 1
    pos = opening + 1
    while depth:
        if source[pos] == '{':
            depth += 1
        elif source[pos] == '}':
            depth -= 1
        pos += 1
    return source[start:pos] + '\n'

for ethernet in (0, 1):
    with tempfile.TemporaryDirectory(prefix='provision-local-http-') as tmp:
        root = Path(tmp)
        source = SOURCE.read_text()
        extracted = root / 'local_http_lifecycle.c'
        fragments = [function(source, sig) for sig in (
            'static bool socket_ipv4(', 'static bool fd_on_sta_subnet(',
            'static bool socket_on_sta_subnet(')]
        fragments += ['#if CONFIG_CAB_ETHERNET_W5500\n' + function(source, 'static esp_err_t sta_socket_open(') + '#endif\n']
        fragments += [function(source, sig) for sig in (
            'static bool request_is_same_origin(', 'static bool check_request(',
            'static void open_worker(void *arg)', 'esp_err_t local_http_start(const char *token)',
            'esp_err_t local_http_stop(void)')]
        extracted.write_text('/* VERBATIM extraction: NOT full integration */\n' + '\n'.join(fragments))
        output = root / 'local-http'
        subprocess.run([os.environ.get('CC', 'cc'), '-D_DEFAULT_SOURCE', f'-DCONFIG_CAB_ETHERNET_W5500={ethernet}',
                        '-DCONFIG_LWIP_IPV6=1', '-std=c11', '-Wall', '-Wextra', '-Werror',
                        '-g', '-fsanitize=address,undefined', '-fno-omit-frame-pointer', '-fno-pie', '-no-pie',
                        '-I', str(root), '-I', str(HERE / 'provisioning_stubs'), '-I', str(HERE.parent / 'main'),
                        str(HERE / 'test_provisioning_local_http.c'), str(HERE.parent / 'main/local_http_policy.c'),
                        '-o', str(output)], check=True)
        subprocess.run([str(output)], check=True)
