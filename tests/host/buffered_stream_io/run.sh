#!/bin/sh
# Host test for BufferedFileStream + FlipperFormat buffered append and Storage IPC counts
# on Sub-GHz RAW capture/playback and Infrared raw signal append paths.
#   tests/host/buffered_stream_io/run.sh
set -eu
HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
OUT="${TMPDIR:-/tmp}/buffered_stream_io_test"
${CC:-gcc} -std=gnu17 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -Wall -Wextra -Werror -Wno-format -Wno-incompatible-pointer-types \
    '-D_ATTRIBUTE(x)=__attribute__(x)' \
    '-DM_ASSERT(x)=((void)0)' \
    -I "$HERE" -I "$HERE/../shim" -I "$R/furi" -I "$R/lib" -I "$R/lib/mlib" \
    "$HERE/test_buffered_stream_io.c" \
    "$R/furi/core/string.c" \
    "$R/lib/toolbox/hex.c" \
    "$R/lib/toolbox/strint.c" \
    "$R/lib/toolbox/stream/stream.c" \
    "$R/lib/toolbox/stream/string_stream.c" \
    "$R/lib/toolbox/stream/file_stream.c" \
    "$R/lib/toolbox/stream/buffered_file_stream.c" \
    "$R/lib/toolbox/stream/stream_cache.c" \
    "$R/lib/update_util/resources/manifest.c" \
    "$R/lib/flipper_format/flipper_format.c" \
    "$R/lib/flipper_format/flipper_format_stream.c" \
    -o "$OUT"
"$OUT"
