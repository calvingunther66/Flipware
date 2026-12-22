#!/usr/bin/env bash
# Host regression tests for ZeroFIDO hardware-only input and device PIN lock checks.
# Verifies that software-injected InputEvents are ignored on approval, assertion
# selection, and PIN/reset/delete confirmation views, while hardware button events
# work normally, and that CTAP2, ClientPIN, and U2F operations are rejected while
# FuriHalRtcFlagLock is set.
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../../.." && pwd)"
OUT="${OUT:-$(mktemp -d)}"
ZF="$ROOT/applications/system/zerofido/src"

SRCS=(
    "$ZF/ui/approval_state.c"
    "$ZF/ui/views.c"
    "$ZF/zerofido_ui_format.c"
    "$ZF/ctap/core/approval.c"
    "$ZF/ctap/dispatch.c"
    "$ZF/u2f/adapter.c"
    "$ZF/u2f/apdu.c"
    "$ZF/pin/client_pin/operations.c"
    "$HERE/test_zerofido_security.c"
)

if [ "$(uname -s)" = "Darwin" ]; then GC_FLAGS=("-Wl,-dead_strip"); else GC_FLAGS=("-Wl,--gc-sections"); fi

${CC:-gcc} -std=gnu11 -O1 -g -Wall -Wextra -Werror \
    -DZF_HOST_TEST=1 -DZF_USB_ONLY=1 \
    -fsanitize=address,undefined -fno-sanitize-recover=all \
    -I"$HERE/stubs" \
    -I"$ZF" \
    -ffunction-sections -fdata-sections "${GC_FLAGS[@]}" \
    "${SRCS[@]}" -o "$OUT/test_zerofido_security" 2>"$OUT/build.log" || { cat "$OUT/build.log" >&2; exit 1; }

"$OUT/test_zerofido_security"
