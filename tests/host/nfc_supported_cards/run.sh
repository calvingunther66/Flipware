#!/bin/sh
# Host test for NFC supported card persistent plugin index and bounded LRU cache.
#   tests/host/nfc_supported_cards/run.sh
set -eu
HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
OUT="${TMPDIR:-/tmp}/nfc_supported_cards_test"
${CC:-gcc} -std=gnu17 -O0 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -Wall -Wextra -Werror -Wno-format -Wno-incompatible-pointer-types \
    '-D_ATTRIBUTE(x)=__attribute__(x)' \
    -I "$HERE/stub" -I "$HERE/../shim" -I "$R/furi" -I "$R/lib" -I "$R/lib/mlib" -I "$R" \
    "$HERE/test_nfc_supported_cards.c" \
    "$R/applications/main/nfc/helpers/nfc_supported_cards.c" \
    "$R/furi/core/string.c" \
    -o "$OUT"
"$OUT"
