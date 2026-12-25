# JSON-0010 - Rename the Mutable Retained Model to JsonTree

Status: Accepted
Date: 2026-07-05

## Context

The prototype name `JsonBuilder` suggested fluent or streaming construction, but the type actually owns a mutable retained JSON value graph. `JsonMutableDocument` was considered, but it falsely implies a symmetric mutable form of `JsonDocument`, even though `JsonDocument` is a borrowed token view over source text.

## Decision

Rename the mutable retained model to `JsonTree`, with tree-specific names for node storage, traversal stack, iterators, and related public types.

## Consequences

The main concepts become easier to teach: `JsonDocument` is a borrowed validated token view, `JsonWriter` emits JSON, and `JsonTree` owns mutable retained JSON values. The name is shorter than `JsonMutableDocument` and does not imply source-preserving document mutation.

## Confirmation

A change preserves this decision when retained mutable APIs and supporting storage/traversal types use the `JsonTree` vocabulary, docs keep the distinction between borrowed `JsonDocument` and owned `JsonTree`, and no new `JsonMutableDocument` symmetry is introduced.

## Related

- [JSON-0002 - Make v1 a read-only token document](../../../../Architecture/Json/json-0002-read-only-token-document-v1.md)
- [JSON-0008 - Split Json into reader, writer, and tree modules](../../../../Architecture/Json/json-0008-reader-writer-tree-modules.md)
