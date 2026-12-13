#!/bin/sh
# Host test for RPC storage 4,096-byte staging buffer:
# verifies byte-for-byte parity, 8x Storage IPC & SD multi-block reduction,
# low-heap fallback, interrupted write cleanup, and error propagation under ASan+UBSan.
#   tests/host/rpc_storage_staging/run.sh
set -eu
HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
OUT="${TMPDIR:-/tmp}/rpc_storage_staging_test"
${CC:-gcc} -std=gnu17 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -Wall -Wextra -Werror -Wno-incompatible-pointer-types \
    '-D_ATTRIBUTE(x)=__attribute__(x)' \
    -I "$HERE/stubs" -I "$HERE/../shim" -I "$R/furi" -I "$R/lib/mlib" \
    "$HERE/test_rpc_storage_staging.c" \
    "$R/applications/services/rpc/rpc_storage.c" \
    "$R/furi/core/string.c" \
    -o "$OUT"
"$OUT"
