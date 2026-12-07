#!/usr/bin/env python3
"""Require clean production baselines and specific assertion failures from compiled mutants."""
import json
import os
from pathlib import Path
import re
import resource
import shlex
import signal
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def compile_command(source, binary, runtime):
    command = [os.environ.get("CC", "cc"), "-std=c11", "-Wall", "-Wextra", "-Werror", "-pedantic"]
    if runtime:
        command += ["-pthread", "-I", str(ROOT / "tests/adh_runtime_stubs")]
    command += ["-I", str(ROOT / "main"), "-I", str(ROOT / "tests"), str(source)]
    if runtime:
        command += [str(ROOT / "main/modbus_rtu.c"), str(ROOT / "tests/test_adh_runtime.c")]
    else:
        command += [str(ROOT / "tests/test_adh_e100.c")]
    return [*command, "-o", str(binary)]


def run(label, phase, command):
    print(f"{label} {phase} COMMAND: {shlex.join(command)}", flush=True)
    result = subprocess.run(command, capture_output=True, text=True, errors="replace",
                            env={**os.environ, "LC_ALL": "C"})
    print(f"{label} {phase} EXIT: {result.returncode}")
    print(f"{label} {phase} STDOUT:\n{result.stdout}", end="\n")
    print(f"{label} {phase} STDERR:\n{result.stderr}", end="\n", flush=True)
    return result


def compile_checked(label, source, binary, runtime):
    result = run(label, "COMPILE", compile_command(source, binary, runtime))
    print(f"{label}_COMPILE={'PASS' if result.returncode == 0 else 'FAIL'}", flush=True)
    if result.returncode != 0:
        raise SystemExit(f"{label}: compiler failed; no detection credit")


def reports_assertion(stderr, function, expression):
    # Require the exact assertion from libc on Linux or macOS, not just SIGABRT
    # or an unrelated harness assertion. Do not depend on source line numbers.
    expr = re.escape(expression)
    func = re.escape(function)
    return bool(re.search(rf": {func}: Assertion [`']{expr}' failed\.$", stderr, re.M)
                or re.search(rf"^Assertion failed: \({expr}\), function {func}, file [^\n]+$", stderr, re.M))


def main():
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    protocol = ROOT / "main/modbus_rtu.c"
    runtime = ROOT / "main/adh_local.c"
    # The five original substitutions remain unchanged. Selector arguments, where
    # needed, expose the original bad-CRC and lost-ACK assertions directly.
    mutations = [
        ("M1", "CRC rejection", protocol, "rtu_crc16(reply, length) != 0", "rtu_crc16(reply, length) == 0",
         ["--mutation-crc"], "test_ack_rejections",
         "rtu_read_e100_ack(reply, sizeof reply, request, &exception) == RTU_BAD_CRC"),
        ("M2", "identity firmware", protocol, "identity->fw_version == E100_FW", "identity->fw_version != E100_FW",
         [], "test_identity", "rtu_is_e100_identity(&identity)"),
        ("M3", "E100 coordinate mapping", protocol, "unsigned w5 = 10 +", "unsigned w5 = 11 +",
         [], "test_all_field_vectors", "memcmp(frame, e100_field_tx[row - 1][column - 1], sizeof frame) == 0"),
        ("M4", "final authorization", runtime, "(!may_send || may_send(context))", "(!may_send || !may_send(context))",
         [], "test_guard_and_wifi_independence", '!strcmp(trace, "IG") && !atomic_load(&physical_writes)'),
        ("M5", "ambiguous outcome", runtime, "return *possibly_sent ? ADH_OPEN_UNKNOWN : ADH_OPEN_NOT_SENT;",
         "return *possibly_sent ? ADH_OPEN_NOT_SENT : ADH_OPEN_UNKNOWN;", ["--mutation-unknown"],
         "test_unknown_no_retry_and_cooldown", "adh_open_e100(1, 1) == ADH_OPEN_UNKNOWN"),
    ]
    with tempfile.TemporaryDirectory(prefix="adh-mutation-") as tmp:
        folder = Path(tmp)
        baselines = [("BASELINE_PROTOCOL", protocol, folder / "protocol"),
                     ("BASELINE_RUNTIME", runtime, folder / "runtime")]
        for label, source, binary in baselines:
            compile_checked(label, source, binary, source == runtime)
        print("BASELINE_COMPILE=PASS")
        for label, _, binary in baselines:
            if run(label, "EXECUTION", [str(binary)]).returncode != 0:
                raise SystemExit(f"{label}: unmodified suite did not pass")
        # Prove the two focused selectors are valid on the same unmodified binaries.
        for label, binary, selector in [("BASELINE_CRC_PROBE", folder / "protocol", "--mutation-crc"),
                                        ("BASELINE_UNKNOWN_PROBE", folder / "runtime", "--mutation-unknown")]:
            if run(label, "EXECUTION", [str(binary), selector]).returncode != 0:
                raise SystemExit(f"{label}: unmodified probe did not pass")
        print("BASELINE_EXECUTION=PASS")
        for mid, title, source, original, changed, _, _, _ in mutations:
            print(f"{mid}: {title}", flush=True)
            content = source.read_bytes()
            if content.count(original.encode()) != 1:
                raise SystemExit(f"{mid}: expected exactly one production mutation site")
            target = folder / (mid + "-" + source.name)
            target.write_bytes(content.replace(original.encode(), changed.encode(), 1))
            compile_checked(mid, target, folder / mid, source == runtime)
        for mid, title, _, _, _, args, function, expression in mutations:
            execution = run(mid, "EXECUTION", [str(folder / mid), *args])
            detected = execution.returncode == -signal.SIGABRT and reports_assertion(execution.stderr, function, expression)
            print(f"{mid}_MUTATION_DETECTED={'PASS' if detected else 'FAIL'}")
            print("MUTATION_RESULT " + json.dumps({"id": mid, "name": title, "compile_exit": 0,
                  "execution_exit": execution.returncode, "expected_function": function,
                  "expected_assertion": expression, "detected": detected}), flush=True)
            if not detected:
                raise SystemExit(f"{mid}: expected assertion in {function} did not terminate this mutant")
        print("MUTATION_TESTING=PASS")


if __name__ == "__main__":
    main()
