# HTTPS-0002 - Defer HTTP until transport setup completes

Status: Accepted
Date: 2026-08-12

## Context

An HTTPS handshake is asynchronous and may fail after TCP connects. HTTP must not send request bytes or parse accepted
bytes before the alternate transport authenticates the peer and exposes plaintext streams. Teardown must release
adapter callbacks before Http destroys socket streams or reuses caller-owned connection slots.

## Decision

Https uses Http's connection-scoped setup completion callback as the gate before HTTP processing. It installs TLS
plaintext streams before completing successfully and reports handshake/authentication failure through the same callback.
After success, Https retains the setup view's terminal failure callback and invokes it once for later TLS record or
encrypted-transport errors. Client and server handshakes expire through a configurable timeout and the same error path.
Http invokes transport close after removing its listeners from active streams and before destroying socket streams;
Https removes its listeners, invalidates pending completion, and closes TLS state in that hook.
Transport close synchronously unschedules any outstanding handshake timer without dispatching unrelated event-loop
callbacks before caller-owned adapter or per-connection storage may be reclaimed.

Client keep-alive retains the established alternate transport only for the same scheme, host, and port. Server TLS state
is selected by HTTP connection ID and is closed before that slot is deactivated or reused. A changed client TLS policy
cannot reuse an existing session; the request fails precisely until the client is closed and reconnected.

## Consequences

HTTP never sees encrypted records and cannot race ahead of authentication. Adapter lifetime rules are strict: completion
is exactly once, borrowed setup views are not retained, and caller storage outlives client/server close. Cancellation and
partial setup require explicit tests.

## Confirmation

Tests prove no HTTP bytes flow before successful setup, setup and post-setup transport errors reach `onError`, handshake
timeouts release clients and server slots, stale completions do not revive a closed client/connection, changed TLS policy
cannot reuse an authenticated session, origin changes tear down TLS, keep-alive retains same-origin TLS, and server slots
can be reused without callbacks from the previous connection.

## Related

- [Https architecture](https-architecture.md)
- [HTTP-0004 - Keep transport concerns in HttpAsyncClient, outside message types](../Http/http-0004-keep-transport-concerns-in-httpasyncclient-outside-message-types.md)
