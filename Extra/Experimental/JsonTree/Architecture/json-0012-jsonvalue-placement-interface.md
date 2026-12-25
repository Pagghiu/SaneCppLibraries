# JSON-0012 - Collapse Tree Mutation Around JsonValue Placement

Status: Accepted
Date: 2026-07-05

## Context

The prototype tree API exposed a method matrix across operation, location, and value type: root setters, object setters, append-member methods, array append/insert/set methods, path setters, and copy variants. This created a wide public interface for one underlying idea: place a JSON value here.

## Decision

Introduce `JsonValue` as a small, mostly opaque, infallible input descriptor with named factories. Collapse ordinary tree mutation to generic placement methods for root values, object members, array elements, and paths. Keep import/copy operations explicit because they require traversal stack and have different failure behavior.

## Consequences

The tree interface becomes smaller and deeper. Type safety comes from named factories rather than overloaded constructors or public union fields. Validation, formatting, copying, and storage failures occur at tree insertion time, where `ResultJson` and storage context are available.

## Confirmation

A change preserves this decision when ordinary tree mutations are expressed through `JsonValue` placement APIs, `JsonValue` internals stay opaque, named factories make input intent explicit, and import/copy operations remain separate because they have traversal and rollback behavior beyond simple value placement.

## Related

- [JSON-0010 - Rename the mutable retained model to JsonTree](json-0010-json-tree-name.md)
- [JSON-0013 - Store JsonTree numbers as one raw JSON number representation](json-0013-unified-tree-number-representation.md)
