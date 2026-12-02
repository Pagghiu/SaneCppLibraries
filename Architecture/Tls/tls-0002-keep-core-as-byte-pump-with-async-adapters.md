# TLS-0002 - Keep TLS as a socket-independent byte pump with async adapters

Status: Accepted
Date: 2026-08-12

## Context

TLS handshakes and records must compose with sockets, tests, and higher-level protocols without making the TLS core own
DNS, native socket lifetime, or an event loop. OpenSSL, GnuTLS, Schannel, and Secure Transport can be driven as byte
pumps. Some modern APIs such as Network.framework own transport flow and cannot be forced into that shape honestly.

## Decision

`TlsConnection` remains a socket-independent pump that exchanges encrypted and plaintext bytes. AsyncStreams adapters
drive the pump over caller-owned encrypted streams and expose plaintext streams. A provider that necessarily owns the
transport may use a dedicated transport adapter presenting the same plaintext async-stream boundary; it is not reported
as an implemented `TlsConnection` backend until it satisfies the pump contract.

## Consequences

The core is deterministic, testable with paired memory pumps, and reusable below protocols other than HTTP. Callers or
adapters own transport and event-loop lifetime. Transport-owned APIs require a separate implementation path, but do not
distort the portable connection contract.

## Confirmation

`TlsConnection` has no socket or event-loop dependency. Async transport initialization accepts existing encrypted
streams, a buffer pool, and fixed queues. Network.framework capability remains false until a working transport-owned
adapter and its public contract exist.

## Related

- [Tls architecture](tls-architecture.md)
- [HTTPS-0001 - Compose Http and Tls without reversing dependencies](../Https/https-0001-compose-http-and-tls-without-reversing-dependencies.md)
