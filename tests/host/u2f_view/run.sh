#!/usr/bin/env bash
# Host regression test for U2F/FIDO2 view hardware input enforcement.
#   tests/host/u2f_view/run.sh
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd -P)"
ROOT="$(cd "$HERE/../../.." && pwd -P)"
OUT="${TMPDIR:-/tmp}/u2f_view_test"

${CC:-gcc} -std=gnu17 -O0 -g -Wall -Wextra -Werror \
    -fsanitize=address,undefined -fno-sanitize-recover=all \
    -I"$HERE/stub" \
    -I"$ROOT/applications/main/u2f/views" \
    "$HERE/test_u2f_view.c" \
    -o "$OUT"

"$OUT"
