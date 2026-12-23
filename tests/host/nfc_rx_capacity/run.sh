#!/bin/sh
# Host test for BitBuffer custom-parity capacity checks and NFC poller RX bounds.
#   tests/host/nfc_rx_capacity/run.sh
set -eu
HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
OUT="${TMPDIR:-/tmp}/nfc_rx_capacity_test"

"${CC:-gcc}" -std=gnu17 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -Wall -Wextra -Werror -Wno-format \
    -I "$HERE/stub" \
    -I "$HERE/../shim" \
    -I "$R/targets/furi_hal_include" \
    -I "$R/lib" \
    -I "$R/lib/nfc" \
    "$HERE/test_nfc_rx_capacity.c" \
    "$R/lib/toolbox/bit_buffer.c" \
    "$R/lib/nfc/nfc.c" \
    -o "$OUT"
"$OUT"
