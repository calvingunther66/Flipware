#!/usr/bin/env bash
# Host regression test for applications/system/hid_app/views/hid_tiktok.c.
#   tests/host/hid_tiktok/run.sh
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd -P)"
ROOT="$(cd "$HERE/../../.." && pwd -P)"
OUT="${TMPDIR:-/tmp}/hid_tiktok_test"

${CC:-gcc} -std=gnu17 -O0 -g -Wall -Wextra -Werror \
    -fsanitize=address,undefined -fno-sanitize-recover=all \
    -DHID_TRANSPORT_BLE \
    -I"$HERE/stub" \
    -I"$ROOT/applications/system/hid_app/views" \
    "$HERE/test_hid_tiktok.c" \
    -o "$OUT"

"$OUT"
