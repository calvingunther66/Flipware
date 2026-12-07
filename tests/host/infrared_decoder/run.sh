#!/bin/sh
# Host test for the Infrared encoders and decoders (lib/infrared/encoder_decoder): every
# protocol round-trips, and three million random timings run through the decoders under
# AddressSanitizer and UndefinedBehaviorSanitizer without a memory error (roadmap 1.9, #123).
# Alignment checks are off: the decoders read uint32_t from a byte array, which the
# Cortex-M4 does in hardware.
#   tests/host/infrared_decoder/run.sh
set -eu
HERE="$(cd "$(dirname "$0")" && pwd -P)"
R="$(cd "$HERE/../../.." && pwd -P)"
E="$R/lib/infrared/encoder_decoder"
OUT="${TMPDIR:-/tmp}/infrared_decoder_test"
${CC:-gcc} -std=gnu17 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-sanitize=alignment \
    -Wall -Wno-unused-parameter -Wno-format \
    -I "$HERE/../shim" -I "$R/furi" -I "$R/lib" -I "$R/lib/mlib" -I "$E" \
    "$HERE/test_infrared_decoder.c" \
    "$E"/*.c "$E"/*/*.c \
    -lm -o "$OUT"
"$OUT"
