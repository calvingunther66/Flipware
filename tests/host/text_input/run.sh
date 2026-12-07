#!/bin/sh
# Host test for the GUI TextInput draw callback (roadmap 1.9, #123): long texts and every
# cursor position under AddressSanitizer and UndefinedBehaviorSanitizer. The GUI, canvas and
# input headers are replaced by the small stubs in stub/ (see test_text_input.c).
#   tests/host/text_input/run.sh
set -eu
HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
M="$R/applications/services/gui/modules"
OUT="${TMPDIR:-/tmp}/text_input_test"
${CC:-gcc} -std=gnu17 -O0 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -Wall -Wno-unused-parameter -Wno-unused-function -Wno-format -Wno-incompatible-pointer-types \
    '-D_ATTRIBUTE(x)=__attribute__(x)' \
    -I "$HERE/stub" -I "$HERE/../shim" -I "$R/furi" -I "$R/lib" -I "$R/lib/mlib" -I "$M" -I "$R" \
    "$HERE/test_text_input.c" "$R/furi/core/string.c" \
    -o "$OUT"
"$OUT"
