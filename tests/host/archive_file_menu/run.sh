#!/bin/sh
# Host test for archive_show_file_menu running archive_is_favorite outside
# the ArchiveBrowserViewModel mutex.
#   tests/host/archive_file_menu/run.sh
set -eu
HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
OUT="${TMPDIR:-/tmp}/archive_file_menu_test"
${CC:-gcc} -std=gnu17 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    --param asan-globals=0 \
    -ffunction-sections -fdata-sections -Wl,--gc-sections \
    -Wall -Wextra -Werror -Wno-unused-function -Wno-unused-const-variable \
    -Wno-unused-parameter -Wno-format -Wno-incompatible-pointer-types -Wno-type-limits \
    '-D_ATTRIBUTE(x)=__attribute__(x)' \
    -I "$HERE/stubs" -I "$HERE/../archive_favorites/stubs" -I "$HERE/../shim" \
    -I "$R/furi" -I "$R/lib" -I "$R/lib/mlib" \
    -I "$R/applications/main" \
    "$HERE/test_archive_file_menu.c" \
    "$R/applications/main/archive/helpers/archive_browser.c" \
    "$R/furi/core/string.c" \
    -o "$OUT"
"$OUT"
