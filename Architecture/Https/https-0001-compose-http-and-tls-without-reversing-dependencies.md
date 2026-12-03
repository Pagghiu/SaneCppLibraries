# HTTPS-0001 - Compose Http and Tls without reversing dependencies

Status: Accepted
Date: 2026-08-12

## Context

Http is useful as a plain HTTP/1.1 stack and must remain independently consumable. Tls is useful below protocols other
than HTTP. Making either depend on the other would broaden its contract and make optional TLS a build dependency for
plain HTTP users.

## Decision

`Http` has no dependency on `Tls`. `Tls` has no dependency on `Http`. `Https` is the only library that depends on both
and composes them through Http's generic connection transport hooks and Tls's plaintext async streams. HTTP message
types contain no TLS options or state.

## Consequences

Plain HTTP and standalone TLS remain independently usable and distributable. Https carries the integration storage and
lifecycle work. Small generic transport-hook changes may require HTTP-owner review, but TLS implementation details never
move into Http.

## Confirmation

Dependency metadata shows `Tls -> AsyncStreams` and `Https -> Http + Tls`, with no `Http -> Tls` edge. Http public
headers contain no Tls symbols. HTTPS behavior is implemented and tested through the Https adapter.

## Related

- [Https architecture](https-architecture.md)
- [Tls architecture](../Tls/tls-architecture.md)
- [HTTP-0004 - Keep transport concerns in HttpAsyncClient, outside message types](../Http/http-0004-keep-transport-concerns-in-httpasyncclient-outside-message-types.md)
- [SC-0003 - Keep libraries independently consumable](../Global/sc-0003-keep-libraries-independently-consumable.md)
