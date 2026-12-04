#!/usr/bin/env python3
"""Host validation matrix. Simulation results are never hardware acceptance."""
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
COMMANDS = [
    ["sh", "tests/run.sh"],
    ["sh", "tests/test_adh_runtime.sh"],
    [sys.executable, "tests/test_hx118_guard.py"],
    [sys.executable, "tests/test_boot_sequence.py"],
    [sys.executable, "tests/test_erp_journal.py"],
    ["sh", "tests/test_event_journal.sh"],
    [sys.executable, "tests/test_config_store.py"],
    [sys.executable, "tests/test_server_config_contract.py"],
    ["sh", "tests/test_network_session.sh"],
    [sys.executable, "tests/test_ml307.py"],
    [sys.executable, "tests/test_ota_isp.py"],
    [sys.executable, "tests/test_runtime_random.py"],
    [sys.executable, "tests/test_provision_ap_key.py"],
    [sys.executable, "tests/test_mock_device_server.py"],
    [sys.executable, "tests/test_mutations.py"],
    [sys.executable, "tests/test_provision_button.py"],
    [sys.executable, "tests/test_provision_wifi.py"],
    [sys.executable, "tests/test_provision_portal.py"],
    [sys.executable, "tests/test_provisioning_ui.py"],
    [sys.executable, "tests/test_provisioning_controller.py"],
    [sys.executable, "tests/test_provisioning_local_http.py"],
    [sys.executable, "tests/test_ethernet_link.py"],
    [sys.executable, "tests/test_ethernet_https.py"],
    [sys.executable, "tests/test_ethernet_session.py", "--output-dir",
     str(Path(tempfile.gettempdir()) / "adh-esp32-ethernet-session-tests")],
    [sys.executable, "tests/test_wifi_linearization.py", "--output-dir",
     str(Path(tempfile.gettempdir()) / "adh-esp32-wifi-linearization-tests")],
]


def main():
    failures = []
    for command in COMMANDS:
        print("HOST TEST:", " ".join(command), flush=True)
        result = subprocess.run(command, cwd=ROOT)
        if result.returncode:
            failures.append((command, result.returncode))
    print("HOST RESULT:", "FAIL" if failures else "PASS", flush=True)
    for command, code in failures:
        print("FAILED:", command, "exit", code)
    return bool(failures)


if __name__ == "__main__":
    sys.exit(main())
