#!/bin/sh
# Host ASan/UBSan regression tests for Opal, Myki, ITSO, SmartRider, and SLIX NDEF parsers.
#   tests/host/nfc_supported_card_parsers/run.sh
set -eu
HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
OUT="${TMPDIR:-/tmp}/nfc_supported_card_parsers_test"
${CC:-gcc} -std=gnu17 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -Wall -Wextra -Werror -Wno-format -Wno-incompatible-pointer-types \
    '-D_ATTRIBUTE(x)=__attribute__(x)' \
    -DNDEF_PROTO=NDEF_PROTO_SLIX \
    -I "$HERE/stub" \
    -I "$HERE/../shim" \
    -I "$R/furi" \
    -I "$R/lib" \
    -I "$R/lib/bit_lib" \
    -I "$R/lib/datetime" \
    -I "$R/lib/mlib" \
    -I "$R" \
    "$HERE/test_nfc_supported_card_parsers.c" \
    "$R/applications/main/nfc/plugins/supported_cards/opal.c" \
    "$R/applications/main/nfc/plugins/supported_cards/myki.c" \
    "$R/applications/main/nfc/plugins/supported_cards/itso.c" \
    "$R/applications/main/nfc/plugins/supported_cards/smartrider.c" \
    "$R/applications/main/nfc/plugins/supported_cards/ndef.c" \
    "$R/furi/core/string.c" \
    "$R/lib/bit_lib/bit_lib.c" \
    "$R/lib/datetime/datetime.c" \
    "$R/lib/toolbox/pretty_format.c" \
    "$R/lib/toolbox/simple_array.c" \
    "$R/lib/toolbox/strint.c" \
    -o "$OUT"
"$OUT" "$@"
