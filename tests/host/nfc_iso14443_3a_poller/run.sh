#!/bin/sh
# Host test for ISO 14443-3A poller cascade level and UID bounds enforcement.
#   tests/host/nfc_iso14443_3a_poller/run.sh
set -eu
HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
OUT="${TMPDIR:-/tmp}/nfc_iso14443_3a_poller_test"

${CC:-gcc} -std=gnu17 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -Wall -Wextra -Werror -Wno-format \
    -I "$HERE/stub" \
    -I "$HERE/../shim" \
    -I "$R" \
    -I "$R/furi" \
    -I "$R/lib" \
    -I "$R/lib/nfc" \
    "$HERE/test_nfc_iso14443_3a_poller.c" \
    "$R/lib/toolbox/bit_buffer.c" \
    "$R/lib/nfc/helpers/iso14443_crc.c" \
    "$R/lib/nfc/protocols/iso14443_3a/iso14443_3a_poller.c" \
    "$R/lib/nfc/protocols/iso14443_3a/iso14443_3a_poller_i.c" \
    -o "$OUT"
"$OUT"
