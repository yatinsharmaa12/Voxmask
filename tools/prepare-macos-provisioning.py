#!/usr/bin/env python3
"""Prepare/verify a local development package. Never installs or loads services."""
import argparse
import hashlib
import json
import os
from pathlib import Path, PurePosixPath
import plistlib
import re
import shutil
import subprocess
import sys

ROOT = Path(__file__).resolve().parent.parent
BROKER_DEST = '/Library/Application Support/VoxMask/Prototype/voxmask-broker'
HAL_DEST = '/Library/Audio/Plug-Ins/HAL/VoxMaskSilent.driver'
PLIST_DEST = '/Library/LaunchDaemons/local.voxmask.producer.plist'


def run(*args):
    result = subprocess.run(args, capture_output=True, text=True)
    if result.returncode:
        raise ValueError(f'{args[0]} failed: {result.stderr.strip() or result.stdout.strip()}')
    return result.stdout + result.stderr


def launchd_config(requirement, account):
    if not re.fullmatch(r'_[a-z][a-z0-9_]{1,30}', account) or account in {
        '_root', '_nobody', '_daemon', '_coreaudiod', '_www', '_sshd',
    }:
        raise ValueError('Use a proposed dedicated non-root service account, such as _voxmask')
    if not requirement.strip() or '\0' in requirement or len(requirement.encode()) > 8192:
        raise ValueError('Invalid consumer requirement')
    return {
        'Label': 'local.voxmask.producer',
        'ProgramArguments': [BROKER_DEST, '--peer-requirement', requirement],
        'UserName': account,
        'MachServices': {'local.voxmask.producer': True},
        'ThrottleInterval': 30,
        'ProcessType': 'Background',
        'Umask': 0o077,
    }


def digest(path):
    h = hashlib.sha256()
    with path.open('rb') as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b''):
            h.update(chunk)
    return h.hexdigest()


def inventory(directory):
    if directory.is_symlink() or not directory.is_dir():
        raise ValueError('Expected a real package directory')
    files = {}
    for base, directories, names in os.walk(directory, followlinks=False):
        for name in directories + names:
            path = Path(base) / name
            if path.is_symlink():
                raise ValueError(f'Symlinks are not accepted: {path}')
        for name in names:
            path = Path(base) / name
            key = path.relative_to(directory).as_posix()
            if key != 'manifest.json':
                files[key] = digest(path)
    return dict(sorted(files.items()))


def check_inventory(directory, expected):
    if not isinstance(expected, dict) or not expected:
        raise ValueError('Missing payload inventory')
    for key, value in expected.items():
        if not isinstance(key, str):
            raise ValueError('Unsafe inventory path')
        parts = PurePosixPath(key)
        if parts.is_absolute() or '..' in parts.parts or str(parts) != key or '\\' in key:
            raise ValueError('Unsafe inventory path')
        if not isinstance(value, str) or not re.fullmatch(r'[0-9a-f]{64}', value):
            raise ValueError('Invalid SHA-256')
    if inventory(directory) != expected:
        raise ValueError('Payload inventory mismatch: missing, extra, or modified file')


def verify(directory):
    if directory.is_symlink() or (directory / 'manifest.json').is_symlink():
        raise ValueError('Symlink package/manifest refused')
    manifest = json.loads((directory / 'manifest.json').read_text())
    if manifest.get('schema') != 1 or manifest.get('mode') != 'local-development-review':
        raise ValueError('Unsupported manifest')
    if manifest.get('ready_to_install') is not False or manifest.get('destinations') != {
        'broker': BROKER_DEST, 'driver': HAL_DEST, 'launchd': PLIST_DEST,
    }:
        raise ValueError('Unexpected deployment metadata')
    check_inventory(directory, manifest['sha256'])
    if not isinstance(manifest.get('rollback_snapshot'), bool) or (
        directory / 'rollback/VoxMaskSilent.driver').is_dir() != manifest['rollback_snapshot']:
        raise ValueError('Inconsistent rollback snapshot metadata')
    broker = directory / 'bin/voxmask-broker'
    driver = directory / 'HAL/VoxMaskSilent.driver'
    broker_requirement = (directory / 'policies/broker.requirement').read_text().strip()
    consumer_requirement = (directory / 'policies/consumer.requirement').read_text().strip()
    if not re.fullmatch(r'cdhash H"[0-9a-f]{40,64}"', broker_requirement):
        raise ValueError('Development broker must be pinned to its exact code hash')
    config = plistlib.loads((directory / 'launchd/local.voxmask.producer.plist').read_bytes())
    if config != launchd_config(consumer_requirement, manifest['proposed_service_account']):
        raise ValueError('Unexpected launchd configuration')
    macro = '#define VOXMASK_BROKER_REQUIREMENT ' + json.dumps(broker_requirement, ensure_ascii=False) + '\n'
    if (directory / 'policies/compiled-broker-config.h').read_text() != macro:
        raise ValueError('Compiled policy evidence differs from broker policy')
    run('/usr/bin/codesign', '--verify', '--strict', '-R', '=' + broker_requirement, str(broker))
    run('/usr/bin/codesign', '--verify', '--strict', str(driver))
    if manifest.get('rollback_snapshot'):
        run('/usr/bin/codesign', '--verify', '--strict', str(directory / 'rollback/VoxMaskSilent.driver'))
    return manifest


