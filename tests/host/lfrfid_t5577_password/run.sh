#!/bin/sh
# Host test for T5577 password write order, SD dictionaries, verified clear,
# downlink password sniffer, and tag test.
#   tests/host/lfrfid_t5577_password/run.sh
set -eu
HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
OUT="${TMPDIR:-/tmp}/lfrfid_t5577_password_test"
${CC:-gcc} -std=gnu17 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -Wall -Wextra -Werror -Wno-format -Wno-incompatible-pointer-types -Wno-unused-parameter -Wno-unused-variable \
    -include math.h '-D_ATTRIBUTE(x)=__attribute__(x)' \
    '-DM_ASSERT(x)=((void)0)' \
    -I "$HERE" -I "$R/tests/host/lfrfid_t5577_dump" -I "$R/tests/host/infrared_remote" -I "$HERE/../shim" \
    -I "$R/furi" -I "$R/lib" -I "$R/lib/bit_lib" -I "$R/lib/mlib" -I "$R" \
    -I "$R/applications/main/lfrfid" \
    "$HERE/test_t5577_password.c" \
    "$R/lib/lfrfid/tools/t5577.c" \
    "$R/applications/main/lfrfid/t5577_password_dict.c" \
    "$R/applications/main/lfrfid/t5577_clear.c" \
    "$R/applications/main/lfrfid/t5577_sniffer.c" \
    "$R/applications/main/lfrfid/t5577_tag_test.c" \
    "$R/lib/toolbox/keys_dict.c" \
    "$R/lib/toolbox/args.c" \
    "$R/lib/toolbox/manchester_decoder.c" \
    "$R/lib/bit_lib/bit_lib.c" \
    "$R/furi/core/string.c" \
    "$R/lib/toolbox/hex.c" \
    "$R/lib/toolbox/strint.c" \
    "$R/lib/toolbox/stream/stream.c" \
    "$R/lib/toolbox/stream/string_stream.c" \
    "$R/lib/toolbox/stream/file_stream.c" \
    "$R/lib/toolbox/stream/buffered_file_stream.c" \
    "$R/lib/toolbox/stream/stream_cache.c" \
    -lm -o "$OUT"
"$OUT" "$@"
