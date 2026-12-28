#!/bin/sh
# Copyright (c) Stefano Cristiano
# SPDX-License-Identifier: MIT
set -eu

cd "$(dirname "$0")/../../.."
PORT_OFFSET=${SC_TEST_NETWORK_OFFSET:-4100}
export SC_NETWORK_PEER="$PWD/Extra/Experimental/TlsNetworkFramework/Tests/NetworkPeer.mjs"
command -v node >/dev/null || { echo "Node.js is required for the independent peer" >&2; exit 1; }
case ${1:-both} in
    both) configs="Debug Release" ;;
    Debug|Release) configs=$1 ;;
    *) echo "Expected Debug or Release" >&2; exit 1 ;;
esac
case ${2:-full} in
    full|--smoke) ;;
    *) echo "Expected --smoke" >&2; exit 1 ;;
esac
log=$(mktemp)
trap 'rm -f "$log"' EXIT

section() {
    if ! ./SC.sh build run SCTlsNetworkTest "$config" -- --test "$1" --test-section "$2" \
        --port-offset "$PORT_OFFSET" >"$log" 2>&1 || ! grep -Eq 'TOTAL Succeeded = [1-9][0-9]*$' "$log"; then
        cat "$log"
        echo "Failed or missing section: $2" >&2
        exit 1
    fi
    echo "$config: $2 passed"
}

for config in $configs; do
    ./SC.sh build compile SCTlsNetworkTest "$config"
    section TlsTest "Private CA verification matrix"
    section TlsTest "Network.framework runtime loads without transport side effects"
    section TlsTest "Network.framework imports a memory-only server identity"
    section TlsTest "Network.framework production event ring is bounded"
    section TlsTest "Network.framework connection waits for cancellation barrier"
    section TlsTest "Network.framework listener waits for cancellation barrier"
    section TlsTest "Network.framework private transport exchanges plaintext"
    section HttpsTest "Network framework adapters serve HTTPS keep-alive"
    section HttpsTest "portable HTTPS server lifecycle"
    section HttpsTest "fixed TLS13 server reuses concurrent connections"
    node Extra/Experimental/TlsNetworkFramework/Tests/NetworkServer.mjs "$config" "$PORT_OFFSET"
    section HttpsTest "Network framework TLS13 server rejects TLS12 and recovers"
    if [ "${2:-full}" != --smoke ]; then
        section HttpsTest "Network framework HTTPS connection stress"
    fi
done
