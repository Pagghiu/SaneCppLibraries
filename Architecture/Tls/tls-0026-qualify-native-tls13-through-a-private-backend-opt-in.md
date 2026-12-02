# TLS-0026 - Qualify Native TLS 1.3 Through A Private Backend Opt-In

Status: Superseded by [TLS-0027](tls-0027-use-schannel-messages-for-tls13.md) for Windows TLS 1.3
Date: 2026-10-31

## Context

Schannel's modern credential and continuation adapters need native TLS 1.3
acceptance without advertising an unqualified capability. The public catalogue
and ordinary backend instances remain TLS 1.2-only. Duplicating the handshake
adapter for a diagnostic would not qualify the product path.

## Decision

Use an opt-in on one backend instance through the existing private
`SC_TLS_ENABLE_TEST_HOOKS` mechanism. No public header or production setting is
added. The hook may enable the instance's existing `supportsTLS13` capability only
when it is initialized as Schannel, has no attached connections, has genuinely
detected a TLS 1.3-capable native runtime, and the SDK provides modern credentials
and both TLS 1.3 protocol masks. The simulated runtime setter cannot establish
native eligibility. Closing/reinitializing the backend clears the opt-in.

Client and server must consult one shared version policy. Initially admit only
explicit TLS 1.3 minimum and maximum on an opted-in instance. Preserve TLS 1.2 for
an unspecified maximum and leave static capabilities and ordinary instances
unchanged. Exercise the real credential, handshake, record and metadata paths;
do not add a parallel handshake implementation or bypass authentication.

## Evidence Boundary

Test the hook's lifecycle, unsupported-runtime/SDK rejection and unchanged public
policy without opening fixture keys. Actual native acceptance requires a new
bounded product fixture packet and independently observed authenticated TLS 1.3
connections, post-handshake progress and lifecycle evidence. The successful
fixture creation/CSR/deletion trial qualifies only ownership tooling, not this
protocol capability. Public support remains gated until product qualification.

The explicit `TlsTest` section `Schannel TLS13 server authenticates to independent
peer` exercises a real borrowed identity, exact TLS 1.3 bounds, negotiated metadata,
fixed request/response bytes and peer-first close-notify. An independent
Node/OpenSSL client authenticated the Windows server with root-only trust and
`localhost` verification in Debug and Release. This demonstrates the native
server path, not full qualification: native client acceptance, KeyUpdate, negative
policy controls and HTTPS acceptance remain separate gates. The ordinary public
Schannel capability is unchanged.

## Branch disposition (2026-11-26)

Public Schannel client and server support stays at TLS 1.2 for this branch.
Independent server runs on Windows builds 26100.9711 and 26300.10075
delivered application data before the reciprocal TLS 1.3 KeyUpdate. The
peer had withheld its application request until the server finished processing
the update. This limits the claim to the builds and SSPI sequence tested.
The private opt-in remains available for qualification if a mitigation or
corrected build becomes available. Completing Linux TLS 1.3 qualification
and native TLS 1.2 regressions can proceed independently.
