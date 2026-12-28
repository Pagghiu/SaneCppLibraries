# TLS-0039: Select Schannel server record mode from a bounded ClientHello

Amend TLS-0030 only for servers explicitly configured for TLS 1.2 through
1.3. Schannel stream mode handles TLS 1.2; message mode handles TLS 1.3.
Both require credentials before the first AcceptSecurityContext call.
Acquire both during setup, release both at close, and fail if either is
unavailable. The client policy and omitted server ceiling stay unchanged.

Collect the first ClientHello in existing handshake scratch space (16 KiB
message, 32 KiB encrypted queue). Read only enough framing to find
supported_versions (RFC 8446 sections 4.1.2 and 4.2.1). Prefer 1.3 when
offered, otherwise require an offer of 1.2 or a legacy 1.2 ClientHello.
Reject ambiguous, malformed or oversized input. Keep all original records
for the selected Schannel path to authenticate. No connection replay,
second handshake, version downgrade on error, or custom cipher selection.

Mixed listeners must keep TLS 1.3 enabled in the stream credential too.
Otherwise Schannel omits the TLS 1.2 ServerHello downgrade signal specified
by [RFC 8446 section 4.1.3](https://www.rfc-editor.org/rfc/rfc8446#section-4.1.3).
Route only a TLS 1.2 offer there and require the negotiated result to match.
The independent message credential remains pinned to TLS 1.3. Never patch
the transcript. A rejected private trust check discards queued handshake
output and session keys before returning the original error.
