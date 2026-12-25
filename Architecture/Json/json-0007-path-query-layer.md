# JSON-0007 - Provide an Ergonomic Path Query Layer Over Token Traversal

Status: Accepted
Date: 2026-05-30

## Context

Low-level traversal with `find`, `childAt`, and iterators is precise but verbose for common config/API payload lookups. A path layer is useful, but a fully general query language or string formatter would add escaping rules and allocation pressure.

## Decision

Provide a small path API over the token document. Dot segments address object keys, bracket segments address array indexes, and integer placeholders are allowed only inside brackets. Empty segments, quoted segments, placeholders in field names, and dot escaping are out of scope; callers can use low-level `find` for unusual keys.

## Consequences

Expected-shape lookups can use `SC_TRY(document.asInt64("a.b[0]", value))`, while optional single-level fields still use `bool find(...)`. Missing paths report `PathNotFound`, and final type mismatches report `WrongTokenType`.

## Confirmation

A change preserves this decision when path lookup stays a small convenience over token traversal, unsupported key shapes are handled through lower-level APIs, placeholder support remains limited to array indexes, and missing path versus wrong final type continue to report distinct errors.

## Related

- [JSON-0002 - Make v1 a read-only token document](json-0002-read-only-token-document-v1.md)
