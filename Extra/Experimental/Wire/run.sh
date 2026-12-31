#!/bin/sh
set -eu
cd "$(dirname "$0")/../../.."
src=$PWD/Extra/Experimental/Wire
source_dir=${FTLC_SOURCE:-$HOME/Developer/Github/ftlc}
revision=$(git -C "$source_dir" rev-parse HEAD)
build=$PWD/_Build/SaneWire
compiler="$build/compiler-$revision"
case $(uname) in Darwin) target=macos;; Linux) target=linux;; esac
export FTLC=${FTLC:-$PWD/_Build/ftlc/ftlc-a64-$target}
if [ ! -f "$compiler/ready" ] || [ ! -x "$compiler/ftlc-plugins" ] || ! cmp -s "$src/Plugin.cpp" "$compiler/ready"; then
    mkdir -p "$compiler"
    git -C "$source_dir" archive "$revision" | tar -xf - -C "$compiler"
    cp "$src/Plugin.cpp" "$compiler/plugins/wire.cpp"
    echo '#include "wire.cpp"' > "$compiler/plugins/ftlc_plugins.inc"
    sh "$compiler/plugins/build.sh"
    cp "$src/Plugin.cpp" "$compiler/ready"
fi
port=${WIRE_PORT:-17890}
if [ "${1:-}" = --test ]; then port=${WIRE_PORT:-17896}; fi
case $port in ''|*[!0-9]*) exit 1 ;; esac
[ "$port" -ge 1024 ] && [ "$port" -le 65535 ] || exit 1
session="$build/vec2-$port"
if [ "${1:-}" = --test ]; then session=$(mktemp -d "$build/test.XXXXXX"); fi
mkdir -p "$session"
cp "$src/index.html" "$src/preset.json" "$session/"
"$compiler/ftlc-plugins" -std=c++23 -O3 -I. -DWIRE_PORT="$port" "$src/Host.cpp" -o "$session/server"
cd "$session"
export FTLC_NOCACHE=1
if [ "${1:-}" = --test ]; then
    exec sh "$src/test.sh" "$compiler/ftlc-plugins" "$src" "$port"
fi
echo "http://127.0.0.1:$port/   Watching $src/Panel.h"
exec ./server "$compiler/ftlc-plugins" "$src/Panel.h"
