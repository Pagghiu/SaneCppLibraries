# TLS-0009 - Preserve structured error identities

Status: Accepted
Date: 2026-10-02

## Context

The shared Result contract now carries a category and numeric error value rather than a diagnostic pointer. TLS and
HTTPS must support machine-readable failures without adding diagnostic strings to the normal public-header surface or
relabeling failures from their underlying transports.

## Decision

Tls and Https own separate registered categories and append-only error enums. Each existing owned failure maps to a
distinct identity. Errors propagated from Async, AsyncStreams, Socket, and Http retain their original category/value.
Cleanup preserves the first failed Result, including its category and value, while completing local teardown.

Human-readable messages live in opt-in TlsErrorFormatter.h and HttpsErrorFormatter.h headers. Neither umbrella header
includes a formatter. Formatting follows the common exact-capacity, null-termination, and foreign-category contract.
Provider-specific failure identities do not promise raw native provider status codes.

## Consequences

Applications can branch on failure identity without depending on English messages. Diagnostic text can change without
altering error identity. The initial enums retain the existing detailed provider distinctions; numeric values must not
be reused or renumbered as the experimental API evolves. Formatter storage remains caller-owned and allocation-free.

## Confirmation

Tests compare structured identities for trust rejection, unsupported policies, unavailable providers, and cleanup
failures. Both formatter suites cover success, sizing, insufficient capacity, successful Result, foreign category, and
unknown values. Normal public umbrella headers compile without diagnostic tables. Generated standalone libraries must
compile against the same error-category contract; the existing amalgamation format includes optional library headers.

## Related

- [Result error formatting](../Common/result-error-formatting.md)
- [TLS-0008 - Enforce backend lifetime and observable cleanup](tls-0008-enforce-backend-lifetime-and-observable-cleanup.md)
- [Https architecture](../Https/https-architecture.md)
