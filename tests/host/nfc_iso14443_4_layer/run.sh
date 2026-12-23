#!/bin/sh
# Host test for ISO 14443-4 frame length validation and bounded S(WTX) retries.
#   tests/host/nfc_iso14443_4_layer/run.sh
set -eu
HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
OUT="${TMPDIR:-/tmp}/nfc_iso14443_4_layer_test"

${CC:-gcc} -std=gnu17 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -Wall -Wextra -Werror -Wno-format \
    '-D_ATTRIBUTE(x)=__attribute__(x)' \
    -I "$HERE/../buffered_stream_io" \
    -I "$HERE/../nfc_iso14443_3a_poller/stub" \
    -I "$HERE/../shim" \
    -I "$R" \
    -I "$R/furi" \
    -I "$R/lib" \
    -I "$R/lib/nfc" \
    "$HERE/test_nfc_iso14443_4_layer.c" \
    "$R/lib/toolbox/bit_buffer.c" \
    "$R/lib/nfc/helpers/iso14443_crc.c" \
    "$R/lib/nfc/helpers/iso14443_4_layer.c" \
    "$R/lib/nfc/protocols/iso14443_4a/iso14443_4a_poller_i.c" \
    -o "$OUT"
"$OUT"
