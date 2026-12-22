#!/usr/bin/env bash
# Host test for Sub-GHz receiver row formatting and width fitting
# (applications/main/subghz/helpers/subghz_receiver_row.c) using real
# canvas.c, elements.c, and u8g2 FontSecondary metrics under ASan + UBSan.
#   tests/host/subghz_receiver_row/run.sh
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
GUI="$R/applications/services/gui"
WORK="$(mktemp -d "${TMPDIR:-/tmp}/subghz_receiver_row.XXXXXX")"
trap 'rm -rf "$WORK"' EXIT

# Extract only the built-in fonts referenced by canvas.c from lib/u8g2/u8g2_fonts.c.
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

COMMON_FLAGS=(-std=gnu17 -O1 -g -ffunction-sections -fdata-sections -DFURI_DEPRECATED= "-fsanitize=address,undefined" -fno-sanitize-recover=undefined)
INCLUDES=(-I "$R/tests/host/elements_fit_width/stub" -I "$R/tests/host/shim" -I "$R/furi" -I "$R/lib" -I "$R/lib/mlib" -I "$R/lib/u8g2" -I "$R/applications/services" -I "$GUI" -I "$R")

"${CC:-gcc}" "${COMMON_FLAGS[@]}" -c "${INCLUDES[@]}" \
    -Wno-unused-parameter -Wno-unused-function -Wno-sign-compare \
    "$R/lib/u8g2/u8g2_font.c" -o "$WORK/u8g2_font.o"
"${CC:-gcc}" "${COMMON_FLAGS[@]}" -c "${INCLUDES[@]}" \
    -Wno-unused-parameter -Wno-unused-function \
    "$R/lib/u8g2/u8x8_8x8.c" -o "$WORK/u8x8_8x8.o"
"${CC:-gcc}" "${COMMON_FLAGS[@]}" -c "${INCLUDES[@]}" \
    "$WORK/fonts_subset.c" -o "$WORK/fonts_subset.o"
"${CC:-gcc}" "${COMMON_FLAGS[@]}" -c "${INCLUDES[@]}" \
    '-D_ATTRIBUTE(x)=__attribute__(x)' -Wno-incompatible-pointer-types -Wno-format \
    "$R/furi/core/string.c" -o "$WORK/string.o"
"${CC:-gcc}" "${COMMON_FLAGS[@]}" -c "${INCLUDES[@]}" \
    '-D_ATTRIBUTE(x)=__attribute__(x)' -Wall -Wextra -Wno-unused-parameter \
    "$GUI/canvas.c" -o "$WORK/canvas.o"
"${CC:-gcc}" "${COMMON_FLAGS[@]}" -c "${INCLUDES[@]}" \
    '-D_ATTRIBUTE(x)=__attribute__(x)' -Wall -Wextra -Wno-unused-parameter -Wno-format \
    "$GUI/elements.c" -o "$WORK/elements.o"
"${CC:-gcc}" "${COMMON_FLAGS[@]}" -c "${INCLUDES[@]}" \
    '-D_ATTRIBUTE(x)=__attribute__(x)' -Wall -Wextra -Werror \
    "$R/applications/main/subghz/helpers/subghz_receiver_row.c" -o "$WORK/subghz_receiver_row.o"
"${CC:-gcc}" "${COMMON_FLAGS[@]}" -c "${INCLUDES[@]}" \
    '-D_ATTRIBUTE(x)=__attribute__(x)' -Wall -Wextra -Werror \
    "$HERE/test_subghz_receiver_row.c" -o "$WORK/test_subghz_receiver_row.o"

"${CC:-gcc}" "${COMMON_FLAGS[@]}" -Wl,--gc-sections \
    "$WORK/test_subghz_receiver_row.o" \
    "$WORK/subghz_receiver_row.o" \
    "$WORK/canvas.o" \
    "$WORK/elements.o" \
    "$WORK/string.o" \
    "$WORK/u8g2_font.o" \
    "$WORK/u8x8_8x8.o" \
    "$WORK/fonts_subset.o" \
    -lm -o "$WORK/test_subghz_receiver_row"

"$WORK/test_subghz_receiver_row"
