#!/usr/bin/env bash
# Host unit tests, regression checks, and benchmarks for TextBox checkpoint cache
# and incremental append layout in applications/services/gui/modules/text_box.c.
#   tests/host/text_box/run.sh
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
MOD="$R/applications/services/gui/modules"
WORK="$(mktemp -d "${TMPDIR:-/tmp}/text_box.XXXXXX")"
trap 'rm -rf "$WORK"' EXIT

INCLUDES=(-I "$HERE/stub" -I "$HERE/../shim" -I "$R/furi" -I "$R/lib" -I "$R/lib/mlib" -I "$MOD" -I "$R")

# 1. ASan + UBSan build: verifies memory safety, zero leaks, exact baseline parity,
#    and regression bounds on upward scrolling and incremental append layout.
ASAN_FLAGS=(-std=gnu17 -O1 -g "-fsanitize=address,undefined" -fno-sanitize-recover=undefined -DFURI_DEPRECATED=)
"${CC:-gcc}" "${ASAN_FLAGS[@]}" -c "${INCLUDES[@]}" \
    '-D_ATTRIBUTE(x)=__attribute__(x)' -Wno-incompatible-pointer-types -Wno-format \
    "$R/furi/core/string.c" -o "$WORK/string_asan.o"
"${CC:-gcc}" "${ASAN_FLAGS[@]}" -c "${INCLUDES[@]}" \
    '-D_ATTRIBUTE(x)=__attribute__(x)' -Wall -Wextra -Werror \
    "$HERE/test_text_box.c" -o "$WORK/test_asan.o"
"${CC:-gcc}" "${ASAN_FLAGS[@]}" \
    "$WORK/test_asan.o" "$WORK/string_asan.o" -o "$WORK/test_text_box_asan"

echo "--- ASan/UBSan parity, regression & leak checks ---"
"$WORK/test_text_box_asan"

# 2. -O2 benchmark build
BENCH_FLAGS=(-std=gnu17 -O2 -DFURI_DEPRECATED=)
"${CC:-gcc}" "${BENCH_FLAGS[@]}" -c "${INCLUDES[@]}" \
    '-D_ATTRIBUTE(x)=__attribute__(x)' -Wno-incompatible-pointer-types -Wno-format \
    "$R/furi/core/string.c" -o "$WORK/string_bench.o"
"${CC:-gcc}" "${BENCH_FLAGS[@]}" -c "${INCLUDES[@]}" \
    '-D_ATTRIBUTE(x)=__attribute__(x)' -Wall -Wextra -Werror \
    "$HERE/test_text_box.c" -o "$WORK/test_bench.o"
"${CC:-gcc}" "${BENCH_FLAGS[@]}" \
    "$WORK/test_bench.o" "$WORK/string_bench.o" -o "$WORK/test_text_box_bench"

echo "--- O2 benchmark run ---"
"$WORK/test_text_box_bench"
