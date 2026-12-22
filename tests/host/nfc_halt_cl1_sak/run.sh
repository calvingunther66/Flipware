#!/bin/sh
# Host tests for NFC HALT command (NfcCommandHalt -> ST25R3916 Sleep) and
# configurable ISO14443-A CL1 SAK APIs across HAL, transport, and listeners.
#   tests/host/nfc_halt_cl1_sak/run.sh
set -eu
HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
OUT_HAL="${TMPDIR:-/tmp}/nfc_halt_cl1_sak_hal_test"
OUT_LST="${TMPDIR:-/tmp}/nfc_halt_cl1_sak_listeners_test"

CFLAGS="-std=gnu17 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -Wall -Wextra -Werror -Wno-format -Wno-incompatible-pointer-types \
    -Wno-unused-parameter -Wno-unused-variable -Wno-unused-function"

${CC:-gcc} $CFLAGS \
    '-D_ATTRIBUTE(x)=__attribute__(x)' \
    '-DM_ASSERT(x)=((void)0)' \
    -I "$HERE/stub" -I "$HERE/../shim" -I "$R/targets/furi_hal_include" \
    -I "$R" -I "$R/furi" -I "$R/lib" -I "$R/lib/mlib" \
    "$HERE/test_hal_transport.c" \
    "$R/targets/f7/furi_hal/furi_hal_nfc_iso14443a.c" \
    "$R/lib/toolbox/bit_buffer.c" \
    -o "$OUT_HAL"
"$OUT_HAL"

${CC:-gcc} $CFLAGS -ffunction-sections -fdata-sections -Wl,--gc-sections \
    '-D_ATTRIBUTE(x)=__attribute__(x)' \
    '-DM_ASSERT(x)=((void)0)' \
    '-DFURI_LOG_RAW_T(...)=((void)0)' \
    '-DFURI_BIT_SET(x,n)=((x)|=(1ULL<<(n)))' \
    '-DFURI_BIT_CLEAR(x,n)=((x)&=~(1ULL<<(n)))' \
    -I "$HERE/stub" -I "$HERE/../buffered_stream_io" -I "$HERE/../shim" -I "$R/targets/furi_hal_include" \
    -I "$R" -I "$R/furi" -I "$R/lib" -I "$R/lib/mlib" \
    -I "$R/lib/bit_lib" -I "$R/lib/flipper_format" -I "$R/lib/nfc" \
    -I "$R/lib/mbedtls/include" \
    "$HERE/test_listeners.c" \
    "$R/furi/core/string.c" \
    "$R/lib/bit_lib/bit_lib.c" \
    "$R/lib/toolbox/bit_buffer.c" \
    "$R/lib/toolbox/hex.c" \
    "$R/lib/toolbox/simple_array.c" \
    "$R/lib/toolbox/strint.c" \
    "$R/lib/toolbox/stream/stream.c" \
    "$R/lib/toolbox/stream/string_stream.c" \
    "$R/lib/flipper_format/flipper_format.c" \
    "$R/lib/flipper_format/flipper_format_stream.c" \
    "$R/lib/nfc/helpers/crypto1.c" \
    "$R/lib/nfc/helpers/nfc_util.c" \
    "$R/lib/nfc/helpers/iso14443_crc.c" \
    "$R/lib/nfc/helpers/iso14443_4_layer.c" \
    "$R/lib/nfc/protocols/iso14443_3a/iso14443_3a.c" \
    "$R/lib/nfc/protocols/iso14443_3a/iso14443_3a_listener.c" \
    "$R/lib/nfc/protocols/iso14443_3a/iso14443_3a_listener_i.c" \
    "$R/lib/nfc/protocols/iso14443_4a/iso14443_4a.c" \
    "$R/lib/nfc/protocols/iso14443_4a/iso14443_4a_i.c" \
    "$R/lib/nfc/protocols/iso14443_4a/iso14443_4a_listener.c" \
    "$R/lib/nfc/protocols/iso14443_4a/iso14443_4a_listener_i.c" \
    "$R/lib/nfc/protocols/mf_classic/mf_classic.c" \
    "$R/lib/nfc/protocols/mf_classic/mf_classic_listener.c" \
    "$R/lib/nfc/protocols/mf_ultralight/mf_ultralight.c" \
    "$R/lib/nfc/protocols/mf_ultralight/mf_ultralight_listener.c" \
    "$R/lib/nfc/protocols/mf_ultralight/mf_ultralight_listener_i.c" \
    "$R/lib/mbedtls/library/des.c" \
    "$R/lib/mbedtls/library/platform_util.c" \
    -o "$OUT_LST"
"$OUT_LST"
