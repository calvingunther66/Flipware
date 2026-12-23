#!/usr/bin/env bash
# Host tests and optional benchmark for FileBrowser and Archive shallow
# INIT_MOVE/MOVE/SWAP hooks, push_move ownership transfer, and selected
# FuriString leak fix.
#   tests/host/browser_archive_move/run.sh [--bench]
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
WORK="$(mktemp -d "${TMPDIR:-/tmp}/browser_archive_move.XXXXXX")"
trap 'rm -rf "$WORK"' EXIT

COMMON_FLAGS=(
    -std=gnu17
    -ffunction-sections -fdata-sections "-Wl,--gc-sections"
    -Wall -Wextra -Werror
    -Wno-unused-function -Wno-unused-const-variable
    -Wno-unused-parameter -Wno-format -Wno-incompatible-pointer-types -Wno-type-limits
    '-D_ATTRIBUTE(x)=__attribute__(x)'
    -DFURI_DEPRECATED=
)

FB_INCS=(
    -I "$HERE/stubs"
    -I "$HERE/../archive_file_menu/stubs"
    -I "$HERE/../archive_favorites/stubs"
    -I "$HERE/../shim"
    -I "$R/furi"
    -I "$R/lib"
    -I "$R/lib/mlib"
    -I "$R/applications/services/gui/modules"
    -I "$R"
)

ARCH_INCS=(
    -I "$HERE/../archive_file_menu/stubs"
    -I "$HERE/../archive_favorites/stubs"
    -I "$HERE/../shim"
    -I "$R/furi"
    -I "$R/lib"
    -I "$R/lib/mlib"
    -I "$R/applications/main"
    -I "$R"
)

# 1. ASan + UBSan + LSan pass (FileBrowser + Archive)
"${CC:-gcc}" -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    --param asan-globals=0 \
    "${COMMON_FLAGS[@]}" "${FB_INCS[@]}" \
    "$HERE/test_file_browser_move.c" \
    "$R/furi/core/string.c" \
    -o "$WORK/fb_asan"
"$WORK/fb_asan"

"${CC:-gcc}" -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    --param asan-globals=0 \
    "${COMMON_FLAGS[@]}" "${ARCH_INCS[@]}" \
    "$HERE/test_archive_browser_move.c" \
    "$R/furi/core/string.c" \
    -o "$WORK/arch_asan"
"$WORK/arch_asan"

# 2. Zero-allocation check via -Wl,--wrap=malloc/calloc/realloc/free (+ optional --bench)
"${CC:-gcc}" -O2 \
    "${COMMON_FLAGS[@]}" -DWRAP_ALLOCATORS "${FB_INCS[@]}" \
    -Wl,--wrap=malloc -Wl,--wrap=calloc -Wl,--wrap=realloc -Wl,--wrap=free \
    "$HERE/test_file_browser_move.c" \
    "$R/furi/core/string.c" \
    -o "$WORK/fb_wrap"

"${CC:-gcc}" -O2 \
    "${COMMON_FLAGS[@]}" -DWRAP_ALLOCATORS "${ARCH_INCS[@]}" \
    -Wl,--wrap=malloc -Wl,--wrap=calloc -Wl,--wrap=realloc -Wl,--wrap=free \
    "$HERE/test_archive_browser_move.c" \
    "$R/furi/core/string.c" \
    -o "$WORK/arch_wrap"

if [ "${1:-}" = "--bench" ]; then
    "$WORK/fb_wrap" --bench
    "$WORK/arch_wrap" --bench
else
    "$WORK/fb_wrap"
    "$WORK/arch_wrap"
fi
