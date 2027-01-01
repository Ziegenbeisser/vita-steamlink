#!/bin/bash
# Builds and runs tools/test_retransmission.c on the host.
# Sanitizer: address (default) or thread, as the first argument.
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
IHS="$ROOT/third_party/ihslib"
OUT="$(mktemp -d)"
gcc -std=gnu11 -g -O1 -w -fsanitize="${1:-address}" -fno-omit-frame-pointer \
    -I"$IHS/src" -I"$IHS/include" -I"$ROOT/third_party/protobuf-c" $(find "$IHS" -type d -name protobuf -printf '-I%h ') \
    "$ROOT/tools/test_retransmission.c" "$IHS/src/session/retransmission.c" "$IHS/src/ihs_timer.c" \
    "$IHS/src/ihs_queue.c" "$IHS/src/ihs_buffer.c" -lpthread -o "$OUT/test" || exit 1
# Without address randomization: ThreadSanitizer fails to start with it on some kernels
timeout 60 setarch "$(uname -m)" -R "$OUT/test" 2>&1 | grep -vE '^ +#[6-9]|^ +#[1-9][0-9]|0x[0-9a-f]+: ' | head -${LINES_SHOWN:-34}
exit ${PIPESTATUS[0]}
