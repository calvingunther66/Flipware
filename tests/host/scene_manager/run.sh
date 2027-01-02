#!/usr/bin/env bash
# Host unit test for scene_manager_stop idempotency and GPIO USB-UART forced-close teardown
# under AddressSanitizer and UndefinedBehaviorSanitizer.
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
OUT="${TMPDIR:-/tmp}/scene_manager_test"

${CC:-gcc} -std=gnu17 -O0 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -Wall -Wextra -Werror -Wno-unused-parameter -Wno-unused-function \
    '-D_ATTRIBUTE(x)=__attribute__(x)' \
    -I "$HERE/../shim" -I "$R/furi" -I "$R/lib" -I "$R/lib/mlib" \
    -I "$R/applications/services" -I "$R/applications/services/gui" -I "$R" \
    "$HERE/test_scene_manager.c" \
    -o "$OUT"
"$OUT"
