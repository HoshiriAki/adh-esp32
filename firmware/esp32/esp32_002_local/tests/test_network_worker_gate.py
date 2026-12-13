#!/usr/bin/env python3
"""Compile verbatim production worker loop/activation against RTOS boundary mocks."""
import os
from pathlib import Path
import re
import shlex
import subprocess
import tempfile

here = Path(__file__).resolve().parent
source = (here.parent / 'main' / 'erp_worker.c').read_text(encoding='utf-8')
masked = re.sub(r'"(?:\\.|[^"\\])*"|//[^\n]*|/\*[\s\S]*?\*/', lambda m: ' ' * len(m.group()), source)
def function(signature):
    start = source.index(signature)
    brace = masked.index('{', start)
    depth = 0
    for pos in range(brace, len(masked)):
        if masked[pos] == '{':
            depth += 1
        elif masked[pos] == '}':
            depth -= 1
            if depth == 0:
                return source[start:pos + 1]
    raise AssertionError('Unterminated production function')

with tempfile.TemporaryDirectory(prefix='adh-worker-gate-') as directory:
    out = Path(directory)
    (out / 'worker_activation.h').write_text(
        source[source.index('typedef struct {\n    const erp_gateway_command_t'):source.index('static const char *claim_blocked_reason')] + '\n' +
        function('static const char *claim_blocked_reason') + '\n' +
        function('static bool may_send(const void *context)') + '\n' +
        function('void erp_worker_request_quiesce(bool requested)') + '\n' +
        function('bool erp_worker_is_quiescent(void)') + '\n' +
        function('esp_err_t erp_worker_pending_receipt(bool *pending)') + '\n' +
        function('static void worker(void *arg)') + '\n' +
        function('esp_err_t erp_worker_activate(void)') + '\n', encoding='utf-8')
    binary = out / 'worker-gate'
    command = shlex.split(os.environ.get('CC', 'cc')) + shlex.split(os.environ.get('CFLAGS', ''))
    command += ['-std=c11', '-Wall', '-Wextra', '-Werror', '-I', str(here / 'network_stubs'),
                '-I', str(here.parent / 'main'), '-I', directory,
                str(here / 'test_network_worker_gate.c'), '-o', str(binary)]
    for wired in (0, 1):
        subprocess.run(command + [f'-DCONFIG_CAB_ETHERNET_ONLY={wired}'], check=True)
        subprocess.run([str(binary)], check=True)
