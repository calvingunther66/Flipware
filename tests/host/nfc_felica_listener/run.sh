#!/bin/sh
# Host test for FeliCa listener frame length validation and protocol handling.
#   tests/host/nfc_felica_listener/run.sh
set -eu
HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
OUT="${TMPDIR:-/tmp}/nfc_felica_listener_test"

${CC:-gcc} -std=gnu17 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -Wall -Wextra -Werror -Wno-format \
    -I "$HERE/stub" \
    -I "$HERE/../shim" \
    -I "$R" \
    -I "$R/furi" \
    -I "$R/lib" \
    -I "$R/lib/toolbox" \
    -I "$R/lib/nfc" \
    "$HERE/test_nfc_felica_listener.c" \
    "$R/lib/toolbox/bit_buffer.c" \
    "$R/lib/nfc/helpers/felica_crc.c" \
    "$R/lib/nfc/protocols/felica/felica_listener.c" \
    "$R/lib/nfc/protocols/felica/felica_listener_i.c" \
    -o "$OUT"
"$OUT"
