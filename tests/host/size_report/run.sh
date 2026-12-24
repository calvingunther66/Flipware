#!/bin/sh
# Host tests for scripts/size_report.py and .github/workflow_data/find_size_baseline.py.
#   tests/host/size_report/run.sh
set -eu
HERE="$(cd "$(dirname "$0")" && pwd -P)"
python3 -I "$HERE/test_size_report.py" "$@"
exec python3 -I "$HERE/test_find_size_baseline.py" "$@"
