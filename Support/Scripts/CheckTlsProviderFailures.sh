#!/bin/sh
set -eu

SCRIPT_DIR=$(cd -- "$(dirname -- "$0")" 2>/dev/null && pwd)
REPO_ROOT=$(cd -- "$SCRIPT_DIR/../.." 2>/dev/null && pwd)
CONFIGURATION=${1:-Debug}
TMP_DIR=$(mktemp -d)
trap 'rm -rf "$TMP_DIR"' EXIT HUP INT TERM

INCOMPLETE_DIR="$TMP_DIR/incomplete"
UNAVAILABLE_DIR="$TMP_DIR/unavailable"
NO_PROVIDER_DIR="$TMP_DIR/no-provider"
mkdir -p "$INCOMPLETE_DIR" "$UNAVAILABLE_DIR" "$NO_PROVIDER_DIR"

INCOMPLETE_SOURCE="$REPO_ROOT/Support/CompileTests/TlsIncompleteProvider.c"
DEPENDENCY_SOURCE="$REPO_ROOT/Support/CompileTests/TlsMissingDependency.c"
UNAVAILABLE_SOURCE="$REPO_ROOT/Support/CompileTests/TlsUnavailableProvider.c"

cc -shared -fPIC "$INCOMPLETE_SOURCE" -Wl,-soname,libgnutls.so.30 -o "$INCOMPLETE_DIR/libgnutls.so.30"

cc -shared -fPIC "$DEPENDENCY_SOURCE" -Wl,-soname,libsc_tls_missing_dependency.so \
    -o "$UNAVAILABLE_DIR/libsc_tls_missing_dependency.so"
cc -shared -fPIC "$UNAVAILABLE_SOURCE" -L"$UNAVAILABLE_DIR" -Wl,--no-as-needed -lsc_tls_missing_dependency \
    -Wl,-rpath,'$ORIGIN' -Wl,-soname,libgnutls.so.30 -o "$UNAVAILABLE_DIR/libgnutls.so.30"
rm "$UNAVAILABLE_DIR/libsc_tls_missing_dependency.so"

for LIBRARY in libgnutls.so.30 libssl.so.3 libcrypto.so.3; do
    cp "$INCOMPLETE_DIR/libgnutls.so.30" "$NO_PROVIDER_DIR/$LIBRARY"
done

cd "$REPO_ROOT"
./SC.sh build compile SCTest "$CONFIGURATION"

./SC.sh build run SCTest "$CONFIGURATION" -- \
    --test "TlsTest" --test-section "OpenSSL required symbols"

LD_LIBRARY_PATH="$UNAVAILABLE_DIR" ./SC.sh build run SCTest "$CONFIGURATION" -- \
    --test "TlsTest" --test-section "Linux unavailable GnuTLS provider"
LD_LIBRARY_PATH="$INCOMPLETE_DIR" ./SC.sh build run SCTest "$CONFIGURATION" -- \
    --test "TlsTest" --test-section "Linux incomplete GnuTLS provider recovers"
LD_LIBRARY_PATH="$NO_PROVIDER_DIR" ./SC.sh build run SCTest "$CONFIGURATION" -- \
    --test "TlsTest" --test-section "Linux incomplete providers reject Auto"

echo "TLS provider failure-path checks passed ($CONFIGURATION)."
