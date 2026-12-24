#!/bin/sh
# Host test for NFC emulation live capture badges and save-result popup formatting.
#   tests/host/nfc_capture_feedback/run.sh
set -eu
HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
OUT="${TMPDIR:-/tmp}/nfc_capture_feedback_test"
"${CC:-gcc}" -std=gnu17 -O0 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -Wall -Wextra -Werror \
    -I "$HERE/../shim" -I "$R/furi" -I "$R/lib" -I "$R" \
    "$HERE/test_nfc_capture_feedback.c" \
    "$R/applications/main/nfc/helpers/nfc_capture_feedback.c" \
    -o "$OUT"
"$OUT"
