#!/usr/bin/env bash
# Host regression test and IPC benchmark for batched ELF section table reads
# and cached .fapmeta / .fapassets spans in lib/flipper_application/elf/elf_file.c.
#   tests/host/elf_section_batch/run.sh
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
OUT="${TMPDIR:-/tmp}/elf_section_batch_test"

if [ ! -f "$R/lib/mlib/m-dict.h" ]; then
    echo "lib/mlib is not checked out: git submodule update --init lib/mlib" >&2
    exit 2
fi

EXTRA_CFLAGS_ARR=()
if [ -n "${EXTRA_CFLAGS:-}" ]; then
    read -r -a EXTRA_CFLAGS_ARR <<< "$EXTRA_CFLAGS"
fi

"${CC:-gcc}" -std=gnu17 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -Wall -Wextra -Werror \
    -Wno-pointer-to-int-cast -Wno-int-to-pointer-cast -Wno-format -Wno-incompatible-pointer-types \
    '-D_ATTRIBUTE(x)=__attribute__(x)' \
    ${EXTRA_CFLAGS_ARR[@]+"${EXTRA_CFLAGS_ARR[@]}"} \
    -I "$HERE/stubs" -I "$HERE/../shim" -I "$R/furi" \
    -I "$R/lib" -I "$R/lib/mlib" \
    "$HERE/test_elf_section_batch.c" \
    "$R/lib/flipper_application/elf/elf_file.c" \
    "$R/lib/flipper_application/flipper_application.c" \
    "$R/furi/core/string.c" \
    -o "$OUT"
"$OUT"
