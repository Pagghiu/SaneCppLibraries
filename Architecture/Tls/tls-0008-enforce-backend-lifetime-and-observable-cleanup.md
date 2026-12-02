# TLS-0008 - Enforce backend lifetime and observable cleanup

Status: Accepted
Date: 2026-09-01

## Context

Each `TlsConnection` calls provider functions through a borrowed `TlsBackend`. Unloading the backend first leaves a
dangling function table. Cleanup can also fail, notably when Schannel cannot delete a temporary persisted private key.
Treating either case as an undocumented caller mistake or discarding the cleanup result makes a security-relevant
failure invisible.

## Decision

An initialized connection registers one allocation-free borrow with its backend. `TlsBackend::close()` rejects unload
while any borrow remains. `TlsConnection::close()` and destruction release exactly one borrow, including for a
connection that was initialized but never started. The backend must still outlive every borrowing connection.

TLS and HTTPS close paths run every deterministic local teardown step and preserve the first failure. When Http invokes
an HTTPS adapter through a void close hook, the adapter retains that failure and returns it from its explicit `close()`.

## Consequences

Premature explicit backend close is recoverable without unloading provider code. The counter uses fixed object state
and adds no allocation. Destruction of a backend that still has borrowers remains lifetime misuse because a destructor
cannot return the error; callers must follow the documented ownership order.

Cleanup may return an error after the object has nevertheless become safely closed and reusable. Callers must inspect
the result rather than assuming failure means teardown stopped.

## Confirmation

Tests cover multiple borrowers, double connection initialization, idle connection destruction, premature backend
close, final close, and backend reinitialization. Provider-specific release gates verify that Schannel temporary-key
deletion failures reach `TlsConnection::close()`, `TlsAsyncTransport::close()`, and the explicit Https adapter close.

## Related

- [Tls architecture](tls-architecture.md)
- [TLS-0001 - Runtime-load providers and report usable capabilities](tls-0001-runtime-load-providers-and-report-usable-capabilities.md)
- [TLS-0005 - Accept PEM and PKCS#12 server identities](tls-0005-accept-pem-and-pkcs12-server-identities.md)
