#!/bin/sh
# Host test of VGM Bench: how it keeps captures, draws and measures them, and
# what its decoders make of signals from the VGM firmware's own generator.
#   tests/host/vgm_bench/run.sh
set -eu
HERE="$(cd "$(dirname "$0")" && pwd -P)"
APP="$(cd "$HERE/../../../applications/system/vgm_bench" && pwd -P)"
OUT="${TMPDIR:-/tmp}/vgm_bench_test"
${CC:-gcc} -std=gnu17 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -Wall -Wextra -Werror \
    -I "$HERE" -I "$HERE/stubs" -I "$APP" \
    "$APP/helpers/bench_capture.c" "$APP/helpers/bench_wave.c" "$APP/helpers/bench_vcd.c" \
    "$APP/plugins/uart.c" "$APP/plugins/i2c.c" "$APP/plugins/spi.c" "$APP/plugins/one_wire.c" \
    "$HERE/bench_synth.c" "$HERE/test_vgm_bench.c" \
    -o "$OUT"
"$OUT"
