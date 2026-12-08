#!/usr/bin/env bash
set -euo pipefail
repo_dir="$(cd "$(dirname "$0")/.." && pwd)"
[[ "$(uname -s)" == Darwin ]] || { echo 'macOS SDK required' >&2; exit 2; }
bundle="$repo_dir/build/macos/VoxMaskSilent.driver"
requirement_file=""
if [[ $# -gt 0 ]]; then
  [[ $# == 2 && "$1" == --broker-requirement ]] || { echo 'Usage: build-macos-hal.sh [--broker-requirement FILE]' >&2; exit 2; }
  requirement_file="$2"
  bash "$repo_dir/tools/build-macos-broker.sh"
fi
mkdir -p "$bundle/Contents/MacOS"
config="$repo_dir/build/macos/broker-config.h"
python3 - "$requirement_file" "$config" "$repo_dir/bin/voxmask-broker" <<'PY'
import json, pathlib, subprocess, sys
source, output, validator = sys.argv[1:]
requirement = ''
if source:
    with pathlib.Path(source).open('rb') as stream:
        raw = stream.read(8193)
    if not raw or len(raw) > 8192 or b'\0' in raw:
        raise SystemExit('Requirement must be nonempty UTF-8 text, at most 8192 bytes, without NULs')
    requirement = raw.decode('utf-8').strip()
    subprocess.run([validator, '--validate-requirement', requirement], check=True)
pathlib.Path(output).write_text('#define VOXMASK_BROKER_REQUIREMENT ' + json.dumps(requirement, ensure_ascii=False) + '\n')
PY
clang++ -std=c++17 -O2 -Wall -Wextra -fvisibility=hidden -pthread -bundle -include "$config" \
  "$repo_dir/native/platform/macos/hal/VoxMaskSilent.cpp" \
  -framework CoreAudio -framework CoreFoundation -framework Security -lbsm \
  -o "$bundle/Contents/MacOS/VoxMaskSilent"
cp "$repo_dir/native/platform/macos/hal/Info.plist" "$bundle/Contents/Info.plist"
plutil -lint "$bundle/Contents/Info.plist"
codesign --force --sign - "$bundle"
codesign --verify --strict "$bundle"
echo "Built development-only bundle: $bundle"
if [[ -n "$requirement_file" ]]; then
  echo 'Not installed. Broker lookup enabled with the supplied signing requirement; service provisioning remains required.'
else
  echo 'Not installed. Broker lookup disabled; this default bundle remains silent.'
fi
