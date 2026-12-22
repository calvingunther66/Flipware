#!/bin/sh
# Host test for shared LF RFID PSK codec helpers (lib/lfrfid/tools/psk_codec.c)
# and all five PSK protocols (Idteck, Indala26, Indala224, Keri, Nexwatch).
#   tests/host/lfrfid_psk_codec/run.sh
set -eu
HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
P="$R/lib/lfrfid/protocols"
OUT="${TMPDIR:-/tmp}/lfrfid_psk_codec_test"
${CC:-gcc} -std=gnu17 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -fno-sanitize=alignment \
    -Wall -Wextra -Werror -Wno-unused-parameter -Wno-format -Wno-incompatible-pointer-types \
    '-D_ATTRIBUTE(x)=__attribute__(x)' \
    -I "$HERE/../shim" -I "$R/furi" -I "$R/lib" -I "$R/lib/mlib" -I "$R" \
    "$HERE/test_psk_codec.c" \
    "$R/lib/lfrfid/tools/psk_codec.c" \
    "$R/lib/bit_lib/bit_lib.c" "$R/furi/core/string.c" \
    "$P/protocol_idteck.c" \
    "$P/protocol_indala26.c" \
    "$P/protocol_indala224.c" \
    "$P/protocol_keri.c" \
    "$P/protocol_nexwatch.c" \
    -o "$OUT"
"$OUT"
