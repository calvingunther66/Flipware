#!/bin/sh
# Host unit tests for js_gui_icon_load_fxbm: verifies FXBM header bounds,
# integer underflow/overflow rejection, dimension validation, malloc NULL
# handling, truncated reads, and valid icon loading under ASan/UBSan.
#   tests/host/js_gui_icon_fxbm/run.sh
set -eu
HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
OUT="${TMPDIR:-/tmp}/js_gui_icon_fxbm_test"

${CC:-gcc} -std=gnu17 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -Wall -Wextra -Werror -Wno-unused-function -Wno-address-of-packed-member \
    -I "$HERE/stubs" \
    -I "$R/tests/host/js_storage_read_directory/stubs" \
    -I "$R/furi" \
    -I "$R/applications/services" \
    -I "$R/lib/mlib" \
    -I "$R" \
    "$HERE/test_js_gui_icon_fxbm.c" \
    -o "$OUT"

"$OUT"
