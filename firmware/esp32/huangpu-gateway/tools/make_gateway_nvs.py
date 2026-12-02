#!/usr/bin/env python3
"""Build a private configuration image for the gateway_cfg partition."""

import argparse
import csv
import getpass
import os
import re
import subprocess
import sys
from pathlib import Path
from tempfile import TemporaryDirectory


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--token-file", type=Path, required=True)
    parser.add_argument("--base-url", required=True)
    parser.add_argument("--site-id", required=True)
    args = parser.parse_args()
    if not re.fullmatch(r"https://[A-Za-z0-9.-]+/?", args.base_url):
        parser.error("use an HTTPS origin without a port or path")
    if not re.fullmatch(r"[A-Za-z0-9-]{1,32}", args.site_id):
        parser.error("use a site ID of 1–32 letters, digits or hyphens")
    output = args.output.resolve()
    if output.exists():
        parser.error("choose a new output file")
    idf = os.environ.get("IDF_PATH")
    if not idf:
        parser.error("run in the ESP-IDF environment")
    token = args.token_file.read_text().strip()
    if not re.fullmatch(r"[A-Za-z0-9_-]{32,128}", token):
        parser.error("the gateway token must be 32–128 URL-safe characters")

    ssid = input("Wi-Fi 名称: ")
    password = getpass.getpass("Wi-Fi 密码: ")
    if not 1 <= len(ssid.encode()) <= 32 or not 8 <= len(password.encode()) <= 63:
        parser.error("check the Wi-Fi name and WPA2 password length")
    if any(character in ssid + password for character in "\r\n\0"):
        parser.error("Wi-Fi values must fit on one line")

    os.umask(0o077)
    generator = Path(idf) / "components/nvs_flash/nvs_partition_generator/nvs_partition_gen.py"
    with TemporaryDirectory() as temp:
        source = Path(temp) / "credentials.csv"
        with source.open("w", encoding="utf-8", newline="") as stream:
            csv.writer(stream).writerows([
                ("key", "type", "encoding", "value"),
                ("wifi_cfg", "namespace", "", ""),
                ("ssid", "data", "string", ssid),
                ("password", "data", "string", password),
                ("erp_cfg", "namespace", "", ""),
                ("base_url", "data", "string", args.base_url),
                ("site_id", "data", "string", args.site_id),
                ("token", "data", "string", token),
            ])
        subprocess.run(
            [sys.executable, str(generator), "generate", str(source), str(output), "0x6000"],
            check=True,
        )
        output.chmod(0o600)


if __name__ == "__main__":
    main()
