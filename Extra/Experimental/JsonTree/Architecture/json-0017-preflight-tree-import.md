# JSON-0017 - Preflight JsonTree Document Replacement

Status: Accepted
Date: 2026-08-10

## Context

`JsonTree::import` originally cleared its destination before discovering insufficient node, string, or nesting storage.
That made retry possible only after reconstructing the previous tree and differed from the rollback behavior of ordinary
tree mutation and `JsonWriter` operations.

A parsed `JsonDocument` already contains the information needed to calculate exact retained storage and to walk its
nesting structure without mutating the destination.

## Decision

Preflight exact node and string requirements and the supplied nesting stack before clearing the destination tree. Return
capacity errors with the existing tree and references unchanged. Materialize the document only after preflight succeeds.

## Consequences

Import performs two linear passes over the document, including string-unescape sizing before string copying. It avoids
requiring temporary tree storage and gives callers the same enlarge-and-retry model as other fixed-storage operations.
The source document and token storage must remain unmodified, as required by the existing `JsonDocument` lifetime
contract.

## Confirmation

A change preserves this decision when expected import failures occur before destination mutation and callers can move
larger storage or provide a larger stack before retrying the same import.
