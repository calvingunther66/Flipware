#!/usr/bin/env bash
# Host regression test for GUI redraw commit gating in VariableItemList and Widget.
# Compiles real view.c, view_scroll_timer.c, variable_item_list.c, widget.c,
# widget_element_button.c, widget_element_string.c, and widget_element_text_scroll.c
# under GCC ASan + UBSan.
#   tests/host/gui_redraw/run.sh
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
GUI="$R/applications/services/gui"
WORK="$(mktemp -d "${TMPDIR:-/tmp}/gui_redraw.XXXXXX")"
trap 'rm -rf "$WORK"' EXIT

COMMON_FLAGS=(-std=gnu17 -O1 -g -ffunction-sections -fdata-sections -DFURI_DEPRECATED= "-fsanitize=address,undefined" -fno-sanitize-recover=undefined --param asan-globals=0)
INCLUDES=(-I "$R/tests/host/scroll_timers/stub" -I "$HERE/../shim" -I "$R/furi" -I "$R/lib" -I "$R/lib/mlib" -I "$R/lib/u8g2" -I "$R/applications/services" -I "$GUI" -I "$GUI/modules" -I "$R")

"${CC:-gcc}" "${COMMON_FLAGS[@]}" -c "${INCLUDES[@]}" \
    '-D_ATTRIBUTE(x)=__attribute__(x)' -Wno-incompatible-pointer-types -Wno-format \
    "$R/furi/core/string.c" -o "$WORK/string.o"

for src in \
    "$GUI/view.c" \
    "$GUI/view_scroll_timer.c" \
    "$GUI/modules/variable_item_list.c" \
    "$GUI/modules/widget.c" \
    "$GUI/modules/widget_elements/widget_element_button.c" \
    "$GUI/modules/widget_elements/widget_element_string.c" \
    "$GUI/modules/widget_elements/widget_element_text_scroll.c"
do
    base="$(basename "$src" .c)"
    "${CC:-gcc}" "${COMMON_FLAGS[@]}" -c "${INCLUDES[@]}" \
        '-D_ATTRIBUTE(x)=__attribute__(x)' -Wall -Wextra -Wno-unused-parameter -Wno-format -Wno-incompatible-pointer-types \
        "$src" -o "$WORK/${base}.o"
done

"${CC:-gcc}" "${COMMON_FLAGS[@]}" -c "${INCLUDES[@]}" \
    '-D_ATTRIBUTE(x)=__attribute__(x)' -Wall -Wextra -Werror \
    "$HERE/test_gui_redraw.c" -o "$WORK/test_gui_redraw.o"

"${CC:-gcc}" "${COMMON_FLAGS[@]}" -Wl,--gc-sections \
    "$WORK/test_gui_redraw.o" \
    "$WORK/string.o" \
    "$WORK/view.o" \
    "$WORK/view_scroll_timer.o" \
    "$WORK/variable_item_list.o" \
    "$WORK/widget.o" \
    "$WORK/widget_element_button.o" \
    "$WORK/widget_element_string.o" \
    "$WORK/widget_element_text_scroll.o" \
    -o "$WORK/test_gui_redraw"

"$WORK/test_gui_redraw"
