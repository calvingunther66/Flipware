#!/bin/sh
# Host test for chunked line scanning in flipper_format_stream (standard and FLIPPER_STREAM_LITE).
#   tests/host/flipper_format_chunked_scan/run.sh
set -eu
HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
OUT_STD="${TMPDIR:-/tmp}/flipper_format_chunked_scan_std"
OUT_LITE="${TMPDIR:-/tmp}/flipper_format_chunked_scan_lite"

build_and_run() {
    out="$1"
    shift
    ${CC:-gcc} -std=gnu17 -O1 -g -ffunction-sections -fsanitize=address,undefined -fno-sanitize-recover=undefined \
        -Wall -Wextra -Werror -Wno-format -Wno-incompatible-pointer-types \
        -Wl,--gc-sections -Wl,--wrap=furi_string_alloc \
        '-D_ATTRIBUTE(x)=__attribute__(x)' \
        '-DM_ASSERT(x)=((void)0)' \
        "$@" \
        -I "$HERE/../buffered_stream_io" -I "$HERE/../shim" -I "$R" -I "$R/furi" -I "$R/lib" -I "$R/lib/mlib" \
        -I "$R/lib/flipper_format" \
        "$HERE/test_flipper_format_chunked_scan.c" \
        "$R/furi/core/string.c" \
        "$R/lib/toolbox/hex.c" \
        "$R/lib/toolbox/strint.c" \
        "$R/lib/toolbox/stream/stream.c" \
        "$R/lib/flipper_format/flipper_format_stream.c" \
        -o "$out"
    "$out"
}

build_and_run "$OUT_STD"
build_and_run "$OUT_LITE" -DFLIPPER_STREAM_LITE
