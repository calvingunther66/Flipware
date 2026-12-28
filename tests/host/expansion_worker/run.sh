#!/bin/sh
# Host test for the expansion worker's Coproc channel: the real
# expansion_worker.c against a scripted module, under ASan + UBSan.
#   tests/host/expansion_worker/run.sh
set -eu
HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
OUT="${TMPDIR:-/tmp}/expansion_worker_test"
${CC:-gcc} -std=gnu17 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -Wall -Wextra -Werror \
    -I "$HERE/stubs" \
    -I "$R/applications/services/expansion" \
    "$HERE/test_expansion_worker.c" \
    -o "$OUT"
"$OUT"
