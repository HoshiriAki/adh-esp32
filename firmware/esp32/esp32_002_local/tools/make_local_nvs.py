#!/usr/bin/env python3
"""Create a private gateway_cfg NVS image for the ESP32-002 experiment."""

import argparse
import csv
import getpass
import os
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
    parser.add_argument("--usb-vid", type=usb_id)
    parser.add_argument("--usb-pid", type=usb_id)
    parser.add_argument("--usb-interface", type=usb_interface)
    parser.add_argument("--without-hx118", action="store_true",
                        help="enable Wi-Fi and local web checks with cabinet writes unavailable")
    args = parser.parse_args()
    usb_args = (args.usb_vid, args.usb_pid, args.usb_interface)
    have_usb = all(value is not None for value in usb_args)
    if args.without_hx118 and any(value is not None for value in usb_args):
        parser.error("--without-hx118 cannot be combined with USB IDs")
    if not args.without_hx118 and not have_usb:
        parser.error("supply all three IDs from the actual HX118, or use --without-hx118")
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
    token = secrets.token_hex(32)
    rows = [
        ("key", "type", "encoding", "value"),
        ("wifi_cfg", "namespace", "", ""),
        ("ssid", "data", "string", ssid),
        ("password", "data", "string", password),
        ("local_cfg", "namespace", "", ""),
        ("token", "data", "string", token),
    ]
    if have_usb:
        rows.extend([
            ("usb_vid", "data", "u16", args.usb_vid),
            ("usb_pid", "data", "u16", args.usb_pid),
            ("usb_if", "data", "u8", args.usb_interface),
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
