# HTTP-0011 - Retire transport callbacks with their connection

Status: Accepted
Date: 2026-12-28

## Context

A client can reconnect and a server can assign the same storage to another peer. Owner tokens identify an adapter across these exchanges. A delayed setup, failure or shutdown callback also needs to identify the connection it belongs to.

## Decision

Bind each transport callback to a connection generation. Client close invalidates the generation before invoking the close hook. Server callbacks capture a slot index and generation, then check the running server and slot state before dispatch. Only a pending setup may transition to active. Enter closing once and keep the slot occupied until the installed streams and built-in socket streams have retired.

The adapter must still discard callbacks on close and drain native work before releasing caller-owned storage. The checks apply while the Http objects are alive. They cannot extend object lifetime or permit callback retention through generation wraparound.

## Consequences

The callback state fits in the existing fixed-size Function storage. The guard adds per-connection state without provider dependencies. Closing an active client connect requests cancellation. Callers must drain the loop before reusing pending socket work or releasing the adapter.

## Confirmation

Exercise retired callbacks during another connection attempt, setup failure followed by slot reuse, stop during deferred setup and shutdown, and delayed stream destruction. Check close counts, slot occupancy and owner release.

## Related

- [HTTP-0005](http-0005-allow-external-async-transports.md)
- [HTTP-0008](http-0008-own-transport-hooks-as-an-exclusive-group.md)
