#!/usr/bin/env bash
# Host regression test for SubGhz receiver view redraw gating, statusbar batching,
# menu item insertion flattening, and zero-allocation idle ticks in
# applications/main/subghz/views/receiver.c and
# applications/main/subghz/scenes/subghz_scene_receiver.c.
#   tests/host/subghz_receiver_view/run.sh
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
WORK="$(mktemp -d "${TMPDIR:-/tmp}/subghz_receiver_view.XXXXXX")"
trap 'rm -rf "$WORK"' EXIT

INCS=(
    -I "$HERE/stub"
    -I "$R/tests/host/shim"
    -I "$R/furi"
    -I "$R/lib"
    -I "$R/lib/mlib"
    -I "$R/applications/services"
    -I "$R/applications/main"
    -I "$R/applications/main/subghz"
    -I "$R/applications/main/subghz/views"
    -I "$R/lib/subghz"
    -I "$R"
)

COMMON_DEFS=(
    '-D_ATTRIBUTE(x)=__attribute__(x)'
    -DFURI_DEPRECATED=
)

compile_and_run() {
    local mode="$1"
    local out="$WORK/subghz_receiver_view_${mode}"
    local extra_cflags=()
    local extra_ldflags=()

    if [ "$mode" = "asan" ]; then
        extra_cflags=(-O1 -g "-fsanitize=address,undefined" -fno-sanitize-recover=undefined)
        extra_ldflags=("-fsanitize=address,undefined")
    else
        extra_cflags=(-O2 -DWRAP_ALLOCATORS)
        extra_ldflags=("-Wl,--wrap=malloc" "-Wl,--wrap=calloc" "-Wl,--wrap=realloc" "-Wl,--wrap=free")
    fi

    ${CC:-gcc} -std=gnu17 "${extra_cflags[@]}" "${COMMON_DEFS[@]}" "${INCS[@]}" \
        -Wno-incompatible-pointer-types -Wno-format \
        -c "$R/furi/core/string.c" -o "$WORK/string_${mode}.o"

    ${CC:-gcc} -std=gnu17 "${extra_cflags[@]}" "${COMMON_DEFS[@]}" "${INCS[@]}" \
        -Wall -Wextra -Werror \
        -c "$R/applications/main/subghz/views/receiver.c" -o "$WORK/receiver_${mode}.o"

    ${CC:-gcc} -std=gnu17 "${extra_cflags[@]}" "${COMMON_DEFS[@]}" "${INCS[@]}" \
        -Wall -Wextra -Werror \
        -c "$R/applications/main/subghz/scenes/subghz_scene_receiver.c" -o "$WORK/scene_${mode}.o"

    ${CC:-gcc} -std=gnu17 "${extra_cflags[@]}" "${COMMON_DEFS[@]}" "${INCS[@]}" \
        -Wall -Wextra -Werror \
        -c "$HERE/test_subghz_receiver_view.c" -o "$WORK/test_${mode}.o"

    ${CC:-gcc} -std=gnu17 "${extra_ldflags[@]}" \
        "$WORK/test_${mode}.o" \
        "$WORK/receiver_${mode}.o" \
        "$WORK/scene_${mode}.o" \
        "$WORK/string_${mode}.o" \
        -lm -o "$out"

    "$out"
}

compile_and_run asan
compile_and_run wrap
