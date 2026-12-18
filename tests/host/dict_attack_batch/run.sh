#!/usr/bin/env bash
# Host regression test and commit-count benchmark for DictAttack batched updates.
#   tests/host/dict_attack_batch/run.sh
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd -P)"
ROOT="$(cd "$HERE/../../.." && pwd -P)"
OUT="${TMPDIR:-/tmp}/dict_attack_batch_test"

${CC:-gcc} -std=gnu17 -O0 -g -Wall -Wextra -Werror \
    -fsanitize=address,undefined -fno-sanitize-recover=all \
    -I"$HERE/stub" \
    -I"$ROOT/applications/main/nfc/views" \
    "$HERE/test_dict_attack_batch.c" \
    -o "$OUT"

"$OUT"
