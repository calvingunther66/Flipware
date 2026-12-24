#!/usr/bin/env bash
# Host regression tests for universal infrared sweep controls, paused state retention
# across Save transitions, and remote name validation/creation.
#   tests/host/infrared_universal_sweep/run.sh
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd -P)"
ROOT="$(cd "$HERE/../../.." && pwd -P)"
OUT="${TMPDIR:-/tmp}/infrared_universal_sweep_test"

${CC:-gcc} -std=gnu17 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all \
    -Wall -Wextra -Werror -Wno-unused-parameter -Wno-unused-function -Wno-format \
    '-D_ATTRIBUTE(x)=__attribute__(x)' \
    '-DM_ASSERT(x)=((void)0)' \
    -I"$HERE/stub" \
    -I"$ROOT/tests/host/shim" \
    -I"$ROOT/furi" \
    -I"$ROOT/lib" \
    -I"$ROOT/lib/infrared/encoder_decoder" \
    -I"$ROOT/lib/mlib" \
    -I"$ROOT/applications/services" \
    -I"$ROOT" \
    "$HERE/test_infrared_universal_sweep.c" \
    "$ROOT/furi/core/string.c" \
    -o "$OUT"

"$OUT"
