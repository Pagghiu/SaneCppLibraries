# TLS-0039: Select Schannel server record mode from a bounded ClientHello

Amend TLS-0030 only for servers explicitly configured for TLS 1.2 through
1.3. Schannel stream mode handles TLS 1.2; message mode handles TLS 1.3.
Both require exact credentials before the first AcceptSecurityContext call.
Acquire both during setup, release both at close, and fail if either is
unavailable. The client policy and omitted server ceiling stay unchanged.

Collect the first ClientHello in existing handshake scratch space (16 KiB
message, 32 KiB encrypted queue). Read only enough framing to find
supported_versions (RFC 8446 sections 4.1.2 and 4.2.1). Prefer 1.3 when
offered, otherwise require an offer of 1.2 or a legacy 1.2 ClientHello.
Reject ambiguous, malformed or oversized input. Keep all original records
for the selected Schannel path to authenticate. No connection replay,
second handshake, version downgrade on error, or custom cipher selection.
