#!/usr/bin/env bash
# Host test for desktop service host management helpers (host_auth_list_hosts,
# host_auth_revoke_host, host_auth_forget_all) under ASan + UBSan.
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../../.." && pwd)"
OUT="${OUT:-$(mktemp -d)}"
MBED="$ROOT/lib/mbedtls"

if [ ! -f "$MBED/library/ecdsa.c" ]; then
    echo "lib/mbedtls is not checked out: git submodule update --init lib/mbedtls" >&2
    exit 2
fi

SRCS=(
    "$ROOT/applications/services/desktop/helpers/host_auth.c"
    "$ROOT/applications/services/desktop/helpers/host_auth_state.c"
    "$ROOT/applications/services/desktop/helpers/host_auth_core.c"
    "$HERE/test_host_auth_manage.c"
)
for f in bignum bignum_core ecdsa ecp ecp_curves md md5 platform_util sha1 sha256; do
    [ -f "$MBED/library/$f.c" ] && SRCS+=("$MBED/library/$f.c")
done

if [ "$(uname -s)" = "Darwin" ]; then GC_FLAGS=("-Wl,-dead_strip"); else GC_FLAGS=("-Wl,--gc-sections"); fi

gcc -std=gnu11 -O1 -g -Wall -Wextra -Werror -Wno-unused-function \
    -fsanitize=address,undefined -fno-sanitize-recover=all \
    -DMBEDTLS_CONFIG_FILE='"mbedtls_cfg.h"' \
    -I"$HERE/stub" \
    -I"$ROOT/lib" -I"$MBED/include" -I"$MBED/library" \
    -I"$ROOT/applications/services/desktop/helpers" \
    -ffunction-sections -fdata-sections "${GC_FLAGS[@]}" \
    "${SRCS[@]}" -o "$OUT/test_host_auth_manage" 2>"$OUT/build.log" || { cat "$OUT/build.log" >&2; exit 1; }

"$OUT/test_host_auth_manage"
