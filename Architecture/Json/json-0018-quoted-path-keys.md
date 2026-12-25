# JSON-0018 - Address Special Object Keys With Quoted Path Segments

Status: Accepted
Date: 2026-08-10

## Context

Dot-separated path keys cannot represent object names containing dots or bracket syntax. Requiring callers to abandon
path helpers for such keys is surprising, while inventing a separate escape language would duplicate JSON string rules.

## Decision

Allow bracketed JSON-string path segments for object keys, such as `settings["build.mode"]` and
`users[0]["display.name"]`. JSON string escapes, including Unicode escapes, identify the logical key. Bracketed integers
and integer placeholders continue to identify array elements.

Compare escaped path keys incrementally without allocating or requiring caller scratch storage. Support the same syntax
for document lookup, tree lookup, mutation, and removal.

## Consequences

Simple identifiers retain the concise `a.b[0]` form. Any JSON object key, including an empty key or one containing path
punctuation, can use the quoted form. The path grammar grows only by reusing strict JSON string syntax and remains a
lookup convenience rather than a JSONPath implementation.

This decision supersedes JSON-0007 where it excluded quoted path segments.

## Confirmation

A change preserves this decision when quoted segments decode with strict JSON string rules, require no allocation, and
behave consistently across `JsonDocument` and `JsonTree` path operations.
