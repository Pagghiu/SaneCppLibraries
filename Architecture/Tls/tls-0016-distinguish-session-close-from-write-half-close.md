# TLS-0016 - Distinguish Session Close From Write Half-Close

Status: Accepted contract; implementation and publication acceptance remain open
Date: 2026-10-16

## Context

Secure Transport's public SSLClose terminates both directions. Its SSLRead can
subsequently report errSSLClosedGraceful without reading another peer record.
The native pending-write regression loses 25 bytes queued before the peer alert
in Debug and Release. Treating that status after local close as proof of a peer
alert is incorrect. Delays or pre-draining cannot recover ciphertext that arrives
after local close.

## Decision

Expose an explicit write-half-close capability. TlsConnection::closeNotify and
TlsAsyncTransport::shutdownWritable retain a lossless write-side shutdown contract:
flush queued output, stop further application writes, and retain the ability to
read peer application records and its closing alert. Unsupported backends reject
this operation before calling the native close function or ending the writable.

Provide distinct TlsConnection::closeSession and
TlsAsyncTransport::shutdownSession operations for terminal full-session closure.
They flush local encrypted output but make no promise to read further peer data or
wait for its closing alert. Explicit session-closing/session-closed state must not
be confused with an observed peer notification. Keep received-close flags factual;
local closure never manufactures them. Caller-owned socket/I/O reclamation remains
separate from TLS output completion and local teardown.

Secure Transport does not support lossless write half-close. Other provider
capabilities require their directional primitive and the advertised-role tests;
do not infer support merely from successful ordinary teardown. Preserve the
pending-data regression for every backend claiming this capability. Unsupported
tests must additionally prove rejection leaves the connection usable and pending
peer plaintext intact.

Schannel initially reports no guaranteed write-half-close capability: its documented
shutdown procedure establishes full connection shutdown, not the stronger lossless
receive contract. This is an evidence boundary, not a finding that Schannel cannot
support it. GnuTLS uses GNUTLS_SHUT_WR, which permits continued reception; OpenSSL
retains its existing tested directional shutdown path.

For Schannel full-session close, apply the shutdown control token once. Preserve
output between continuation calls; completion requires SEC_E_OK or
SEC_I_CONTEXT_EXPIRED, followed by draining the final output. Native token generation
is not socket transmission completion. Handle retryable provider output without
discarding previously accepted application writes.

Https selects full-session close only for terminal transport shutdown. Current
client shutdown hooks precede reconnect closure; server hooks run after a response
that will not reuse the connection, then close it after completion. No Http-to-Tls
dependency or Http API change is required. Keep ordinary HTTP message boundaries
distinct from TLS shutdown and preserve connection reuse.

## Confirmation

Require native unsupported-half-close rejection without side effects; exact pending
plaintext preservation after rejection; full-session output drain under delayed
completion; factual peer-alert flags; one terminal callback; cancellation and reuse;
and HTTPS terminal-close/reconnect regressions. Retain lossless half-close tests for
capable providers. Validate the complete matrix before removing release warnings.

## Consequences

Native TLS is not a uniform directional stream abstraction. Applications can select
an installed provider supporting half-close when their protocol needs it, or opt
into full-session close when no more peer data is required. This decision does not
promote Network.framework, add a provider, waive validation, or authorize publication.

## References

- [Apple close/read implementation](https://github.com/apple-oss-distributions/Security/blob/main/OSX/libsecurity_ssl/lib/sslTransport.c)
- [Schannel shutdown procedure](https://learn.microsoft.com/en-us/windows/win32/secauthn/shutting-down-an-schannel-connection)
- [GnuTLS transfer and termination](https://www.gnutls.org/manual/html_node/Data-transfer-and-termination.html)
