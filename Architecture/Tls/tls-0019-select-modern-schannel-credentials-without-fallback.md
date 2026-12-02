# TLS-0019 - Select Modern Schannel Credentials Without Fallback

Status: Accepted for the experimental branch; publication is not authorized
Date: 2026-10-29

## Context

Schannel TLS 1.3 requires SCH_CREDENTIALS rather than the legacy SCHANNEL_CRED
structure. A modern SDK does not prove that the running OS implements that API,
permits TLS 1.3, or accepts a particular identity.

## Decision

Use a shared private credential-acquisition helper for client and borrowed-server
connections. On Windows 10 / Server version 1809 and later, use SCH_CREDENTIALS
with one mandatory TLS_PARAMETERS policy. On older runtimes, retain the legacy
TLS-1.2-only structure. Select API compatibility using runtime-loaded RtlGetVersion;
do not add link dependencies or public system headers. Failure to query the runtime
is explicit. A failed modern credential acquisition is never retried through the
legacy API.

Construct disabled-protocol masks from named, role-specific known protocol flags,
not a complement containing reserved bits. Disable obsolete protocols and DTLS;
honor the requested TLS 1.2/1.3 range. Do not set TLS_PARAMS_OPTIONAL. Preserve
verification flags, strong crypto, NO_DEFAULT_CREDS and the borrowed server's
memory-store flag. Certificate-chain construction, caller-owned CNG key lifetime,
identity checks and rollback remain unchanged.

Runtime compatibility is not an enabled-protocol or signing-capability test.
Windows 11 and Server 2022 are the native TLS 1.3 OS floors; OS policy and identity
compatibility still require authenticated handshake evidence. During this staged
change, public Schannel startup and capabilities remain TLS-1.2-only, including an
unspecified maximum. Promotion requires the separate post-handshake continuation
and native qualification targets. Secure Transport is unaffected.

## Confirmation

Test role-specific masks, invalid ranges and runtime version boundaries. On a
modern Windows runtime, exercise modern and forced legacy outbound credential
acquisition with verified TLS 1.2 ClientHello generation and no identities or
network connection. These checks do not qualify server signing or TLS 1.3.
Authenticated borrowed-server Debug/Release qualification belongs to the bounded,
separately authorized Windows fixture batch.

## References

- [SCH_CREDENTIALS](https://learn.microsoft.com/en-us/windows/win32/api/schannel/ns-schannel-sch_credentials)
- [TLS_PARAMETERS](https://learn.microsoft.com/en-us/windows/win32/api/schannel/ns-schannel-tls_parameters)
- [RtlGetVersion](https://learn.microsoft.com/en-us/windows/win32/devnotes/rtlgetversion)
