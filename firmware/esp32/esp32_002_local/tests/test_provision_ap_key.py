#!/usr/bin/env python3
"""Real provision_ap_key.c with deterministic virtual NVS/RNG; no device/network.

Run python3 tests/test_provision_ap_key.py (CC=cc, optional CFLAGS).
Set PROVISION_AP_KEY_SANITIZERS=1 for ASan/UBSan. Stubs deliberately provide no
logging or erase APIs: accidental dependencies fail to compile/link.
"""
import os
from pathlib import Path
import re
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
STUBS = {
    "esp_err.h": """#pragma once
typedef int esp_err_t;
#define ESP_OK 0
#define ESP_FAIL -1
#define ESP_ERR_INVALID_ARG 1
#define ESP_ERR_INVALID_STATE 2
#define ESP_ERR_NO_MEM 3
#define ESP_ERR_NVS_NOT_FOUND 4
#define ESP_ERR_NVS_INVALID_LENGTH 5
#define ESP_ERR_NVS_TYPE_MISMATCH 6
#define ESP_ERR_NVS_NOT_ENOUGH_SPACE 7
#define ESP_ERR_NVS_INVALID_HANDLE 8
#define ESP_ERR_NVS_NOT_INITIALIZED 9
#define ESP_ERR_NVS_NEW_VERSION_FOUND 10
#define ESP_ERR_NVS_PART_NOT_FOUND 11
""",
    "nvs.h": """#pragma once
#include <stddef.h>
#include "esp_err.h"
typedef unsigned nvs_handle_t;
#define NVS_READONLY 0
#define NVS_READWRITE 1
esp_err_t nvs_open(const char *, int, nvs_handle_t *);
void nvs_close(nvs_handle_t);
esp_err_t nvs_get_blob(nvs_handle_t, const char *, void *, size_t *);
esp_err_t nvs_set_blob(nvs_handle_t, const char *, const void *, size_t);
esp_err_t nvs_commit(nvs_handle_t);
""",
}


def main():
    source = (ROOT / "main/provision_ap_key.c").read_text()
    assert not re.search(r"\b(?:ESP_LOG\w*|printf|fprintf|puts|nvs_erase\w*)\s*\(", source)
    assert "clear_secret(key, sizeof key);" in source
    assert "clear_secret(confirmed, sizeof confirmed);" in source
    with tempfile.TemporaryDirectory(prefix="provision-ap-key-") as temp:
        out = Path(temp)
        for name, content in STUBS.items():
            (out / name).write_text(content)
        flags = shlex.split(os.environ.get("CFLAGS", ""))
        if os.environ.get("PROVISION_AP_KEY_SANITIZERS") == "1":
            flags += ["-g", "-fsanitize=address,undefined", "-fno-omit-frame-pointer"]
        for name, defines in [("default", []), ("explicit-default", ["-DPROVISION_AP_KEY_EXTERNAL_INITIALIZER=0"]),
                              ("external", ["-DPROVISION_AP_KEY_EXTERNAL_INITIALIZER=1"])]:
            exe = out / (name + (".exe" if os.name == "nt" else ""))
            subprocess.run(shlex.split(os.environ.get("CC", "cc")) + flags + defines + [
                "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
                "-I", str(out), "-I", str(ROOT / "main"),
                str(ROOT / "tests/test_provision_ap_key.c"), "-o", str(exe)], check=True)
            # The real helper must not emit anything, even during injected failures.
            result = subprocess.run([str(exe)], capture_output=True)
            assert result.returncode == 0, result.stderr.decode(errors="replace")
            assert result.stdout == b"" and result.stderr == b"", result
            print(f"provision_ap_key {name}: PASS (persistence, I/O faults, cleanup, no logs)")


if __name__ == "__main__":
    main()
