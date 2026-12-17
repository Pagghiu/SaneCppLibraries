# Https Architecture

## Purpose

`Libraries/Https` is the narrow composition between Sane C++'s async HTTP/1.1 protocol stack and TLS async transport.
Its purpose is to add authenticated `https://` client requests and TLS-protected server connections without making
`Http` depend on `Tls` or teaching `Tls` about HTTP.

The Draft contract is HTTP/1.1 over TLS/TCP. It does not become HTTP/2 merely because a TLS backend can negotiate ALPN,
and it does not inherit native high-level HTTP behavior from `HttpClient`.
The first Draft scope is tested Windows Schannel with borrowed CurrentUser keys, macOS Secure Transport and Network.framework,
and Linux runtime GnuTLS/OpenSSL 3. See [the shared Draft policy](../../Documentation/Pages/TlsHttpsDraftPolicy.md).

## Architectural Shape

[HTTPS-0005](https-0005-compose-a-fixed-capacity-listener.md) defines the common
server lifecycle over the socket and Network.framework transports.

`HttpsClientTransport` attaches to one initialized `HttpAsyncClient`. After TCP connects, it derives the TLS service
identity from the parsed URL, initializes a backend and `TlsAsyncTransport` over the connection's socket streams,
installs the plaintext TLS streams as the active HTTP transport, and completes setup only after authentication and
handshake succeed. Plain `http://` leaves the socket streams active.

`HttpsServerTransport` attaches to one initialized `HttpAsyncServer` and a matching span of
`HttpsServerConnection` slots. The HTTP connection ID selects exactly one TLS slot. Each accepted TCP connection
initializes its own backend and async transport, installs plaintext streams, and releases HTTP parsing only after the
server handshake succeeds.

## Boundaries

`Https` owns Http/Tls composition, URL-authority handoff to TLS, HTTP/1.1 ALPN policy, alternate stream installation,
adapter callback lifetime, and the mapping between server HTTP connections and TLS state slots.

`Https` does not own HTTP parsing, request/response policy, DNS, sockets, provider internals, certificate issuance,
durable identity storage, redirects, retries, HTTP/2/3, or native proxy behavior. `HttpClient` remains the neighboring
choice for outbound native HTTP(S).

## Http Transport Contract

The generic Http transport seam is asynchronous and connection-scoped:

- Client setup runs after TCP socket streams are initialized and before any request bytes are sent. The setup view
  borrows the connection, event loop, parsed URL, native socket, setup completion, and terminal failure callbacks.
- Server setup runs after accept and socket-stream initialization and before HTTP starts reading request bytes. The setup
  view borrows the connection, event loop, setup completion, and terminal failure callbacks.
- An adapter may install alternate streams with `setTransportStreams()`. It calls completion exactly once after those
  streams are ready, or with an error. A synchronous setup error is returned directly and must not also complete later.
- Http ignores a stale client completion after the client leaves `Connecting`. Server adapters must invalidate their
  completion callback when the connection closes so no callback retains a reused connection slot.
- On setup success, Http attaches its listeners to the active transport streams. On failure, it reports through the
  normal error path and closes the connection before sending or parsing HTTP.
- After setup success, Https retains the terminal failure callback until transport close. A record/authentication error
  invokes it exactly once so Http fails the active request and releases the connection.
- Client and server handshakes use a configurable timeout, 30 seconds by default. Expiration completes setup with a
  `Result` error and follows the same teardown order as any other authentication failure.
- Transport teardown synchronously unschedules an outstanding loop timer without dispatching unrelated event-loop
  callbacks, preserving both the caller-owned request lifetime and close non-reentrancy contracts.
- Client keep-alive reuses the active TLS transport only for the same scheme, host, and port. A different origin invokes
  transport close, resets active streams to the socket streams, and creates a new connection.
- Changing client TLS options marks the active policy generation stale. A subsequent HTTPS request is rejected until
  the caller closes the client, preventing reuse of a session authenticated under older policy.
- Transport close runs after Http removes its listeners from the active streams and before it destroys socket streams,
  resets active stream pointers, and closes the socket. The adapter must remove its own listeners and stop callbacks in
  that hook.
- Server transport close runs after Http removes request listeners and before socket-stream destruction and connection
  slot deactivation. The adapter closes the TLS state corresponding to that HTTP connection ID.
- The client must be closed before `HttpsClientTransport::close()`. The server must be stopped and closed before
  `HttpsServerTransport::close()`. Caller-owned HTTP/TLS storage outlives those operations. Cleanup completes every
  local teardown step and returns the first provider or timer failure; errors encountered inside Http's void close hook
  are retained for the adapter's explicit `close()`.

This seam is the sole required Http coupling point. Https must not reach into HTTP message types or add a Tls dependency
to Http.

## Authentication And Protocol Policy

The HTTPS URL authority is the source of SNI and verification identity. A separate caller value cannot authenticate a
different host. The first Draft authority contract accepts tested ASCII DNS names, including normalized IDNA A-labels,
and permits IPv4 literals only for explicit insecure connections. Verified IPv4, IPv6, Unicode IDNA, wildcard,
trailing-dot, and malformed-label ambiguity are rejected rather than delegated to divergent provider behavior.

