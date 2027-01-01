#!/bin/bash
# Builds and runs tools/test_window.c on the host, with AddressSanitizer and UBSan.
set -e
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
IHS="$ROOT/third_party/ihslib"
OUT="$(mktemp -d)"
gcc -std=gnu11 -g -O1 -Wall -Wextra -fsanitize=address,undefined -fno-omit-frame-pointer \
    -I"$IHS/src" -I"$IHS/include" -I"$ROOT/third_party/protobuf-c" \
    "$ROOT/tools/test_window.c" "$IHS/src/session/window.c" "$IHS/src/ihs_buffer.c" \
    -o "$OUT/test_window"
"$OUT/test_window"
