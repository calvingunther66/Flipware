#!/bin/sh
# Host test for MIFARE Classic listener PRNG modes (Hard/Weak/Static/Static Encrypted)
# and persistent NFC settings load/save behavior.
#   tests/host/nfc_mfc_prng/run.sh
set -eu
HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
OUT="${TMPDIR:-/tmp}/nfc_mfc_prng_test"
${CC:-gcc} -std=gnu17 -O0 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -Wall -Wextra -Werror -Wno-format -Wno-incompatible-pointer-types \
    '-D_ATTRIBUTE(x)=__attribute__(x)' \
    -I "$HERE/stub" -I "$HERE/stub/flipper_format" -I "$HERE/../shim" -I "$R/furi" -I "$R/lib" -I "$R/lib/nfc" -I "$R/lib/mlib" -I "$R" \
    "$HERE/test_nfc_mfc_prng.c" \
    "$R/lib/nfc/protocols/mf_classic/mf_classic_listener.c" \
    "$R/lib/nfc/helpers/crypto1.c" \
    "$R/lib/nfc/helpers/nfc_util.c" \
    "$R/lib/nfc/helpers/iso14443_crc.c" \
    "$R/lib/bit_lib/bit_lib.c" \
    "$R/lib/toolbox/bit_buffer.c" \
    "$R/applications/main/nfc/nfc_settings.c" \
    "$R/furi/core/string.c" \
    -o "$OUT"
"$OUT"
