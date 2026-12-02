# TLS-0010 - Use removable write-drain notifications

Status: Accepted
Date: 2026-10-02

## Context

A completion callback submitted to a borrowed encrypted writable can survive TLS transport close. Binding the TLS
transport into that callback permits late access to destroyed storage or delivery into a reinitialized session.

## Decision

TLS record writes submit no callback borrowing TlsAsyncTransport. Encryption resumes through the encrypted writable's
removable eventDrain listener, just as handshake output uses removable stream notifications. Transport close removes
this listener before destroying local record streams. Listener-capacity failures are structured TLS errors.
Both drain and finish notifications resume pool-blocked receive work, including upstream reads that paused before
delivering a TLS record.

## Consequences

Closing the TLS transport retires its notifications without cancelling caller-owned kernel I/O. The caller still owns
the underlying stream and buffer pool and must keep them alive until their own I/O reclamation barrier completes.
Draining the whole encrypted queue may delay resumption compared with a per-write callback; this is compatible with
exclusive ownership of a TLS byte stream.
The shared Event API snapshots listeners during emission. Removing a listener does not retire an already copied
notification: close may run during dispatch, but adapter storage reclamation and reinitialization must wait until the
entire dispatch returns. Supporting reclamation during dispatch would require a separate shared-event lifetime design.

## Confirmation

A delayed-writer regression requires an installed OpenSSL backend, establishes a real memory-BIO handshake, queues an
encrypted record, and verifies the queued request has no borrowing callback. It closes, reinitializes, closes, and
destroys TLS transport storage before completing the underlying write. Existing bounded-stream and close-notify tests
cover synchronous drain reentrancy and ordinary asynchronous operation.

## Related

- [TLS-0002 - Keep TLS as a byte pump with async adapters](tls-0002-keep-core-as-byte-pump-with-async-adapters.md)
- [TLS-0008 - Enforce backend lifetime and observable cleanup](tls-0008-enforce-backend-lifetime-and-observable-cleanup.md)
