#!/usr/bin/env bash
# Host regression test for applications/main/subghz/views/receiver_info.c.
#   tests/host/subghz_receiver_info/run.sh
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd -P)"
ROOT="$(cd "$HERE/../../.." && pwd -P)"
OUT="${TMPDIR:-/tmp}/subghz_receiver_info_test"

${CC:-gcc} -std=gnu17 -O0 -g -Wall -Wextra -Werror \
    -fsanitize=address,undefined -fno-sanitize-recover=all \
    -I"$HERE/stub" \
    -I"$ROOT/applications/main/subghz/views" \
    "$HERE/test_subghz_receiver_info.c" \
    -o "$OUT"

"$OUT"
