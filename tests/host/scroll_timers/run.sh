#!/usr/bin/env bash
# Host test for demand-gated scroll timers and VariableItemList lifecycle.
# Compiles real canvas.c, elements.c, button_menu.c, variable_item_list.c,
# file_browser.c, menu.c, and archive_browser_view.c under GCC ASan + UBSan.
#   tests/host/scroll_timers/run.sh
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
GUI="$R/applications/services/gui"
WORK="$(mktemp -d "${TMPDIR:-/tmp}/scroll_timers.XXXXXX")"
trap 'rm -rf "$WORK"' EXIT

# Extract only the 5 built-in fonts from lib/u8g2/u8g2_fonts.c for fast compilation.
python3 - "$R/lib/u8g2/u8g2_fonts.c" "$WORK/fonts_subset.c" <<'PY'
import sys

src_path, dst_path = sys.argv[1], sys.argv[2]
wanted = {
    "u8g2_font_helvB08_tr",
    "u8g2_font_haxrcorp4089_tr",
    "u8g2_font_profont11_mr",
    "u8g2_font_profont22_tn",
    "u8g2_font_5x7_tr",
}

found = set()
with open(src_path, "r", encoding="utf-8") as src, open(dst_path, "w", encoding="utf-8") as dst:
    dst.write('#include "u8g2.h"\n\n')
    capturing = False
    for line in src:
        if not capturing:
            if line.startswith("const uint8_t u8g2_font_"):
                name = line.split()[2].split("[")[0]
                if name in wanted:
                    capturing = True
                    found.add(name)
                    dst.write(line)
        else:
            dst.write(line)
            if line.strip().endswith(";"):
                capturing = False
                dst.write("\n")

missing = wanted - found
if missing:
    sys.exit(f"Missing fonts in {src_path}: {sorted(missing)}")
PY

COMMON_FLAGS=(-std=gnu17 -O1 -g -ffunction-sections -fdata-sections -DFURI_DEPRECATED= "-fsanitize=address,undefined" -fno-sanitize-recover=undefined --param asan-globals=0)
INCLUDES=(-I "$HERE/stub" -I "$HERE/../shim" -I "$R/furi" -I "$R/lib" -I "$R/lib/mlib" -I "$R/lib/u8g2" -I "$R/applications/services" -I "$R/applications/main" -I "$GUI" -I "$GUI/modules" -I "$R")

# Compile u8g2 font measurement
"${CC:-gcc}" "${COMMON_FLAGS[@]}" -c "${INCLUDES[@]}" \
    -Wno-unused-parameter -Wno-unused-function -Wno-sign-compare \
    "$R/lib/u8g2/u8g2_font.c" -o "$WORK/u8g2_font.o"
"${CC:-gcc}" "${COMMON_FLAGS[@]}" -c "${INCLUDES[@]}" \
    -Wno-unused-parameter -Wno-unused-function \
    "$R/lib/u8g2/u8x8_8x8.c" -o "$WORK/u8x8_8x8.o"
"${CC:-gcc}" "${COMMON_FLAGS[@]}" -c "${INCLUDES[@]}" \
    "$WORK/fonts_subset.c" -o "$WORK/fonts_subset.o"

# Compile furi string
"${CC:-gcc}" "${COMMON_FLAGS[@]}" -c "${INCLUDES[@]}" \
    '-D_ATTRIBUTE(x)=__attribute__(x)' -Wno-incompatible-pointer-types -Wno-format \
    "$R/furi/core/string.c" -o "$WORK/string.o"

# Compile production GUI & Archive modules
for src in \
    "$GUI/canvas.c" \
    "$GUI/elements.c" \
    "$GUI/view_scroll_timer.c" \
    "$GUI/modules/button_menu.c" \
    "$GUI/modules/variable_item_list.c" \
    "$GUI/modules/file_browser.c" \
    "$GUI/modules/menu.c" \
    "$R/applications/main/archive/views/archive_browser_view.c"
do
    base="$(basename "$src" .c)"
    "${CC:-gcc}" "${COMMON_FLAGS[@]}" -c "${INCLUDES[@]}" \
        '-D_ATTRIBUTE(x)=__attribute__(x)' -Wall -Wextra -Wno-unused-parameter -Wno-format -Wno-incompatible-pointer-types \
        "$src" -o "$WORK/${base}.o"
done

# Compile test harness with -Wall -Wextra -Werror
"${CC:-gcc}" "${COMMON_FLAGS[@]}" -c "${INCLUDES[@]}" \
    '-D_ATTRIBUTE(x)=__attribute__(x)' -Wall -Wextra -Werror \
    "$HERE/test_scroll_timers.c" -o "$WORK/test_scroll_timers.o"

"${CC:-gcc}" "${COMMON_FLAGS[@]}" -Wl,--gc-sections \
    -Wl,--wrap=canvas_draw_str \
    -Wl,--wrap=canvas_draw_str_aligned \
    -Wl,--wrap=canvas_draw_icon \
    -Wl,--wrap=canvas_draw_icon_animation \
    -Wl,--wrap=canvas_draw_icon_animation_ex \
    -Wl,--wrap=canvas_draw_bitmap \
    -Wl,--wrap=canvas_draw_overlay \
    "$WORK/test_scroll_timers.o" \
    "$WORK/canvas.o" \
    "$WORK/elements.o" \
    "$WORK/view_scroll_timer.o" \
    "$WORK/button_menu.o" \
    "$WORK/variable_item_list.o" \
    "$WORK/file_browser.o" \
    "$WORK/menu.o" \
    "$WORK/archive_browser_view.o" \
    "$WORK/u8g2_font.o" \
    "$WORK/u8x8_8x8.o" \
    "$WORK/fonts_subset.o" \
    "$WORK/string.o" \
    -lm -o "$WORK/test_scroll_timers"

"$WORK/test_scroll_timers"
