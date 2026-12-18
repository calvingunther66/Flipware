#!/bin/sh
# Host unit tests and Storage IPC benchmarks for asset pack directory enumeration.
#   tests/host/asset_packs/run.sh
set -eu
HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
OUT="${TMPDIR:-/tmp}/asset_packs_test"
STR_OBJ="${TMPDIR:-/tmp}/asset_packs_furi_string.o"

if [ ! -f "$R/lib/mlib/m-list.h" ]; then
    echo "lib/mlib is not checked out: git submodule update --init lib/mlib" >&2
    exit 2
fi

${CC:-gcc} -std=gnu17 -O0 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -Wno-incompatible-pointer-types \
    '-D_ATTRIBUTE(x)=__attribute__(x)' \
    -I "$HERE/../shim" -I "$R/furi" -I "$R/lib/mlib" \
    -c "$R/furi/core/string.c" -o "$STR_OBJ"

${CC:-gcc} -std=gnu17 -O0 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -Wall -Wextra -Werror \
    '-D_ATTRIBUTE(x)=__attribute__(x)' -DFURI_DEPRECATED= \
    -I "$HERE/stub" -I "$HERE/../shim" -I "$R/furi" \
    -I "$R/applications/services" -I "$R/lib" -I "$R/lib/mlib" -I "$R" \
    "$HERE/test_asset_packs.c" "$R/lib/momentum/asset_packs.c" "$STR_OBJ" \
    -o "$OUT"

"$OUT"
