#!/usr/bin/env bash
# Host regression test for SubGhz frequency analyzer idle redraw gating,
# initial trigger/state setup, and unlock view-model lock coalescing in
# applications/main/subghz/views/subghz_frequency_analyzer.c and
# applications/main/subghz/helpers/subghz_frequency_analyzer_worker.c.
#   tests/host/subghz_frequency_analyzer/run.sh
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
WORK="$(mktemp -d "${TMPDIR:-/tmp}/subghz_frequency_analyzer.XXXXXX")"
trap 'rm -rf "$WORK"' EXIT

INCS=(
    -I "$HERE/stub"
    -I "$R/tests/host/shim"
    -I "$R/furi"
    -I "$R/lib"
    -I "$R/lib/toolbox"
    -I "$R/lib/mlib"
    -I "$R/applications/services"
    -I "$R/applications/main"
    -I "$R/applications/main/subghz"
    -I "$R/applications/main/subghz/views"
    -I "$R/applications/main/subghz/helpers"
    -I "$R/lib/subghz"
    -I "$R"
)

COMMON_DEFS=(
    '-D_ATTRIBUTE(x)=__attribute__(x)'
    -DFURI_DEPRECATED=
)

CFLAGS=(
    -std=gnu17
    -O1
    -g
    "-fsanitize=address,undefined"
    -fno-sanitize-recover=undefined
)

LDFLAGS=(
    "-fsanitize=address,undefined"
)

"${CC:-gcc}" "${CFLAGS[@]}" "${COMMON_DEFS[@]}" "${INCS[@]}" \
    -Wno-incompatible-pointer-types -Wno-format \
    -c "$R/lib/toolbox/float_tools.c" -o "$WORK/float_tools.o"

"${CC:-gcc}" "${CFLAGS[@]}" "${COMMON_DEFS[@]}" "${INCS[@]}" \
    -Wall -Wextra -Werror -Wno-format \
    -c "$R/applications/main/subghz/views/subghz_frequency_analyzer.c" \
    -o "$WORK/subghz_frequency_analyzer.o"

"${CC:-gcc}" "${CFLAGS[@]}" "${COMMON_DEFS[@]}" "${INCS[@]}" \
    -Wall -Wextra -Werror -Wno-format \
    -c "$R/applications/main/subghz/helpers/subghz_frequency_analyzer_worker.c" \
    -o "$WORK/subghz_frequency_analyzer_worker.o"

"${CC:-gcc}" "${CFLAGS[@]}" "${COMMON_DEFS[@]}" "${INCS[@]}" \
    -Wall -Wextra -Werror \
    -c "$HERE/test_subghz_frequency_analyzer.c" \
    -o "$WORK/test_subghz_frequency_analyzer.o"

"${CC:-gcc}" -std=gnu17 "${LDFLAGS[@]}" \
    "$WORK/test_subghz_frequency_analyzer.o" \
    "$WORK/subghz_frequency_analyzer.o" \
    "$WORK/subghz_frequency_analyzer_worker.o" \
    "$WORK/float_tools.o" \
    -lm -o "$WORK/test_subghz_frequency_analyzer"

"$WORK/test_subghz_frequency_analyzer"
