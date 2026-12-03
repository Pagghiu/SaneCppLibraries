#!/bin/sh
set -eu

SCRIPT_DIR=$(cd -- "$(dirname -- "$0")" 2>/dev/null && pwd)
REPO_ROOT=$(cd -- "$SCRIPT_DIR/../.." 2>/dev/null && pwd)
CONFIGURATION=${1:-Debug}

cd "$REPO_ROOT"
./SC.sh build compile SCTest "$CONFIGURATION"
if [ "$(uname -s)" = "Linux" ]; then
    ./SC.sh build run SCTest "$CONFIGURATION" -- \
        --test "TlsTest" --test-section "OpenSSL3 boundary mutation corpus"
else
    echo "Skipping the OpenSSL3 stream corpus: it is mandatory on Linux and not applicable on $(uname -s)."
fi
./SC.sh build run SCTest "$CONFIGURATION" -- \
    --test "HttpsTest" --test-section "URL authority mutation corpus"

echo "Applicable TLS and HTTPS boundary mutation targets passed ($CONFIGURATION)."
