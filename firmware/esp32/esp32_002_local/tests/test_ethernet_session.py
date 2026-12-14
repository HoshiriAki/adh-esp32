#!/usr/bin/env python3
"""Compile frozen actual Ethernet manager/session sources; no hardware access."""
import argparse
import datetime
import hashlib
import json
import os
from pathlib import Path
import shlex
import subprocess
import sys

PROJECT = Path(__file__).resolve().parents[1]

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output-dir', required=True, type=Path)
    args = parser.parse_args()
    out = args.output_dir / ('run-' + datetime.datetime.now().strftime('%Y%m%dT%H%M%S-%f'))
    out.mkdir(parents=True)
    snapshot = out/'source'
    cjson = Path(os.environ.get('CJSON_DIR') or Path(os.environ.get('IDF_PATH', ''))/'components/json/cJSON')
    if not (cjson/'cJSON.c').is_file():
        raise SystemExit('Set CJSON_DIR or IDF_PATH to existing cJSON source')
    files = list((PROJECT/'main').glob('*.c')) + list((PROJECT/'main').glob('*.h'))
    files += [PROJECT/'tests'/n for n in ('test_network_session.c','test_ethernet_session.c','test_ethernet_generation.c','test_poll_ticket.c','test_lease_retry.c','test_ethernet_session.py')]
    files += [p for folder in ('network_stubs','ethernet_session_stubs') for p in (PROJECT/'tests'/folder).rglob('*') if p.is_file()]
    hashes = {}
    for source in sorted(files):
        rel = source.relative_to(PROJECT)
        target = snapshot/rel
        target.parent.mkdir(parents=True, exist_ok=True)
        data = source.read_bytes()
        target.write_bytes(data)
        hashes[rel.as_posix()] = hashlib.sha256(data).hexdigest()
    for name in ('cJSON.c','cJSON.h'):
        target = snapshot/'cjson'/name
        target.parent.mkdir(exist_ok=True)
        target.write_bytes((cjson/name).read_bytes())
        hashes['cjson/'+name] = hashlib.sha256(target.read_bytes()).hexdigest()
    manifest = (json.dumps(hashes, indent=2, sort_keys=True)+'\n').encode()
    (out/'source-sha256.json').write_bytes(manifest)
    gc_sections = "-Wl,-dead_strip" if sys.platform == "darwin" else "-Wl,--gc-sections"
    command = [os.environ.get('CC','cc'), *shlex.split(os.environ.get('CFLAGS','')),
        '-std=c11','-Wall','-Wextra','-Werror','-DML307_HOST_TEST','-DCONFIG_CAB_ETHERNET_W5500=1',
        '-ffunction-sections','-fdata-sections','-Itests/ethernet_session_stubs','-Itests/network_stubs','-Imain','-Icjson',
        'tests/test_ethernet_session.c','main/network_manager.c','main/server_session.c','main/erp_gateway.c',
        'main/ml307_at.c','main/ml307_socket.c','main/telemetry.c','cjson/cJSON.c',
        '-lm',gc_sections,'-o',str((out/'ethernet-session').resolve())]
    generation_command = command[:command.index('tests/test_ethernet_session.c')] + [
        'tests/test_ethernet_generation.c', '-lm', gc_sections, '-o', str((out/'ethernet-generation').resolve())]
    field_command = [*generation_command[:-1], str((out/'ethernet-field').resolve())]
    field_command.insert(1, '-DCONFIG_CAB_ETHERNET_CELLULAR_ONLY=1')
    wired_command = [*generation_command[:-1], str((out/'ethernet-wired-only').resolve())]
    wired_command.insert(1, '-DCONFIG_CAB_ETHERNET_ONLY=1')
    ticket_command = [*wired_command[:wired_command.index('tests/test_ethernet_generation.c')],
        'tests/test_poll_ticket.c', 'cjson/cJSON.c', '-lm',gc_sections,'-o',str((out/'poll-ticket').resolve())]
    lease_command = ['tests/test_lease_retry.c' if arg == 'tests/test_ethernet_session.c' else arg for arg in command]
    lease_command.insert(1, '-DCONFIG_CAB_ETHERNET_ONLY=1')
    lease_command[-1] = str((out/'lease-retry').resolve())
    lease_checks = [[lease_command[-1], mode] for mode in
        ('poll', 'result', 'continuous', 'expired', 'revoked', 'certificate', 'protocol', 'link', 'first_connect', 'dns', 'native_connect', 'unknown_tls', 'legacy', 'stale_ack', 'edge_poll', 'edge_result', 'edge_bad_json', 'edge_wrong_id', 'edge_expired', 'cold_poll', 'cold_result', 'cold_bad_json', 'cold_bad_id', 'cold_link', 'cold_no_warm')]
    codes=[]
    with (out/'commands.log').open('w') as log:
        for cmd in (command, [str((out/'ethernet-session').resolve())],
                    generation_command, [str((out/'ethernet-generation').resolve())],
                    field_command, [str((out/'ethernet-field').resolve())],
                    wired_command, [str((out/'ethernet-wired-only').resolve())], ticket_command, [str((out/'poll-ticket').resolve())], lease_command, *lease_checks):
            print('COMMAND '+shlex.join(cmd),file=log,flush=True)
            result=subprocess.run(cmd,cwd=snapshot,stdout=log,stderr=subprocess.STDOUT)
            print('EXIT '+str(result.returncode),file=log,flush=True)
            codes.append(result.returncode)
            if result.returncode: break
    result={'output':str(out),'source_manifest_sha256':hashlib.sha256(manifest).hexdigest(),
            'log_sha256':hashlib.sha256((out/'commands.log').read_bytes()).hexdigest(),
            'exits':codes,'hardware':'NOT_RUN','sanitizers':os.environ.get('CFLAGS','')}
    (out/'result.json').write_text(json.dumps(result,indent=2)+'\n')
    print(json.dumps(result,indent=2),flush=True)
    if any(codes):
        print((out/'commands.log').read_text(),flush=True)
        raise SystemExit(1)

if __name__=='__main__':
    main()
