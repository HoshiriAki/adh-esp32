#!/usr/bin/env python3
"""Create a private gateway_cfg NVS image for the ESP32-002 experiment."""

import argparse
import csv
import getpass
import os
import re
from pathlib import Path
import secrets
import subprocess
import sys
from tempfile import TemporaryDirectory


def usb_id(value):
    try:
        number = int(value, 16)
        if 1 <= number <= 0xffff:
            return number
    except ValueError:
        pass
    raise argparse.ArgumentTypeError("expected a nonzero USB ID in hexadecimal")


def usb_interface(value):
    try:
        number = int(value, 10)
        if 0 <= number <= 255:
            return number
    except ValueError:
        pass
    raise argparse.ArgumentTypeError("expected a USB interface number from 0 to 255")


def check_wifi(parser, ssid, password):
    if not 1 <= len(ssid.encode()) <= 32 or not 8 <= len(password.encode()) <= 63:
        parser.error("expected a 1–32 byte SSID and an 8–63 byte WPA2 password")
    if any(char in ssid + password for char in "\r\n\0"):
        parser.error("Wi-Fi values must fit on one line")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output-dir", type=Path, required=True, help="new private directory")
    parser.add_argument("--maintenance-token-file", type=Path, help="preserve an existing local token")
    parser.add_argument("--erp-base-url")
    parser.add_argument("--erp-site-id")
    parser.add_argument("--erp-token-file", type=Path)
    parser.add_argument("--usb-vid", type=usb_id)
    parser.add_argument("--usb-pid", type=usb_id)
    parser.add_argument("--usb-interface", type=usb_interface)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--without-hx118", action="store_true",
                      help="run Wi-Fi and local web checks without starting USB Host")
    mode.add_argument("--probe-hx118", action="store_true",
                      help="print descriptors for the supplied VID/PID without opening a VCP")
    args = parser.parse_args()
    have_ids = args.usb_vid is not None and args.usb_pid is not None
    if args.without_hx118:
        if any(value is not None for value in (args.usb_vid, args.usb_pid, args.usb_interface)):
            parser.error("--without-hx118 cannot be combined with USB IDs")
    elif args.probe_hx118:
        if not have_ids or args.usb_interface is not None:
            parser.error("--probe-hx118 requires VID/PID only")
    elif not have_ids or args.usb_interface is None:
        parser.error("supply VID/PID/interface, or explicitly choose a diagnostic mode")
    erp_options = (args.erp_base_url, args.erp_site_id, args.erp_token_file)
    erp_token = None
    if any(erp_options):
        if not all(erp_options) or args.probe_hx118 or args.without_hx118:
            parser.error("ERP provisioning requires a complete HX118 tuple and all ERP settings")
        if not re.fullmatch(r"https://[A-Za-z0-9.-]+/?", args.erp_base_url):
            parser.error("enter an ERP HTTPS origin without a path or port")
        if not re.fullmatch(r"[A-Za-z0-9-]{1,32}", args.erp_site_id):
            parser.error("invalid ERP site ID")
        erp_token = args.erp_token_file.read_text(encoding="ascii").strip()
        if not re.fullmatch(r"[A-Za-z0-9_-]{32,128}", erp_token):
            parser.error("invalid ERP gateway token")
    idf = os.environ.get("IDF_PATH")
    if not idf:
        parser.error("run from an activated ESP-IDF environment")
    generator = Path(idf) / "components/nvs_flash/nvs_partition_generator/nvs_partition_gen.py"
    if not generator.is_file():
        parser.error("ESP-IDF NVS generator not found")
    output = args.output_dir.resolve()
    if output.exists():
        parser.error("choose a new output directory")

    ssid = input("Wi-Fi SSID: ")
    password = getpass.getpass("Wi-Fi password: ")
    check_wifi(parser, ssid, password)
    token = (args.maintenance_token_file.read_text(encoding="ascii").strip()
             if args.maintenance_token_file else secrets.token_hex(32))
    if not re.fullmatch(r"[0-9a-f]{64}", token):
        parser.error("invalid local maintenance token")
    if erp_token == token:
        parser.error("use separate ERP and local maintenance tokens")
    rows = [
        ("key", "type", "encoding", "value"),
        ("wifi_cfg", "namespace", "", ""),
        ("ssid", "data", "string", ssid),
        ("password", "data", "string", password),
        ("local_cfg", "namespace", "", ""),
        ("token", "data", "string", token),
    ]
    if have_ids:
        rows.extend([
            ("usb_vid", "data", "u16", args.usb_vid),
            ("usb_pid", "data", "u16", args.usb_pid),
        ])
        if args.probe_hx118:
            rows.append(("usb_probe", "data", "u8", 1))
        else:
            rows.append(("usb_if", "data", "u8", args.usb_interface))

    if erp_token:
        rows.extend([
            ("erp_cfg", "namespace", "", ""),
            ("base_url", "data", "string", args.erp_base_url.rstrip("/")),
            ("site_id", "data", "string", args.erp_site_id),
            ("token", "data", "string", erp_token),
        ])

    os.umask(0o077)
    output.mkdir(mode=0o700)
    image = output / "local-config.bin"
    token_file = output / "maintenance-token.txt"
    with TemporaryDirectory(dir=output) as temp:
        source = Path(temp) / "credentials.csv"
        with source.open("x", encoding="utf-8", newline="") as stream:
            csv.writer(stream).writerows(rows)
        subprocess.run([sys.executable, str(generator), "generate", str(source), str(image), "0x6000"],
                       check=True, cwd=output)
        token_file.write_text(token + "\n", encoding="ascii")
    print("Created local-config.bin and maintenance-token.txt in the private directory.")
    print("Writing the image at 0x110000 replaces the existing gateway_cfg partition.")


if __name__ == "__main__":
    main()
