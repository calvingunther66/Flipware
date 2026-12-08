#!/bin/sh
# Host test for scripts/audit_slot_imports.py and the module-slot ABI/resolver.
#   tests/host/module_slots/run.sh
set -eu
HERE="$(cd "$(dirname "$0")" && pwd -P)"
ROOT="$(cd "$HERE/../../.." && pwd -P)"
python3 -I "$HERE/test_module_slots.py" "$@"

CC="${CC:-cc}"
TMP_BIN="$(mktemp -t test_module_slot_abi.XXXXXX)"
trap 'rm -f "$TMP_BIN"' EXIT

"$CC" -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -DMODULE_SLOT_HOST_TEST \
    -I"$ROOT/lib" \
    -I"$ROOT/lib/flipper_application/elf" \
    -I"$ROOT/lib/flipper_application/module_slots" \
    "$HERE/test_module_slot_abi.c" \
    "$ROOT/lib/flipper_application/module_slots/module_slot.c" \
    -o "$TMP_BIN"
"$TMP_BIN"
