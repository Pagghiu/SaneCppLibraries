# JSON-0006 - Support Incremental Parsing Over a Growing Contiguous Source Prefix

Status: Accepted
Date: 2026-05-30

## Context

Network and protocol users may receive JSON progressively, but tokens store offsets into a logical source. Supporting fragmented source storage would require a separate source-provider abstraction and complicate slice APIs.

## Decision

Expose an incremental parser that accepts the entire accumulated source prefix on each `process` or `finalize` call. The source may move as it grows, but it must not shrink, and its encoding must remain stable. One-shot `JsonDocument::parse` is a convenience wrapper over the parser.

## Consequences

Each new input invalidates the previous finalization. A terminal error resets the parser and releases its source view.
An incomplete prefix remains retryable after `UnexpectedEnd`.

The parser supports practical append-buffer receive loops without owning source bytes. True fragmented streaming and JSON sequences remain out of scope. `process` reports successful progress/incomplete state separately from final document availability; callers call `getDocument` only after finalization succeeds.

## Confirmation

A change preserves this decision when incremental parsing accepts the caller's accumulated contiguous prefix, supports the same logical source moving to a larger buffer, rejects shrinking or inconsistent prefixes, and does not introduce fragmented-source ownership or JSON-sequence semantics into the v1 reader.

## Related

- [JSON-0003 - Use caller-owned token and stack storage](json-0003-caller-owned-reader-storage.md)
