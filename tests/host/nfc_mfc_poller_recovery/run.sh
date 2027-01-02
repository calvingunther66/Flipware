#!/usr/bin/env bash
# Host regression tests for MIFARE Classic poller recovery and NFC plugin prechecks.
#   tests/host/nfc_mfc_poller_recovery/run.sh
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
WORK="$(mktemp -d "${TMPDIR:-/tmp}/nfc_mfc_poller_recovery.XXXXXX")"
trap 'rm -rf "$WORK"' EXIT

COMMON_FLAGS=(-std=gnu17 -O1 -g -ffunction-sections -fdata-sections -DFURI_DEPRECATED= "-fsanitize=address,undefined" -fno-sanitize-recover=undefined)
INCLUDES=(-I "$HERE/stub" -I "$HERE/../shim" -I "$R/furi" -I "$R/lib" -I "$R/lib/mlib" -I "$R/lib/nfc" -I "$R/lib/toolbox" -I "$R/lib/flipper_format" -I "$R/lib/bit_lib" -I "$R/applications/services" -I "$R")

# 1. MIFARE Classic poller read-sector-blocks & activation error recovery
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
    '-D_ATTRIBUTE(x)=__attribute__(x)' -Wall -Wextra -Wno-unused-parameter \
    "$R/lib/toolbox/bit_buffer.c" -o "$WORK/bit_buffer.o"

"${CC:-gcc}" "${COMMON_FLAGS[@]}" -c "${INCLUDES[@]}" \
    '-D_ATTRIBUTE(x)=__attribute__(x)' -Wall -Wextra -Werror \
    "$HERE/test_poller_recovery.c" -o "$WORK/test_poller_recovery.o"

"${CC:-gcc}" "${COMMON_FLAGS[@]}" -Wl,--gc-sections \
    "$WORK/test_poller_recovery.o" \
    "$WORK/mf_classic_poller.o" \
    "$WORK/crypto1.o" \
    "$WORK/nfc_util.o" \
    "$WORK/bit_lib.o" \
    "$WORK/bit_buffer.o" \
    -lm -o "$WORK/test_poller_recovery"

"$WORK/test_poller_recovery"

# 2. Supported-card plugin prechecks (bip, disney_infinity, saflok)
"${CC:-gcc}" "${COMMON_FLAGS[@]}" -c "${INCLUDES[@]}" \
    '-D_ATTRIBUTE(x)=__attribute__(x)' -Wall -Wextra -Wno-unused-parameter -Wno-format \
    "$R/applications/main/nfc/plugins/supported_cards/bip.c" -o "$WORK/bip.o"

"${CC:-gcc}" "${COMMON_FLAGS[@]}" -c "${INCLUDES[@]}" \
    '-D_ATTRIBUTE(x)=__attribute__(x)' -Wall -Wextra -Wno-unused-parameter -Wno-format \
    "$R/applications/main/nfc/plugins/supported_cards/disney_infinity.c" -o "$WORK/disney_infinity.o"

"${CC:-gcc}" "${COMMON_FLAGS[@]}" -DSL_PROTO=SL_PROTO_MFC -c "${INCLUDES[@]}" \
    '-D_ATTRIBUTE(x)=__attribute__(x)' -Wall -Wextra -Wno-unused-parameter -Wno-format \
    "$R/applications/main/nfc/plugins/supported_cards/saflok.c" -o "$WORK/saflok.o"

"${CC:-gcc}" "${COMMON_FLAGS[@]}" -c "${INCLUDES[@]}" \
    '-D_ATTRIBUTE(x)=__attribute__(x)' -Wall -Wextra -Werror \
    "$HERE/test_plugin_prechecks.c" -o "$WORK/test_plugin_prechecks.o"

"${CC:-gcc}" "${COMMON_FLAGS[@]}" -Wl,--gc-sections \
    "$WORK/test_plugin_prechecks.o" \
    "$WORK/bip.o" \
    "$WORK/disney_infinity.o" \
    "$WORK/saflok.o" \
    "$WORK/bit_lib.o" \
    -o "$WORK/test_plugin_prechecks"

"$WORK/test_plugin_prechecks"
