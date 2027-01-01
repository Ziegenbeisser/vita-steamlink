#!/bin/bash
# Compiles the simulator into the work directory given as argument. Needs gcc and VitaSDK's headers.
set -e
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
SDK="${VITASDK:-$HOME/vitasdk}/arm-vita-eabi/include"
WORK="$1"
# No check of shifts: the SDK's RGBA8() macro shifts into the sign bit.
# Only the SDK's own headers: the directory also holds a C library for the Vita
mkdir -p "$WORK/include" "$WORK/out"
for h in psp2 psp2common vitasdk vita2d.h; do [ ! -e "$SDK/$h" ] || ln -sfn "$SDK/$h" "$WORK/include/$h"; done
SOURCES=()
for f in settings config input actions ui screens; do SOURCES+=("$ROOT/src/$f.c"); done
gcc -std=gnu11 -g -O1 -Wall -Wextra -Wno-unknown-pragmas -fsanitize=address,undefined -fno-sanitize=shift -fno-omit-frame-pointer \
    -I"$ROOT/src" -I"$ROOT/third_party/ihslib/include" -isystem "$WORK/include" \
    "$ROOT/tools/simulator/script.c" "$ROOT/tools/simulator/fakes.c" "${SOURCES[@]}" -o "$WORK/simulator" -lm -lpthread
