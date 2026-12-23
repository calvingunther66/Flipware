#!/bin/sh
# Host test for NFC emulation trace ring buffer and Proxmark3 .trace binary export.
#   tests/host/nfc_emu_trace/run.sh
set -eu
HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
OUT="${TMPDIR:-/tmp}/nfc_emu_trace_test"
"${CC:-gcc}" -std=gnu17 -O0 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -Wall -Wextra -Werror -Wno-format -Wno-incompatible-pointer-types \
    '-D_ATTRIBUTE(x)=__attribute__(x)' \
    -I "$HERE/stub" -I "$HERE/../shim" -I "$R/furi" -I "$R/lib" -I "$R/lib/mlib" -I "$R" \
    "$HERE/test_nfc_emu_trace.c" \
    "$R/applications/main/nfc/helpers/nfc_trace.c" \
    "$R/applications/main/nfc/helpers/nfc_trace_export.c" \
    "$R/furi/core/string.c" \
    -o "$OUT"
"$OUT"
