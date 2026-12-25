# JSON-0002 - Make v1 a Read-Only Token Document

Status: Accepted
Date: 2026-05-30

## Context

The library could have started as a mutable JSON tree/editor, but that would require node storage, string storage, insertion/deletion semantics, and more public policy before the parser/query core was proven. The immediate useful gap is a dependency-light way to parse and inspect JSON text without allocations.

## Decision

Make the first Json library shape a read-only token document. Parse caller-owned JSON text into caller-provided `JsonToken` storage and expose traversal, object lookup, array indexing, typed conversion, raw slices, and explicit string unescaping.

## Consequences

The first stable core is smaller and easier to test. Mutation, retained value ownership, and editing are deferred to a separate `JsonTree` module. The read-only document should not be called a DOM in the primary documentation because it does not own nodes or source bytes.

## Confirmation

A change preserves this decision when `JsonDocument` remains a borrowed validated token view over caller-owned source text, parsing does not allocate retained values, and mutation or ownership APIs live in `JsonTree` rather than in the reader document.

## Related

- [JSON-0003 - Use caller-owned token and stack storage](json-0003-caller-owned-reader-storage.md)
- [JSON-0008 - Split Json into reader, writer, and tree modules](json-0008-reader-writer-tree-modules.md)
