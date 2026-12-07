#!/usr/bin/env python3
"""Run one exact-source R1 check, with separate append-only evidence and a fail-closed verifier."""
import argparse
from datetime import datetime, timezone
import hashlib
import json
from pathlib import Path
import re
import subprocess
import sys
import uuid

PACKAGE = 'ADH-R1-20261207'
ROOT = Path(__file__).resolve().parents[4]
APP = Path(__file__).resolve().parents[1]


def utc():
    return datetime.now(timezone.utc).isoformat()


def git(*words):
    return subprocess.check_output(['git','-C',str(ROOT),*words], text=True).strip()


def sha(path):
    with path.open('rb') as f:
        return hashlib.file_digest(f, 'sha256').hexdigest()


def item(path, base):
    return {'path':path.relative_to(base).as_posix(),'size_bytes':path.stat().st_size,'sha256':sha(path)}


def require(ok, text):
    if not ok:
        raise ValueError(text)


def expected_host():
    # Freeze the known suite in source; the launcher is separately validated by the caller.
    return ['tests/'+p for p in ('run.sh','test_adh_runtime.sh','test_hx118_guard.py','test_boot_sequence.py',
        'test_erp_journal.py','test_event_journal.sh','test_config_store.py','test_server_config_contract.py',
        'test_network_session.sh','test_ml307.py','test_ota_isp.py','test_runtime_random.py','test_provision_ap_key.py',
        'test_mock_device_server.py','test_mutations.py','test_provision_button.py','test_provision_wifi.py',
        'test_provision_portal.py','test_provisioning_ui.py','test_provisioning_controller.py',
        'test_provisioning_local_http.py','test_ethernet_link.py','test_ethernet_https.py','test_ethernet_session.py',
        'test_wifi_linearization.py')]


def verify_host(log):
    rows = [x.split()[3] for x in log.splitlines() if x.startswith('HOST TEST: ') and len(x.split())>=4]
    require(rows==expected_host(), 'missing, repeated or out-of-order Host suite entry')
    require(re.findall(r'^HOST RESULT: (\S+)$',log,re.M)==['PASS'] and
            not re.search(r'^FAILED:',log,re.M), 'missing terminal success or recorded Host failure')
    cases = [json.loads(x.split(' ',1)[1]) for x in log.splitlines() if x.startswith('MUTATION_RESULT ')]
    require([x['id'] for x in cases]==['M1','M2','M3','M4','M5'] and
            all(x['detected'] is True and x['compile_exit']==0 and x['execution_exit']==-6 for x in cases),
            'mutation missing successful compile / expected detection')
    require(log.count('BASELINE_COMPILE=PASS')==log.count('BASELINE_EXECUTION=PASS')==1,
            'mutation baseline proof missing')
    return {'host_total':len(rows), 'mutation_total':len(cases)}


