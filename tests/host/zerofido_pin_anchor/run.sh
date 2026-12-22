#!/usr/bin/env bash
# Host regression tests for ZeroFIDO internal flash PIN state anchor.
# Verifies deletion bypass protection, retry/generation rollback detection,
# legacy v1 migration, fail-closed on internal flash write errors, and reset clearing.
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../../.." && pwd)"
OUT="${OUT:-$(mktemp -d)}"
ZF="$ROOT/applications/system/zerofido/src"

SRCS=(
    "$ZF/crypto/sha256.c"
    "$ZF/zerofido_storage.c"
    "$ZF/pin/store/state_store.c"
    "$ZF/pin/core/lifecycle.c"
    "$ZF/pin/core/retry.c"
    "$ZF/pin/core/plaintext.c"
    "$ZF/store/bootstrap.c"
    "$HERE/test_zerofido_pin_anchor.c"
)

if [ "$(uname -s)" = "Darwin" ]; then GC_FLAGS=("-Wl,-dead_strip"); else GC_FLAGS=("-Wl,--gc-sections"); fi

gcc -std=gnu11 -O1 -g -Wall -Wextra -Werror \
    -DZF_HOST_TEST=1 -DZF_USB_ONLY=1 \
    -fsanitize=address,undefined -fno-sanitize-recover=all \
    -I"$HERE/stubs" \
    -I"$ZF" \
    -ffunction-sections -fdata-sections "${GC_FLAGS[@]}" \
    "${SRCS[@]}" -o "$OUT/test_zerofido_pin_anchor" 2>"$OUT/build.log" || { cat "$OUT/build.log" >&2; exit 1; }

"$OUT/test_zerofido_pin_anchor"
