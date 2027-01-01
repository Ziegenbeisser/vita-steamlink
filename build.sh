#!/bin/bash
# Builds VitaSteamLink.vpk. Run from Linux/WSL with VitaSDK installed.
set -e

export VITASDK="${VITASDK:-$HOME/vitasdk}"
export PATH="$VITASDK/bin:$HOME/.local/bin:$PATH"

SOURCE_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
# Building on the Linux filesystem is much faster than on a mounted Windows drive
BUILD_DIR="${BUILD_DIR:-$HOME/.cache/vita-steamlink-build}"

cmake -S "$SOURCE_DIR" -B "$BUILD_DIR" -DCMAKE_BUILD_TYPE=Release
cmake --build "$BUILD_DIR" -j"$(nproc)"
cp "$BUILD_DIR/VitaSteamLink.vpk" "$SOURCE_DIR/VitaSteamLink.vpk"

# Keep the unstripped ELF of every build: a crash dump can only be symbolized against the
# exact build that crashed (tools/parse_core.py). The newest ten are kept.
mkdir -p "$SOURCE_DIR/builds"
cp "$BUILD_DIR/vita_steamlink" "$SOURCE_DIR/builds/vita_steamlink-$(date +%Y%m%d-%H%M%S).elf"
ls -t "$SOURCE_DIR/builds"/*.elf | tail -n +11 | xargs -r rm -f
echo "Built $SOURCE_DIR/VitaSteamLink.vpk"
