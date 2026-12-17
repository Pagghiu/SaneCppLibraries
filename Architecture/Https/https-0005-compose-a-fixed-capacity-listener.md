# HTTPS-0005: Compose a fixed-capacity listener

Status: Accepted for Draft

## Context

TLS-0032 enables native Apple TLS 1.3, but Network.framework owns TCP. The
example previously carried two sets of server connections and separate startup,
metadata and cancellation paths. Socket adoption would violate that ownership.

## Decision

Offer `HttpsServer<N>` for a caller with a fixed array of N HTTP slots and an
event loop. Keep the adapters for callers who already own an HTTP server or
want provider-specific storage. Do not change Http, TlsBackend Auto or the
client adapters: a client can also use plain HTTP and reuse an existing session.

`forVersion` pins both bounds and selects Schannel on Windows, Secure Transport
for Apple TLS 1.2 or Network.framework for Apple TLS 1.3. Linux uses normal
provider discovery unless explicitly overridden. Identity provisioning stays
with the caller. Missing capabilities must fail, not retry at a lower version.

Use a discriminated union so the two listeners cannot run together or consume
additive storage. Construct the selected member in place and end its lifetime
only after successful teardown. Do not move the enclosing object. Each member
owns its HTTP server to release partially constructed sockets on failed starts.
Require explicit stop, loop drain and close before reuse or destruction. Report
asynchronous startup failures through the error callback before readiness.

## Consequences

This costs the larger transport's storage. Network.framework-only users can
choose the lower-level mapping API to avoid the socket slot reservation.
The portable lifecycle test measures sizes and exercises failed initialization,
premature close, duplicate start and 1.3/1.2/1.3 reuse on the same storage.
