#!/usr/bin/env bash
# Host regression test for session-cached FIDO2 PIN unlock gate in U2F passkey management.
#   tests/host/u2f_pin_gate/run.sh
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd -P)"
ROOT="$(cd "$HERE/../../.." && pwd -P)"
OUT="${TMPDIR:-/tmp}/u2f_pin_gate_test"

${CC:-gcc} -std=gnu17 -O0 -g -Wall -Wextra -Werror \
    -fsanitize=address,undefined -fno-sanitize-recover=all \
    -I"$HERE/stub" \
    -I"$ROOT/tests/host/u2f_pin_scenes/stub" \
    -I"$ROOT/tests/host/u2f_passkey_delete/stub" \
    -I"$ROOT/lib" \
    -I"$ROOT/applications/services" \
    -I"$ROOT/applications/main/u2f/scenes" \
    "$HERE/test_u2f_pin_gate.c" \
    "$ROOT/lib/datetime/datetime.c" \
    -o "$OUT"

"$OUT"
