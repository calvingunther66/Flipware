#!/bin/sh
# Host test for FeliCa poller polling, read, and write response frame validation.
#   tests/host/nfc_felica_poller/run.sh
set -eu
HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
OUT="${TMPDIR:-/tmp}/nfc_felica_poller_test"

${CC:-gcc} -std=gnu17 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -Wall -Wextra -Werror -Wno-format \
    -I "$HERE/stub" \
    -I "$HERE/../shim" \
    -I "$R" \
    -I "$R/furi" \
    -I "$R/lib" \
    -I "$R/lib/toolbox" \
    -I "$R/lib/nfc" \
    "$HERE/test_nfc_felica_poller.c" \
    "$R/lib/toolbox/bit_buffer.c" \
    "$R/lib/nfc/helpers/felica_crc.c" \
    "$R/lib/nfc/protocols/felica/felica_poller_i.c" \
    -o "$OUT"
"$OUT"
