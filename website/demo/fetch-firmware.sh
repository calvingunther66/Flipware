#!/bin/sh
# Downloads a Flipware release's update package for the demo image.
#
#   fetch-firmware.sh TAG OUT.tgz     TAG is a release tag, or "latest" for the
#                                     newest published release (pre-releases too)
#
# The package is checked against the release's SHA256SUMS when it has one.
# FIRMWARE_URL, if set, is used instead (a CI build's package, say; no check).
set -eu
tag="${1:?usage: fetch-firmware.sh TAG OUT.tgz}"
out="${2:?usage: fetch-firmware.sh TAG OUT.tgz}"
repo="calvingunther66/Flipware"

if [ -n "${FIRMWARE_URL:-}" ]; then
    curl -fsSL --retry 3 -o "$out" "$FIRMWARE_URL"
    echo "firmware: $FIRMWARE_URL"
    exit 0
fi

if [ "$tag" = latest ]; then
    api="https://api.github.com/repos/$repo/releases?per_page=10"
    json="$(curl -fsSL --retry 3 -H 'Accept: application/vnd.github+json' "$api")"
    tag="$(printf '%s' "$json" | jq -r '[.[] | select(.draft | not)][0].tag_name')"
fi
case "$tag" in *[!A-Za-z0-9._-]* | "") echo "bad tag: $tag" >&2; exit 2 ;; esac

base="https://github.com/$repo/releases/download/$tag"
api="https://api.github.com/repos/$repo/releases/tags/$tag"
name="$(curl -fsSL --retry 3 -H 'Accept: application/vnd.github+json' "$api" \
        | jq -r '.assets[].name | select(test("^flipper-z-f7-update-.*\\.tgz$"))' | head -n1)"
[ -n "$name" ] || { echo "release $tag has no update package" >&2; exit 1; }
curl -fsSL --retry 3 -o "$out" "$base/$name"
if curl -fsSL --retry 3 -o /tmp/SHA256SUMS "$base/SHA256SUMS" 2>/dev/null; then
    want="$(awk -v n="$name" '$2 == n || $2 == "*" n {print $1}' /tmp/SHA256SUMS)"
    have="$(sha256sum "$out" | cut -d' ' -f1)"
    [ "$want" = "$have" ] || { echo "checksum of $name does not match SHA256SUMS" >&2; exit 1; }
    echo "firmware: $tag $name (checksum ok)"
else
    echo "firmware: $tag $name (the release has no SHA256SUMS)"
fi
