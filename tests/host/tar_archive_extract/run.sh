#!/bin/sh
# Host regression test for tar_archive extraction under ASan+UBSan:
# verifies negative mtar_read_data error rejection, short storage_file_write
# rejection, zero-byte files, multi-block extraction, compressed stream errors,
# and >UINT16_MAX read/write non-truncation.
#   tests/host/tar_archive_extract/run.sh
set -eu
HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
MTAR="$R/lib/microtar"
OUT="${TMPDIR:-/tmp}/tar_archive_extract_test"

if [ ! -f "$MTAR/src/microtar.c" ]; then
    echo "lib/microtar is not checked out: git submodule update --init lib/microtar" >&2
    exit 2
fi

${CC:-gcc} -std=gnu17 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -Wall -Wextra -Werror -Wno-incompatible-pointer-types \
    '-D_ATTRIBUTE(x)=__attribute__(x)' \
    -I "$HERE/stubs" -I "$HERE/../shim" -I "$R/furi" \
    -I "$R/applications/services" -I "$R/applications/services/storage" \
    -I "$R/lib" -I "$R/lib/mlib" -I "$MTAR/src" \
    "$HERE/test_tar_archive_extract.c" \
    "$R/lib/toolbox/tar/tar_archive.c" \
    "$MTAR/src/microtar.c" \
    "$R/lib/toolbox/path.c" \
    "$R/furi/core/string.c" \
    -o "$OUT"
"$OUT"
