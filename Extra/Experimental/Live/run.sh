#!/bin/sh
# Copyright (c) Stefano Cristiano
# SPDX-License-Identifier: MIT
set -eu
cd "$(dirname "$0")/../../.."
compiler=${FTLC:-ftlc}
if [ "$compiler" = ftlc ] && ! command -v ftlc >/dev/null; then
    case "$(uname -s)-$(uname -m)" in
        Darwin-arm64) compiler=_Build/ftlc/ftlc-a64-macos ;;
        Linux-aarch64) compiler=_Build/ftlc/ftlc-a64-linux ;;
        Linux-x86_64) compiler=_Build/ftlc/ftlc-x64-linux ;;
    esac
fi
compiler=$(command -v "$compiler") || { echo "Set FTLC to the FTLC executable" >&2; exit 1; }
case "$compiler" in /*) ;; *) compiler="$PWD/$compiler" ;; esac
"$compiler" --version
if [ "${1:-}" = test ]; then
    export SC_LIVE_PORT=${SC_LIVE_PORT:-17843}
fi
output=_Build/Live
if [ -n "${SC_LIVE_PORT:-}" ]; then
    case "$SC_LIVE_PORT" in *[!0-9]*) exit 1 ;; esac
    output="_Build/Live-$SC_LIVE_PORT"
fi
mkdir -p "$output"
cd "$output"
export FTLC_NOCACHE=1
"$compiler" -std=c++23 -O3 ../../Extra/Experimental/Live/Host.cpp -o live
if [ "${1:-}" = test ]; then
    "$compiler" -std=c++23 -O3 ../../Extra/Experimental/Live/Test.cpp -o check
    ./live "$compiler" >server.log 2>&1 &
    pid=$!
    trap 'kill "$pid" 2>/dev/null || true' EXIT
    sleep 1
    cat server.log
    kill -0 "$pid"
    ./check
    exit 0
fi
exec ./live "$compiler"
