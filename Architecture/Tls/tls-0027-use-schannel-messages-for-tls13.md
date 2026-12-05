# TLS-0027 - Delegate TLS 1.3 handshakes to Schannel in message mode

Status: Version selection superseded by [TLS-0030](tls-0030-select-schannel-record-mode-by-version.md)
Date: 2026-12-11

## Context

The ordinary Windows stream provider returned application data ahead of a
requested reciprocal KeyUpdate on tested systems. The Windows SDK exposes
ISC_REQ_MESSAGES and ASC_REQ_MESSAGES to separate the record layer from the
Schannel handshake. A standalone experiment with both roles on Windows 11
build 26300.10248 demonstrated ordered updates with an independent TLS peer.

## Decision

Replace the [TLS-0026](tls-0026-qualify-native-tls13-through-a-private-backend-opt-in.md)
private qualification switch with an explicit per-backend option, `experimentalSchannelTLS13`.
An application must opt in and set both connection bounds to TLS 1.3. This
makes native tests and HTTPS use the same capability checks as applications. The static
catalogue and defaults remain unchanged. Keep stream mode for TLS 1.2. Schannel owns
all handshake messages, negotiation, authentication, key agreement and Finished.
Use its returned traffic secrets and byte ranges only inside the connection.
Use Windows BCrypt for record protection and HMAC. SC provides bounded framing,
record counters, key transitions and reciprocal KeyUpdate scheduling according
to [RFC 9846](https://www.rfc-editor.org/rfc/rfc9846.html#section-4.7.3).
No secrets cross the public API. The existing peer verification settings and
caller-owned server identity contract apply.

## Version selection

Select the mode before creating the first context. On Windows 11 ARM 26300.10251
a standalone InitializeSecurityContext probe using modern credentials gave
the following results.

| Requested versions | Mode | First call |
| --- | --- | --- |
| 1.3 | Messages | Continue, raw ClientHello |
| 1.2 through 1.3 | Messages | SEC_E_INVALID_PARAMETER, no ClientHello |
| 1.2 through 1.3 | Stream | Continue, framed ClientHello |

A successful first stream call does not address the observed KeyUpdate ordering
failure. Keep the existing TLS 1.2 default. Reject explicit mixed bounds before
I/O in either role. Never retry a failed handshake at a lower version. Inspecting
the peer Hello in SC or implementing a second negotiation path would expand
the handshake boundary. Reconsider automatic negotiation when a Windows provider
supports the full range and passes the reciprocal update test.

## Consequences

Record protection is security-sensitive. Fail closed on unsupported provider
output, record limits, failed authentication or unavailable OS primitives.
Never reset a sequence number on duplicate reports of the same key. Keep
pending control output ahead of new application data. Bound the entire padded
inner plaintext to 16,385 bytes. On a fatal record error discard key material
and buffered plaintext. Only a queued fatal alert may remain for transport.

The async pump submits a queued alert after previously accepted ciphertext and
reports the original failure on drain or write error. It fails immediately if
no whole-alert buffer or writable queue slot is available. The caller still
owns timeouts, cancellation and socket closure.

The experimental path was exercised
against OpenSSL 3.5.10 on Windows 11 ARM build 26300.10248 in both roles.
It also passed system trust, hostname rejection and a local HTTPS exchange.
Broader OS qualification and review remain prerequisites for default use.
