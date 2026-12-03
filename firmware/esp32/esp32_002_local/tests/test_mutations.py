#!/usr/bin/env python3
"""Prove existing safety assertions detect compiled semantic mutations (host only)."""
import os
from pathlib import Path
import resource
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
resource.setrlimit(resource.RLIMIT_CORE, (0, 0))


def execute(source, replacement, runtime=False):
    original, changed = replacement
    assert source.count(original) == 1, original
    with tempfile.TemporaryDirectory(prefix="adh-mutation-") as name:
        folder = Path(name)
        target = folder / ("adh_local.c" if runtime else "modbus_rtu.c")
        target.write_text(source.replace(original, changed))
        command = [os.environ.get("CC", "cc"), "-std=c11", "-Wall", "-Wextra", "-Werror", "-pedantic"]
        if runtime:
            command += ["-pthread", "-I", str(ROOT / "tests/adh_runtime_stubs")]
        command += ["-I", str(ROOT / "main"), "-I", str(ROOT / "tests"), str(target)]
        if runtime:
            command += [str(ROOT / "main/modbus_rtu.c"), str(ROOT / "tests/test_adh_runtime.c")]
        else:
            command += [str(ROOT / "tests/test_adh_e100.c")]
        binary = folder / "test"
        subprocess.run(command + ["-o", str(binary)], check=True, capture_output=True)
        return subprocess.run([str(binary)], capture_output=True).returncode


def main():
    protocol = (ROOT / "main/modbus_rtu.c").read_text()
    runtime = (ROOT / "main/adh_local.c").read_text()
    mutations = [
        ("CRC rejection", protocol, ("rtu_crc16(reply, length) != 0", "rtu_crc16(reply, length) == 0"), False),
        ("identity firmware", protocol, ("identity->fw_version == E100_FW", "identity->fw_version != E100_FW"), False),
        ("E100 coordinate mapping", protocol, ("unsigned w5 = 10 +", "unsigned w5 = 11 +"), False),
        ("final authorization", runtime, ("(!may_send || may_send(context))", "(!may_send || !may_send(context))"), True),
        ("ambiguous outcome", runtime, ("return *possibly_sent ? ADH_OPEN_UNKNOWN : ADH_OPEN_NOT_SENT;", "return *possibly_sent ? ADH_OPEN_NOT_SENT : ADH_OPEN_UNKNOWN;"), True),
    ]
    # A baseline must compile and execute successfully before testing mutant failures.
    assert execute(protocol, ("rtu_crc16(reply, length) != 0", "rtu_crc16(reply, length) != 0")) == 0
    assert execute(runtime, ("(!may_send || may_send(context))", "(!may_send || may_send(context))"), True) == 0
    for title, source, change, is_runtime in mutations:
        result = execute(source, change, is_runtime)
        assert result != 0, "UNDETECTED mutation: " + title
        print("DETECTED", title, "exit", result)
    print("PASS: 5 compiled safety mutations detected; no source files modified")


if __name__ == "__main__":
    main()