def verify_sdk(log):
    totals = {}
    for k in ('tests','pass','fail','cancelled','skipped','todo'):
        rows=re.findall(rf'^[#ℹ]\s+{k}\s+(\d+)\s*$',log,re.M)
        require(len(rows)==1, 'missing or duplicate SDK test count: '+k)
        totals[k]=int(rows[0])
    require(totals['tests']>=29 and totals['tests']==totals['pass'] and
            all(totals[k]==0 for k in ('fail','cancelled','skipped','todo')), 'SDK suite incomplete or not green')
    return totals


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--output-parent',type=Path,required=True)
    p.add_argument('--test-id',required=True)
    p.add_argument('--verifier',required=True,choices=('host25','sdk','artifacts','process','expected-failure'))
    p.add_argument('--profile',required=True)
    p.add_argument('--environment',type=Path,required=True,help='audited description of resolved real toolchain/versions')
    p.add_argument('--config',type=Path,action='append',default=[])
    p.add_argument('--previous',type=Path)
    p.add_argument('--artifact',action='append',default=[],help='required artifact relative to the new run directory')
    p.add_argument('--expect-exit',type=int,default=0)
    p.add_argument('--expect-error',help='required diagnostic fragment for the negative run')
    p.add_argument('--timeout',type=int,default=900)
    p.add_argument('--relative-cwd',default=str(APP.relative_to(ROOT)))
    p.add_argument('command',nargs=argparse.REMAINDER)
    a=p.parse_args()
    command=a.command[1:] if a.command and a.command[0]=='--' else a.command
    if not command or not re.fullmatch(r'[A-Za-z0-9_-]{1,64}',a.test_id): p.error('command and safe test ID required')
    if (a.verifier=='expected-failure') != (a.expect_exit!=0 and bool(a.expect_error)):
        p.error('negative control requires a nonzero exit and a specific diagnostic')
    if a.verifier=='artifacts' and not a.artifact: p.error('list required artifacts explicitly')
    base=a.output_parent.resolve()
    if base.is_relative_to(ROOT): p.error('run outputs must be outside source checkout')
    cwd=(ROOT/a.relative_cwd).resolve()
    if not cwd.is_relative_to(ROOT) or not cwd.is_dir(): p.error('working directory must exist in source checkout')
    run=base/f'{a.test_id}-{uuid.uuid4().hex}'
    run.mkdir(parents=True)
    print(f'RUN_ID={run.name}',flush=True)
    command=[x.replace('{run}',str(run)) for x in command]
    record={'schema':'adh.r1.run.v1','workpackage_id':PACKAGE,'run_id':run.name,'test_id':a.test_id,
            'executor':'local engineering workbench','profile':a.profile,'argv':command,'cwd':str(cwd),
            'started_utc':utc(),'expected_exit':a.expect_exit,'verifier':a.verifier,'exit_code':None,
            'result':'INCOMPLETE','limits':['no hardware qualification']}
    out=run/'stdout.log'; err=run/'stderr.log'
    try:
        record['commit']=git('rev-parse','HEAD'); record['tree']=git('rev-parse','HEAD^{tree}')
        require(git('status','--porcelain')=='','source checkout is not clean')
        meta=a.environment.read_bytes(); require(bool(meta.strip()), 'toolchain record missing')
        env=run/'environment.txt'; env.write_bytes(meta); record['environment']=item(env,run)
        record['configuration_inputs']=[{'name':x.name,'bytes':x.stat().st_size,'sha256':sha(x)} for x in a.config]
        if a.previous:
            previous=json.loads(a.previous.read_bytes())
            require(previous['workpackage_id']==PACKAGE and previous['run_id']!=run.name,'bad previous run reference')
            record['previous']={'run_id':previous['run_id'],'sha256':sha(a.previous)}
        with out.open('xb') as stdout, err.open('xb') as stderr:
            r=subprocess.run(command,cwd=cwd,stdout=stdout,stderr=stderr,timeout=a.timeout)
        record['exit_code']=r.returncode
        require(out.is_file() and err.is_file(),'missing stdout or stderr file')
        require(r.returncode==a.expect_exit, f'unexpected process exit: {r.returncode}')
        require(git('status','--porcelain')=='' and git('rev-parse','HEAD')==record['commit'] and
                git('rev-parse','HEAD^{tree}')==record['tree'],'source modified during run')
        if a.verifier=='host25': record['verified']=verify_host(out.read_text(encoding='utf-8'))
        elif a.verifier=='sdk': record['verified']=verify_sdk(out.read_text(encoding='utf-8'))
        elif a.verifier=='expected-failure':
            require(any(a.expect_error in x.read_text(encoding='utf-8',errors='replace') for x in (out,err)),
                    'failure was not the expected negative-control rejection')
        artifacts=[]
        for name in a.artifact:
            x=(run/name).resolve()
            require(x.is_relative_to(run) and x.is_file() and x.stat().st_size>0, 'missing or empty required artifact: '+name)
            artifacts.append(item(x,run))
        record['artifacts']=artifacts
        record['result']='PASS'
    except (OSError,ValueError,KeyError,subprocess.SubprocessError) as e:
        record['result']='FAIL' if record['exit_code'] is not None else 'INCOMPLETE'
        record['first_error']=str(e)
    finally:
        record['logs']=[item(x,run) for x in (out,err) if x.is_file()]
        record['finished_utc']=utc()
        with (run/'run.json').open('x',encoding='utf-8',newline='\n') as f:
            f.write(json.dumps(record,indent=2,ensure_ascii=False)+'\n')
    print(f"{record['result']} {run/'run.json'}")
    return 0 if record['result']=='PASS' else 1


if __name__=='__main__':
    sys.exit(main())
