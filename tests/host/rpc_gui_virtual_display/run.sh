#!/bin/sh
# Host test for RPC GUI virtual display frame validation:
# verifies pointer and byte-length checks in StartVirtualDisplay and ScreenFrame
# handlers under ASan+UBSan (no OOB read on short frames, no null dereference).
#   tests/host/rpc_gui_virtual_display/run.sh
set -eu
HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
OUT="${TMPDIR:-/tmp}/rpc_gui_virtual_display_test"
${CC:-gcc} -std=gnu17 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -Wall -Wextra -Werror \
    -I "$HERE/stubs" -I "$HERE/../shim" -I "$R/applications/services" \
    "$HERE/test_rpc_gui_virtual_display.c" \
    "$R/applications/services/rpc/rpc_gui.c" \
    -o "$OUT"
"$OUT"
