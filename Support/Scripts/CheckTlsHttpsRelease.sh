#!/bin/sh
set -eu

SCRIPT_DIR=$(cd -- "$(dirname -- "$0")" 2>/dev/null && pwd)
REPO_ROOT=$(cd -- "$SCRIPT_DIR/../.." 2>/dev/null && pwd)
CONFIGURATION=${1:-Debug}
PORT_OFFSET=${SC_TLS_HTTPS_RELEASE_PORT_OFFSET:-900}

case "$CONFIGURATION" in
Debug|Release) ;;
*)
    echo "Usage: $0 [Debug|Release]" >&2
    exit 2
    ;;
esac

cd "$REPO_ROOT"
./SC.sh build compile SCTest "$CONFIGURATION"
if [ "$(uname -s)" = Darwin ]; then
    ./SC.sh build run SCTest "$CONFIGURATION" -- --test "TlsTest" \
        --test-section "native server runtime required" --port-offset "$PORT_OFFSET"
fi
./SC.sh build run SCTest "$CONFIGURATION" -- --test "TlsTest" --port-offset "$PORT_OFFSET"
./SC.sh build run SCTest "$CONFIGURATION" -- --test "HttpsTest" --port-offset "$((PORT_OFFSET + 100))"

for SECTION in \
    "delayed encrypted write cannot borrow a closed transport" \
    "shared pool recovers receive after delayed encrypted write" \
    "shared pool recovers plaintext after write finish" \
    "shared pool resumes upstream receive after write drain" \
    "shared pool resumes upstream receive after write finish" \
    "close during encrypted finish dispatch retires shutdown" \
    "close during handshake drain dispatch retires copied listener" \
    "narrow-string providers reject UTF16 options"
do
    ./SC.sh build run SCTest "$CONFIGURATION" -- --test "TlsTest" --test-section "$SECTION" \
        --port-offset "$PORT_OFFSET"
done

"$SCRIPT_DIR/CheckTlsProviderABI.sh"
"$SCRIPT_DIR/CheckTlsBoundaryFuzz.sh" "$CONFIGURATION"
SC_ASYNC_WEB_SERVER_FAILURE_PORT=$((PORT_OFFSET + 18931)) \
    "$SCRIPT_DIR/CheckAsyncWebServerWebSocketFailure.sh" "$CONFIGURATION"

case "$(uname -s)" in
Darwin)
    ./SC.sh build run SCTest "$CONFIGURATION" -- \
        --test "HttpsTest" --test-section "Secure Transport system trust interoperability" \
        --port-offset "$((PORT_OFFSET + 200))"
    SC_HTTPS_INTEROP_PORT_OFFSET=$((PORT_OFFSET + 300)) \
        "$SCRIPT_DIR/CheckHttpsIndependentClients.sh" "$CONFIGURATION"
    ;;
Linux)
    ./SC.sh build run SCTest "$CONFIGURATION" -- \
        --test "TlsTest" --test-section "Linux providers explicit protocol versions" \
        --port-offset "$PORT_OFFSET"
    ./SC.sh build run SCTest "$CONFIGURATION" -- \
        --test "HttpsTest" --test-section "Linux providers system trust interoperability" \
        --port-offset "$((PORT_OFFSET + 200))"
    "$SCRIPT_DIR/CheckTlsProviderFailures.sh" "$CONFIGURATION"
    SC_HTTPS_INTEROP_PORT_OFFSET=$((PORT_OFFSET + 300)) \
        "$SCRIPT_DIR/CheckHttpsIndependentClients.sh" "$CONFIGURATION"
    ;;
*)
    echo "Unsupported POSIX release-gate host: $(uname -s)" >&2
    exit 1
    ;;
esac

echo "TLS and HTTPS release gates passed on $(uname -s) ($CONFIGURATION)."
