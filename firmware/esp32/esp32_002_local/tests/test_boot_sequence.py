#!/usr/bin/env python3
"""Compile actual main.c boot functions with SDK-boundary mocks; no device I/O."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]

def main():
    cc = os.environ.get("CC") or shutil.which("gcc") or shutil.which("clang")
    if not cc and Path("C:/msys64/ucrt64/bin/gcc.exe").is_file():
        cc = "C:/msys64/ucrt64/bin/gcc.exe"
    if not cc:
        raise SystemExit("host C compiler required; set CC")
    env = dict(os.environ)
    env["PATH"] = str(Path(cc).resolve().parent) + os.pathsep + env.get("PATH", "")
    source = (ROOT / "main/main.c").read_text(encoding="utf-8")
    # Only SDK includes are removed; execute the real current app_main and helper.
    source = source[source.index('static const char *TAG ='):]
    with tempfile.TemporaryDirectory(prefix="boot-sequence-test-") as tmp:
        out = Path(tmp)
        (out / "boot_main.h").write_text(source, encoding="utf-8")
        exe = out / ("test.exe" if os.name == "nt" else "test")
        subprocess.run([cc, "-std=c11", "-Wall", "-Wextra", "-Werror", "-pedantic",
                        "-DCONFIG_CAB_LOCAL_CONTROL_LAB=1", "-DCONFIG_CAB_ERP_GATEWAY=1",
                        "-I", str(out), str(ROOT / "tests/test_boot_sequence.c"),
                        "-o", str(exe)], check=True, env=env)
        subprocess.run([str(exe)], check=True, env=env)

if __name__ == "__main__":
    main()
