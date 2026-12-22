#!/usr/bin/env bash
# Host test for cached active decoder dispatch array in lib/subghz/receiver.c.
# Verifies dispatch order, filter/ignore_filter transitions, edge cases (empty
# registry, NULL feed, unchanged reset/callback/search) under ASan + UBSan,
# zero heap allocations on filter updates and no malloc(0) via linker wrapping,
# plus a fixed-pulse 86-slot (40 ignored) benchmark.
#   tests/host/subghz_receiver/run.sh [--bench]
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
WORK="$(mktemp -d "${TMPDIR:-/tmp}/subghz_receiver.XXXXXX")"
trap 'rm -rf "$WORK"' EXIT
ASAN_OUT="$WORK/subghz_receiver_asan_test"
WRAP_OUT="$WORK/subghz_receiver_wrap_test"

SRCS=(
    "$R/lib/subghz/receiver.c"
    "$R/lib/subghz/registry.c"
    "$HERE/test_subghz_receiver.c"
)

INCS=(
    -I "$HERE/stubs"
    -I "$R/tests/host/shim"
    -I "$R/furi"
    -I "$R/lib/mlib"
    -I "$R/lib/subghz"
    -I "$R"
)

# 1. ASan + UBSan pass
"${CC:-gcc}" -std=gnu17 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -Wall -Wextra -Werror \
    '-D_ATTRIBUTE(x)=__attribute__(x)' -DFURI_DEPRECATED= \
    "${INCS[@]}" "${SRCS[@]}" \
    -o "$ASAN_OUT"
"$ASAN_OUT"

# 2. Allocator-wrap check (-Wl,--wrap=malloc/calloc/free) + optimized benchmark
"${CC:-gcc}" -std=gnu17 -O2 \
    -Wall -Wextra -Werror \
    '-D_ATTRIBUTE(x)=__attribute__(x)' -DFURI_DEPRECATED= \
    -DWRAP_ALLOCATORS \
    -Wl,--wrap=malloc -Wl,--wrap=calloc -Wl,--wrap=free \
    "${INCS[@]}" "${SRCS[@]}" \
    -o "$WRAP_OUT"

if [ "${1:-}" = "--bench" ]; then
    "$WRAP_OUT" --bench
else
    "$WRAP_OUT"
fi
