#!/usr/bin/env python3
"""Verbatim real local_http start/stop/worker host test, NOT full HTTP integration.
Only these three production function bodies are extracted without modification;
network/parser/ADH are not compiled here. Assertions exercise executable C.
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

with tempfile.TemporaryDirectory(prefix='provision-local-http-') as tmp:
    root = Path(tmp)
    source = SOURCE.read_text()
    extracted = root / 'local_http_lifecycle.c'
    extracted.write_text('/* VERBATIM extraction: NOT full integration */\n' + '\n'.join(
        function(source, signature) for signature in ('static void open_worker(void *arg)',
        'esp_err_t local_http_start(const char *token)', 'esp_err_t local_http_stop(void)')))
    output = root / 'local-http'
    subprocess.run([os.environ.get('CC', 'cc'), '-std=c11', '-Wall', '-Wextra', '-Werror',
                    '-g', '-fsanitize=address,undefined', '-fno-omit-frame-pointer', '-fno-pie', '-no-pie',
                    '-I', str(root), '-I', str(HERE / 'provisioning_stubs'),
                    str(HERE / 'test_provisioning_local_http.c'), '-o', str(output)], check=True)
    subprocess.run([str(output)], check=True)
