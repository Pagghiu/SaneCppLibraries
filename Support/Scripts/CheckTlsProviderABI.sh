#!/bin/sh
set -eu

SCRIPT_DIR=$(cd -- "$(dirname -- "$0")" 2>/dev/null && pwd)
REPO_ROOT=$(cd -- "$SCRIPT_DIR/../.." 2>/dev/null && pwd)
TEST_FILE="$REPO_ROOT/Support/CompileTests/TlsProviderABIProbe.cpp"
CXX=${CXX:-clang++}

case "$(uname -s)" in
Darwin)
    OPENSSL_ROOT=${SC_TLS_OPENSSL_INCLUDE_ROOT:-}
    if [ -z "$OPENSSL_ROOT" ] && command -v brew >/dev/null 2>&1; then
        OPENSSL_ROOT=$(brew --prefix openssl@3 2>/dev/null || true)
    fi
    if [ -z "$OPENSSL_ROOT" ] || [ ! -f "$OPENSSL_ROOT/include/openssl/ssl.h" ]; then
        echo "OpenSSL 3 headers are required for the Apple TLS provider ABI probe." >&2
        echo "Set SC_TLS_OPENSSL_INCLUDE_ROOT to an OpenSSL 3 installation prefix." >&2
        exit 1
    fi
    "$CXX" -std=c++14 -fsyntax-only -Wno-deprecated-declarations -I"$OPENSSL_ROOT/include" "$TEST_FILE"
    ;;
Linux)
    INCLUDE_ROOT=${SC_TLS_PROVIDER_INCLUDE_ROOT:-/usr}
    INCLUDE_FLAGS="-I$INCLUDE_ROOT/include"
    for CONFIG_HEADER in "$INCLUDE_ROOT"/include/*/openssl/opensslconf.h; do
        if [ -f "$CONFIG_HEADER" ]; then
            CONFIG_INCLUDE=$(dirname "$(dirname "$CONFIG_HEADER")")
            INCLUDE_FLAGS="$INCLUDE_FLAGS -I$CONFIG_INCLUDE"
            break
        fi
    done
    # Provider headers are a maintainer-only input to this probe, never a Tls build dependency.
    # shellcheck disable=SC2086
    "$CXX" -std=c++14 -fsyntax-only $INCLUDE_FLAGS "$TEST_FILE"
    ;;
*)
    echo "Unsupported host for TLS provider ABI probe: $(uname -s)" >&2
    exit 1
    ;;
esac

echo "TLS provider ABI probe passed."
