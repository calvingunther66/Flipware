#!/bin/sh
# Host test for loader low-memory and fragmentation launch checks (#49).
set -eu
HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
OUT="${TMPDIR:-/tmp}/loader_mem_test"
${CC:-gcc} -std=gnu17 -O0 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -Wall -Wextra -Werror \
    -I "$R/applications/services/loader" \
    "$HERE/test_loader_mem.c" \
    -o "$OUT"
"$OUT"
