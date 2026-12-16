#!/bin/sh
# Host test for NULL FT_POINTER string validation in rpc_property.c,
# rpc_system.c, and update_operation.c under ASan and UBSan.
#   tests/host/rpc_null_strings/run.sh
set -eu
HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
OUT="${TMPDIR:-/tmp}/rpc_null_strings_test"
${CC:-gcc} -std=gnu17 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -Wall -Wextra -Werror -Wno-incompatible-pointer-types \
    '-D_ATTRIBUTE(x)=__attribute__(x)' \
    -DAPP_UPDATER \
    -I "$HERE/stubs" \
    -I "$HERE/../shim" \
    -I "$R/furi" \
    -I "$R/lib/mlib" \
    -I "$R/lib" \
    -I "$R/applications/services/rpc" \
    "$HERE/test_rpc_null_strings.c" \
    "$R/applications/services/rpc/rpc_property.c" \
    "$R/applications/services/rpc/rpc_system.c" \
    "$R/lib/update_util/update_operation.c" \
    "$R/furi/core/string.c" \
    -o "$OUT"
"$OUT"
