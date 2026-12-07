#!/usr/bin/env bash
set -euo pipefail
repo_dir="$(cd "$(dirname "$0")/.." && pwd)"
[[ "$(uname -s)" == Darwin ]] || { echo 'macOS required' >&2; exit 2; }
mkdir -p "$repo_dir/bin"
"${CXX:-clang++}" -std=c++17 -O2 -Wall -Wextra -pthread \
  "$repo_dir/native/platform/macos/broker/main.cpp" -framework Security -framework CoreFoundation -lbsm \
  -o "$repo_dir/bin/voxmask-broker"
echo 'Built development broker. No service installed; a signed-consumer policy and launchd provisioning are required.'
