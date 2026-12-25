# JSON-0016 - Narrow JsonTree to Retained Editing Primitives

Status: Accepted
Date: 2026-08-10

## Context

The draft `JsonTree` interface included optional object and array indexes plus a family of operations for copying
subtrees within or between trees. These features introduced public storage records, structural-version invalidation
rules, traversal-stack requirements, sizing helpers, and many operation variants. No application consumer currently
needs either feature cluster.

The retained tree is most useful when it concentrates caller-owned storage, mutation rollback, reference validity,
import, and writing behind a small interface. Speculative accelerators and transfer operations make that interface
shallower before their actual workload is known.

## Decision

Remove optional object and array indexes and the cross-tree subtree-copy operation family from the draft interface.
Keep linear `find` and `at` traversal, scalar access, ordinary mutation, path operations, storage movement and
compaction, document import, writing, sizing for import, and integrity validation.

Add either removed feature back only when a concrete consumer establishes its required lifetime, performance, and
failure contracts.

## Consequences

Callers perform linear object and array lookup. Moving retained subtrees between trees requires serialization through a
`JsonDocument` or application-specific reconstruction for now. The tree exposes fewer public records and substantially
fewer mutation variants, leaving room for a future design based on measured use rather than compatibility with the
prototype.

This decision narrows the copy and index portions of JSON-0009, JSON-0012, and JSON-0014; their remaining decisions
continue to apply.

## Confirmation

A change preserves this decision when indexes and subtree copying remain absent unless accompanied by a concrete
consumer and a new ADR, while the retained editing primitives continue to work without hidden allocation.
