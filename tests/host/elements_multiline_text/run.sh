#!/usr/bin/env bash
# Host test and microbenchmark for bounded-length string width measurement and
# zero-allocation multiline aligned text rendering in canvas.c / elements.c.
# Compiles the real canvas.c, elements.c, lib/u8g2 font measurement code, and the
# 5 built-in fonts (plus 2 UTF-8 fonts) extracted from lib/u8g2/u8g2_fonts.c
# under ASan and UBSan.
#   tests/host/elements_multiline_text/run.sh
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
GUI="$R/applications/services/gui"
WORK="$(mktemp -d "${TMPDIR:-/tmp}/elements_multiline_text.XXXXXX")"
trap 'rm -rf "$WORK"' EXIT

# Extract only the fonts we test from lib/u8g2/u8g2_fonts.c (~30 MB) so compilation stays sub-second.
python3 - "$R/lib/u8g2/u8g2_fonts.c" "$WORK/fonts_subset.c" <<'PY'
import sys

src_path, dst_path = sys.argv[1], sys.argv[2]
wanted = {
    "u8g2_font_helvB08_tr",
    "u8g2_font_haxrcorp4089_tr",
    "u8g2_font_profont11_mr",
    "u8g2_font_profont22_tn",
    "u8g2_font_5x7_tr",
    "u8g2_font_helvB08_tf",
    "u8g2_font_6x12_t_cyrillic",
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

# Create an instrumented temporary copy of u8g2_font.c to count every u8g2_GetGlyphWidth call
# (including intra-TU calls from u8g2_string_width) without touching lib/u8g2/.
python3 - "$R/lib/u8g2/u8g2_font.c" "$WORK/u8g2_font_instrumented.c" <<'PY'
import sys

src = open(sys.argv[1], "r", encoding="utf-8").read()
needle = "int8_t u8g2_GetGlyphWidth(u8g2_t* u8g2, uint16_t requested_encoding) {"
assert src.count(needle) == 1, "Expected exactly one u8g2_GetGlyphWidth definition"
instrumented = "extern void test_on_glyph_lookup(void);\n" + src.replace(
    needle, needle + "\n    test_on_glyph_lookup();", 1
)
open(sys.argv[2], "w", encoding="utf-8").write(instrumented)
PY

COMMON_FLAGS=(
    -std=gnu17
    -O1
    -g
    -ffunction-sections
    -fdata-sections
    "-DFURI_DEPRECATED="
    "-fsanitize=address,undefined"
    -fno-sanitize-recover=undefined
)
INCLUDES=(
    -I "$HERE/../elements_fit_width/stub"
    -I "$HERE/../shim"
    -I "$R/furi"
    -I "$R/lib"
    -I "$R/lib/mlib"
    -I "$R/lib/u8g2"
    -I "$R/applications/services"
    -I "$GUI"
    -I "$R"
)

# Compile u8g2 font measurement
"${CC:-gcc}" "${COMMON_FLAGS[@]}" -c "${INCLUDES[@]}" \
    -Wno-unused-parameter -Wno-unused-function -Wno-sign-compare \
    "$WORK/u8g2_font_instrumented.c" -o "$WORK/u8g2_font.o"
"${CC:-gcc}" "${COMMON_FLAGS[@]}" -c "${INCLUDES[@]}" \
    -Wno-unused-parameter -Wno-unused-function \
    "$R/lib/u8g2/u8x8_8x8.c" -o "$WORK/u8x8_8x8.o"
"${CC:-gcc}" "${COMMON_FLAGS[@]}" -c "${INCLUDES[@]}" \
    "$WORK/fonts_subset.c" -o "$WORK/fonts_subset.o"

# Compile furi string
"${CC:-gcc}" "${COMMON_FLAGS[@]}" -c "${INCLUDES[@]}" \
    '-D_ATTRIBUTE(x)=__attribute__(x)' -Wno-incompatible-pointer-types -Wno-format \
    "$R/furi/core/string.c" -o "$WORK/string.o"

# Compile production canvas.c and elements.c
"${CC:-gcc}" "${COMMON_FLAGS[@]}" -c "${INCLUDES[@]}" \
    '-D_ATTRIBUTE(x)=__attribute__(x)' -Wall -Wextra -Wno-unused-parameter \
    "$GUI/canvas.c" -o "$WORK/canvas.o"
"${CC:-gcc}" "${COMMON_FLAGS[@]}" -c "${INCLUDES[@]}" \
    '-D_ATTRIBUTE(x)=__attribute__(x)' -Wall -Wextra -Wno-unused-parameter -Wno-format \
    "$GUI/elements.c" -o "$WORK/elements.o"

# Compile test harness with -Wall -Wextra -Werror
"${CC:-gcc}" "${COMMON_FLAGS[@]}" -c "${INCLUDES[@]}" \
    '-D_ATTRIBUTE(x)=__attribute__(x)' -Wall -Wextra -Werror \
    "$HERE/test_elements_multiline_text.c" -o "$WORK/test_elements_multiline_text.o"

# Link with --gc-sections and wrap draw + FuriString allocation functions
"${CC:-gcc}" "${COMMON_FLAGS[@]}" -Wl,--gc-sections \
    -Wl,--wrap=canvas_draw_str_aligned \
    -Wl,--wrap=furi_string_alloc \
    -Wl,--wrap=furi_string_alloc_set \
    -Wl,--wrap=furi_string_alloc_set_str \
    -Wl,--wrap=furi_string_alloc_printf \
    -Wl,--wrap=furi_string_free \
    "$WORK/test_elements_multiline_text.o" \
    "$WORK/canvas.o" \
    "$WORK/elements.o" \
    "$WORK/u8g2_font.o" \
    "$WORK/u8x8_8x8.o" \
    "$WORK/fonts_subset.o" \
    "$WORK/string.o" \
    -lm -o "$WORK/test_elements_multiline_text"

"$WORK/test_elements_multiline_text"
