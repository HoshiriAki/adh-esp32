#!/usr/bin/env python3
"""Negative controls for the existing mutation recorder, not new firmware mutations."""
import os
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile

APP=Path(__file__).resolve().parents[1]


def main():
    with tempfile.TemporaryDirectory(prefix='r1-mutation-negative-') as t:
        cc=Path(t)/'cc'
        actual=shlex.quote(os.environ.get('CC','cc'))
        cc.write_text(f'''#!/bin/sh
set -eu
m1=no
for arg do
    case "$arg" in */M1-modbus_rtu.c) m1=yes ;; esac
done
if [ "$m1" = yes ] && [ "$NEGATIVE" = compiler ]; then
    printf 'CONTROLLED STDOUT\\n'
    printf 'CONTROLLED STDERR\\n' >&2
    exit 86
fi
{actual} "$@"
if [ "$m1" = yes ] && [ "$NEGATIVE" = unrelated ]; then
    for out do :; done
    printf '%s\\n' '#!/bin/sh' 'printf "unrelated assertion\\n" >&2' 'kill -ABRT $$' > "$out"
fi
''',encoding='utf-8')
        cc.chmod(0o700)
        for failure in ('compiler','unrelated'):
            r=subprocess.run([sys.executable,'tests/test_mutations.py'],cwd=APP,
                             env={**os.environ,'CC':str(cc),'NEGATIVE':failure},
                             stdout=subprocess.PIPE,stderr=subprocess.PIPE,text=True,timeout=60)
            print(failure,'exit',r.returncode); print(r.stdout,end=''); print(r.stderr,file=sys.stderr,end='')
            if not (r.returncode!=0 and 'BASELINE_COMPILE=PASS' in r.stdout and 'BASELINE_EXECUTION=PASS' in r.stdout and
                    'MUTATION_TESTING=PASS' not in r.stdout and 'M1_MUTATION_DETECTED=PASS' not in r.stdout):
                raise SystemExit('negative control was accepted or never reached tested failure')
            if failure=='compiler' and not all(x in r.stdout for x in ('M1 COMPILE EXIT: 86','M1_COMPILE=FAIL','CONTROLLED STDOUT','CONTROLLED STDERR')):
                raise SystemExit('missing compiler rejection or output')
            if failure=='unrelated' and not all(x in r.stdout for x in ('M1 EXECUTION EXIT: -6','M1_MUTATION_DETECTED=FAIL','unrelated assertion')):
                raise SystemExit('missing unrelated abort rejection')


if __name__=='__main__': main()
