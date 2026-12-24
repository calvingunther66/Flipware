#!/usr/bin/env bash
# Host test for scripts/flipper/assets (tarball, icon, dolphin, and asset_packer).
#   tests/host/flipper_assets/run.sh
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "$0")/../../.." && pwd -P)"
exec "${PYTHON:-python3}" -m unittest discover -s "$REPO_ROOT/scripts/flipper/assets" -p "test_*.py" -v
