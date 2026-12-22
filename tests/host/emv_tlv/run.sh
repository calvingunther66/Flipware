#!/bin/sh
# Host ASan/UBSan regression tests for the EMV TLV parser and poller helpers.
#   tests/host/emv_tlv/run.sh
set -eu
HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
OUT="${TMPDIR:-/tmp}/emv_tlv_test"
${CC:-gcc} -std=gnu17 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -Wall -Wextra -Werror -Wno-unused-parameter \
    -I "$HERE" \
    -I "$HERE/../shim" \
    -I "$R" \
    -I "$R/furi" \
    -I "$R/lib" \
    -I "$R/lib/bit_lib" \
    -I "$R/lib/nfc" \
    "$HERE/test_emv_tlv.c" \
    "$R/lib/nfc/protocols/emv/emv_poller_i.c" \
    "$R/lib/toolbox/bit_buffer.c" \
    "$R/lib/bit_lib/bit_lib.c" \
    -o "$OUT"
"$OUT" "$@"
