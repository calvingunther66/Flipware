#!/bin/sh
# Host test for RPC GPIO protobuf enum validation:
# verifies valid enum values preserve existing behavior and out-of-range enum
# values return PB_CommandStatus_ERROR_INVALID_PARAMETERS without invoking HAL
# functions or triggering ASan/UBSan.
#   tests/host/rpc_gpio/run.sh
set -eu
HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
OUT="${TMPDIR:-/tmp}/rpc_gpio_test"
${CC:-gcc} -std=gnu17 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -Wall -Wextra -Werror \
    -I "$HERE/stubs" -I "$HERE/../shim" -I "$R" \
    "$HERE/test_rpc_gpio.c" \
    "$R/applications/services/rpc/rpc_gpio.c" \
    -o "$OUT"
"$OUT"
