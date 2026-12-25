# JSON-0013 - Store JsonTree Numbers as One Raw JSON Number Representation

Status: Accepted
Date: 2026-07-05

## Context

The prototype stored inserted integers as typed payloads and imported numbers as raw number text. Storing inserted doubles as raw text but integers as payloads would make the tree's durable model asymmetric. JSON itself has one number kind, while `int64`, `uint64`, and `double` are caller conversion conveniences.

## Decision

Represent all durable `JsonTree` numbers as one semantic `JsonValue_Number` kind backed by valid raw JSON number text in tree string storage. `JsonValue::int64`, `JsonValue::uint64`, `JsonValue::doubleValue`, and `JsonValue::rawNumber` are input forms that all insert a number. Imported numbers preserve source spelling until replaced.

## Consequences

Inserted and imported numbers behave consistently. `rawNumber` readback is always available for number values, and typed numeric reads parse lazily from stored number text. Insertion of integer and double inputs now formats number text and can fail with string storage exhaustion, but write-back no longer needs a separate durable numeric representation.

## Confirmation

A change preserves this decision when `JsonTree` stores numbers as one durable number kind backed by valid raw JSON number text, integer and double insertion both format into that representation, imported number spelling is preserved until replacement, and typed numeric accessors parse lazily from stored text.

## Related

- [JSON-0004 - Strictly validate JSON while preserving raw source slices](../../../../Architecture/Json/json-0004-strict-validation-raw-slices.md)
- [JSON-0012 - Collapse tree mutation around JsonValue placement](json-0012-jsonvalue-placement-interface.md)
