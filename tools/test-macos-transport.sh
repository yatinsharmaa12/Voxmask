#!/usr/bin/env bash
set -euo pipefail
repo_dir="$(cd "$(dirname "$0")/.." && pwd)"
[[ "$(uname -s)" == Darwin ]] || { echo 'macOS required' >&2; exit 2; }
sanitizers="${1:-address,undefined}"
case "$sanitizers" in address,undefined|thread) ;; *) echo 'Use address,undefined or thread' >&2; exit 2;; esac
mkdir -p "$repo_dir/build/transport-tests"
"${CXX:-clang++}" -std=c++17 -O1 -g -Wall -Wextra -fno-omit-frame-pointer -pthread \
  "-fsanitize=$sanitizers" "$repo_dir/native/platform/macos/tests/mach_transport_test.cpp" \
  -lbsm -o "$repo_dir/build/transport-tests/mach-$sanitizers"
"$repo_dir/build/transport-tests/mach-$sanitizers"
