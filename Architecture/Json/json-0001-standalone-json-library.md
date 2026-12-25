# JSON-0001 - Create a Standalone Json Library Separate From SerializationText

Status: Accepted
Date: 2026-05-30

## Context

`SerializationText` already contains JSON-related code, but that code is reflection-shaped and its tokenizer is tied to dependencies such as `Strings`. The new work needs a dependency-light JSON module that can parse and query arbitrary JSON without requiring Reflection serialization concepts.

## Decision

Create `Libraries/Json` as its own library with primary public concepts such as `JsonDocument`, `JsonToken`, `JsonParser`, `JsonWriter`, and a separate retained editing experiment. Keep the library mentally and technically separate from `SerializationText`; `SerializationText` may use it later only after the Json API is stable.

## Consequences

The Json library can stay focused on strict JSON parsing, querying, and writing under the Sane C++ constraints. Some implementation overlap with the older tokenizer is accepted for now because reusing it would import the wrong dependencies and validation policy.

## Confirmation

A change preserves this decision when `Libraries/Json` can be built and consumed without depending on `SerializationText`, the public Json concepts remain useful for arbitrary JSON payloads, and any later `SerializationText` integration depends on Json rather than folding Json back into reflection-shaped code.

## Related

- [JSON-0002 - Make v1 a read-only token document](json-0002-read-only-token-document-v1.md)
- [SC-0001 - Library code must not hide dynamic allocation](../Global/sc-0001-no-hidden-allocation.md)
