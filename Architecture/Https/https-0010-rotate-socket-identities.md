# HTTPS-0010: Rotate the default identity on socket listeners

A listener must accept a new certificate without dropping active HTTP peers.
Keep rotation synchronous and serialized on the event-loop thread. Do not
change backend selection, version, client trust, ALPN or SNI mappings.

Validate replacement inputs by starting a temporary TLS session with the
same options and closing it before publishing. Use transient stack storage
for the backend and connection, even if all listener slots are occupied.
This checks provider setup, not client trust, expiry or deployment policy.
No TLS key provisioning, automatic retirement or file watching is implied.

An accepted peer adopts the current default at transport setup, not when
its handshake completes. Mark all active slots as previous at commit and
clear each mark only after successful SC slot teardown. Allow one previous generation;
another rotation returns ServerPreviousIdentityBusy until it drains. This
avoids generation counters, allocation and ambiguous retirement. Callers must
also account for aliases, staged options and any other users of old inputs.

Preflight and slot close propagate errors reported by SC components. They
cannot attest to native resource release: Schannel cleanup, for example,
attempts native releases without reporting each return code. The mark tracks
SC input lifetime, not authorization to retire a persisted key. Repeated close
cannot establish that a previous native release succeeded.
Staged low-level options remain independent. The facade discards its staging
copy immediately after init.

Network.framework currently binds its identity when creating listener
parameters. Do not infer server-side selection from client certificate
challenge callbacks. Return ServerRotationUnsupported until a live switch
can preserve in-flight connections and callback lifetimes. No implicit
listener restart. SNI tables also require a separate replacement contract.

Qualification: CheckHttpsRotation.py checks rollback, two distinct verified
leaves, an outstanding handshake, an established peer, busy rejection and
rotation back on Linux GnuTLS/OpenSSL and macOS Secure Transport. Use an
OpenSSL-backed Python (the system LibreSSL build may reject these fixture
anchors). Windows lifecycle checks cover missing keys, mismatched leaves
and valid replacement. With Invoke-TlsWindowsTestFixture -IncludeChain
-IncludeRenewal, the rotation driver checks the exact Schannel leaf before,
during and after a renewal on the same borrowed key. This verifies certificate
renewal, not rollover between two distinct persisted keys.
