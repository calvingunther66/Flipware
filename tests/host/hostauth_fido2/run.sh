#!/usr/bin/env bash
# Host test for scripts/hostauth-fido2/flipware_auth_fido2.py.
#   tests/host/hostauth_fido2/run.sh
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd -P)"
ROOT="$(cd "$HERE/../../.." && pwd -P)"

exec "${PYTHON:-python3}" -m unittest discover -s "$ROOT/scripts/hostauth-fido2" -p 'test_*.py' -v
