#!/usr/bin/env python3
"""Real ConfigStore -> Session/Gateway contract, isolated host temp build only."""
import os
from pathlib import Path
import shlex
import subprocess
import tempfile
from test_config_store import ROOT, STUBS

cjson = Path(os.environ["CJSON_DIR"]) if os.environ.get("CJSON_DIR") else Path(os.environ["IDF_PATH"]) / "components/json/cJSON"
with tempfile.TemporaryDirectory(prefix="server-config-contract-") as tmp:
    out = Path(tmp)
    for name, text in STUBS.items():
        if name == "esp_err.h":
            text += "\n#define ESP_ERR_INVALID_SIZE 8\n#define ESP_ERR_TIMEOUT 9\n#define ESP_ERR_INVALID_RESPONSE 10\n"
        (out / name).write_text(text)
    cc = os.environ.get("CC", "cc")
    flags = shlex.split(os.environ.get("CFLAGS", ""))
    sources = [ROOT / "tests/test_server_config_contract.c"] + [
        ROOT / "main" / name for name in (
            "network_manager.c", "server_session.c", "erp_gateway.c",
            "ml307_at.c", "ml307_socket.c", "telemetry.c")]
    subprocess.run([cc, *flags, "-std=c11", "-D_POSIX_C_SOURCE=200809L", "-Wall", "-Wextra", "-Werror",
                    "-DCONFIG_STORE_HOST_TEST", "-DML307_HOST_TEST", "-I", str(out),
                    "-I", str(ROOT / "tests/network_stubs"), "-I", str(ROOT / "main"),
                    "-I", str(cjson), *map(str, sources), str(cjson / "cJSON.c"), "-lm", "-o", str(out / "test")], check=True)
    subprocess.run([str(out / "test")], check=True)
