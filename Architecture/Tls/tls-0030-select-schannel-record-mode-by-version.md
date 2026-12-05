# TLS-0030 - Select Schannel record mode by version

Status: Accepted for Draft
Date: 2026-12-15

## Context

[TLS-0027](tls-0027-use-schannel-messages-for-tls13.md) introduced a separate
backend switch to qualify message mode. Independent OpenSSL exchanges now
exercise both roles, both AES-GCM suites and reciprocal KeyUpdate ordering.
A separate switch duplicates the version requirement.

## Decision

Use the connection minimum to select Schannel stream mode for TLS 1.2
(the default) or message mode for TLS 1.3. An omitted ceiling equals the
minimum on this backend. Reject explicit mixed ranges before exchanging data.
Keep the handshake and handshake key schedule in Schannel. Keep the existing
record and traffic-key limits. No retry, protocol sniffing or external provider.

Static capabilities describe the compiled SDK. Backend initialization checks
the OS and BCrypt. The native handshake still checks the returned SSPI flags,
key layout and negotiated version, and can fail under local policy.

## Consequences

Remove the experimental backend switch from the Draft API. Existing callers
using that switch should remove it and keep their TLS 1.3 connection minimum.
A Windows 11 ARM64 probe on build 26300.10251 with SDK 10.0.26100.0 returned
SEC_E_INVALID_PARAMETER on the first client call in message mode with mixed
or OS-default versions, with and without ISC_REQ_STREAM. Exact TLS 1.3 worked.
Stream mode produced a ClientHello but did not activate message mode.
Revisit automatic negotiation when a supported path preserves ordered
KeyUpdate in both roles without taking over the handshake.
