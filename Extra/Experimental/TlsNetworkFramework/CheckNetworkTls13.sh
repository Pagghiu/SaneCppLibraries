#!/bin/sh
# Copyright (c) Stefano Cristiano
# SPDX-License-Identifier: MIT
set -eu

cd "$(dirname "$0")/../../.."
PORT_OFFSET=${SC_TEST_NETWORK_OFFSET:-4100}
export SC_NETWORK_PEER="$PWD/Extra/Experimental/TlsNetworkFramework/Tests/NetworkPeer.mjs"
command -v node >/dev/null || { echo "Node.js is required for the independent peer" >&2; exit 1; }

section() {
    ./SC.sh build run SCTlsNetworkTest "$config" -- --test "$1" --test-section "$2" \
        --port-offset "$PORT_OFFSET"
}

for config in Debug Release; do
    ./SC.sh build compile SCTlsNetworkTest "$config"
    section TlsTest "Network.framework runtime loads without transport side effects"
    section TlsTest "Network.framework imports a memory-only server identity"
    section TlsTest "Network.framework production event ring is bounded"
    section TlsTest "Network.framework connection waits for cancellation barrier"
    section TlsTest "Network.framework listener waits for cancellation barrier"
    section TlsTest "Network.framework private transport exchanges plaintext"
    section HttpsTest "Network framework adapters serve HTTPS keep-alive"
    section HttpsTest "portable HTTPS server lifecycle"
    node Extra/Experimental/TlsNetworkFramework/Tests/NetworkServer.mjs "$config" "$PORT_OFFSET"
    section HttpsTest "Network framework TLS13 server rejects TLS12 and recovers"
    section HttpsTest "Network framework HTTPS connection stress"
done
