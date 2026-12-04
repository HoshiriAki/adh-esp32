#!/usr/bin/env python3
"""Private provisioning: init-image DESTRUCTIVE first setup; patch/apply safe CAS updates.

No command flashes a partition. Normal firmware/OTA updates must NEVER include
local-config.bin. Patch files are sensitive, ignored private files, not firmware.
New cell_cfg.apn provisioning/patch generation supports only an empty string
(operator default); nonempty APN/PDP reconfiguration is unsupported and rejected,
never silently ignored. Existing legacy APN values are not automatically erased.
"""
import argparse
import csv
import getpass
import json
import os
from pathlib import Path
import re
import secrets
import struct
import subprocess
import sys
from tempfile import TemporaryDirectory
import time

# Stable wire field IDs; append only, in lockstep with config_store.c schema.
FIELDS = [
    ("wifi_cfg", "ssid", 1, 32), ("wifi_cfg", "password", 1, 63),
    ("local_cfg", "token", 1, 64), ("local_cfg", "private_lab", 2, 1),
    ("local_cfg", "usb_vid", 3, 65535), ("local_cfg", "usb_pid", 3, 65535),
    ("local_cfg", "usb_if", 2, 255), ("local_cfg", "usb_probe", 2, 1),
    ("erp_cfg", "base_url", 1, 127), ("erp_cfg", "site_id", 1, 32),
    ("erp_cfg", "token", 1, 192), ("device_cfg", "device_id", 1, 64),
    ("device_cfg", "model", 1, 32), ("device_cfg", "hw_rev", 1, 32),
    ("device_cfg", "protocol", 2, 1), ("cell_cfg", "enabled", 2, 1),
    ("cell_cfg", "rx", 5, 48), ("cell_cfg", "tx", 5, 48),
    ("cell_cfg", "baud", 4, 4000000), ("cell_cfg", "apn", 1, 100),
]


def dns_origin(value):
    """Strict HTTPS DNS origin, matching firmware; no port/IP/path or DNS I/O."""
    if not value.startswith("https://") or not 9 <= len(value) <= 127:
        return False
    host = value[8:]
    labels = host.split(".")
    return (any(c not in "0123456789." for c in host)
            and all(re.fullmatch(r"[A-Za-z0-9](?:[A-Za-z0-9-]{0,61}[A-Za-z0-9])?", label)
                    for label in labels))


def validate(ns, key, value):
    try:
        index = next(i for i, f in enumerate(FIELDS) if f[:2] == (ns, key))
    except StopIteration:
        raise ValueError(f"unknown config field {ns}.{key}") from None
    _, _, kind, limit = FIELDS[index]
    if kind == 1:
        if not isinstance(value, str) or len(value.encode()) > limit or any(ord(c) < 32 or ord(c) == 127 for c in value):
            raise ValueError(f"invalid {ns}.{key}")
        if (ns, key) == ("wifi_cfg", "ssid") and not value:
            raise ValueError("SSID cannot be empty")
        if (ns, key) == ("wifi_cfg", "password") and len(value.encode()) < 8:
            raise ValueError("WPA2 password must be 8-63 bytes")
        if (ns, key) == ("cell_cfg", "apn") and value:
            raise ValueError("nonempty cell_cfg.apn is currently unsupported; only empty operator-default APN is supported (no PDP reconfiguration)")
        patterns = {
            ("local_cfg", "token"): r"[0-9a-f]{64}",
            ("erp_cfg", "site_id"): r"[A-Za-z0-9-]{1,32}",
            # SDK supports 1..192; device provisioning deliberately requires
            # 32..192 bytes of high-entropy visible ASCII, including punctuation.
            ("erp_cfg", "token"): r"[\x21-\x7e]{32,192}",
            ("cell_cfg", "apn"): r"[A-Za-z0-9._-]*",
        }
        if (ns, key) == ("erp_cfg", "base_url") and not dns_origin(value):
            raise ValueError("invalid erp_cfg.base_url: require strict HTTPS DNS origin, max 127 bytes")
        pattern = patterns.get((ns, key), r"[A-Za-z0-9_.-]+" if ns == "device_cfg" else None)
        if pattern and not re.fullmatch(pattern, value):
            raise ValueError(f"invalid {ns}.{key}")
        wire = value.encode() + b"\0"
    else:
        if type(value) is not int or not 0 <= value <= limit or (key in ("usb_vid", "usb_pid") and not value):
            raise ValueError(f"invalid {ns}.{key}")
        if key == "baud" and value < 1200:
            raise ValueError("baud must be 1200-4000000")
        wire = struct.pack({2: "<B", 3: "<H", 4: "<I", 5: "<i"}[kind], value)
    return index, kind, wire