def snapshot_installed(output):
    installed = Path(HAL_DEST)
    if not os.path.lexists(installed):
        return False
    before = inventory(installed)
    run('/usr/bin/codesign', '--verify', '--strict', str(installed))
    destination = output / 'rollback/VoxMaskSilent.driver'
    destination.parent.mkdir()
    shutil.copytree(installed, destination)
    if inventory(destination) != before or inventory(installed) != before:
        raise ValueError('Installed driver changed while snapshotting; prepare a fresh package')
    return True


def prepare(output, consumer, account):
    if os.path.lexists(output):
        raise ValueError('Output already exists; choose a fresh package directory')
    broker = ROOT / 'bin/voxmask-broker'
    run('/usr/bin/codesign', '--verify', '--strict', str(broker))
    run('/usr/bin/codesign', '--verify', '--strict', str(consumer))
    consumer_info = run('/usr/bin/codesign', '-d', '-r-', str(consumer))
    match = re.search(r'^(?:# )?designated => (.+)$', consumer_info, re.M)
    if not match:
        raise ValueError('Cannot extract consumer designated requirement')
    consumer_requirement = match[1]
    config = launchd_config(consumer_requirement, account)
    output.mkdir(parents=True, mode=0o700)
    for subdir in ('bin', 'policies', 'launchd', 'HAL'):
        (output / subdir).mkdir()
    frozen = output / 'bin/voxmask-broker'
    shutil.copy2(broker, frozen)
    info = run('/usr/bin/codesign', '-d', '--verbose=4', str(frozen))
    match = re.search(r'^CDHash=([0-9a-f]{40,64})$', info, re.M)
    if not match:
        raise ValueError('Cannot extract broker code hash')
    broker_requirement = f'cdhash H"{match[1]}"'
    broker_policy = output / 'policies/broker.requirement'
    broker_policy.write_text(broker_requirement + '\n')
    (output / 'policies/consumer.requirement').write_text(consumer_requirement + '\n')
    # Freeze the broker first. A later repo build cannot change the packaged pin.
    try:
        run('bash', str(ROOT / 'tools/build-macos-hal.sh'), '--broker-requirement', str(broker_policy))
        source = ROOT / 'build/macos/VoxMaskSilent.driver'
        inventory(source)  # reject any symlinks before copy
        shutil.copytree(source, output / 'HAL/VoxMaskSilent.driver')
        shutil.copy2(ROOT / 'build/macos/broker-config.h', output / 'policies/compiled-broker-config.h')
    finally:
        run('bash', str(ROOT / 'tools/build-macos-hal.sh'))  # restore silent default build
    (output / 'launchd/local.voxmask.producer.plist').write_bytes(plistlib.dumps(config))
    rollback = snapshot_installed(output)
    (output / 'REVIEW.txt').write_text(
        'LOCAL DEVELOPMENT REVIEW PACKAGE — NOT INSTALLED\n\n'
        'This package pins an ad-hoc broker binary and contains a configured HAL.\n'
        'The source workspace default HAL has been rebuilt with lookup disabled.\n'
        'The consumer policy identifies a candidate Apple host, not the VoxMask plug-in itself.\n'
        'Confirm which process loads this driver and review its plug-in trust boundary.\n'
        'Provision a dedicated non-root account; verify launchd domain and sandbox access.\n'
        'Back up the existing driver before any replacement; do not restart active audio.\n'
        'If rollback/ is present, it is a verified snapshot of the installed bundle at staging time.\n'
        'No installer, account creation, service registration or audio restart is performed.\n'
        'The broker closes attachments silently; no converted-audio publisher exists.\n'
        'Manifest hashes detect accidental changes, not malicious manifest replacement.\n'
    )
    manifest = {
        'schema': 1, 'mode': 'local-development-review', 'ready_to_install': False,
        'proposed_service_account': account,
        'consumer_candidate': str(consumer),
        'rollback_snapshot': rollback,
        'destinations': {'broker': BROKER_DEST, 'driver': HAL_DEST, 'launchd': PLIST_DEST},
        'unresolved': ['confirm actual plugin-host identity and authorization boundary',
                       'provision dedicated non-root service account',
                       'qualify system service visibility and audio-host sandbox',
                       'review backup, replacement and rollback procedure'],
        'sha256': inventory(output),
    }
    (output / 'manifest.json').write_text(json.dumps(manifest, indent=2) + '\n')
    verify(output)
    return manifest


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest='action', required=True)
    create = sub.add_parser('prepare')
    create.add_argument('--output', type=Path, required=True)
    create.add_argument('--consumer', type=Path, required=True)
    create.add_argument('--service-account', default='_voxmask')
    create.add_argument('--development', action='store_true', required=True)
    check = sub.add_parser('verify')
    check.add_argument('package', type=Path)
    args = parser.parse_args()
    try:
        if args.action == 'prepare':
            manifest = prepare(args.output.absolute(), args.consumer.resolve(strict=True), args.service_account)
        else:
            manifest = verify(args.package.absolute())
        print(json.dumps({'verified': True, 'mode': manifest['mode'],
                          'ready_to_install': False, 'payload_files': len(manifest['sha256'])}))
    except (ValueError, OSError, KeyError) as error:
        print(f'error: {error}', file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
