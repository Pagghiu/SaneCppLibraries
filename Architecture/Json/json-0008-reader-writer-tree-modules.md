# JSON-0008 - Split Json Into Reader, Writer, and Tree Modules

Status: Accepted
Date: 2026-07-05

## Context

The prototype grew into parser, document query, writer, and mutable builder/editor functionality in one broad header. That made code completion noisy and blurred distinct use cases. Users should not have to see tree-editing types to emit JSON, or writer state to parse JSON.

## Decision

Split the public library into `JsonCommon`, `JsonReader`, and `JsonWriter` headers, with implementation split by module. `Includes/SaneCppJson.h` is the public umbrella include; a local `Libraries/Json/Json.h` umbrella is not needed.

## Consequences

The library presents focused modules while keeping single-file consumption through `SaneCppJson.h`. Shared private helpers live in a Json-internal implementation header and are not part of the public surface.

## Confirmation

A change preserves this decision when reader and writer users can include focused public headers, `Includes/SaneCppJson.h` remains the public umbrella and single-file entry point, and Json-internal helpers do not leak into the documented public API.

## Related

- [JSON-0009 - Keep JsonWriter independent from JsonTree](json-0009-writer-independent-from-tree.md)
