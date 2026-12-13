#!/bin/sh
# Host tests for FatFS f_telldir/f_seekdir (FAT32 and exFAT) and BrowserWorker
# sparse directory checkpoint index under ASan and UBSan.
#   tests/host/dir_seek/run.sh
set -eu
HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
OUT_FATFS="${TMPDIR:-/tmp}/fatfs_dir_seek_test"
OUT_WORKER="${TMPDIR:-/tmp}/browser_worker_checkpoints_test"

# 1. Real FatFS (ff.c + unicode.c) on in-memory FAT32 and exFAT RAM disks
${CC:-gcc} -std=gnu17 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -Wall -Wno-unused-parameter -Wno-unused-function -Wno-implicit-fallthrough \
    -I "$R/targets/f7/fatfs" -I "$R/lib/fatfs" \
    "$HERE/test_fatfs_dir_seek.c" "$R/lib/fatfs/ff.c" "$R/lib/fatfs/option/unicode.c" \
    -o "$OUT_FATFS"
"$OUT_FATFS"

# 2. Real file_browser_worker.c checkpoint index, cancellation, and benchmarks
${CC:-gcc} -std=gnu17 -O0 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -Wall -Wno-unused-parameter -Wno-unused-function -Wno-format -Wno-incompatible-pointer-types \
    '-D_ATTRIBUTE(x)=__attribute__(x)' \
    -I "$HERE/stub" -I "$HERE/../shim" -I "$R/furi" -I "$R/lib" -I "$R/lib/mlib" \
    -I "$R/applications/services/gui/modules" -I "$R" \
    "$HERE/test_browser_worker_checkpoints.c" "$R/furi/core/string.c" \
    -o "$OUT_WORKER"
"$OUT_WORKER"
