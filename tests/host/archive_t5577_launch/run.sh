#!/bin/sh
# Host tests for Archive .t5577 file classification/tab filter and LF RFID
# T5577 direct-launch scene navigation.
#   tests/host/archive_t5577_launch/run.sh
set -eu
HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"

OUT_ARCHIVE="${TMPDIR:-/tmp}/archive_t5577_test"
${CC:-gcc} -std=gnu17 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    --param asan-globals=0 \
    -ffunction-sections -fdata-sections -Wl,--gc-sections \
    -Wall -Wextra -Werror -Wno-unused-function -Wno-unused-const-variable \
    -Wno-unused-parameter -Wno-format -Wno-incompatible-pointer-types -Wno-type-limits \
    '-D_ATTRIBUTE(x)=__attribute__(x)' \
    -I "$HERE/stubs" -I "$HERE/../archive_file_menu/stubs" -I "$HERE/../archive_favorites/stubs" -I "$HERE/../shim" \
    -I "$R/furi" -I "$R/lib" -I "$R/lib/mlib" \
    -I "$R/applications/main" \
    "$HERE/test_archive_t5577.c" \
    "$R/applications/main/archive/helpers/archive_files.c" \
    "$R/furi/core/string.c" \
    -o "$OUT_ARCHIVE"
"$OUT_ARCHIVE"

OUT_SCENES="${TMPDIR:-/tmp}/t5577_scenes_test"
STAGE_DIR="$(mktemp -d "${TMPDIR:-/tmp}/t5577_scenes_XXXXXX")"
trap 'rm -rf "$STAGE_DIR"' EXIT
mkdir -p "$STAGE_DIR/scenes"
cp "$HERE/stubs/lfrfid_i.h" "$STAGE_DIR/lfrfid_i.h"
cp "$R/applications/main/lfrfid/scenes/lfrfid_scene_t5577_dump_view.c" \
   "$R/applications/main/lfrfid/scenes/lfrfid_scene_t5577_dump_mode.c" \
   "$R/applications/main/lfrfid/scenes/lfrfid_scene_t5577_write_confirm.c" \
   "$STAGE_DIR/scenes/"
${CC:-gcc} -std=gnu17 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -Wall -Wextra -Werror -Wno-unused-function -Wno-unused-parameter -Wno-unused-variable \
    '-D_ATTRIBUTE(x)=__attribute__(x)' \
    '-DM_ASSERT(x)=((void)0)' \
    -I "$STAGE_DIR" -I "$HERE/../shim" \
    -I "$R/furi" -I "$R/lib" -I "$R/lib/mlib" \
    -I "$R/applications/services" \
    "$HERE/test_t5577_scenes.c" \
    "$R/applications/services/gui/scene_manager.c" \
    "$STAGE_DIR/scenes/lfrfid_scene_t5577_dump_view.c" \
    "$STAGE_DIR/scenes/lfrfid_scene_t5577_dump_mode.c" \
    "$STAGE_DIR/scenes/lfrfid_scene_t5577_write_confirm.c" \
    "$R/furi/core/string.c" \
    -o "$OUT_SCENES"
"$OUT_SCENES"
