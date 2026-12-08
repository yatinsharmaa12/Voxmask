#!/usr/bin/env bash
set -euo pipefail
repo_dir="$(cd "$(dirname "$0")/.." && pwd)"
[[ "$(uname -s)" == Darwin ]] || { echo 'macOS required' >&2; exit 2; }
sanitizers="${1:-address,undefined}"
case "$sanitizers" in address,undefined|thread) ;; *) echo 'Use address,undefined or thread' >&2; exit 2;; esac
mkdir -p "$repo_dir/build/broker-tests"
"${CXX:-clang++}" -std=c++17 -O1 -g -Wall -Wextra -fno-omit-frame-pointer -pthread \
  "-fsanitize=$sanitizers" -DVOXMASK_HAL_BROKER_TESTING -bundle \
  "$repo_dir/native/platform/macos/hal/VoxMaskSilent.cpp" \
  -framework CoreAudio -framework CoreFoundation -framework Security -lbsm \
  -o "$repo_dir/build/broker-tests/hal-$sanitizers.bundle"
"${CXX:-clang++}" -std=c++17 -O1 -g -Wall -Wextra -fno-omit-frame-pointer -pthread \
  "-fsanitize=$sanitizers" "$repo_dir/native/platform/macos/tests/broker_hal_test.cpp" \
  -framework CoreAudio -framework CoreFoundation -lbsm \
  -o "$repo_dir/build/broker-tests/test-$sanitizers"
"$repo_dir/build/broker-tests/test-$sanitizers" "$repo_dir/build/broker-tests/hal-$sanitizers.bundle"
"${CXX:-clang++}" -std=c++17 -O1 -g -Wall -Wextra -fno-omit-frame-pointer -pthread \
  "-fsanitize=$sanitizers" "$repo_dir/native/platform/macos/tests/signed_peer_test.cpp" \
  -framework Security -framework CoreFoundation -lbsm \
  -o "$repo_dir/build/broker-tests/signed-peer-$sanitizers"
"$repo_dir/build/broker-tests/signed-peer-$sanitizers"
"${CXX:-clang++}" -std=c++17 -O1 -g -Wall -Wextra -fno-omit-frame-pointer -pthread \
  "-fsanitize=$sanitizers" "$repo_dir/native/platform/macos/tests/supervisor_test.cpp" \
  -framework Security -framework CoreFoundation -lbsm \
  -o "$repo_dir/build/broker-tests/supervisor-$sanitizers"
"$repo_dir/build/broker-tests/supervisor-$sanitizers"
