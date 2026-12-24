#!/usr/bin/env bash
# Host regression test for applications/settings/power_settings_app/views/battery_info.c.
# Compiles battery_info.c with real u8g2 fonts and Power icon bitmaps under ASan and UBSan.
#   tests/host/battery_info/run.sh
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd -P)"
ROOT="$(cd "$HERE/../../.." && pwd -P)"
WORK="$(mktemp -d "${TMPDIR:-/tmp}/battery_info_test.XXXXXX")"
trap 'rm -rf "$WORK"' EXIT

# Extract only the 3 fonts used by battery_info from lib/u8g2/u8g2_fonts.c.
python3 - "$ROOT/lib/u8g2/u8g2_fonts.c" "$WORK/fonts_subset.c" <<'PY'
import sys

src_path, dst_path = sys.argv[1], sys.argv[2]
wanted = {
    "u8g2_font_helvB08_tr",
    "u8g2_font_haxrcorp4089_tr",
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

# Decode the real Power and button PNG icons into 1-bit pixel arrays using Python stdlib only.
python3 - "$ROOT/assets/icons" "$WORK/icons_data.c" <<'PY'
import os
import struct
import sys
import zlib

icons_root, dst_path = sys.argv[1], sys.argv[2]
icons = [
    ("I_BatteryBody_52x28", "Power/BatteryBody_52x28.png"),
    ("I_FaceCharging_29x14", "Power/FaceCharging_29x14.png"),
    ("I_FaceConfused_29x14", "Power/FaceConfused_29x14.png"),
    ("I_FaceNopower_29x14", "Power/FaceNopower_29x14.png"),
    ("I_FaceNormal_29x14", "Power/FaceNormal_29x14.png"),
    ("I_Battery_16x16", "Power/Battery_16x16.png"),
    ("I_Temperature_16x16", "Power/Temperature_16x16.png"),
    ("I_Voltage_16x16", "Power/Voltage_16x16.png"),
    ("I_Health_16x16", "Power/Health_16x16.png"),
    ("I_ButtonLeft_4x7", "Common/ButtonLeft_4x7.png"),
    ("I_ButtonRight_4x7", "Common/ButtonRight_4x7.png"),
]

def decode_png_1bit(path):
    with open(path, "rb") as f:
        data = f.read()
    assert data[:8] == b"\x89PNG\r\n\x1a\n", f"Not a PNG: {path}"
    pos = 8
    idat = bytearray()
    palette = None
    trns = None
    width = height = bit_depth = color_type = 0
    while pos < len(data):
        length, ctype = struct.unpack(">I4s", data[pos:pos + 8])
        chunk = data[pos + 8:pos + 8 + length]
        pos += 12 + length
        if ctype == b"IHDR":
            width, height, bit_depth, color_type = struct.unpack(">IIBB", chunk[:10])
        elif ctype == b"PLTE":
            palette = [tuple(chunk[i:i + 3]) for i in range(0, len(chunk), 3)]
        elif ctype == b"tRNS":
            trns = chunk
        elif ctype == b"IDAT":
            idat.extend(chunk)
        elif ctype == b"IEND":
            break

    raw = zlib.decompress(bytes(idat))
    if color_type == 6:
        bpp = 4
    elif color_type == 4:
        bpp = 2
    elif color_type == 2:
        bpp = 3
    elif color_type in (0, 3):
        bpp = 1
    else:
        raise ValueError(f"Unsupported PNG color_type {color_type} in {path}")

    stride = (width * bit_depth * (bpp if color_type != 3 else 1) + 7) // 8
    filter_bpp = max(1, (bit_depth * bpp) // 8)
    recon = bytearray()
    idx = 0
    for row in range(height):
        ftype = raw[idx]
        idx += 1
        scan = bytearray(raw[idx:idx + stride])
        idx += stride
        prev_row = recon[(row - 1) * stride:row * stride] if row > 0 else bytes(stride)
        for i in range(stride):
            a = scan[i - filter_bpp] if i >= filter_bpp else 0
            b = prev_row[i]
            c = prev_row[i - filter_bpp] if i >= filter_bpp else 0
            if ftype == 1:
                scan[i] = (scan[i] + a) & 0xFF
            elif ftype == 2:
                scan[i] = (scan[i] + b) & 0xFF
            elif ftype == 3:
                scan[i] = (scan[i] + ((a + b) >> 1)) & 0xFF
            elif ftype == 4:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                pr = a if (pa <= pb and pa <= pc) else (b if pb <= pc else c)
                scan[i] = (scan[i] + pr) & 0xFF
        recon.extend(scan)

    pixels = []
    for y in range(height):
        row_bytes = recon[y * stride:(y + 1) * stride]
        for x in range(width):
            if color_type == 6 and bit_depth == 8:
                r, g, b, a = row_bytes[x * 4:x * 4 + 4]
                on = 1 if (a > 128 and r < 128) else 0
            elif color_type == 4 and bit_depth == 8:
                g, a = row_bytes[x * 2:x * 2 + 2]
                on = 1 if (a > 128 and g < 128) else 0
            elif color_type == 2 and bit_depth == 8:
                r, g, b = row_bytes[x * 3:x * 3 + 3]
                on = 1 if r < 128 else 0
            elif color_type == 0:
                if bit_depth == 1:
                    val = (row_bytes[x // 8] >> (7 - (x % 8))) & 1
                    on = 1 if val == 0 else 0
                else:
                    on = 1 if row_bytes[x] < 128 else 0
            elif color_type == 3:
                if bit_depth == 1:
                    pidx = (row_bytes[x // 8] >> (7 - (x % 8))) & 1
                elif bit_depth == 2:
                    pidx = (row_bytes[x // 4] >> (6 - 2 * (x % 4))) & 3
                elif bit_depth == 4:
                    pidx = (row_bytes[x // 2] >> (4 - 4 * (x % 2))) & 15
                else:
                    pidx = row_bytes[x]
                a = trns[pidx] if (trns is not None and pidx < len(trns)) else 255
                r = palette[pidx][0]
                on = 1 if (a > 128 and r < 128) else 0
            else:
                raise ValueError(f"Unsupported PNG format ({color_type}, {bit_depth}) in {path}")
            pixels.append(on)
    return width, height, pixels

with open(dst_path, "w", encoding="utf-8") as out:
    out.write('#include "assets_icons.h"\n\n')
    for sym, rel in icons:
        w, h, px = decode_png_1bit(os.path.join(icons_root, rel))
        out.write(f"static const uint8_t {sym}_px[{len(px)}] = {{\n")
        for i in range(0, len(px), w):
            out.write("    " + ",".join(str(v) for v in px[i:i + w]) + ",\n")
        out.write("};\n")
        out.write(f"const Icon {sym} = {{ .width = {w}, .height = {h}, .pixels = {sym}_px }};\n\n")
PY

COMMON_FLAGS=(
    -std=gnu17 -O1 -g
    -ffunction-sections -fdata-sections
    "-fsanitize=address,undefined" -fno-sanitize-recover=all
)
INCLUDES=(
    -I"$HERE/stub"
    -I"$ROOT/lib/u8g2"
    -I"$ROOT/applications/settings/power_settings_app/views"
)

"${CC:-gcc}" "${COMMON_FLAGS[@]}" "${INCLUDES[@]}" \
    -Wno-unused-parameter -Wno-unused-function -Wno-sign-compare \
    -c "$WORK/fonts_subset.c" -o "$WORK/fonts_subset.o"

"${CC:-gcc}" "${COMMON_FLAGS[@]}" "${INCLUDES[@]}" \
    -Wall -Wextra -Werror \
    -c "$WORK/icons_data.c" -o "$WORK/icons_data.o"

for src in \
    u8g2_box.c u8g2_buffer.c u8g2_circle.c u8g2_d_memory.c u8g2_font.c \
    u8g2_hvline.c u8g2_intersection.c u8g2_line.c u8g2_ll_hvline.c u8g2_setup.c \
    u8x8_8x8.c u8x8_byte.c u8x8_cad.c u8x8_display.c u8x8_gpio.c u8x8_setup.c; do
    "${CC:-gcc}" "${COMMON_FLAGS[@]}" "${INCLUDES[@]}" \
        -Wno-unused-parameter -Wno-unused-function -Wno-sign-compare \
        -c "$ROOT/lib/u8g2/$src" -o "$WORK/${src%.c}.o"
done

"${CC:-gcc}" "${COMMON_FLAGS[@]}" "${INCLUDES[@]}" \
    -Wall -Wextra -Werror -Wno-format \
    -c "$HERE/test_battery_info.c" -o "$WORK/test_battery_info.o"

"${CC:-gcc}" "${COMMON_FLAGS[@]}" -Wl,--gc-sections \
    "$WORK"/*.o -o "$WORK/test_battery_info"

"$WORK/test_battery_info"
