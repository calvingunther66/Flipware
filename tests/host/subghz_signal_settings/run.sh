#!/bin/sh
# Host test for Sub-GHz Read Config manual frequency entry and Signal Settings
# Frequency/Modulation/Button editing (subghz_scene_receiver_config.c and
# subghz_scene_signal_settings.c) with real FlipperFormat file I/O under ASan + UBSan.
#   tests/host/subghz_signal_settings/run.sh
set -eu
HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
WORK="$(mktemp -d "${TMPDIR:-/tmp}/subghz_signal_settings.XXXXXX")"
trap 'rm -rf "$WORK"' EXIT
OUT="$WORK/subghz_signal_settings_test"

# Stage scenes with stub subghz_i.h so relative #include "../subghz_i.h" resolves to host stub.
mkdir -p "$WORK/scenes"
cp "$R/applications/main/subghz/scenes/subghz_scene_receiver_config.c" "$WORK/scenes/"
cp "$R/applications/main/subghz/scenes/subghz_scene_signal_settings.c" "$WORK/scenes/"
cp "$R/applications/main/subghz/scenes/subghz_scene_saved_menu.c" "$WORK/scenes/"
ln -s "$HERE/stub/subghz_i.h" "$WORK/subghz_i.h"
ln -s "$R/applications/main/subghz/helpers" "$WORK/helpers"

"${CC:-gcc}" -std=gnu17 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -Wall -Wextra -Werror -Wno-format \
    '-D_ATTRIBUTE(x)=__attribute__(x)' \
    '-DM_ASSERT(x)=((void)0)' \
    -I "$HERE/stub" \
    -I "$R/tests/host/infrared_remote" \
    -I "$R/tests/host/shim" \
    -I "$R/furi" \
    -I "$R/lib" \
    -I "$R/lib/mlib" \
    -I "$R" \
    "$WORK/scenes/subghz_scene_receiver_config.c" \
    "$WORK/scenes/subghz_scene_signal_settings.c" \
    "$WORK/scenes/subghz_scene_saved_menu.c" \
    "$HERE/test_subghz_signal_settings.c" \
    "$R/furi/core/string.c" \
    "$R/lib/toolbox/hex.c" \
    "$R/lib/toolbox/strint.c" \
    "$R/lib/toolbox/value_index.c" \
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
