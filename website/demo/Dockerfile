# The demo container: FlipperEmu (QEMU with the Flipper Zero board) running a
# Flipware release, and bridge.py in front of it. One per visitor.
#
#   docker build -t flipware-demo website/demo
#   docker build --build-arg FIRMWARE_TAG=flpw-003 -t flipware-demo website/demo
#   docker run --rm -p 8080:8080 flipware-demo     # then ws://localhost:8080/ws
#
# `wrangler deploy` builds it too (wrangler.jsonc). About 15 minutes the first
# time (QEMU), a few with only the firmware changed.

# The FlipperEmu commit to build: the one Flipware's emulator CI uses
# (.github/emulator/flipperemu.pin; a test keeps the two the same).
ARG FLIPPEREMU_REF=f1791e30a545cdaa8e9f642e4de48494321ddf8c

FROM python:3.13-bookworm AS build
ARG FLIPPEREMU_REF
ARG DEBIAN_FRONTEND=noninteractive

# What FlipperEmu's scripts/setup_qemu.sh needs (see .github/emulator/Dockerfile)
RUN apt-get update \
 && apt-get install -y --no-install-recommends \
        build-essential ca-certificates curl flex bison git gnupg libfdt-dev \
        libglib2.0-dev libgtk-3-dev libpixman-1-dev libslirp-dev ninja-build \
        patch pkg-config xz-utils \
 && rm -rf /var/lib/apt/lists/*

RUN test -n "$FLIPPEREMU_REF" \
 && git clone --quiet https://github.com/calvingunther66/FlipperEmu /opt/flipperemu \
 && git -C /opt/flipperemu checkout --quiet "$FLIPPEREMU_REF"
WORKDIR /opt/flipperemu
RUN scripts/setup_qemu.sh \
 && find build -name '*.o' -delete \
 && rm -rf third_party/*.tar.xz third_party/*.tar.xz.sig .git
RUN build/qemu/qemu-system-arm -M help | grep -q flipper


FROM python:3.13-slim-bookworm
ARG DEBIAN_FRONTEND=noninteractive
# FIRMWARE_TAG: a Flipware release tag, or "latest". FIRMWARE_URL: a package
# from somewhere else (a CI build's), which wins.
ARG FIRMWARE_TAG=flpw-002
ARG FIRMWARE_URL=

# QEMU's libraries (it is built with GTK, which a headless run does not use but
# the loader wants), and what FlipperEmu's headless device needs: dosfstools and
# mtools make the SD card image, Pillow and numpy are its screenshot tools.
RUN apt-get update \
 && apt-get install -y --no-install-recommends \
        libgtk-3-0 libglib2.0-0 libpixman-1-0 libfdt1 libslirp0 \
        dosfstools mtools procps curl jq ca-certificates \
 && rm -rf /var/lib/apt/lists/*

COPY requirements.txt /tmp/requirements.txt
RUN pip install --no-cache-dir --require-hashes -r /tmp/requirements.txt \
 && rm -f /tmp/requirements.txt

COPY --from=build /opt/flipperemu /opt/flipperemu
# Nothing may be missing, or the first visitor finds out.
RUN ! ldd /opt/flipperemu/build/qemu/qemu-system-arm | grep 'not found' \
 && /opt/flipperemu/build/qemu/qemu-system-arm -M help | grep -q flipper \
 && /opt/flipperemu/flipperemu --help > /dev/null

COPY fetch-firmware.sh make-snapshot.sh bridge.py /opt/demo/
RUN FIRMWARE_URL="$FIRMWARE_URL" /opt/demo/fetch-firmware.sh "$FIRMWARE_TAG" /opt/demo/firmware.tgz \
 && /opt/demo/make-snapshot.sh /opt/demo/firmware.tgz

ENV PORT=8080 FLIPPEREMU_HOME=/opt/flipperemu
EXPOSE 8080
CMD ["python3", "-u", "/opt/demo/bridge.py"]
