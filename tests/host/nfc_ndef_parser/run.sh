#!/bin/sh
# Host ASan/UBSan regression tests for the NDEF supported-card parser.
#   tests/host/nfc_ndef_parser/run.sh
set -eu
HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
OUT="${TMPDIR:-/tmp}/nfc_ndef_parser_test"
${CC:-gcc} -std=gnu17 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -Wall -Wextra -Werror -Wno-format -Wno-incompatible-pointer-types \
    '-D_ATTRIBUTE(x)=__attribute__(x)' \
    -DNDEF_PROTO=NDEF_PROTO_UL \
    -I "$HERE/stub" \
    -I "$HERE/../shim" \
    -I "$R/furi" \
    -I "$R/lib" \
    -I "$R/lib/bit_lib" \
    -I "$R/lib/mlib" \
    -I "$R" \
    "$HERE/test_nfc_ndef_parser.c" \
    "$R/applications/main/nfc/plugins/supported_cards/ndef.c" \
    "$R/furi/core/string.c" \
    "$R/lib/bit_lib/bit_lib.c" \
    "$R/lib/toolbox/pretty_format.c" \
    -o "$OUT"
"$OUT" "$@"
