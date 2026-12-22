#!/usr/bin/env bash
# Host test and benchmark for mf_classic_poller_search_dicts_for_nonce_key cursor preservation.
# Compiles the real mf_classic_poller.c, crypto1.c, nfc_util.c, and bit_lib.c under ASan & UBSan.
#   tests/host/nfc_nested_dict_cursor/run.sh
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
WORK="$(mktemp -d "${TMPDIR:-/tmp}/nfc_nested_dict_cursor.XXXXXX")"
trap 'rm -rf "$WORK"' EXIT

COMMON_FLAGS=(-std=gnu17 -O1 -g -ffunction-sections -fdata-sections -DFURI_DEPRECATED= "-fsanitize=address,undefined" -fno-sanitize-recover=undefined)
INCLUDES=(-I "$HERE/stub" -I "$HERE/../shim" -I "$R/furi" -I "$R/lib" -I "$R/lib/mlib" -I "$R/lib/nfc" -I "$R/lib/toolbox" -I "$R/lib/flipper_format" -I "$R/applications/services" -I "$R")

"${CC:-gcc}" "${COMMON_FLAGS[@]}" --param asan-globals=0 -c "${INCLUDES[@]}" \
    '-D_ATTRIBUTE(x)=__attribute__(x)' -Wno-unused-parameter -Wno-format -Wno-implicit-function-declaration -Wno-int-conversion -Wno-incompatible-pointer-types \
    "$R/lib/nfc/protocols/mf_classic/mf_classic_poller.c" -o "$WORK/mf_classic_poller.o"

"${CC:-gcc}" "${COMMON_FLAGS[@]}" -fno-sanitize=shift -c "${INCLUDES[@]}" \
    '-D_ATTRIBUTE(x)=__attribute__(x)' -Wall -Wextra -Wno-unused-parameter \
    "$R/lib/nfc/helpers/crypto1.c" -o "$WORK/crypto1.o"

"${CC:-gcc}" "${COMMON_FLAGS[@]}" -c "${INCLUDES[@]}" \
    '-D_ATTRIBUTE(x)=__attribute__(x)' -Wall -Wextra -Wno-unused-parameter \
    "$R/lib/nfc/helpers/nfc_util.c" -o "$WORK/nfc_util.o"

"${CC:-gcc}" "${COMMON_FLAGS[@]}" -c "${INCLUDES[@]}" \
    '-D_ATTRIBUTE(x)=__attribute__(x)' -Wall -Wextra -Wno-unused-parameter \
    "$R/lib/bit_lib/bit_lib.c" -o "$WORK/bit_lib.o"

"${CC:-gcc}" "${COMMON_FLAGS[@]}" -c "${INCLUDES[@]}" \
    '-D_ATTRIBUTE(x)=__attribute__(x)' -Wall -Wextra -Werror \
    "$HERE/test_nfc_nested_dict_cursor.c" -o "$WORK/test_nfc_nested_dict_cursor.o"

"${CC:-gcc}" "${COMMON_FLAGS[@]}" -Wl,--gc-sections \
    "$WORK/test_nfc_nested_dict_cursor.o" \
    "$WORK/mf_classic_poller.o" \
    "$WORK/crypto1.o" \
    "$WORK/nfc_util.o" \
    "$WORK/bit_lib.o" \
    -lm -o "$WORK/test_nfc_nested_dict_cursor"

"$WORK/test_nfc_nested_dict_cursor"