def encode_patch(config):
    if not isinstance(config, dict) or not config:
        raise ValueError("patch must be a nonempty namespace object")
    entries = []
    for ns, values in config.items():
        if not isinstance(values, dict) or not values:
            raise ValueError("each namespace must be a nonempty object")
        for key, value in values.items():
            index, kind, wire = validate(ns, key, value)
            entries.append(struct.pack("<BBH", index, kind, len(wire)) + wire)
    if len(entries) > len(FIELDS):
        raise ValueError("too many fields")
    patch = b"CFG2" + bytes([len(entries)]) + b"".join(entries)
    if len(patch) > 3900:  # leaves room for token/revision in the 8192-byte REPL line
        raise ValueError("patch too large")
    return patch


def load_private_json(path):
    def no_duplicates(pairs):
        result = {}
        for key, value in pairs:
            if key in result:
                raise ValueError("duplicate JSON key")
            result[key] = value
        return result
    return json.loads(path.read_text(encoding="utf-8"), object_pairs_hook=no_duplicates)


def read_token(path):
    value = path.read_text(encoding="ascii").strip()
    if not re.fullmatch(r"[0-9a-f]{64}", value):
        raise ValueError("invalid local maintenance token")
    return value


def write_private(path, text):
    # O_EXCL avoids clobbering private config. Windows ACLs must also be restricted
    # by the operator; POSIX mode/umask do not establish a private Windows ACL.
    with path.open("x", encoding="utf-8") as stream:
        stream.write(text)
    path.chmod(0o600)


def init_image(args):
    if not args.confirm_new_device:
        raise ValueError("init-image is destructive; require --confirm-new-device, NEVER use for updates")
    idf = os.environ.get("IDF_PATH")
    generator = Path(idf or ".") / "components/nvs_flash/nvs_partition_generator/nvs_partition_gen.py"
    if not idf or not generator.is_file():
        raise ValueError("run init-image from an activated ESP-IDF environment")
    if args.output_dir.exists():
        raise ValueError("choose a NEW private output directory")
    config = load_private_json(args.input) if args.input else {}
    if not isinstance(config, dict):
        raise ValueError("input must be a namespace object")
    config.setdefault("wifi_cfg", {})
    if "ssid" not in config["wifi_cfg"]:
        config["wifi_cfg"]["ssid"] = input("Wi-Fi SSID: ")
    if "password" not in config["wifi_cfg"]:
        config["wifi_cfg"]["password"] = getpass.getpass("Wi-Fi password: ")
    local = config.setdefault("local_cfg", {})
    if "token" not in local:
        local["token"] = read_token(args.maintenance_token_file) if args.maintenance_token_file else secrets.token_hex(32)
    if args.private_lab:
        local["private_lab"] = 1
    else:
        local.setdefault("private_lab", 0)
    config.setdefault("device_cfg", {}).setdefault("protocol", 1)
    config.setdefault("cell_cfg", {}).setdefault("enabled", 0)
    encode_patch(config)  # reject all unknown/malformed input, before creating output
    if local["token"] == config.get("erp_cfg", {}).get("token"):
        raise ValueError("ERP and local maintenance credentials must be distinct")
    erp = config.get("erp_cfg", {})
    if erp and set(erp) != {"base_url", "site_id", "token"}:
        raise ValueError("initial ERP identity needs base_url, site_id and token")
    rows = [("key", "type", "encoding", "value"), ("config_meta", "namespace", "", ""), ("schema", "data", "u32", 2)]
    for ns, values in config.items():
        rows.append((ns, "namespace", "", ""))
        for key, value in values.items():
            _, kind, _ = validate(ns, key, value)
            rows.append((key, "data", {1: "string", 2: "u8", 3: "u16", 4: "u32", 5: "i32"}[kind], value))
    args.output_dir.mkdir(mode=0o700, parents=False)
    image = args.output_dir.resolve() / "local-config.bin"
    with TemporaryDirectory(dir=args.output_dir) as temp:
        source = Path(temp) / "credentials.csv"
        with source.open("x", encoding="utf-8", newline="") as stream:
            csv.writer(stream).writerows(rows)
        subprocess.run([sys.executable, str(generator.resolve()), "generate", str(source.resolve()), str(image), args.partition_size], check=True)
    write_private(args.output_dir / "maintenance-token.txt", local["token"] + "\n")
    print("INITIALIZATION IMAGE ONLY: local-config.bin contains a COMPLETE replacement partition.")
    print("No flashing performed. Determine gateway_cfg offset/size from the actual installed partition table.")
    print("Writing this image destroys existing configuration/credentials; NEVER include it in firmware updates.")


