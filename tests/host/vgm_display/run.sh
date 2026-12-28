#!/bin/sh
# Host tests for scripts/vgm_display.py, the computer's viewer of the VGM desktop.
#   tests/host/vgm_display/run.sh
set -eu
HERE="$(cd "$(dirname "$0")" && pwd -P)"
exec "${PYTHON:-python3}" -I "$HERE/test_vgm_display.py" "$@"
