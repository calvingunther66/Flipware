#!/bin/sh
# Host ASan/UBSan regression test for PPK transit card parsing (dual-ticket free/leak check).
#   tests/host/nfc_ppk_parse/run.sh
set -eu
HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
OUT="${TMPDIR:-/tmp}/nfc_ppk_parse_test"
"${CC:-gcc}" -std=gnu17 -O0 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -Wall -Wextra -Werror -Wno-format -Wno-incompatible-pointer-types \
    '-D_ATTRIBUTE(x)=__attribute__(x)' \
    -I "$HERE/stub" \
    -I "$HERE/../shim" \
    -I "$R/furi" \
    -I "$R/lib" \
    -I "$R/lib/bit_lib" \
    -I "$R/lib/datetime" \
    -I "$R/lib/mlib" \
    -I "$R" \
    "$HERE/test_nfc_ppk_parse.c" \
    "$R/applications/main/nfc/api/ppk/ppk_util.c" \
    "$R/applications/main/nfc/plugins/supported_cards/sevppk_tk.c" \
    "$R/applications/main/nfc/plugins/supported_cards/szppk_so.c" \
    "$R/applications/main/nfc/plugins/supported_cards/sk_tk.c" \
    "$R/furi/core/string.c" \
    "$R/lib/bit_lib/bit_lib.c" \
    "$R/lib/datetime/datetime.c" \
    -o "$OUT"
ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 "$OUT"