def serial_exchange(args, command, expected):
    try:
        import serial
    except ImportError:
        raise ValueError("serial apply/status requires pyserial; no update has been attempted") from None
    # Stock ESP console echoes credentials. This tool NEVER prints serial input,
    # disables no physical monitor, and cannot prevent another local UART snooper.
    print("Trusted physical UART only: stop serial monitors/loggers; console may echo credentials.")
    with serial.Serial(args.port, args.baud, timeout=0.2, write_timeout=3, dsrdtr=False, rtscts=False) as port:
        port.dtr = False
        port.rts = False
        port.reset_input_buffer()
        port.write((command + "\n").encode("ascii"))
        port.flush()
        deadline = time.monotonic() + args.timeout
        pending = bytearray()
        while time.monotonic() < deadline:
            pending.extend(port.read(256))
            if len(pending) > 16384:
                pending = pending[-8192:]
            while b"\n" in pending:
                line, _, pending = pending.partition(b"\n")
                text = line.decode("ascii", errors="ignore").strip()
                if re.fullmatch(expected, text):
                    print(text)
                    return
                if text.startswith("CFG_ERROR "):
                    raise ValueError("device rejected update OR storage outcome uncertain; reboot and query config-status")
    raise ValueError("NO verified acknowledgement: outcome UNKNOWN. Reboot/query config-status; never assume update success or blindly retry")


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="mode", required=True)
    init = sub.add_parser("init-image", help="DESTRUCTIVE complete partition, first setup only")
    init.add_argument("--confirm-new-device", action="store_true")
    init.add_argument("--output-dir", type=Path, required=True)
    init.add_argument("--input", type=Path, help="private complete config JSON; not committed")
    init.add_argument("--maintenance-token-file", type=Path)
    init.add_argument("--private-lab", action="store_true", help="explicitly enable private Wi-Fi HTTP lab")
    init.add_argument("--partition-size", default="0x6000", help="actual gateway_cfg size, NOT an offset")
    patch = sub.add_parser("patch", help="generate incremental patch ONLY; does not contact device")
    patch.add_argument("--input", type=Path, required=True)
    patch.add_argument("--expected-revision", type=int, required=True)
    patch.add_argument("--output", type=Path, required=True)
    apply = sub.add_parser("apply", help="authenticated physical serial CAS update, verifies device ACK")
    apply.add_argument("--patch", type=Path, required=True)
    apply.add_argument("--maintenance-token-file", type=Path, required=True)
    status = sub.add_parser("status", help="read nonsecret schema/revision over physical UART")
    for p in (apply, status):
        p.add_argument("--port", required=True)
        p.add_argument("--baud", type=int, default=115200)
        p.add_argument("--timeout", type=float, default=12)
    args = parser.parse_args(argv)
    os.umask(0o077)
    try:
        if args.mode == "init-image":
            init_image(args)
        elif args.mode == "patch":
            if not 1 <= args.expected_revision < 0xffffffff:
                raise ValueError("expected revision must be 1..4294967294, read config-status first")
            config = load_private_json(args.input)
            wire = encode_patch(config)
            write_private(args.output, json.dumps({"format": "adh-config-patch-v2", "expected_revision": args.expected_revision, "wire_hex": wire.hex()}, indent=2) + "\n")
            print("Patch prepared ONLY. Device unchanged. Use apply and require CFG_OK, then reboot.")
        elif args.mode == "status":
            serial_exchange(args, "config-status", r"CFG_STATUS 2 [1-9][0-9]*")
        else:
            doc = load_private_json(args.patch)
            revision = doc["expected_revision"]
            wire = bytes.fromhex(doc["wire_hex"])
            if doc.get("format") != "adh-config-patch-v2" or type(revision) is not int or not 1 <= revision < 0xffffffff or not 5 <= len(wire) <= 3900 or not wire.startswith(b"CFG2"):
                raise ValueError("invalid patch bundle")
            token = read_token(args.maintenance_token_file)
            serial_exchange(args, f"config-update {token} {revision} {wire.hex()}", rf"CFG_OK {revision + 1} reboot_required")
            print("Configuration durable; reboot required. Running network/identity was NOT hot-reconfigured.")
    except (OSError, ValueError, KeyError, TypeError, subprocess.CalledProcessError) as error:
        # Never interpolate raw input, credentials, serial echo or exception text
        # from third-party serial implementations into diagnostics.
        if isinstance(error, ValueError):
            parser.error(str(error))
        parser.error("private provisioning I/O or format failed; inspect local inputs without publishing secrets")


if __name__ == "__main__":
    main()
