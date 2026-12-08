#!/bin/sh
# Host test: MenuStyle enum entries match menu.c's plugin table, plugin sources, and application.fam.
#   tests/host/menu_styles/run.sh
set -eu
HERE="$(cd "$(dirname "$0")" && pwd -P)"
exec python3 -I "$HERE/test_menu_styles.py" "$@"
