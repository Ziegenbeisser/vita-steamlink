#!/bin/bash
# Builds and runs tools/test_hid_report.c on the host, with AddressSanitizer and UBSan.
set -e
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
IHS="$ROOT/third_party/ihslib"
OUT="$(mktemp -d)"
gcc -std=gnu11 -g -O1 -w -fsanitize=address,undefined -fno-omit-frame-pointer \
    -I"$IHS/src" -I"$IHS/include" -I"$IHS/protobuf" -I"$ROOT/third_party/protobuf-c" $(find "$IHS" -type d -name protobuf -printf '-I%h ') \
    "$ROOT/tools/test_hid_report.c" "$IHS/src/hid/report.c" "$IHS/src/ihs_buffer.c" "$IHS/src/ihs_arraylist.c" \
    $(find "$IHS/src" -name 'crc32.c') $(find "$IHS" -name 'hiddevices.pb-c.c' | head -1) \
    $(find "$ROOT/third_party/protobuf-c" -name 'protobuf-c.c' | head -1) \
    -o "$OUT/test"
ASAN_OPTIONS=detect_leaks=0 "$OUT/test"
