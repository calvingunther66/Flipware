#!/bin/sh
# Host unit tests for js_storage_read_directory: verifies FileInfo payload,
# hoisted volume timestamp IPC reduction (2N+3 -> N+4), empty/missing directory
# handling, and zero File* handle leaks on error paths.
#   tests/host/js_storage_read_directory/run.sh
set -eu
HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
OUT="${TMPDIR:-/tmp}/js_storage_read_directory_test"

${CC:-gcc} -std=gnu17 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -Wall -Wextra -Werror -Wno-unused-function \
    -I "$HERE/stubs" -I "$R" \
    "$HERE/test_js_storage_read_directory.c" \
    -o "$OUT"

"$OUT"
