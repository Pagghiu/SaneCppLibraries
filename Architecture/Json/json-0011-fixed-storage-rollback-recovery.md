# JSON-0011 - Use Fixed Storage With Rollback-Safe Recovery Hooks

Status: Accepted
Date: 2026-07-05

## Context

Growable writer output and growable tree storage complicate the public API and raise questions about typed node alignment and adapter contracts. At the same time, callers still need a practical recovery path when fixed storage runs out.

## Decision

Remove growable storage from the Json public API for now. Use fixed caller-provided spans, normalize storage failures as `OutOf...Storage` errors, and provide recovery hooks for stateful objects: `JsonWriter::moveOutput` and `JsonTree` storage movement methods. Public writer operations and public tree mutations are rollback-safe on failure.

## Consequences

The no-allocation story is simpler and more consistent. Callers can reserve/commit larger memory externally, move the writer/tree to larger spans, and retry failed operations. Reader/parser recovery remains restart-based for now: callers retry parsing with larger token or stack storage.

## Confirmation

A change preserves this decision when Json public APIs use fixed caller-provided spans, storage exhaustion errors share the `OutOf...Storage` naming shape, writer and tree mutation failures leave their prior state retryable, and moving to a larger caller-owned buffer is supported without forcing a growable-storage adapter.

## Related

- [JSON-0003 - Use caller-owned token and stack storage](json-0003-caller-owned-reader-storage.md)
- [SC-0001 - Library code must not hide dynamic allocation](../Global/sc-0001-no-hidden-allocation.md)
