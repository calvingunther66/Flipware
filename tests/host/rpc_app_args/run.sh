#!/bin/sh
# Host test for RPC app launch argument validation, loader CLI RPC arg rejection,
# and active RpcAppSystem* pointer validation under ASan and UBSan.
#   tests/host/rpc_app_args/run.sh
set -eu
HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
OUT="${TMPDIR:-/tmp}/rpc_app_args_test"
${CC:-gcc} -std=gnu17 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -Wall -Wextra -Werror -Wno-incompatible-pointer-types -Wno-int-to-pointer-cast \
    -Wno-format -Wno-unused-variable -Wno-unused-parameter \
    '-D_ATTRIBUTE(x)=__attribute__(x)' \
    -I "$HERE/stubs" \
    -I "$HERE/../shim" \
    -I "$R/furi" \
    -I "$R/lib/mlib" \
    -I "$R/lib" \
    -I "$R/applications/services" \
    -I "$R/applications/services/rpc" \
    -I "$R/applications/services/loader" \
    -I "$R" \
    -include "$HERE/stubs/test_furi_extra.h" \
    "$HERE/test_rpc_app_args.c" \
    "$R/applications/services/rpc/rpc_app.c" \
    "$R/applications/services/loader/loader_cli.c" \
    "$R/lib/toolbox/args.c" \
    "$R/lib/toolbox/hex.c" \
    "$R/lib/toolbox/strint.c" \
    "$R/furi/core/string.c" \
    -lm \
    -o "$OUT"
"$OUT"
