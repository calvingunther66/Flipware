#!/usr/bin/env bash
# Host test for internal 128-bit SubGhz generic helpers in lib/subghz/blocks/generic.c
# and their use in kinggates_stylo_4k, beninca_arc, and jarolift under ASan + UBSan.
#   tests/host/subghz_generic_128/run.sh
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
WORK="$(mktemp -d "${TMPDIR:-/tmp}/subghz_generic_128.XXXXXX")"
trap 'rm -rf "$WORK"' EXIT
OUT="$WORK/subghz_generic_128_test"

SRCS=(
    "$HERE/test_subghz_generic_128.c"
    "$R/furi/core/string.c"
    "$R/lib/toolbox/hex.c"
    "$R/lib/toolbox/strint.c"
    "$R/lib/toolbox/stream/stream.c"
    "$R/lib/toolbox/stream/string_stream.c"
    "$R/lib/flipper_format/flipper_format.c"
    "$R/lib/flipper_format/flipper_format_stream.c"
    "$R/lib/subghz/blocks/generic.c"
    "$R/lib/subghz/blocks/math.c"
    "$R/lib/subghz/blocks/encoder.c"
    "$R/lib/subghz/blocks/decoder.c"
    "$R/lib/subghz/blocks/custom_btn.c"
    "$R/lib/subghz/protocols/keeloq_common.c"
    "$R/lib/subghz/protocols/aes_common.c"
    "$R/lib/subghz/protocols/kinggates_stylo_4k.c"
    "$R/lib/subghz/protocols/beninca_arc.c"
    "$R/lib/subghz/protocols/jarolift.c"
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

"${CC:-gcc}" -std=gnu17 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -Wall -Wextra -Werror -Wno-format -Wno-empty-body -Wno-incompatible-pointer-types \
    '-D_ATTRIBUTE(x)=__attribute__(x)' -DFURI_DEPRECATED= \
    -DM_USE_DEBUG=0 \
    "${INCS[@]}" "${SRCS[@]}" \
    -o "$OUT"

"$OUT"
