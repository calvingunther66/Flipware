#!/bin/sh
# Host regression tests for LF RFID raw file header max_buffer_size bounds
# under ASan+UBSan.
#   tests/host/lfrfid_raw_file/run.sh
set -eu
HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
OUT="${TMPDIR:-/tmp}/lfrfid_raw_file_test"

"${CC:-gcc}" -std=gnu17 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -Wall -Wextra -Werror \
    -I "$HERE/stubs" -I "$HERE/../shim" -I "$R/lib" \
    "$HERE/test_lfrfid_raw_file.c" \
    "$R/lib/lfrfid/lfrfid_raw_file.c" \
    "$R/lib/lfrfid/tools/varint_pair.c" \
    "$R/lib/toolbox/varint.c" \
    -o "$OUT"
"$OUT"
