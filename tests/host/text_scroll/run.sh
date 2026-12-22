#!/usr/bin/env bash
# Host regression test and benchmark for read-only cursor text wrapping in
# applications/services/gui/modules/widget_elements/widget_element_text_scroll.c.
#   tests/host/text_scroll/run.sh
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
ELEM="$R/applications/services/gui/modules/widget_elements"
WORK="$(mktemp -d "${TMPDIR:-/tmp}/text_scroll.XXXXXX")"
trap 'rm -rf "$WORK"' EXIT

INCLUDES=(-I "$HERE/stub" -I "$HERE/../shim" -I "$R/furi" -I "$R/lib" -I "$R/lib/mlib" -I "$ELEM" -I "$R")

# 1. ASan + UBSan build: verifies memory safety (including trailing lone '\e'),
#    exact baseline parity, and zero furi_string_right calls.
ASAN_FLAGS=(-std=gnu17 -O1 -g "-fsanitize=address,undefined" -fno-sanitize-recover=undefined -DFURI_DEPRECATED=)
"${CC:-gcc}" "${ASAN_FLAGS[@]}" -c "${INCLUDES[@]}" \
    '-D_ATTRIBUTE(x)=__attribute__(x)' -Wno-incompatible-pointer-types -Wno-format \
    "$R/furi/core/string.c" -o "$WORK/string_asan.o"
"${CC:-gcc}" "${ASAN_FLAGS[@]}" -c "${INCLUDES[@]}" \
    '-D_ATTRIBUTE(x)=__attribute__(x)' -Wall -Wextra -Werror \
    "$HERE/test_text_scroll.c" -o "$WORK/test_asan.o"
"${CC:-gcc}" "${ASAN_FLAGS[@]}" -Wl,--wrap=furi_string_right \
    "$WORK/test_asan.o" "$WORK/string_asan.o" -o "$WORK/test_text_scroll_asan"

echo "--- ASan/UBSan regression check ---"
"$WORK/test_text_scroll_asan"

# 2. -O2 build with --wrap=memmove and --wrap=furi_string_right: verifies zero suffix
#    memmove calls/bytes and measures clean before/after 4 KB wall-clock runtime.
BENCH_FLAGS=(-std=gnu17 -O2 -fno-builtin-memmove -DWRAP_MEMMOVE -DFURI_DEPRECATED=)
"${CC:-gcc}" "${BENCH_FLAGS[@]}" -c "${INCLUDES[@]}" \
    '-D_ATTRIBUTE(x)=__attribute__(x)' -Wno-incompatible-pointer-types -Wno-format \
    "$R/furi/core/string.c" -o "$WORK/string_bench.o"
"${CC:-gcc}" "${BENCH_FLAGS[@]}" -c "${INCLUDES[@]}" \
    '-D_ATTRIBUTE(x)=__attribute__(x)' -Wall -Wextra -Werror \
    "$HERE/test_text_scroll.c" -o "$WORK/test_bench.o"
"${CC:-gcc}" "${BENCH_FLAGS[@]}" -Wl,--wrap=memmove -Wl,--wrap=furi_string_right \
    "$WORK/test_bench.o" "$WORK/string_bench.o" -o "$WORK/test_text_scroll_bench"

echo "--- O2 memmove interposer & 4 KB benchmark ---"
"$WORK/test_text_scroll_bench"
