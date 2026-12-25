# JSON-0009 - Keep JsonWriter Independent From JsonTree

Status: Accepted
Date: 2026-07-05

## Context

Once a mutable JSON tree exists, it can write JSON, so `JsonWriter` may look redundant. But a retained tree and an event writer solve different problems: one owns editable state, the other emits known program state directly.

## Decision

Keep `JsonWriter` as a first-class standalone event writer. `JsonTree` writes through `JsonWriter`, but does not replace it.

## Consequences

Users can emit JSON without allocating or preparing tree node/string storage. `JsonTree` remains focused on retained mutable JSON values: import, edit, remove, compact, and write. The dependency direction is tree-to-writer, not writer-to-tree.

## Confirmation

A change preserves this decision when `JsonWriter` can be used without `JsonTree` storage or headers, direct event-style emission remains possible, and any tree serialization code uses the writer rather than duplicating a separate output engine.

## Related

- [JSON-0008 - Split Json into reader, writer, and tree modules](json-0008-reader-writer-tree-modules.md)
