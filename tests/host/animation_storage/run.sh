#!/bin/sh
# Host unit tests and benchmark for animation_storage_load_frames:
# verifies valid/missing/empty/oversized/short-read frame handling and zero
# per-frame storage_common_stat (f_stat) calls on L1_Sad_song_128x64 (63 frames).
#   tests/host/animation_storage/run.sh
set -eu
HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
OUT="${TMPDIR:-/tmp}/animation_storage_test"
STR_OBJ="${TMPDIR:-/tmp}/animation_storage_furi_string.o"

if [ ! -f "$R/lib/mlib/m-list.h" ]; then
    echo "lib/mlib is not checked out: git submodule update --init lib/mlib" >&2
    exit 2
fi

${CC:-gcc} -std=gnu17 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -Wno-incompatible-pointer-types \
    '-D_ATTRIBUTE(x)=__attribute__(x)' \
    -I "$HERE/../shim" -I "$R/furi" -I "$R/lib/mlib" \
    -c "$R/furi/core/string.c" -o "$STR_OBJ"

${CC:-gcc} -std=gnu17 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -Wall -Wextra -Werror -Wno-format -Wno-unused-function -Wno-unused-parameter \
    '-D_ATTRIBUTE(x)=__attribute__(x)' -DFURI_DEPRECATED= \
    -include "$HERE/stubs/extra.h" \
    -I "$HERE/stubs" -I "$HERE/../shim" -I "$R/furi" \
    -I "$R/applications/services" -I "$R/lib/mlib" \
    "$HERE/test_animation_storage.c" "$STR_OBJ" \
    -o "$OUT"

"$OUT"
