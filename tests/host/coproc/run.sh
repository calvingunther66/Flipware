#!/bin/sh
# Host test for Coproc capability hello handshake, stock VGM detection,
# windows and size limits, events, and reusable event flag (zero allocations/leaks on repeated timeouts)
# under ASan + UBSan.
#   tests/host/coproc/run.sh
set -eu
HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
OUT="${TMPDIR:-/tmp}/coproc_test"
${CC:-gcc} -std=gnu17 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -Wall -Wextra -Werror \
    -I "$HERE/stubs" \
    -I "$R/applications/services/coproc" \
    -I "$R/applications/services" \
    -I "$R/applications/services/expansion" \
    "$R/applications/services/coproc/coproc.c" \
    "$HERE/test_coproc.c" \
    -o "$OUT"
"$OUT"
