#!/usr/bin/env python3
"""Compile actual Ethernet C with SDK boundary fakes; all output outside repo.
GPIO values below are artificial HOST TEST fixtures, NEVER wiring guidance.
"""
import argparse
import os
from pathlib import Path
import shlex
import subprocess
import tempfile


def main():
    p = argparse.ArgumentParser()
    p.add_argument('--output-dir')
    p.add_argument('--sanitize', action='store_true')
    args = p.parse_args()
    tests = Path(__file__).resolve().parent
    out = Path(args.output_dir or tempfile.mkdtemp(prefix='adh-ethernet-'))
    out.mkdir(parents=True, exist_ok=True)
    repo = tests.parents[3]
    if out.resolve().is_relative_to(repo):
        p.error('output-dir must be outside the repository')
    env = dict(os.environ, PYTHONDONTWRITEBYTECODE='1')
    for mode, enabled, confirmed, irq in [('disabled', 0, 0, -1), ('unconfirmed', 1, 0, -1), ('poll', 1, 1, -1), ('irq', 1, 1, 10)]:
        binary = out / ('ethernet-' + mode)
        command = [os.environ.get('CC', 'gcc'), *shlex.split(os.environ.get('CFLAGS', '')), '-std=c11', '-Wall', '-Wextra', '-Werror', '-g',
                   '-I' + str(tests / 'ethernet_stubs'),
                   f'-DCONFIG_CAB_ETHERNET_W5500={enabled}',
                   f'-DCONFIG_CAB_ETHERNET_HARDWARE_CONFIRMED={confirmed}',
                   '-DCONFIG_CAB_ETHERNET_SPI_HOST=2',
                   '-DCONFIG_CAB_ETHERNET_SPI_CLOCK_MHZ=1',
                   '-DCONFIG_CAB_ETHERNET_SCLK_GPIO=4',
                   '-DCONFIG_CAB_ETHERNET_MOSI_GPIO=5',
                   '-DCONFIG_CAB_ETHERNET_MISO_GPIO=6',
                   '-DCONFIG_CAB_ETHERNET_CS_GPIO=7',
                   f'-DCONFIG_CAB_ETHERNET_INT_GPIO={irq}',
                   f'-DCONFIG_CAB_ETHERNET_RESET_GPIO={8 if mode == "irq" else -1}',
                   '-DCONFIG_CAB_ETHERNET_POLL_MS=20',
                   str(tests / 'test_ethernet_link.c'), '-pthread', '-o', str(binary)]
        if confirmed:
            command += ['-I' + str(tests / 'network_stubs'),
                        '-I' + str(tests / 'ethernet_session_stubs'),
                        str(tests.parent / 'main' / 'network_manager.c')]
        if args.sanitize:
            command += ['-fsanitize=address,undefined', '-fno-omit-frame-pointer', '-no-pie']
        print('+', ' '.join(command), flush=True)
        subprocess.run(command, check=True, env=env)
        subprocess.run([str(binary)], check=True, env=env, timeout=30)
    print('Ethernet production-C fakeSDK four modes PASS (hardware NOT_RUN)')


if __name__ == '__main__':
    main()
