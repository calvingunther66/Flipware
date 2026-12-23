#!/bin/sh
# Host test for shared LF RFID Manchester decoder helpers
# (lib/lfrfid/tools/lfrfid_manchester_helper.c) and all seven Manchester protocols
# (Viking, Noralsy, Gallagher, Securakey, EM4100/16/32/64, Electra, InstaFob).
#   tests/host/lfrfid_manchester_helper/run.sh
set -eu
HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
P="$R/lib/lfrfid/protocols"
OUT="${TMPDIR:-/tmp}/lfrfid_manchester_helper_test"
${CC:-gcc} -std=gnu17 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -fno-sanitize=alignment \
    -Wall -Wextra -Werror -Wno-unused-parameter -Wno-unused-function -Wno-format -Wno-incompatible-pointer-types \
    '-D_ATTRIBUTE(x)=__attribute__(x)' \
    -I "$HERE/../shim" -I "$R/furi" -I "$R/lib" -I "$R/lib/mlib" -I "$R" \
    "$HERE/test_manchester_helper.c" \
    "$R/lib/lfrfid/tools/lfrfid_manchester_helper.c" \
    "$R/lib/toolbox/manchester_decoder.c" \
    "$R/lib/toolbox/pulse_protocols/pulse_glue.c" \
    "$R/lib/bit_lib/bit_lib.c" "$R/furi/core/string.c" \
    "$P/protocol_viking.c" \
    "$P/protocol_noralsy.c" \
    "$P/protocol_gallagher.c" \
    "$P/protocol_securakey.c" \
    "$P/protocol_em4100.c" \
    "$P/protocol_electra.c" \
    "$P/protocol_insta_fob.c" \
    -o "$OUT"
"$OUT"
