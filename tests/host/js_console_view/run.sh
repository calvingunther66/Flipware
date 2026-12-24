#!/usr/bin/env bash
# Host regression test and benchmark for hoisted strlen and batched view-model
# updates in applications/system/js_app/views/console_view.c.
#   tests/host/js_console_view/run.sh
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
WORK="$(mktemp -d "${TMPDIR:-/tmp}/js_console_view.XXXXXX")"
trap 'rm -rf "$WORK"' EXIT

INCLUDES=(-I "$HERE/stub" -I "$HERE/../shim" -I "$R/furi" -I "$R/lib" -I "$R/lib/mlib" -I "$R")

# 1. ASan + UBSan build: verifies memory safety, parity with baseline, lock/redraw
#    counts, UTF-8 replacement, consecutive newlines, and LINE_BREAKS_MAX trimming.
ASAN_FLAGS=(-std=gnu17 -O1 -g "-fsanitize=address,undefined" -fno-sanitize-recover=undefined -DFURI_DEPRECATED=)
"${CC:-gcc}" "${ASAN_FLAGS[@]}" -c "${INCLUDES[@]}" \
    '-D_ATTRIBUTE(x)=__attribute__(x)' -Wno-incompatible-pointer-types -Wno-format \
    "$R/furi/core/string.c" -o "$WORK/string_asan.o"
"${CC:-gcc}" "${ASAN_FLAGS[@]}" -c "${INCLUDES[@]}" \
    '-D_ATTRIBUTE(x)=__attribute__(x)' -Wall -Wextra -Werror \
    "$HERE/test_js_console_view.c" -o "$WORK/test_asan.o"
"${CC:-gcc}" "${ASAN_FLAGS[@]}" \
    "$WORK/test_asan.o" "$WORK/string_asan.o" -o "$WORK/test_js_console_view_asan"

echo "--- ASan/UBSan regression check ---"
"$WORK/test_js_console_view_asan"

# 2. -O2 build with --wrap=strlen: verifies strlen call count (1001 -> 1), lock/redraw
#    counts (40 -> 1), and measures before/after 40-line 1,000-byte runtime.
BENCH_FLAGS=(-std=gnu17 -O2 -fno-builtin-strlen -DWRAP_STRLEN -DFURI_DEPRECATED=)
"${CC:-gcc}" "${BENCH_FLAGS[@]}" -c "${INCLUDES[@]}" \
    '-D_ATTRIBUTE(x)=__attribute__(x)' -Wno-incompatible-pointer-types -Wno-format \
    "$R/furi/core/string.c" -o "$WORK/string_bench.o"
"${CC:-gcc}" "${BENCH_FLAGS[@]}" -c "${INCLUDES[@]}" \
    '-D_ATTRIBUTE(x)=__attribute__(x)' -Wall -Wextra -Werror \
    "$HERE/test_js_console_view.c" -o "$WORK/test_bench.o"
"${CC:-gcc}" "${BENCH_FLAGS[@]}" -Wl,--wrap=strlen \
    "$WORK/test_bench.o" "$WORK/string_bench.o" -o "$WORK/test_js_console_view_bench"

echo "--- O2 strlen interposer & 40-line 1000-byte benchmark ---"
"$WORK/test_js_console_view_bench"
