#!/bin/sh
# Host regression and stat-count tests for /int and /data alias directory
# gating, per-mount caching, and remove/rename/mount/unmount/format invalidation
# in applications/services/storage/storage_processing.c under ASan and UBSan.
#   tests/host/storage_alias_cache/run.sh
set -eu
HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
OUT="${TMPDIR:-/tmp}/storage_alias_cache_test"

${CC:-gcc} -std=gnu17 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    --param asan-globals=0 \
    -ffunction-sections -fdata-sections -Wl,--gc-sections \
    -Wall -Wextra -Werror -Wno-format -Wno-incompatible-pointer-types -Wno-pointer-to-int-cast \
    '-D_ATTRIBUTE(x)=__attribute__(x)' \
    -include "$HERE/host_stubs.h" \
    -I "$R/tests/host/storage_copy_md5/stubs" -I "$HERE/../shim" -I "$R/furi" \
    -I "$R/applications/services" -I "$R/applications/services/storage" \
    -I "$R/lib" -I "$R/lib/mlib" \
    "$HERE/test_storage_alias_cache.c" \
    "$R/applications/services/storage/storage_processing.c" \
    "$R/applications/services/storage/storage_glue.c" \
    "$R/furi/core/string.c" \
    -o "$OUT"
"$OUT"
