#!/bin/sh
# Host test for DirWalk bounded open directory handle stack and rewind fallback.
# Runs with default cap (8), small cap (3), and single-handle fallback (1)
# under AddressSanitizer and UndefinedBehaviorSanitizer.
#   tests/host/dir_walk/run.sh
set -eu
HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
OUT="${TMPDIR:-/tmp}/dir_walk_test"
STR_OBJ="${TMPDIR:-/tmp}/dir_walk_furi_string.o"

${CC:-gcc} -std=gnu17 -O0 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -Wno-incompatible-pointer-types \
    '-D_ATTRIBUTE(x)=__attribute__(x)' \
    -I "$HERE/../shim" -I "$R/furi" -I "$R/lib/mlib" \
    -c "$R/furi/core/string.c" -o "$STR_OBJ"

for cap in 8 3 1; do
    ${CC:-gcc} -std=gnu17 -O0 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
        -Wall -Wextra -Werror \
        '-D_ATTRIBUTE(x)=__attribute__(x)' \
        "-DDIR_WALK_MAX_OPEN_DIRS=$cap" \
        -I "$HERE/stub" -I "$HERE/../shim" -I "$R/furi" -I "$R/lib" -I "$R/lib/mlib" -I "$R" \
        "$HERE/test_dir_walk.c" "$R/lib/toolbox/dir_walk.c" "$STR_OBJ" \
        -o "$OUT"
    "$OUT"
done
