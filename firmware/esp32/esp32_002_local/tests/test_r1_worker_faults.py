#!/usr/bin/env python3
"""Run production delivery/receipt state transitions with a controllable test platform."""
from pathlib import Path
import os
import subprocess
import tempfile

APP=Path(__file__).resolve().parents[1]


def main():
    cjson=Path(os.environ['CJSON_DIR'])
    worker=(APP/'main/r1_worker.c').read_text(encoding='utf-8')
    start='static bool complete(erp_gateway_outcome_t result)'
    end='static bool upload_event(void)'
    assert worker.count(start)==worker.count(end)==1 and worker.index(start)<worker.index(end)
    with tempfile.TemporaryDirectory(prefix='r1-worker-faults-') as tmp:
        out=Path(tmp)
        (out/'esp_err.h').write_text('#pragma once\ntypedef int esp_err_t;\n#define ESP_OK 0\n',encoding='utf-8')
        (out/'r1_worker_fault_verbatim.h').write_text(worker[worker.index(start):worker.index(end)],encoding='utf-8')
        for mode in ('plain','sanitized'):
            flags=['-fsanitize=address,undefined','-fno-omit-frame-pointer','-fno-pie','-no-pie'] if mode=='sanitized' else []
            exe=out/mode
            argv=[os.environ.get('CC','cc'),'-std=c11','-Wall','-Wextra','-Werror','-pedantic',*flags,
                  '-I',str(out),'-I',str(APP/'main'),'-I',str(cjson),str(APP/'tests/test_r1_worker_faults.c'),
                  str(APP/'main/r1_wire.c'),str(cjson/'cJSON.c'),'-o',str(exe)]
            print('Compiling production delivery fixture:',*argv,flush=True)
            subprocess.run(argv,check=True,timeout=60)
            subprocess.run([str(exe)],check=True,timeout=10)


if __name__=='__main__': main()
