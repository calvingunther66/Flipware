#!/bin/sh
# Host test for passive MFKey32 logger initialization, nonce pairing, and emulate exit teardown.
#   tests/host/nfc_mfkey32_emulate/run.sh
set -eu
HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
OUT="${TMPDIR:-/tmp}/nfc_mfkey32_emulate_test"
${CC:-gcc} -std=gnu17 -O0 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -Wall -Wextra -Werror -Wno-format -Wno-incompatible-pointer-types \
    '-D_ATTRIBUTE(x)=__attribute__(x)' \
    -I "$HERE/stub" -I "$HERE/../shim" -I "$R/furi" -I "$R/lib" -I "$R/lib/mlib" -I "$R" \
    "$HERE/test_nfc_mfkey32_emulate.c" \
    "$R/applications/main/nfc/helpers/mfkey32_logger.c" \
    "$R/lib/bit_lib/bit_lib.c" \
    "$R/furi/core/string.c" \
    -o "$OUT"
"$OUT"
