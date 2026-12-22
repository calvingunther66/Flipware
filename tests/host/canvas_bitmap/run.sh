#!/usr/bin/env bash
# Host test for the ST756x unrotated bitmap fast path in applications/services/gui/canvas.c.
# Verifies 100% byte-identical 1,024-byte framebuffer parity against canvas_draw_u8g2_bitmap_int
# and asserts zero u8g2_DrawHVLine calls on the U8G2_R0 + IconRotation0 fast path.
#   tests/host/canvas_bitmap/run.sh [--bench]
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
OUT="${TMPDIR:-/tmp}/canvas_bitmap_test"

U8G2_SRCS=(
    "$R/lib/u8g2/u8g2_setup.c"
    "$R/lib/u8g2/u8g2_hvline.c"
    "$R/lib/u8g2/u8g2_ll_hvline.c"
    "$R/lib/u8g2/u8g2_intersection.c"
    "$R/lib/u8g2/u8x8_setup.c"
    "$R/lib/u8g2/u8x8_display.c"
    "$R/lib/u8g2/u8x8_cad.c"
    "$R/lib/u8g2/u8x8_byte.c"
    "$R/lib/u8g2/u8x8_gpio.c"
)

"${CC:-gcc}" -std=gnu17 -O0 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -Wall -Wextra -Werror \
    -Wl,--wrap=u8g2_DrawHVLine \
    -I "$HERE/stub" -I "$R/furi" -I "$R/lib/u8g2" -I "$R/applications/services" -I "$R" \
    "$HERE/test_canvas_bitmap.c" "${U8G2_SRCS[@]}" \
    -o "$OUT"
"$OUT"

if [ "${1:-}" = "--bench" ]; then
    BENCH_OUT="${TMPDIR:-/tmp}/canvas_bitmap_bench"
    "${CC:-gcc}" -std=gnu17 -O2 \
        -Wall -Wextra -Werror \
        -Wl,--wrap=u8g2_DrawHVLine \
        -I "$HERE/stub" -I "$R/furi" -I "$R/lib/u8g2" -I "$R/applications/services" -I "$R" \
        "$HERE/test_canvas_bitmap.c" "${U8G2_SRCS[@]}" \
        -o "$BENCH_OUT"
    "$BENCH_OUT" --bench
fi
