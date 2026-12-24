#!/bin/sh
# Host ASan/UBSan test for custom preset validation in lib/subghz/subghz_setting.c.
#   tests/host/subghz_custom_preset/run.sh
set -eu
HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
WORK="$(mktemp -d "${TMPDIR:-/tmp}/subghz_custom_preset.XXXXXX")"
trap 'rm -rf "$WORK"' EXIT
OUT="$WORK/subghz_custom_preset_test"

"${CC:-gcc}" -std=gnu17 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -Wall -Wextra -Werror -Wno-format -Wno-unused-variable \
    '-D_ATTRIBUTE(x)=__attribute__(x)' \
    '-DM_ASSERT(x)=((void)0)' \
    -I "$HERE/stub" \
    -I "$R/tests/host/infrared_remote" \
    -I "$R/tests/host/shim" \
    -I "$R/furi" \
    -I "$R/lib" \
    -I "$R/lib/mlib" \
    -I "$R" \
    "$R/lib/subghz/subghz_setting.c" \
    "$HERE/test_subghz_custom_preset.c" \
    "$R/furi/core/string.c" \
    "$R/lib/toolbox/hex.c" \
    "$R/lib/toolbox/strint.c" \
    "$R/lib/toolbox/stream/stream.c" \
    "$R/lib/toolbox/stream/string_stream.c" \
    "$R/lib/toolbox/stream/file_stream.c" \
    "$R/lib/toolbox/stream/buffered_file_stream.c" \
    "$R/lib/toolbox/stream/stream_cache.c" \
    "$R/lib/flipper_format/flipper_format.c" \
    "$R/lib/flipper_format/flipper_format_stream.c" \
    -lm \
    -o "$OUT"

"$OUT" "$WORK"
