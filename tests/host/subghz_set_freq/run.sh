#!/bin/sh
# Host test for Sub-GHz Add Manually protocol deduplication, unified SetFreq
# scene (frequency/preset pickers, custom kHz NumberInput + error Popup retry,
# lazy view release, Basic/Advanced routing), and custom preset lookup under
# ASan + UBSan.
#   tests/host/subghz_set_freq/run.sh
set -eu
HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
WORK="$(mktemp -d "${TMPDIR:-/tmp}/subghz_set_freq.XXXXXX")"
trap 'rm -rf "$WORK"' EXIT
OUT="$WORK/subghz_set_freq_test"

# Stage scenes & helpers with stub subghz_i.h so relative #include "../subghz_i.h" resolves to host stub.
mkdir -p "$WORK/scenes" "$WORK/helpers"
cp "$R/applications/main/subghz/scenes/subghz_scene_set_type.c" "$WORK/scenes/"
ln -s "$R/applications/main/subghz/scenes/subghz_scene_set_type.h" "$WORK/scenes/"
cp "$R/applications/main/subghz/scenes/subghz_scene_set_freq.c" "$WORK/scenes/"
ln -s "$R/applications/main/subghz/scenes/subghz_scene_start.h" "$WORK/scenes/"
ln -s "$R/applications/main/subghz/helpers/subghz_gen_info.c" "$WORK/helpers/"
ln -s "$R/applications/main/subghz/helpers/subghz_gen_info.h" "$WORK/helpers/"
ln -s "$R/applications/main/subghz/helpers/subghz_custom_event.h" "$WORK/helpers/"
ln -s "$R/applications/main/subghz/helpers/subghz_types.h" "$WORK/helpers/"
ln -s "$R/applications/main/subghz/helpers/subghz_txrx_create_protocol_key.h" "$WORK/helpers/"
ln -s "$HERE/stub/subghz_txrx.h" "$WORK/helpers/subghz_txrx.h"
ln -s "$HERE/stub/subghz_i.h" "$WORK/subghz_i.h"

"${CC:-gcc}" -std=gnu17 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -Wall -Wextra -Werror -Wno-format \
    '-D_ATTRIBUTE(x)=__attribute__(x)' \
    '-DM_ASSERT(x)=((void)0)' \
    -DSUBGHZ_ADD_MANUALLY \
    -I "$HERE/stub" \
    -I "$R/tests/host/infrared_remote" \
    -I "$R/tests/host/shim" \
    -I "$R/furi" \
    -I "$R/lib" \
    -isystem "$R/lib/mlib" \
    -I "$R" \
    "$WORK/scenes/subghz_scene_set_type.c" \
    "$WORK/scenes/subghz_scene_set_freq.c" \
    "$WORK/helpers/subghz_gen_info.c" \
    "$HERE/test_subghz_set_freq.c" \
    "$R/lib/subghz/blocks/math.c" \
    "$R/furi/core/string.c" \
    -o "$OUT"

"$OUT"
