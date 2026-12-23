#!/bin/sh
# Host regression tests for DFU element and radio stack bounds validation
# under ASan+UBSan.
#   tests/host/dfu_file_bounds/run.sh
set -eu
HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
OUT="${TMPDIR:-/tmp}/dfu_file_bounds_test"

"${CC:-gcc}" -std=gnu17 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -Wall -Wextra -Werror \
    -I "$HERE/stubs" -I "$HERE/../shim" -I "$R/lib" \
    "$HERE/test_dfu_file_bounds.c" \
    "$R/lib/update_util/dfu_file.c" \
    "$R/lib/toolbox/crc32_calc.c" \
    -o "$OUT"
"$OUT"
