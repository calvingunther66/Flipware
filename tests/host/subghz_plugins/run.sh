#!/bin/sh
# Host test: the Sub-GHz plugin bundle table matches the plugin sources and the app manifest,
# plus C regression tests for deferred plugin selection and loader fast paths.
#   tests/host/subghz_plugins/run.sh
set -eu
HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
python3 -I "$HERE/test_subghz_plugins.py" "$@"

OUT="${TMPDIR:-/tmp}/subghz_loader_fast_paths_test"
${CC:-gcc} -std=gnu17 -O0 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -Wall -Wextra -Werror \
    -I "$HERE/stub" \
    -I "$R/applications/main/subghz/helpers" \
    -I "$R/applications/main/subghz/plugins" \
    -I "$R/lib/subghz" \
    -I "$R" \
    "$HERE/test_subghz_loader_fast_paths.c" \
    "$R/applications/main/subghz/helpers/subghz_plugins.c" \
    "$R/applications/main/subghz/helpers/subghz_plugins_table.c" \
    "$R/applications/main/subghz/helpers/subghz_txrx.c" \
    "$R/lib/subghz/environment.c" \
    "$R/lib/subghz/registry.c" \
    -o "$OUT"
"$OUT"
