#!/usr/bin/env bash
# Host regression tests for U2F CTAP1 PIN-lock enforcement and P1 allowlist validation.
# Compiles u2f.c, u2f_data.c, and ctaphid.c under ASan + UBSan.
# Needs: gcc and the lib/mbedtls submodule checked out.
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../../.." && pwd)"
OUT="${OUT:-$(mktemp -d)}"
MBED="$ROOT/lib/mbedtls"
U2F="$ROOT/applications/main/u2f"

if [ ! -f "$MBED/library/ecdsa.c" ]; then
    echo "lib/mbedtls is not checked out: git submodule update --init lib/mbedtls" >&2
    exit 2
fi

SRCS=(
    "$U2F/ctap1/u2f_data.c"
    "$U2F/ctap1/u2f.c"
    "$U2F/transport/ctaphid.c"
    "$HERE/test_u2f_ctap1.c"
)

for f in asn1parse bignum bignum_core constant_time ecdsa ecp ecp_curves md md5 platform_util sha1 sha256; do
    [ -f "$MBED/library/$f.c" ] && SRCS+=("$MBED/library/$f.c")
done

if [ "$(uname -s)" = "Darwin" ]; then GC_FLAGS=("-Wl,-dead_strip"); else GC_FLAGS=("-Wl,--gc-sections"); fi

gcc -std=gnu11 -O1 -g -Wall -Wextra -Werror \
    -fsanitize=address,undefined -fno-sanitize-recover=all \
    -DMBEDTLS_CONFIG_FILE='"mbedtls_cfg.h"' \
    -I"$HERE/stub" -I"$ROOT/tests/host/u2f_cert/stub" -I"$ROOT/tests/host/shim" \
    -I"$ROOT/lib" -I"$MBED/include" -I"$MBED/library" \
    -I"$U2F" \
    -ffunction-sections -fdata-sections "${GC_FLAGS[@]}" \
    "${SRCS[@]}" -o "$OUT/test_u2f_ctap1" 2>"$OUT/build.log" || { cat "$OUT/build.log" >&2; exit 1; }

"$OUT/test_u2f_ctap1" "$U2F/resources/u2f/assets/cert.der"
