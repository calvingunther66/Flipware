#!/bin/sh
# Host regression tests for case-only file renames:
# 1. Real FatFS f_rename on in-memory FAT32 and exFAT RAM disks
# 2. Real storage_common_rename, storage_common_rename_safe, and validator_is_file_callback
#    under ASan and UBSan.
#   tests/host/storage_case_rename/run.sh
set -eu
HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
OUT_FATFS="${TMPDIR:-/tmp}/fatfs_case_rename_test"
OUT_API="${TMPDIR:-/tmp}/storage_case_rename_test"

# 1. Real FatFS (ff.c + unicode.c) case-only rename on FAT32 and exFAT
${CC:-gcc} -std=gnu17 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -Wall -Wno-unused-parameter -Wno-unused-function -Wno-implicit-fallthrough \
    -I "$R/targets/f7/fatfs" -I "$R/lib/fatfs" \
    "$HERE/test_fatfs_case_rename.c" "$R/lib/fatfs/ff.c" "$R/lib/fatfs/option/unicode.c" \
    -o "$OUT_FATFS"
"$OUT_FATFS"

# 2. Real storage_external_api.c + validators.c on mock case-insensitive/case-sensitive storage
${CC:-gcc} -std=gnu17 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    --param asan-globals=0 \
    -ffunction-sections -fdata-sections -Wl,--gc-sections \
    -Wall -Wextra -Werror -Wno-format -Wno-incompatible-pointer-types \
    '-D_ATTRIBUTE(x)=__attribute__(x)' \
    -include "$R/furi/core/record.h" \
    -I "$R/tests/host/storage_copy_md5/stubs" -I "$HERE/../shim" -I "$R/furi" \
    -I "$R/applications/services" -I "$R/applications/services/storage" \
    -I "$R/applications/services/gui/modules" \
    -I "$R/lib" -I "$R/lib/mlib" \
    "$HERE/test_storage_case_rename.c" \
    "$R/applications/services/storage/storage_external_api.c" \
    "$R/applications/services/gui/modules/validators.c" \
    "$R/lib/toolbox/path.c" \
    "$R/furi/core/string.c" \
    -o "$OUT_API"
"$OUT_API"
