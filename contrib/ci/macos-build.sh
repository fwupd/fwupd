#!/usr/bin/env bash
set -e
set -x

export PKG_CONFIG_PATH="/opt/homebrew/Cellar/readline/8.2.13/lib/pkgconfig:$PKG_CONFIG_PATH"

mkdir -p build-macos && cd build-macos
meson setup .. \
    -Dbuild=standalone \
    -Dman=false \
    -Dlibxmlb:gtkdoc=false \
    "$@"
