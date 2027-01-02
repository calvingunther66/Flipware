#!/usr/bin/env bash
# Host regression test for BinRAW upload bounds checks, encoder upload capacity
# preservation across reloads, and 8.5 KB decoder capture buffer release/realloc
# in lib/subghz/blocks/encoder.c and lib/subghz/protocols/bin_raw.c.
#   tests/host/subghz_bin_raw/run.sh
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
WORK="$(mktemp -d "${TMPDIR:-/tmp}/subghz_bin_raw.XXXXXX")"
trap 'rm -rf "$WORK"' EXIT

SRCS=(
    "$HERE/test_subghz_bin_raw.c"
    "$R/furi/core/string.c"
    "$R/lib/toolbox/hex.c"
    "$R/lib/toolbox/strint.c"
    "$R/lib/toolbox/float_tools.c"
    "$R/lib/toolbox/stream/stream.c"
    "$R/lib/toolbox/stream/string_stream.c"
    "$R/lib/flipper_format/flipper_format.c"
    "$R/lib/flipper_format/flipper_format_stream.c"
    "$R/lib/subghz/blocks/generic.c"
    "$R/lib/subghz/blocks/math.c"
    "$R/lib/subghz/blocks/encoder.c"
    "$R/lib/subghz/blocks/decoder.c"
    "$R/lib/subghz/protocols/base.c"
    "$R/lib/subghz/protocols/bin_raw.c"
)

INCS=(
    -I "$HERE/stubs"
    -I "$R/tests/host/shim"
    -I "$R/furi"
    -I "$R/lib"
    -I "$R/lib/mlib"
    -I "$R/lib/flipper_format"
    -I "$R/lib/subghz"
    -I "$R"
)

COMMON_DEFS=(
    '-D_ATTRIBUTE(x)=__attribute__(x)'
    -DFURI_DEPRECATED=
    -DM_USE_DEBUG=0
)

compile_and_run() {
    local mode="$1"
    local out="$WORK/subghz_bin_raw_${mode}"
    local extra_cflags=()
    local extra_ldflags=()

    if [ "$mode" = "asan" ]; then
        extra_cflags=(-O1 -g "-fsanitize=address,undefined" -fno-sanitize-recover=undefined)
        extra_ldflags=("-fsanitize=address,undefined")
    else
        extra_cflags=(-O2 -DWRAP_ALLOCATORS)
        extra_ldflags=("-Wl,--wrap=calloc" "-Wl,--wrap=free")
    fi

    "${CC:-gcc}" -std=gnu17 "${extra_cflags[@]}" "${COMMON_DEFS[@]}" \
        -Wall -Wextra -Werror -Wno-format -Wno-empty-body -Wno-incompatible-pointer-types \
        "${INCS[@]}" "${SRCS[@]}" \
        "${extra_ldflags[@]}" -lm -o "$out"

    "$out"
}

compile_and_run asan
compile_and_run wrap
