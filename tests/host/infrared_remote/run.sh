#!/bin/sh
# Host regression test and I/O benchmark for InfraredRemote
# (applications/main/infrared/infrared_remote.c).
#   tests/host/infrared_remote/run.sh
set -eu
HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
E="$R/lib/infrared/encoder_decoder"
OUT="${TMPDIR:-/tmp}/infrared_remote_test"
${CC:-gcc} -std=gnu17 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-sanitize=alignment \
    -Wall -Wextra -Werror -Wno-format -Wno-incompatible-pointer-types -Wno-unused-parameter -Wno-unused-variable \
    '-D_ATTRIBUTE(x)=__attribute__(x)' \
    '-DM_ASSERT(x)=((void)0)' \
    -I "$HERE" -I "$HERE/../shim" -I "$R/furi" -I "$R/lib" -I "$R/lib/mlib" \
    -I "$E" -I "$R" \
    "$HERE/test_infrared_remote.c" \
    "$R/applications/main/infrared/infrared_remote.c" \
    "$R/lib/infrared/signal/infrared_signal.c" \
    "$E"/*.c "$E"/*/*.c \
    "$R/furi/core/string.c" \
    "$R/lib/toolbox/hex.c" \
    "$R/lib/toolbox/path.c" \
    "$R/lib/toolbox/strint.c" \
    "$R/lib/toolbox/stream/stream.c" \
    "$R/lib/toolbox/stream/string_stream.c" \
    "$R/lib/toolbox/stream/file_stream.c" \
    "$R/lib/toolbox/stream/buffered_file_stream.c" \
    "$R/lib/toolbox/stream/stream_cache.c" \
    "$R/lib/flipper_format/flipper_format.c" \
    "$R/lib/flipper_format/flipper_format_stream.c" \
    -lm -o "$OUT"
"$OUT" "$@"
