#!/usr/bin/env bash
# Host test for direct in-memory heatshrink decompression in lib/toolbox/compress.c.
# Verifies byte-identical decompression, exact-fit/overflow/truncation edge cases under
# ASan + UBSan, zero malloc/calloc/free calls via linker wrapping, and optional --bench.
#   tests/host/compress_icon/run.sh [--bench]
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
WORK="$(mktemp -d "${TMPDIR:-/tmp}/compress_icon.XXXXXX")"
trap 'rm -rf "$WORK"' EXIT
ASAN_OUT="$WORK/compress_icon_asan_test"
WRAP_OUT="$WORK/compress_icon_wrap_test"

SRCS=(
    "$R/lib/toolbox/compress.c"
    "$R/lib/heatshrink/heatshrink_encoder.c"
    "$R/lib/heatshrink/heatshrink_decoder.c"
    "$HERE/test_compress_icon.c"
)

INCS=(
    -I "$HERE/stubs"
    -I "$R/tests/host/shim"
    -I "$R/furi"
    -I "$R/lib/mlib"
    -I "$R"
)

# 1. ASan + UBSan pass
"${CC:-gcc}" -std=gnu17 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -Wall -Wextra -Werror \
    '-D_ATTRIBUTE(x)=__attribute__(x)' -DFURI_DEPRECATED= \
    "${INCS[@]}" "${SRCS[@]}" \
    -o "$ASAN_OUT"
"$ASAN_OUT"

# 2. Zero-allocation check via -Wl,--wrap=malloc/calloc/free (plus optional --bench)
"${CC:-gcc}" -std=gnu17 -O2 \
    -Wall -Wextra -Werror \
    '-D_ATTRIBUTE(x)=__attribute__(x)' -DFURI_DEPRECATED= \
    -DWRAP_ALLOCATORS \
    -Wl,--wrap=malloc -Wl,--wrap=calloc -Wl,--wrap=free \
    "${INCS[@]}" "${SRCS[@]}" \
    -o "$WRAP_OUT"

if [ "${1:-}" = "--bench" ]; then
    "$WRAP_OUT" --bench
else
    "$WRAP_OUT"
fi
