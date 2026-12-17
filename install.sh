#!/bin/sh
# Quick install wrapper: ./install.sh [--deps]
set -eu
DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
exec "$DIR/bin/waybar-utils" install "$@"
