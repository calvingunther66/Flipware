#!/bin/sh
# Host test: MenuStyle enum/table/plugin consistency and async MenuStyleWorker under ASan + UBSan.
#   tests/host/menu_styles/run.sh
set -eu
HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
M="$R/applications/services/gui/modules"
OUT="${TMPDIR:-/tmp}/menu_worker_test"

python3 -I "$HERE/test_menu_styles.py" "$@"

${CC:-gcc} -std=gnu17 -O1 -g -pthread -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -Wall -Wextra -Werror -Wno-unused-parameter -Wno-unused-function -Wno-format -Wno-incompatible-pointer-types \
    '-D_ATTRIBUTE(x)=__attribute__(x)' \
    -I "$HERE/stub" -I "$HERE/../shim" -I "$R/furi" -I "$R/lib" -I "$R/lib/mlib" -I "$M" -I "$R" \
    "$HERE/test_menu_worker.c" "$R/furi/core/string.c" \
    -o "$OUT"
"$OUT"

