#!/bin/sh
# Host test for characters typed over RPC into the GUI NumberInput (roadmap 3.4, #53), with
# AddressSanitizer and UndefinedBehaviorSanitizer. Shares the GUI stubs of ../text_input.
#   tests/host/number_input/run.sh
set -eu
HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
M="$R/applications/services/gui/modules"
OUT="${TMPDIR:-/tmp}/number_input_test"
${CC:-gcc} -std=gnu17 -O0 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -Wall -Wno-unused-parameter -Wno-unused-function -Wno-format -Wno-incompatible-pointer-types \
    '-D_ATTRIBUTE(x)=__attribute__(x)' \
    -I "$HERE/stub" -I "$HERE/../text_input/stub" -I "$HERE/../shim" -I "$R/furi" -I "$R/lib" -I "$R/lib/mlib" -I "$M" -I "$R" \
    "$HERE/test_number_input.c" "$R/furi/core/string.c" "$R/lib/toolbox/strint.c" \
    -o "$OUT"
"$OUT"
