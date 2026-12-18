#!/bin/sh
# Host regression test and microbenchmark for lazy event flag and pubsub
# allocation on contention in storage_file_open and storage_dir_open.
#   tests/host/storage_lazy_open/run.sh
set -eu
HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
OUT="${TMPDIR:-/tmp}/storage_lazy_open_test"

${CC:-gcc} -std=gnu17 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    --param asan-globals=0 \
    -ffunction-sections -fdata-sections -Wl,--gc-sections \
    -Wall -Wextra -Werror -Wno-format -Wno-incompatible-pointer-types \
    '-D_ATTRIBUTE(x)=__attribute__(x)' \
    -I "$R/tests/host/storage_copy_md5/stubs" -I "$HERE/../shim" -I "$R/furi" \
    -I "$R/applications/services" -I "$R/applications/services/storage" \
    -I "$R/lib" -I "$R/lib/mlib" \
    "$HERE/test_storage_lazy_open.c" \
    "$R/applications/services/storage/storage_external_api.c" \
    "$R/lib/toolbox/path.c" \
    "$R/furi/core/string.c" \
    -o "$OUT"
"$OUT"
