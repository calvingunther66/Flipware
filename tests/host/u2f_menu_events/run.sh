#!/usr/bin/env bash
# Host regression test for U2F menu and passkeys custom event namespacing and USB handling.
#   tests/host/u2f_menu_events/run.sh
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd -P)"
ROOT="$(cd "$HERE/../../.." && pwd -P)"
OUT="${TMPDIR:-/tmp}/u2f_menu_events_test"

"${CC:-gcc}" -std=gnu17 -O0 -g -Wall -Wextra -Werror \
    -fsanitize=address,undefined -fno-sanitize-recover=all \
    -I"$ROOT/tests/host/u2f_pin_gate/stub" \
    -I"$ROOT/tests/host/u2f_pin_scenes/stub" \
    -I"$ROOT/tests/host/u2f_passkey_delete/stub" \
    -I"$ROOT/applications/services" \
    -I"$ROOT/applications/main/u2f/scenes" \
    "$HERE/test_u2f_menu_events.c" \
    -o "$OUT"

"$OUT"
