#!/bin/sh
# Host regression test and benchmark for adaptive 4,096-byte transfer buffers with
# 512-byte low-RAM fallback in stream_copy, storage_file_copy_to_file, md5_calc_file,
# and crc32_calc_file.
#   tests/host/storage_copy_md5/run.sh
set -eu
HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
MBED="$R/lib/mbedtls"
OUT="${TMPDIR:-/tmp}/storage_copy_md5_test"

if [ ! -f "$MBED/library/md5.c" ]; then
    echo "lib/mbedtls is not checked out: git submodule update --init lib/mbedtls" >&2
    exit 2
fi

${CC:-gcc} -std=gnu17 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    --param asan-globals=0 \
    -ffunction-sections -fdata-sections -Wl,--gc-sections \
    -Wall -Wextra -Werror -Wno-format -Wno-incompatible-pointer-types \
    '-D_ATTRIBUTE(x)=__attribute__(x)' \
    -DMBEDTLS_CONFIG_FILE='"mbedtls_cfg.h"' \
    -I "$HERE/stubs" -I "$HERE/../shim" -I "$R/furi" \
    -I "$R/applications/services" -I "$R/applications/services/storage" \
    -I "$R/lib" -I "$R/lib/mlib" \
    -I "$MBED/include" -I "$MBED/library" \
    "$HERE/test_storage_copy_md5.c" \
    "$R/applications/services/storage/storage_external_api.c" \
    "$R/lib/toolbox/stream/stream.c" \
    "$R/lib/toolbox/stream/file_stream.c" \
    "$R/lib/toolbox/md5_calc.c" \
    "$R/lib/toolbox/crc32_calc.c" \
    "$R/lib/toolbox/path.c" \
    "$R/furi/core/string.c" \
    "$MBED/library/md5.c" \
    "$MBED/library/platform_util.c" \
    -o "$OUT"
"$OUT"
