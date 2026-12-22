#!/usr/bin/env bash
# Host regression tests for ZeroFIDO PIN protocol decrypt bounds and hmac-secret validation.
# Needs: gcc and the lib/mbedtls submodule checked out.
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../../.." && pwd)"
OUT="${OUT:-$(mktemp -d)}"
MBED="$ROOT/lib/mbedtls"
ZF="$ROOT/applications/system/zerofido/src"

if [ ! -f "$MBED/library/aes.c" ]; then
    echo "lib/mbedtls is not checked out: git submodule update --init lib/mbedtls" >&2
    exit 2
fi

SRCS=(
    "$ZF/pin/protocol.c"
    "$ZF/ctap/extensions/hmac_secret.c"
    "$ZF/zerofido_cbor.c"
    "$ZF/crypto/sha256.c"
    "$ZF/crypto/hmac_sha256.c"
    "$MBED/library/aes.c"
    "$MBED/library/platform_util.c"
    "$HERE/test_zerofido_pin_decrypt.c"
)

if [ "$(uname -s)" = "Darwin" ]; then GC_FLAGS=("-Wl,-dead_strip"); else GC_FLAGS=("-Wl,--gc-sections"); fi

gcc -std=gnu11 -O1 -g -Wall -Wextra -Werror \
    -DZF_HOST_TEST=1 \
    -fsanitize=address,undefined -fno-sanitize-recover=all \
    -DMBEDTLS_CONFIG_FILE='"mbedtls_cfg.h"' \
    -I"$HERE/stub" \
    -I"$ROOT/lib" -I"$MBED/include" -I"$MBED/library" \
    -I"$ZF" \
    -ffunction-sections -fdata-sections "${GC_FLAGS[@]}" \
    "${SRCS[@]}" -o "$OUT/test_zerofido_pin_decrypt" 2>"$OUT/build.log" || { cat "$OUT/build.log" >&2; exit 1; }

"$OUT/test_zerofido_pin_decrypt"
