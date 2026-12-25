# JSON-0004 - Strictly Validate JSON While Preserving Raw Source Slices

Status: Accepted
Date: 2026-05-30

## Context

A token document could perform only structural tokenization and defer validation to accessors, but then callers would not know whether the parsed document is actually valid JSON. At the same time, eager conversion of strings and numbers would require storage or lose source spelling.

## Decision

Parse strictly: validate JSON structure, literals, strings, escapes, UTF-8, and number grammar during parsing. Preserve raw source slices for strings, keys, numbers, and full token lexemes. Convert numbers and booleans through explicit accessors, and unescape strings only into caller-provided output buffers.

## Consequences

`JsonDocument` means "validated JSON" rather than "probably tokenizable text." Callers can perform zero-copy reads when raw slices are sufficient, and pay conversion/unescape cost only when needed. Numeric spelling remains available for parse-edit-write flows and diagnostics.

## Confirmation

A change preserves this decision when successful parsing guarantees JSON grammar validity, raw string/key/number slices remain available without allocation, typed numeric and boolean access remains explicit, and string unescaping still writes only into caller-provided buffers.

## Related

- [JSON-0005 - Store tokens as public preorder POD records](json-0005-public-preorder-token-records.md)
- [JSON-0013 - Store JsonTree numbers as one raw JSON number representation](../../Extra/Experimental/JsonTree/Architecture/json-0013-unified-tree-number-representation.md)
