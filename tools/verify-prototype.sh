#!/usr/bin/env bash
# Offline checks only: never opens a microphone, installs a driver, or restarts audio.
set -euo pipefail
repo_dir="$(cd "$(dirname "$0")/.." && pwd)"
cd "$repo_dir"
mkdir -p build/go-cache build/go-mod-cache bin
export GOCACHE="${GOCACHE:-$repo_dir/build/go-cache}"
export GOMODCACHE="${GOMODCACHE:-$repo_dir/build/go-mod-cache}"
export GOTOOLCHAIN=local
export GOPROXY=off
export GOSUMDB=off
go test ./...
go test -race ./...
go vet ./...
python3 -m unittest discover -s tools/tests -p 'test_*.py'
go build -o bin/voxmask-audio ./cmd/voxmask-audio
bin/voxmask-audio buffer-check
bash tools/test-native.sh address,undefined
bash tools/test-native.sh thread
if [[ "$(uname -s)" == Darwin ]]; then
  bash tools/test-macos-transport.sh address,undefined
  bash tools/test-macos-transport.sh thread
  bash tools/test-macos-broker.sh address,undefined
  bash tools/test-macos-broker.sh thread
  bash tools/build-macos-broker.sh
  bash tools/test-macos-hal.sh address,undefined
  bash tools/test-macos-hal.sh thread
  bash tools/build-macos-hal.sh
  if nm -gU build/macos/VoxMaskSilent.driver/Contents/MacOS/VoxMaskSilent | grep -q VoxMaskTest; then
    echo 'Production bundle contains test injection symbols' >&2
    exit 1
  fi
fi
echo 'Prototype verification passed. Hardware and production release gates remain.'
