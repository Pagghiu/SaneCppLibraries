# TLS-0031 - Keep the Apple TLS 1.3 transport opt-in

Status: Accepted for experimental use
Date: 2026-12-16

## Context

[TLS-0007](tls-0007-use-network-framework-as-a-transport-owned-provider.md)
separates Network.framework connections from the socket-independent TLS pump.
The [local matrix](../../Extra/Experimental/TlsNetworkFramework/README.md)
now exercises native TLS 1.3 clients and servers, including HTTP/1.1, from
C++ without editing the normal build or using Objective-C++.

## Decision

Keep the transport in Extra/Experimental. Do not route TlsBackend Auto,
TlsConnection or the public HTTPS adapters through it. Secure Transport
remains the native TLS 1.2 path. A TLS 1.3 requirement must not silently
retry as TLS 1.2.

Network.framework owns the listener, TCP connections, TLS and native callbacks.
SC exposes plaintext to Http via its existing external transport hooks. The
caller owns the event rings, connection slots, requests and buffers. Stopping
acceptance or observing peer EOF does not release those resources. Wait for
native cancellation and pending I/O, then close the connection on the loop
before reusing its slot. Detach each send callback before advancing the write
queue: completing a write can synchronously install the next callback.

## Consequences

An independent authenticated HTTPS exchange, rejection of TLS 1.2 and recovery
on one listener establish feasibility, not socket adoption or a portable
half-close contract. The tests cover bounded queues, cancellation and trust
failures, not every concurrent teardown or a minimum-OS compatibility matrix.

Before promotion, review an explicit transport-owning client and listener API,
including cancellation, deadlines, peer EOF and storage reclamation. Exercise
concurrent slots and teardown under load and verify memory-only identity
handling on the oldest supported macOS. No keychain fallback, Http dependency
on TLS, or new public provider capability follows from this experiment.
