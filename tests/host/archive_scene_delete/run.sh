#!/bin/sh
# Host regression test for Archive delete confirmation prompt sizing,
# formatting, and null-file guards in archive_scene_delete.c.
#   tests/host/archive_scene_delete/run.sh
set -eu
HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
OUT="${TMPDIR:-/tmp}/archive_scene_delete_test"
"${CC:-gcc}" -std=gnu17 -D_GNU_SOURCE -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -Wall -Wextra -Werror -Wno-unused-function -Wno-unused-const-variable \
    -Wno-incompatible-pointer-types \
    '-D_ATTRIBUTE(x)=__attribute__(x)' \
    -I "$HERE/stubs" -I "$HERE/../archive_search/stubs" -I "$HERE/../archive_favorites/stubs" -I "$HERE/../shim" \
    -I "$R/furi" -I "$R/lib" -I "$R/lib/mlib" \
    -I "$R/applications/main" \
    "$HERE/test_archive_scene_delete.c" \
    "$R/applications/main/archive/scenes/archive_scene_delete.c" \
    "$R/lib/toolbox/path.c" \
    "$R/furi/core/string.c" \
    -o "$OUT"
"$OUT"
