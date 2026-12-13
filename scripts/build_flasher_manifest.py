#!/usr/bin/env python3
"""Write build.json for the web flasher from CI firmware builds.

The flasher reads this file to find each reader's firmware, verify the
download (SHA-256), and check the device's partition table before writing.
Partition data comes straight from the repo's partition CSVs, so the page
can never disagree with what PlatformIO builds.

Usage:
  build_flasher_manifest.py --firmware-dir DIR --commit SHA --output build.json
"""
import argparse
import configparser
import csv
import datetime
import hashlib
import json
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent

# PlatformIO env -> flasher device id (the env's custom_firmware_device_type).
ENVS = ['default', 'x4-pro', 'x4-classic', 'picco', 'sticky', 'eego_a4']

# Devices whose stock boot region must survive: the flasher writes only this
# app partition. Anything below its offset (bootloader, partition table,
# otadata, NVS, Picco's safeboot recovery) is off limits.
APP_ONLY = {'picco': 'app'}

SUBTYPES = {
    ('app', 'factory'): 'app-factory', ('app', 'ota_0'): 'app-ota_0', ('app', 'ota_1'): 'app-ota_1',
    ('data', 'ota'): 'data-ota', ('data', 'phy'): 'data-phy', ('data', 'nvs'): 'data-nvs',
    ('data', 'coredump'): 'data-coredump', ('data', 'spiffs'): 'data-spiffs',
}


def env_options():
    parser = configparser.ConfigParser(interpolation=None, strict=False)
    parser.read(ROOT / 'platformio.ini', encoding='utf-8')
    result = {}
    for env in ENVS:
        section = parser[f'env:{env}']
        base = parser[section.get('extends', 'base')] if section.get('extends') else parser['base']

        def get(key, default=None, section=section, base=base):
            return section.get(key, base.get(key, parser['base'].get(key, default)))

        result[env] = {
            'device': get('custom_firmware_device_type') or env,
            'partitions': get('board_build.partitions', 'partitions.csv'),
            'app_label': get('custom_firmware_app_partition'),
            'mcu': get('board_build.mcu', 'esp32c3'),
        }
    return result


def read_partitions(name):
    rows = []
    with (ROOT / name).open(newline='', encoding='utf-8') as table:
        for row in csv.reader(table):
            if not row or row[0].strip().startswith('#'):
                continue
            label, kind, subtype, offset, size = (cell.strip() for cell in row[:5])
            rows.append({
                'label': label,
                'type': SUBTYPES[(kind, subtype)],
                'offset': int(offset, 0),
                'size': int(size, 0),
            })
    return rows


def app_only_target(device, partitions, label):
    slots = [p for p in partitions if p['label'] == label]
    if len(slots) != 1 or not slots[0]['type'].startswith('app-ota_'):
        raise SystemExit(f'{device}: app-only partition {label!r} must be exactly one OTA app slot')
    target = slots[0]
    for p in partitions:
        if p is target:
            continue
        if p['offset'] < target['offset'] + target['size'] and target['offset'] < p['offset'] + p['size']:
            raise SystemExit(f'{device}: app slot overlaps {p["label"]}')
        if p['type'] == 'app-factory' and p['offset'] > target['offset']:
            raise SystemExit(f'{device}: recovery partition must sit below the app slot')
    return {'type': target['type'], 'offset': target['offset'], 'size': target['size']}


def main():
    args = argparse.ArgumentParser(description=__doc__)
    args.add_argument('--firmware-dir', required=True, type=Path)
    args.add_argument('--commit', required=True)
    args.add_argument('--version', default='')
    args.add_argument('--run-url', default='')
    args.add_argument('--output', required=True, type=Path)
    opts = args.parse_args()

    devices = {}
    for env, info in env_options().items():
        device = info['device']
        firmware = opts.firmware_dir / f'firmware-{device}.bin'
        data = firmware.read_bytes()
        if data[:1] != b'\xe9':
            raise SystemExit(f'{firmware}: not an ESP32 app image')
        partitions = read_partitions(info['partitions'])
        entry = {
            'env': env,
            'file': f'firmware/{firmware.name}',
            'size': len(data),
            'sha256': hashlib.sha256(data).hexdigest(),
            'chip': 'ESP32-S3' if info['mcu'] == 'esp32s3' else 'ESP32-C3',
            'layout': [{k: p[k] for k in ('type', 'offset', 'size')} for p in partitions],
        }
        if device in APP_ONLY:
            if info['app_label'] != APP_ONLY[device]:
                raise SystemExit(f'{device}: platformio.ini app partition does not match the flasher')
            entry['appTarget'] = app_only_target(device, partitions, APP_ONLY[device])
            if len(data) > entry['appTarget']['size']:
                raise SystemExit(f'{device}: firmware does not fit its app slot')
        devices[device] = entry

    manifest = {
        'commit': opts.commit,
        'version': opts.version,
        'builtAt': datetime.datetime.now(datetime.timezone.utc).replace(microsecond=0).isoformat(),
        'runUrl': opts.run_url,
        'devices': devices,
    }
    opts.output.write_text(json.dumps(manifest, indent=2) + '\n', encoding='utf-8')
    print(json.dumps({d: {'size': e['size'], 'appTarget': e.get('appTarget')} for d, e in devices.items()}, indent=2))


if __name__ == '__main__':
    main()
