#!/bin/sh
# Host test for NFC poller RX BitBuffer capacity guards in lib/nfc/nfc.c.
#   tests/host/nfc_poller_rx_bounds/run.sh
set -eu
HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
OUT="${TMPDIR:-/tmp}/nfc_poller_rx_bounds_test"

"${CC:-gcc}" -std=gnu17 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -Wall -Wextra -Werror \
    -I "$HERE/stub" \
    -I "$HERE/../shim" \
    -I "$R/lib" \
    -I "$R/targets/furi_hal_include" \
    "$HERE/test_nfc_poller_rx_bounds.c" \
    "$R/lib/nfc/nfc.c" \
    "$R/lib/toolbox/bit_buffer.c" \
    -o "$OUT"
"$OUT"