Https offers only `http/1.1` in ALPN and accepts no other selected application protocol. A backend without implemented
ALPN support sends no ALPN extension and proceeds as HTTP/1.1. Https never advertises `h2` or `h3`, because the attached
Http library cannot speak them. TLS setup succeeds only after the selected backend satisfies the requested trust and
version policy.

## Storage And Lifetime

The client adapter embeds one backend, one async transport, and fixed transport queues. The server caller supplies one
`HttpsServerConnection` per HTTP connection slot; initialization rejects mismatched spans. TLS option objects are copied
by value, while certificate, key, trust, SNI, and ALPN spans remain borrowed for every connection that uses them.

No Https object owns a heap connection or silently grows storage. Provider-internal allocations remain possible and are
documented as provider behavior, not SC-owned memory.

## Similarities With Other Libraries

Https follows SC composition patterns: explicit adapters, caller-owned state, fixed queues, `Result` errors, and no
public system headers. Its stream replacement resembles other AsyncStreams transforms while retaining connection
lifecycle ownership in Http.

## Differences From Other Libraries

Unlike `Http`, Https owns TLS policy but no HTTP message behavior. Unlike `Tls`, it understands URL authority and the
single application protocol Http can speak. Unlike `HttpClient`, it composes the SC HTTP/1.1 stack over caller-selected
runtime TLS instead of delegating an HTTP operation to a native backend.

## Inspirations

The design follows explicit transport middleware: a lower byte transport becomes an authenticated plaintext stream
before the application protocol starts. The exact ownership model comes from Http connection hooks, TlsAsyncTransport,
and fixed server connection slots.

## Anti-Inspirations

Do not melt TLS into Http, expose a generic middleware chain with hidden ownership, infer insecure fallback, negotiate
protocols Http cannot speak, or present client-only platform backends as HTTPS server support.

## Architectural Choices

- Keep `Http` independent from `Tls`; place the only two-library dependency in Https.
- Complete authenticated TLS setup before HTTP sends or parses bytes.
- Bind SNI and verification identity to the HTTPS URL authority.
- Negotiate only HTTP/1.1 through ALPN.
- Reuse established TLS only for the same scheme/host/port origin.
- Give each accepted server connection one caller-owned TLS state slot.
- Preflight server provider policy and identity before installing Http hooks or accepting work, then use that validated
  option snapshot for the attachment lifetime.
- Require the HTTP server to remain stopped until Https is attached, and reject reattachment until the previous adapter
  has closed, so no plaintext accept can race hook installation or outlive its original TLS slot mapping.
- Close adapter state before Http destroys socket streams or reuses a connection slot.
- Report unsupported platform roles and policies instead of silently weakening them.

## Explicitly Excluded Targets

Https is not a native HTTP client, reverse proxy, HTTP/2/3 implementation, mixed cleartext/TLS listener, certificate
manager, retry/redirect layer, or universal TLS server. Native servers default to TLS 1.2. Windows also accepts an explicit
[experimental Schannel TLS 1.3 option](../Tls/tls-0027-use-schannel-messages-for-tls13.md). Native server ALPN,
SNI identity selection, mutual TLS, macOS TLS 1.3 over existing sockets, automatic identity reload and
portable mTLS parity remain outside the Draft contract.

## Sources

- [Https documentation](../../Documentation/Libraries/Https.md)
- [Https public adapter API](../../Libraries/Https/Https.h)
- [Https implementation](../../Libraries/Https/Https.cpp)
- [Http architecture](../Http/http-architecture.md)
- [HTTP-0004 - Keep transport concerns in HttpAsyncClient, outside message types](../Http/http-0004-keep-transport-concerns-in-httpasyncclient-outside-message-types.md)
- [Tls architecture](../Tls/tls-architecture.md)
- [HTTPS-0001 - Compose Http and Tls without reversing dependencies](https-0001-compose-http-and-tls-without-reversing-dependencies.md)
- [HTTPS-0002 - Defer HTTP until transport setup completes](https-0002-defer-http-until-transport-setup-completes.md)
- [HTTPS-0003 - Bind HTTPS identity to the URL and negotiate only HTTP/1.1](https-0003-bind-url-identity-and-http11-alpn.md)
- [SC-0001 - Library code must not hide dynamic allocation](../Global/sc-0001-no-hidden-allocation.md)
- [SC-0003 - Keep libraries independently consumable](../Global/sc-0003-keep-libraries-independently-consumable.md)

## Decision Log

- [TLS-0009 - Preserve structured TLS and HTTPS error identities](../Tls/tls-0009-preserve-structured-error-identities.md)
- [HTTPS-0001 - Compose Http and Tls without reversing dependencies](https-0001-compose-http-and-tls-without-reversing-dependencies.md)
- [HTTPS-0002 - Defer HTTP until transport setup completes](https-0002-defer-http-until-transport-setup-completes.md)
- [HTTPS-0003 - Bind HTTPS identity to the URL and negotiate only HTTP/1.1](https-0003-bind-url-identity-and-http11-alpn.md)
