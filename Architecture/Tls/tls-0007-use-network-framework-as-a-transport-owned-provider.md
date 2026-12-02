# TLS-0007 - Use Network.framework as a transport-owned provider

Status: Accepted for private prototype; excluded from the public Draft contract
Date: 2026-08-20

## Context

Secure Transport fits the portable `TlsConnection` byte pump but is limited to TLS 1.2. Network.framework provides the
supported Apple TLS 1.3 client and server path, but owns DNS, TCP, TLS, connection callbacks, and listener acceptance.
Its public API cannot adopt an existing connected or accepted BSD socket.

## Decision

Implement Network.framework beside the `TlsConnection` pump as a transport-owned provider. Its eventual Tls adapter
owns native connections and listeners and exposes plaintext async streams. It uses the documented C API from ordinary
C++ translation units, locally mirrors only the required public ABI, runtime-loads framework symbols, and marshals
Dispatch callbacks onto the SC event-loop thread through bounded caller-owned storage.

Network.framework is not advertised through `TlsBackend` or `TlsConnection`. Https integration requires separate,
transport-neutral Http hooks that allow an external provider to own connection establishment and listener acceptance;
Http must not depend on Tls or Https.

## Private Transport Contract

The first implementation remains private to Tls and consists of three roles:

- `TlsNetworkRuntime` owns the dynamically loaded Network, Security, CoreFoundation, and Dispatch entry points and
  reports runtime capabilities without creating a connection.
- `TlsNetworkConnection` owns one `nw_connection_t`, its serial Dispatch queue, a plaintext readable stream, and a
  plaintext writable stream. Client startup accepts an endpoint plus `TlsClientOptions`; accepted server startup
  accepts a retained native connection plus `TlsServerOptions`.
- `TlsNetworkListener` owns one `nw_listener_t` and assigns accepted native connections to a caller-provided span of
  connection slots on the SC event-loop thread. Exhausted slots are cancelled without entering Http state.

Each connection and listener receives caller-provided fixed-capacity event and AsyncStreams request storage. Dispatch
callbacks are the single producer of an SPSC event ring; the SC event loop is its single consumer. Incoming
`dispatch_data_t` values may be retained in ring entries and copied into caller-owned `AsyncBuffersPool` buffers only
on the SC event-loop thread. Outgoing buffers remain referenced by `AsyncWritableStream` until the corresponding send
completion is consumed on that thread. Ring exhaustion force-cancels the affected native object and is reported as a
precise transport error.

`cancel()` begins asynchronous teardown. `close()` never spins the event loop and refuses to reclaim storage until the
native object has reached a terminal state, every queued event has been consumed, and no read or write completion is
in flight. A terminal listener follows the same rule for its callback storage. Slot reuse is allowed only after
`close()` resets all native handles, stream state, callbacks, and ring indices.

The contract supports full-connection cancellation, not TLS half-close. A final content marker alone is acknowledged
locally but does not promptly deliver peer EOF. `finishWritesAndClose()` attaches the final marker to the last real
plaintext buffer, waits for native send acknowledgement, and then cancels the local connection. The peer receives the
payload followed by a receive callback whose content context is both complete and final; only that callback becomes
`AsyncReadableStream::eventEnd`. This sequence closes the whole connection and cannot be used to continue reading or
writing after a one-sided TLS `close_notify`.

Server identity import uses `kSecImportToMemoryOnly` on macOS 15 and later. The deprecated temporary file-keychain path
remains prototype-only until it is exercised without authorization UI on macOS 13 and 14. Native server startup must
report that identity support is unavailable on those systems rather than touch the default keychain.

## Consequences

Cancellation is monotonic: queued native ready/failed notifications after local cancellation must not reopen
streams, invoke readiness callbacks, or report cancellation as a new connection failure. Native cancelled and
outstanding I/O completions still establish the reclamation barrier; ignoring late readiness does not permit early
storage reuse.

The portable pump remains deterministic and socket-independent while macOS can gain native TLS 1.3 and ALPN. The Apple
provider needs a separate lifecycle contract, fixed callback queues, and a cancellation barrier before caller storage
can be reclaimed. Secure Transport remains the TLS 1.2 compatibility path until the new provider is fully evidenced.

Private Network.framework symbols, including connected-socket adoption found in some runtimes, are forbidden.

## Confirmation

Tests must compile the provider path as `.cpp`, verify no Network or Security framework link dependency, negotiate a
TLS 1.3 client/server connection, exercise trust rejection and ALPN, bound callback and data storage, and wait for final
cancelled states before teardown. The PKCS#12 lifecycle prototype is opt-in while lifecycle stress coverage and the
pre-macOS 15 identity path remain incomplete; routine test runs must never import identities into the default keychain.

`TlsBackend::capabilitiesOf(NetworkFramework)` remains false until a public transport-owned contract is implemented
and validated.

## Related

- [TLS-0002 - Keep TLS as a socket-independent byte pump with async adapters](tls-0002-keep-core-as-byte-pump-with-async-adapters.md)
- [Tls architecture](tls-architecture.md)
