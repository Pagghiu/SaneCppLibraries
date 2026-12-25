# JSON-0020 - Report Retry Capacity and Derive Source Locations

Status: Accepted
Date: 2026-08-10

## Context

Caller-owned storage is useful only when exhaustion is actionable. Error kinds identify which storage ran out, but
callers otherwise have to guess how much to add. Parser byte offsets are efficient and precise, yet applications often
need a line and column for diagnostics. Storing line information in every token would increase the permanent document
footprint for an occasional error path.

## Decision

Expose `requiredTokens`, `requiredDepth`, and `requiredBytes` on `ResultJson`. A non-zero value is enough
to pass the operation's current failure point. The parser and writer values are progressive hints and may increase after retrying.

Keep byte offsets as the primary source position. Provide `ResultJson::sourceLocation` to derive a one-based line and
Unicode-code-point column from the original ASCII or UTF-8 source on demand, without allocation or parser-side indexes.

Use the Json result category and the same error code when propagating an error as a plain `Result`. Keep diagnostic
text available through `ResultJson::getMessage`.

## Consequences

Callers can resize geometrically while respecting the reported minimum and retry through the existing parser, writer,
and experimental tree recovery contracts. Common error reporting becomes straightforward without increasing token size. Computing a
line and column is linear in the error offset, which is appropriate for the exceptional path.

## Confirmation

A change preserves this decision when storage failures identify the relevant next capacity, source locations remain derived rather than stored per token, and no hidden allocation is
introduced.

## Related

- [JSON-0003 - Use caller-owned token and stack storage](json-0003-caller-owned-reader-storage.md)
- [JSON-0011 - Use fixed storage with rollback-safe recovery hooks](json-0011-fixed-storage-rollback-recovery.md)
- [JSON-0017 - Preflight JsonTree document replacement](../../Extra/Experimental/JsonTree/Architecture/json-0017-preflight-tree-import.md)
