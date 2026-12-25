# JSON-0003 - Use Caller-Owned Token and Stack Storage

Status: Accepted
Date: 2026-05-30

## Context

The project forbids hidden allocation in library code. JSON parsing also needs two bounded resources: output token count and nesting depth. Recursion would hide stack usage, while internal growable storage would violate the library direction.

## Decision

Require callers to provide both token storage and parser stack storage. Parsing fails when either storage span is exhausted, and the document is invalid on any parse failure.

## Consequences

Memory limits are explicit and predictable. Callers can retry one-shot parsing with larger spans. Partial documents are not inspectable after parse failure, which avoids treating truncated JSON as valid data. The stack storage type is public because callers must be able to allocate it, but its fields are parser internals.

## Confirmation

A change preserves this decision when reader parsing requires caller-provided token and stack spans, failures for exhausted reader storage are explicit `OutOf...Storage` results, and no reader path silently allocates, recurses through unbounded nesting, or exposes a partially failed document as valid.

## Related

- [JSON-0002 - Make v1 a read-only token document](json-0002-read-only-token-document-v1.md)
- [JSON-0011 - Use fixed storage with rollback-safe recovery hooks](json-0011-fixed-storage-rollback-recovery.md)
- [SC-0001 - Library code must not hide dynamic allocation](../Global/sc-0001-no-hidden-allocation.md)
