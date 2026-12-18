#!/usr/bin/env bash
set -euo pipefail
REPO_ROOT="$(cd "$(dirname "$0")/../../.." && pwd)"
"${PYTHON:-python3}" -m unittest discover -s "$REPO_ROOT/scripts/flipper" -p "test_storage.py" -v
