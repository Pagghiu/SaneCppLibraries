# JSON-0005 - Store Tokens as Public Preorder POD Records

Status: Accepted
Date: 2026-05-30

## Context

The read-only document needs compact traversal without allocations. Token identity could be an opaque handle, but public storage and debugging are important in this codebase. Tokens also need to remain valid if the caller moves the source bytes.

## Decision

Store `JsonToken` values as public lightweight POD records in contiguous preorder. Tokens store source offsets and sizes, child counts, subtree sizes, optional key slices, and flags such as key/string escape information. Keys are not separate child tokens; object member value tokens carry their key slice.

## Consequences

Traversal and subtree skipping are cheap, and caller-provided token storage is simple. Offsets avoid pointer invalidation when source storage moves. Public fields make debugging easier, while `JsonDocument` methods remain the blessed way to resolve slices and navigate safely.

## Confirmation

A change preserves this decision when `JsonToken` remains a lightweight contiguous preorder record, token references are stable across source buffer moves because they are offset-based, and object member keys remain metadata on value tokens rather than separate child tokens.

## Related

- [JSON-0004 - Strictly validate JSON while preserving raw source slices](json-0004-strict-validation-raw-slices.md)
