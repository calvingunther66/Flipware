#!/usr/bin/env bash
# Host regression test for U2F single-passkey DialogEx delete confirmation flow.
#   tests/host/u2f_passkey_delete/run.sh
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd -P)"
ROOT="$(cd "$HERE/../../.." && pwd -P)"
OUT="${TMPDIR:-/tmp}/u2f_passkey_delete_test"

${CC:-gcc} -std=gnu17 -O0 -g -Wall -Wextra -Werror \
    -fsanitize=address,undefined -fno-sanitize-recover=all \
    -I"$HERE/stub" \
    -I"$ROOT/lib" \
    -I"$ROOT/applications/services" \
    -I"$ROOT/applications/main/u2f/scenes" \
    "$HERE/test_u2f_passkey_delete.c" \
    "$ROOT/lib/datetime/datetime.c" \
    -o "$OUT"

"$OUT"
