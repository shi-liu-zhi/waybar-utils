#!/bin/sh
# Quick uninstall wrapper: ./uninstall.sh [--keep-config]
set -eu
DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
if [ -x "$DIR/build/waybar-utils" ]; then
    exec "$DIR/build/waybar-utils" uninstall "$@"
fi
make -C "$DIR" >/dev/null
exec "$DIR/build/waybar-utils" uninstall "$@"
