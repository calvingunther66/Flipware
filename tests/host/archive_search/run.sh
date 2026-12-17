#!/bin/sh
# Host test for Archive search display redraw throttling and consolidated
# final commit in archive_scene_search.c.
#   tests/host/archive_search/run.sh
set -eu
HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
OUT="${TMPDIR:-/tmp}/archive_search_test"
${CC:-gcc} -std=gnu17 -D_GNU_SOURCE -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -Wall -Wextra -Werror -Wno-unused-function -Wno-unused-const-variable \
    -Wno-incompatible-pointer-types \
    '-D_ATTRIBUTE(x)=__attribute__(x)' \
    -I "$HERE/stubs" -I "$HERE/../archive_favorites/stubs" -I "$HERE/../shim" \
    -I "$R/furi" -I "$R/lib" -I "$R/lib/mlib" \
    -I "$R/applications/main" \
    "$HERE/test_archive_search.c" \
    "$R/applications/main/archive/scenes/archive_scene_search.c" \
    "$R/furi/core/string.c" \
    -o "$OUT"
"$OUT"
