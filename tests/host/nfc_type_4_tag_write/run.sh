#!/bin/sh
# Host test for Type 4 Tag listener NLEN header clamping, length validation, and write-lock checks.
#   tests/host/nfc_type_4_tag_write/run.sh
set -eu
HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
OUT="${TMPDIR:-/tmp}/nfc_type_4_tag_write_test"
${CC:-gcc} -std=gnu17 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -Wall -Wextra -Werror -Wno-format \
    '-D_ATTRIBUTE(x)=__attribute__(x)' \
    '-DM_ASSERT(x)=((void)0)' \
    -I "$HERE/../buffered_stream_io" -I "$HERE/../shim" -I "$R" -I "$R/furi" -I "$R/lib" \
    -I "$R/lib/mlib" -I "$R/lib/bit_lib" -I "$R/lib/flipper_format" -I "$R/lib/nfc" \
    "$HERE/test_nfc_type_4_tag_write.c" \
    "$R/furi/core/string.c" \
    "$R/lib/bit_lib/bit_lib.c" \
    "$R/lib/toolbox/simple_array.c" \
    "$R/lib/toolbox/bit_buffer.c" \
    "$R/lib/nfc/protocols/type_4_tag/type_4_tag_i.c" \
    "$R/lib/nfc/protocols/type_4_tag/type_4_tag_listener_i.c" \
    -o "$OUT"
"$OUT" "$@"
