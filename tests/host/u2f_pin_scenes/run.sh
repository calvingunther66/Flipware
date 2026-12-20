#!/usr/bin/env bash
# Host regression test for U2F FIDO2 PIN confirmation, Device UV PIN confirmation,
# lockout Reset shortcuts, PIN error status mapping, and Require PIN menu toggle.
#   tests/host/u2f_pin_scenes/run.sh
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd -P)"
ROOT="$(cd "$HERE/../../.." && pwd -P)"
OUT="${TMPDIR:-/tmp}/u2f_pin_scenes_test"

${CC:-gcc} -std=gnu17 -O0 -g -Wall -Wextra -Werror \
    -fsanitize=address,undefined -fno-sanitize-recover=all \
    -I"$HERE/stub" \
    -I"$ROOT/tests/host/u2f_passkey_delete/stub" \
    -I"$ROOT/applications/services" \
    -I"$ROOT/applications/main/u2f/scenes" \
    "$HERE/test_u2f_pin_scenes.c" \
    -o "$OUT"

"$OUT"
