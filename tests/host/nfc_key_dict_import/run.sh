#!/bin/sh
# Host regression test for NFC MIFARE Classic Save Keys to Dictionary import scene.
# Compiles the real nfc_scene_key_dict_import.c and lib/toolbox/keys_dict.c under ASan & UBSan.
#   tests/host/nfc_key_dict_import/run.sh
set -eu
HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
WORK="$(mktemp -d "${TMPDIR:-/tmp}/nfc_key_dict_import.XXXXXX")"
trap 'rm -rf "$WORK"' EXIT

mkdir -p "$WORK/scenes"
cp "$HERE/stub/nfc_app_i.h" "$WORK/nfc_app_i.h"
cp "$R/applications/main/nfc/scenes/nfc_scene_key_dict_import.c" "$WORK/scenes/nfc_scene_key_dict_import.c"

${CC:-gcc} -std=gnu17 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -Wall -Wextra -Werror -Wno-format -Wno-incompatible-pointer-types \
    -include math.h '-D_ATTRIBUTE(x)=__attribute__(x)' \
    -I "$HERE/stub" \
    -I "$R/tests/host/keys_dict_readonly" \
    -I "$HERE/../shim" \
    -I "$R/applications/main/nfc" \
    -I "$R/furi" \
    -I "$R/lib" \
    -I "$R/lib/mlib" \
    "$HERE/test_nfc_key_dict_import.c" \
    "$WORK/scenes/nfc_scene_key_dict_import.c" \
    "$R/furi/core/string.c" \
    "$R/lib/toolbox/args.c" \
    "$R/lib/toolbox/hex.c" \
    "$R/lib/toolbox/strint.c" \
    "$R/lib/toolbox/keys_dict.c" \
    "$R/lib/toolbox/stream/stream.c" \
    "$R/lib/toolbox/stream/file_stream.c" \
    "$R/lib/toolbox/stream/buffered_file_stream.c" \
    "$R/lib/toolbox/stream/stream_cache.c" \
    -lm -o "$WORK/nfc_key_dict_import_test"

"$WORK/nfc_key_dict_import_test"
