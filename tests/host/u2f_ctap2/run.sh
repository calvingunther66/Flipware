#!/usr/bin/env bash
# Host unit tests for U2F FIDO2/CTAP2 engine, CBOR, PIN P1/P2, legacy U2F handles, and atomic store.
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
    "$U2F/ctap2/cbor.c"
    "$U2F/ctap2/crypto.c"
    "$U2F/ctap2/pin.c"
    "$U2F/ctap2/attestation.c"
    "$U2F/ctap2/ctap2.c"
    "$U2F/store/passkey_store.c"
    "$HERE/test_u2f_ctap2.c"
)

for f in aes asn1parse bignum bignum_core constant_time ecdh ecdsa ecp ecp_curves md md5 platform_util sha1 sha256; do
    [ -f "$MBED/library/$f.c" ] && SRCS+=("$MBED/library/$f.c")
done

if [ "$(uname -s)" = "Darwin" ]; then GC_FLAGS=("-Wl,-dead_strip"); else GC_FLAGS=("-Wl,--gc-sections"); fi

gcc -std=gnu11 -O1 -g -Wall -Wextra -Werror \
    -DU2F_HOST_TEST=1 \
    -fsanitize=address,undefined -fno-sanitize-recover=all \
    -DMBEDTLS_CONFIG_FILE='"mbedtls_cfg.h"' \
    -I"$ROOT/lib" -I"$MBED/include" -I"$MBED/library" \
    -I"$U2F" \
    -ffunction-sections -fdata-sections "${GC_FLAGS[@]}" \
    "${SRCS[@]}" -o "$OUT/test_u2f_ctap2" 2>"$OUT/build.log" || { cat "$OUT/build.log" >&2; exit 1; }

"$OUT/test_u2f_ctap2"
