#!/bin/sh
# Host test for Expansion async DMA UART TX, single-write frame encoding,
# event-driven Coproc handoff, and before/after CPU benchmark under ASan + UBSan.
#   tests/host/expansion_async/run.sh
set -eu
HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
OUT="${TMPDIR:-/tmp}/expansion_async_test"
${CC:-gcc} -std=gnu17 -O1 -g -pthread -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -Wall -Wextra -Werror \
    -I "$R/applications/services/expansion" \
    "$HERE/test_expansion_async.c" \
    -o "$OUT"
"$OUT"
