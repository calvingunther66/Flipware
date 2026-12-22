#!/bin/sh
# Host test & benchmark for NFC protocol loaders (Mifare DESFire, ISO14443-4A,
# ISO15693-3, SLIX, EMV) over BufferedFileStream with instrumented Storage IPC counters.
#   tests/host/nfc_protocol_load/run.sh
set -eu
HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
OUT="${TMPDIR:-/tmp}/nfc_protocol_load_test"
${CC:-gcc} -std=gnu17 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -Wall -Wextra -Werror -Wno-format -Wno-incompatible-pointer-types \
    '-D_ATTRIBUTE(x)=__attribute__(x)' \
    '-DM_ASSERT(x)=((void)0)' \
    -I "$HERE/../buffered_stream_io" -I "$HERE/../shim" -I "$R" -I "$R/furi" -I "$R/lib" \
    -I "$R/lib/mlib" -I "$R/lib/bit_lib" -I "$R/lib/flipper_format" -I "$R/lib/nfc" \
    "$HERE/test_nfc_protocol_load.c" \
    "$R/furi/core/string.c" \
    "$R/lib/bit_lib/bit_lib.c" \
    "$R/lib/toolbox/hex.c" \
    "$R/lib/toolbox/strint.c" \
    "$R/lib/toolbox/simple_array.c" \
    "$R/lib/toolbox/bit_buffer.c" \
    "$R/lib/toolbox/stream/stream.c" \
    "$R/lib/toolbox/stream/string_stream.c" \
    "$R/lib/toolbox/stream/file_stream.c" \
    "$R/lib/toolbox/stream/buffered_file_stream.c" \
    "$R/lib/toolbox/stream/stream_cache.c" \
    "$R/lib/flipper_format/flipper_format.c" \
    "$R/lib/flipper_format/flipper_format_stream.c" \
    "$R/lib/nfc/protocols/iso14443_3a/iso14443_3a.c" \
    "$R/lib/nfc/protocols/iso14443_4a/iso14443_4a.c" \
    "$R/lib/nfc/protocols/emv/emv.c" \
    "$R/lib/nfc/protocols/mf_desfire/mf_desfire.c" \
    "$R/lib/nfc/protocols/mf_desfire/mf_desfire_i.c" \
    "$R/lib/nfc/protocols/iso15693_3/iso15693_3.c" \
    "$R/lib/nfc/protocols/slix/slix.c" \
    -o "$OUT"
"$OUT" "$@"
