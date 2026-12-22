#!/usr/bin/env bash
# Host test for scripts/fbt_tools/fbt_extapps.py.
#   tests/host/fbt_extapps/run.sh
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "$0")/../../.." && pwd -P)"
exec "${PYTHON:-python3}" -m unittest discover -s "$REPO_ROOT/scripts/fbt_tools" -p "test_fbt_extapps.py" -v
