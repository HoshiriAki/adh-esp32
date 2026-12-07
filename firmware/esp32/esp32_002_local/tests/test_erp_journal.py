#!/usr/bin/env python3
"""Real journal + verbatim worker execution host tests. Temp files only, no device I/O."""
import os
from pathlib import Path
import shutil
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
#define ESP_ERR_INVALID_RESPONSE 3
#define ESP_ERR_NVS_NOT_FOUND 4
#define ESP_ERR_NO_MEM 5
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
    cc = os.environ.get("CC") or shutil.which("gcc") or shutil.which("clang")
    if not cc and Path("C:/msys64/ucrt64/bin/gcc.exe").is_file():
        cc = "C:/msys64/ucrt64/bin/gcc.exe"
    if not cc:
        raise SystemExit("host C compiler required; set CC")
    env = dict(os.environ)
    env["PATH"] = str(Path(cc).resolve().parent) + os.pathsep + env.get("PATH", "")
    worker = (ROOT / "main/erp_worker.c").read_text(encoding="utf-8")
    # Test the actual implementation, not a separately maintained model.
    logic = worker[worker.index("static esp_err_t persist("):worker.index("static void report_pending(")]
    with tempfile.TemporaryDirectory(prefix="erp-journal-test-") as tmp:
        out = Path(tmp)
        for name, text in STUBS.items():
            (out / name).write_text(text, encoding="utf-8")
        # The extracted span excludes the worker's standard-library includes.
        (out / "worker_execute.h").write_text("#include <time.h>\n" + logic, encoding="utf-8")
        exe = out / ("test.exe" if os.name == "nt" else "test")
        subprocess.run([cc, "-std=c11", "-Wall", "-Wextra", "-Werror", "-pedantic",
                        "-I", str(out), "-I", str(ROOT / "main"),
                        str(ROOT / "tests/test_erp_journal.c"), "-o", str(exe)], check=True, env=env)
        subprocess.run([str(exe)], check=True, env=env)

if __name__ == "__main__":
    main()
