#!/bin/sh
# Host test and benchmark for KeysDictModeOpenExistingReadOnly and zero-copy nested dict open.
#   tests/host/keys_dict_readonly/run.sh
set -eu
HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
OUT="${TMPDIR:-/tmp}/keys_dict_readonly_test"
${CC:-gcc} -std=gnu17 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -Wall -Wextra -Werror -Wno-format -Wno-incompatible-pointer-types \
    -include math.h '-D_ATTRIBUTE(x)=__attribute__(x)' \
    -I "$HERE" -I "$HERE/../shim" -I "$R/furi" -I "$R/lib" -I "$R/lib/mlib" \
    "$HERE/test_keys_dict_readonly.c" \
    "$R/furi/core/string.c" \
    "$R/lib/toolbox/args.c" \
    "$R/lib/toolbox/hex.c" \
    "$R/lib/toolbox/strint.c" \
    "$R/lib/toolbox/keys_dict.c" \
    "$R/lib/toolbox/stream/stream.c" \
    "$R/lib/toolbox/stream/file_stream.c" \
    "$R/lib/toolbox/stream/buffered_file_stream.c" \
    "$R/lib/toolbox/stream/stream_cache.c" \
    -lm -o "$OUT"
"$OUT" "$R/applications/main/nfc/resources/nfc/assets/mf_classic_dict.nfc"
