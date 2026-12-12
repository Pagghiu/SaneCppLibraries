# TLS-0032: Promote Network.framework transport

Status: Accepted for Draft. Supersedes the private-only boundary of [TLS-0031](tls-0031-keep-apple-tls13-transport-opt-in.md).

## Context

Secure Transport cannot supply TLS 1.3. Network.framework controls TCP, so selecting
it inside a caller-driven encrypted byte pump would break socket ownership.

## Decision

Expose TlsNetworkConnection and TlsNetworkListener separately on Apple Clang with
blocks. Ship the same implementation in ordinary and single-file builds. Load OS
symbols at runtime and require memory-only server identity import. Do not select
this path via Auto or fall back on missing capabilities. The HTTPS adapters use
the existing Http external transport interfaces and restrict ALPN to HTTP/1.1.

The application owns the loop, runtime, identity, stable connection slots and
backing storage. Each slot has a distinct pool shared with its matching HTTP
connection. A listener reserves its slots until shutdown. An attached adapter
claims its transport exclusively. Concurrent peers share one SC loop, not state.
The native queue delivers events into bounded rings; excess accepts are shed
before they can consume cancellation capacity.

Stop accepting first. Drive cancellations, timers and pending callbacks to
completion before closing or reusing slots. Release the HTTP adapter before
listener shutdown, then shut down connections before releasing provider state.
Never destroy objects from a callback. Cancellation does not promise half-close.

## Evidence and limits

The [local matrix](../../Extra/Experimental/TlsNetworkFramework/README.md) on
macOS 27.2.1 arm64 exercises authenticated peers, simultaneous keep-alive,
overload, rejection, reuse and shutdown. This does not qualify macOS 15 for
the new path or establish production-scale throughput. The suite remains
opt-in because it requires a native host and an independent Node.js peer.
