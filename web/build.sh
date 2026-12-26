#!/usr/bin/env bash
# Builds the web version in web/dist. It needs clang and lld, not XC8.
#   web/build.sh [firmware.hex]
set -euo pipefail

hex="$(realpath "${1:-"$(dirname "${BASH_SOURCE[0]}")/../main.hex"}")"
cd "$(dirname "${BASH_SOURCE[0]}")"

mkdir -p dist
rm -rf dist/*
cp -r site/. dist
cp "$hex" dist/main.hex
clang --target=wasm32 -mbulk-memory -std=gnu99 -O3 -Wall -Wextra -ffreestanding -nostdlib \
    -Wl,--no-entry -Wl,--strip-all -o dist/pic.wasm pic.c
echo "Site: $PWD/dist"
