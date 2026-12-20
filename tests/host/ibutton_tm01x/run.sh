#!/bin/sh
# Host test for TM01x Cyfral and Metakom write routines, misc protocol group
# write_id / comparator readback verification, and write-target gating.
#   tests/host/ibutton_tm01x/run.sh
set -eu
HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
OUT="${TMPDIR:-/tmp}/ibutton_tm01x_test"
${CC:-gcc} -std=gnu17 -D_GNU_SOURCE -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -Wall -Wextra -Werror -Wno-unused-function -Wno-unused-const-variable \
    -Wno-incompatible-pointer-types -Wno-unused-parameter -Wno-unused-variable \
    '-D_ATTRIBUTE(x)=__attribute__(x)' \
    -I "$HERE/stubs" -I "$HERE/../shim" \
    -I "$R" -I "$R/furi" -I "$R/lib" -I "$R/lib/mlib" \
    "$HERE/test_ibutton_tm01x.c" \
    "$R/lib/ibutton/protocols/blanks/tm01x.c" \
    "$R/lib/ibutton/protocols/misc/protocol_cyfral.c" \
    "$R/lib/ibutton/protocols/misc/protocol_metakom.c" \
    "$R/lib/ibutton/protocols/misc/protocol_group_misc_defs.c" \
    "$R/lib/ibutton/protocols/misc/protocol_group_misc.c" \
    "$R/lib/ibutton/ibutton_worker_modes.c" \
    "$R/lib/ibutton/ibutton_key.c" \
    "$R/lib/toolbox/protocols/protocol_dict.c" \
    "$R/lib/bit_lib/bit_lib.c" \
    "$R/furi/core/string.c" \
    -o "$OUT"
"$OUT"
