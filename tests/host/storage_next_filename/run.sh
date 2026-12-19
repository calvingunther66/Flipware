#!/bin/sh
# Host regression test for single-pass bitset scan in storage_get_next_filename.
#   tests/host/storage_next_filename/run.sh
set -eu
HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
OUT="${TMPDIR:-/tmp}/storage_next_filename_test"

${CC:-gcc} -std=gnu17 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    --param asan-globals=0 \
    -ffunction-sections -fdata-sections -Wl,--gc-sections \
    -Wall -Wextra -Werror -Wno-format -Wno-incompatible-pointer-types \
    '-D_ATTRIBUTE(x)=__attribute__(x)' \
    -I "$R/tests/host/storage_copy_md5/stubs" -I "$HERE/../shim" -I "$R/furi" \
    -I "$R/applications/services" -I "$R/applications/services/storage" \
    -I "$R/lib" -I "$R/lib/mlib" \
    "$HERE/test_storage_next_filename.c" \
    "$R/applications/services/storage/storage_external_api.c" \
    "$R/lib/toolbox/path.c" \
    "$R/furi/core/string.c" \
    -o "$OUT"
"$OUT"
