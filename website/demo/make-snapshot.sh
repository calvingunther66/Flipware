#!/bin/sh
# Boots the firmware once, while the image is built, and saves the device as a
# snapshot of its desktop: a visitor's Flipper then starts in a few seconds
# instead of booting and installing. If anything here fails the image is still
# good, only without the snapshot (bridge.py boots the firmware from cold).
#
#   make-snapshot.sh FIRMWARE.tgz
set -u
fw="${1:?usage: make-snapshot.sh FIRMWARE.tgz}"
cd "${FLIPPEREMU_HOME:-/opt/flipperemu}" || exit 1
fe() { ./flipperemu -d demo "$@"; }

fail() {
    echo "make-snapshot: $1; the image gets no snapshot" >&2
    fe stop >/dev/null 2>&1
    rm -rf devices/demo/snapshots
    exit 0
}

fe run -f "$fw" --headless --detach --audio none || fail "the emulator did not start"
fe wait --timeout 300 || fail "the firmware's CLI never answered"
# the first-start scene, then the desktop
sleep 5
fe press back
sleep 3
fe shot --text
fe snapshot save demo || fail "no snapshot"
fe stop
ls -la devices/demo/snapshots
