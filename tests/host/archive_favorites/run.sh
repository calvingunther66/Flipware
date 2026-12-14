#!/bin/sh
# Host test for Archive favorites buffered stream I/O, single-stat read path,
# failure safety, and Storage IPC reduction.
#   tests/host/archive_favorites/run.sh
set -eu
HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
OUT="${TMPDIR:-/tmp}/archive_favorites_test"
${CC:-gcc} -std=gnu17 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -Wall -Wextra -Werror -Wno-unused-function -Wno-unused-const-variable -Wno-format \
    -Wno-incompatible-pointer-types \
    '-D_ATTRIBUTE(x)=__attribute__(x)' \
    -I "$HERE/stubs" -I "$HERE/../shim" -I "$R/furi" -I "$R/lib" -I "$R/lib/mlib" \
    -I "$R/applications/main" \
    "$HERE/test_archive_favorites.c" \
    "$R/applications/main/archive/helpers/archive_favorites.c" \
    "$R/furi/core/string.c" \
    "$R/lib/toolbox/stream/stream.c" \
    "$R/lib/toolbox/stream/file_stream.c" \
    "$R/lib/toolbox/stream/buffered_file_stream.c" \
    "$R/lib/toolbox/stream/stream_cache.c" \
    -o "$OUT"
"$OUT"
