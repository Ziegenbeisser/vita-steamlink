#!/bin/bash
# Runs all host-side tests of the patched streaming library.
T="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
D="$(mktemp -d)"
bash "$T/test_window.sh" > "$D/window" 2>&1 & W=$!
bash "$T/test_hid_report.sh" > "$D/hid_report" 2>&1 & H=$!
bash "$T/test_retransmission.sh" address > "$D/retransmission" 2>&1 & R=$!
wait $W; W=$?; wait $H; H=$?; wait $R; R=$?
LINES_SHOWN=24 bash "$T/test_retransmission.sh" thread > "$D/retransmission_threads" 2>&1; S=$?
for f in "$D"/*; do echo "== $(basename "$f")"; tail -14 "$f"; done
echo "exit codes: window $W, hid report $H, retransmission $R, with thread checks $S"
[ $((W + H + R + S)) = 0 ]
