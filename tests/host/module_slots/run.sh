#!/bin/sh
# Host test for scripts/audit_slot_imports.py and the module-slot ABI/resolver.
#   tests/host/module_slots/run.sh
set -eu
HERE="$(cd "$(dirname "$0")" && pwd -P)"
ROOT="$(cd "$HERE/../../.." && pwd -P)"
python3 -I "$HERE/test_module_slots.py" "$@"

CC="${CC:-cc}"
TMP_DIR="$(mktemp -d -t test_module_slot.XXXXXX)"
trap 'rm -rf "$TMP_DIR"' EXIT

# test_module_slot_flash.c includes module_slot.c itself, to reach its state
"$CC" -std=gnu11 -Wall -Wextra -Werror -g -O1 -fsanitize=address,undefined \
    -I"$HERE/shim" \
    -I"$ROOT/lib" \
    -I"$ROOT/lib/flipper_application/elf" \
    -I"$ROOT/targets/f7/furi_hal" \
    "$HERE/test_module_slot_flash.c" \
    -o "$TMP_DIR/flash"
"$TMP_DIR/flash"

"$CC" -std=gnu11 -Wall -Wextra -Werror -fsanitize=address,undefined -DFURI_RAM_EXEC \
    -I"$HERE/shim" \
    -I"$ROOT/lib" \
    -I"$ROOT/lib/flipper_application/elf" \
    -I"$ROOT/lib/flipper_application/module_slots" \
    "$HERE/test_module_slot_abi.c" \
    "$ROOT/lib/flipper_application/module_slots/module_slot.c" \
    -o "$TMP_DIR/abi"
"$TMP_DIR/abi"
