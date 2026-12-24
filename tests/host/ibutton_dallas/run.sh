#!/bin/sh
# Host test for all six Dallas iButton protocols and dallas_common callbacks.
#   tests/host/ibutton_dallas/run.sh
set -eu
HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
OUT="${TMPDIR:-/tmp}/ibutton_dallas_test"
"${CC:-gcc}" -std=gnu17 -D_GNU_SOURCE -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -Wall -Wextra -Werror -Wno-format -Wno-unused-function -Wno-unused-const-variable \
    '-D_ATTRIBUTE(x)=__attribute__(x)' \
    '-DM_ASSERT(x)=((void)0)' \
    -I "$HERE/stubs" -I "$HERE/../buffered_stream_io" -I "$HERE/../shim" \
    -I "$R" -I "$R/furi" -I "$R/lib" -I "$R/lib/mlib" -I "$R/lib/flipper_format" \
    "$HERE/test_ibutton_dallas.c" \
    "$R/lib/ibutton/protocols/dallas/dallas_common.c" \
    "$R/lib/ibutton/protocols/dallas/protocol_ds1990.c" \
    "$R/lib/ibutton/protocols/dallas/protocol_ds1420.c" \
    "$R/lib/ibutton/protocols/dallas/protocol_ds_generic.c" \
    "$R/lib/ibutton/protocols/dallas/protocol_ds1992.c" \
    "$R/lib/ibutton/protocols/dallas/protocol_ds1996.c" \
    "$R/lib/ibutton/protocols/dallas/protocol_ds1971.c" \
    "$R/lib/one_wire/maxim_crc.c" \
    "$R/lib/toolbox/pretty_format.c" \
    "$R/lib/toolbox/hex.c" \
    "$R/lib/toolbox/strint.c" \
    "$R/lib/toolbox/stream/stream.c" \
    "$R/lib/toolbox/stream/string_stream.c" \
    "$R/lib/flipper_format/flipper_format.c" \
    "$R/lib/flipper_format/flipper_format_stream.c" \
    "$R/furi/core/string.c" \
    -o "$OUT"
"$OUT"
