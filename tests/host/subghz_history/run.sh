#!/bin/sh
# Host test for Sub-GHz history deduplication and compaction
# (applications/main/subghz/subghz_history.c) under ASan + UBSan and -O2 benchmark.
#   tests/host/subghz_history/run.sh [--bench]
set -eu
HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
WORK="$(mktemp -d "${TMPDIR:-/tmp}/subghz_history.XXXXXX")"
trap 'rm -rf "$WORK"' EXIT

BENCH="${1:-}"
set -- \
    -I "$HERE/stubs" \
    -I "$R/tests/host/shim" \
    -I "$R/furi" \
    -I "$R/lib" \
    -I "$R/lib/mlib" \
    -I "$R/applications/main/subghz" \
    -I "$R"

# 1. ASan + UBSan pass
${CC:-gcc} -std=gnu17 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -DFURI_DEPRECATED= '-D_ATTRIBUTE(x)=__attribute__(x)' \
    -Wno-incompatible-pointer-types -Wno-format \
    "$@" -c "$R/furi/core/string.c" -o "$WORK/string_asan.o"

${CC:-gcc} -std=gnu17 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -Wall -Wextra -Werror -DFURI_DEPRECATED= '-D_ATTRIBUTE(x)=__attribute__(x)' \
    "$@" \
    "$R/applications/main/subghz/subghz_history.c" \
    "$HERE/test_subghz_history.c" \
    "$WORK/string_asan.o" \
    -o "$WORK/test_subghz_history_asan"

"$WORK/test_subghz_history_asan"

# 2. Optimized pass / benchmark
${CC:-gcc} -std=gnu17 -O2 \
    -DFURI_DEPRECATED= '-D_ATTRIBUTE(x)=__attribute__(x)' \
    -Wno-incompatible-pointer-types -Wno-format \
    "$@" -c "$R/furi/core/string.c" -o "$WORK/string_opt.o"

${CC:-gcc} -std=gnu17 -O2 \
    -Wall -Wextra -Werror -DFURI_DEPRECATED= '-D_ATTRIBUTE(x)=__attribute__(x)' \
    "$@" \
    "$R/applications/main/subghz/subghz_history.c" \
    "$HERE/test_subghz_history.c" \
    "$WORK/string_opt.o" \
    -o "$WORK/test_subghz_history_opt"

if [ "$BENCH" = "--bench" ]; then
    "$WORK/test_subghz_history_opt" --bench
else
    "$WORK/test_subghz_history_opt"
fi
