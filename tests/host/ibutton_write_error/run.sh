#!/bin/sh
# Host test for up-front iButton write rejection, write scene error rendering
# and red LED cleanup, and CLI write error formatting.
#   tests/host/ibutton_write_error/run.sh
set -eu
HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
OUT="${TMPDIR:-/tmp}/ibutton_write_error_test"
${CC:-gcc} -std=gnu17 -D_GNU_SOURCE -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -Wall -Wextra -Werror -Wno-unused-function -Wno-unused-const-variable \
    -Wno-incompatible-pointer-types \
    '-D_ATTRIBUTE(x)=__attribute__(x)' \
    -I "$HERE/stubs" -I "$HERE/../shim" \
    -I "$R/furi" -I "$R/lib" -I "$R/lib/mlib" \
    -I "$R/applications/main" \
    "$HERE/test_ibutton_write_error.c" \
    "$R/lib/ibutton/ibutton_worker.c" \
    "$R/lib/ibutton/ibutton_key.c" \
    "$R/lib/one_wire/maxim_crc.c" \
    "$R/applications/main/ibutton/scenes/ibutton_scene_write.c" \
    "$R/applications/main/ibutton/ibutton_cli.c" \
    "$R/furi/core/string.c" \
    -o "$OUT"
"$OUT"
