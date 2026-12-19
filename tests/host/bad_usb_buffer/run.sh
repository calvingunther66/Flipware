#!/bin/sh
# Host test for BadUSB 512-byte read buffer and short-read EOF gating.
#   tests/host/bad_usb_buffer/run.sh
set -eu
HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
OUT="${TMPDIR:-/tmp}/bad_usb_buffer_test"
${CC:-gcc} -std=gnu17 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -Wall -Wextra -Werror -Wno-format \
    '-D_ATTRIBUTE(x)=__attribute__(x)' \
    '-DM_ASSERT(x)=((void)0)' \
    "-DFW_ROOT=\"$R\"" \
    -I "$HERE" \
    -I "$HERE/../shim" \
    -I "$R" \
    -I "$R/furi" \
    -I "$R/lib" \
    -I "$R/lib/mlib" \
    -I "$R/applications/main/bad_usb/helpers" \
    "$HERE/test_bad_usb_buffer.c" \
    "$R/applications/main/bad_usb/helpers/ducky_script_commands.c" \
    "$R/applications/main/bad_usb/helpers/ducky_script_keycodes.c" \
    "$R/furi/core/string.c" \
    "$R/lib/toolbox/strint.c" \
    -o "$OUT"
"$OUT"
