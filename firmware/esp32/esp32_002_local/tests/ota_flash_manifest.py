#!/usr/bin/env python3
"""Offline, app-only installation manifest. NEVER executes a flash operation.
Not a signed OTA release manifest, not a complete manufacturing/migration bundle.
Requires operator-supplied read-only evidence of the installed layout+active slot.
Missing recovery evidence means fresh-device/partition migration stays BLOCKED.
"""
import argparse
import hashlib
import json
from pathlib import Path

PROJECT = Path(__file__).resolve().parents[1]
SLOTS = {'ota_0': (0x120000, 0x200000), 'ota_1': (0x320000, 0x200000)}

def create_manifest(image, destination, running, layout_digest, recovery_digest):
    table = PROJECT / 'partitions.ota.csv'
    expected_layout = hashlib.sha256(table.read_bytes()).hexdigest()
    if layout_digest.lower() != expected_layout:
        raise ValueError('installed partition table does not match confirmed OTA layout')
    if running not in ('factory', 'ota_0', 'ota_1') or destination not in SLOTS:
        raise ValueError('unknown running/destination slot')
    if running == destination:
        raise ValueError('refusing to overwrite running slot')
    if len(recovery_digest) != 64 or any(c not in '0123456789abcdef' for c in recovery_digest.lower()):
        raise ValueError('verified retained factory recovery SHA256 is required')
    contents = image.read_bytes()
    offset, capacity = SLOTS[destination]
    if len(contents) < 256 or contents[0] != 0xE9 or not 1 <= contents[1] <= 16:
        raise ValueError('not a plausible native ESP app image; no device access performed')
    if len(contents) > capacity:
        raise ValueError('application exceeds inactive OTA slot')
    return {
        'schema': 1,
        'purpose': 'review-only app-only flash plan; does not execute commands',
        'not_a_manufacturing_bundle': True,
        'default_idf_py_flash_forbidden': True,
        'partition_table_sha256': expected_layout,
        'minimum_flash_bytes': 8 * 1024 * 1024,
        'running_partition_verified_by_operator': running,
        'retained_factory_recovery_sha256': recovery_digest.lower(),
        'writes': [{'offset': hex(offset), 'partition': destination,
                    'file': str(image.resolve()), 'size': len(contents),
                    'sha256': hashlib.sha256(contents).hexdigest()}],
        'never_write': ['bootloader', 'partition-table', 'otadata', 'nvs', 'gateway_cfg', 'event_log', 'factory', 'eFuse'],
        'activation': 'NOT INCLUDED; native authenticated OTA boot-selection/recovery procedure required',
        'authentication': 'SHA256 inventory only; remote install still requires pinned release signature',
        'fresh_device_or_partition_migration': 'BLOCKED: separate verified recovery+layout+backup procedure required'
    }

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--app', type=Path, required=True)
    parser.add_argument('--slot', choices=list(SLOTS), required=True)
    parser.add_argument('--running-slot', choices=['factory', 'ota_0', 'ota_1'], required=True)
    parser.add_argument('--device-layout-sha256', required=True,
                        help='independently confirmed installed partition CSV digest, not a guessed value')
    parser.add_argument('--factory-recovery-sha256', required=True,
                        help='independently verified retained <=1MiB recovery app digest')
    args = parser.parse_args()
    try:
        result = create_manifest(args.app, args.slot, args.running_slot,
                                 args.device_layout_sha256, args.factory_recovery_sha256)
    except (ValueError, OSError) as exc:
        parser.error(str(exc))
    print(json.dumps(result, indent=2))

if __name__ == '__main__':
    main()
