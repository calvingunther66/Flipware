#!/bin/sh
# Host test for NXP native command continuation length guards, AF chaining cap,
# and bit_buffer_append_right underflow/overflow checks.
#   tests/host/nfc_nxp_native_command/run.sh
set -eu
HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
OUT="${TMPDIR:-/tmp}/nfc_nxp_native_command_test"

"${CC:-gcc}" -std=gnu17 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -Wall -Wextra -Werror -Wno-format \
    '-D_ATTRIBUTE(x)=__attribute__(x)' \
    '-DM_ASSERT(x)=((void)0)' \
    -I "$HERE/../nfc_iso14443_3a_poller/stub" \
    -I "$HERE/../buffered_stream_io" \
    -I "$HERE/../shim" \
    -I "$R" \
    -I "$R/furi" \
    -I "$R/lib" \
    -I "$R/lib/nfc" \
    "$HERE/test_nfc_nxp_native_command.c" \
    "$R/lib/toolbox/bit_buffer.c" \
    "$R/lib/nfc/helpers/iso14443_4_layer.c" \
    "$R/lib/nfc/protocols/iso14443_4a/iso14443_4a_poller_i.c" \
    "$R/lib/nfc/helpers/nxp_native_command.c" \
    -o "$OUT"
"$OUT" "$@"
