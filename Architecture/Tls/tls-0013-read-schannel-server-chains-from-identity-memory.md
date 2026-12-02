# TLS-0013 - Read Schannel Server Chains From Identity Memory

Status: Accepted for experimental implementation; publication acceptance remains open
Date: 2026-10-13

## Context

The normalized PKCS#12 identity preserves its public intermediate certificates, but Schannel's default TLS 1.2
server credential path does not present them to an independent client trusting only the root. Installing them into
shared Windows certificate stores is outside the library's contract.

## Decision

Set the public SDK flag `SCH_CRED_MEMORY_STORE_CERT` when constructing server `SCHANNEL_CRED` credentials. Retain the
existing imported identity store and certificate context through credential and connection teardown. The flag adds
no public storage, function ABI, dependency or client behavior change. Do not redefine another flag or change identity
import, persistence, deletion, trust, protocol bounds or client authentication policy.

This decision applies only to the existing TLS 1.2 server path. It does not promise TLS 1.3 or `SCH_CREDENTIALS`
behavior. Microsoft ships the flag in its SDK, but its public credential reference does not establish the behavior's
supported-version floor. Record observed OS/SDK/provider evidence and validate every Windows baseline claimed at
publication; successful credential acquisition alone is not proof of chain delivery on an older OS.

## Confirmation

A bounded control/candidate experiment on Windows 11 Enterprise ARM64 build 26200, running x64 executables, uses the production TLS implementation
and the same identity/key path. The control sends only the leaf and fails issuer verification. Adding only the flag
sends the leaf and intermediate, permits root-only hostname verification by OpenSSL 3.1.4, and delivers application
data. Default peer trust sources are disabled. User/machine Software KSP names and CA certificate hashes are restored
after explicit close. This is observed behavior, not a general Windows compatibility or key-ownership guarantee.
The recorded toolchain is MSVC 14.44.35207 with Windows SDK 10.0.26100.0. The actual HTTPS library also passes
strict root-only OpenSSL chain/hostname checks in Debug and Release with coordinated peer completion. This does not
prove revocation checking: the offline chain fixture provides no revocation information.

A separate actual-library HTTPS fixture on the same host passes default Schannel curl 8.4.0 in Debug and Release:
current valid CRLs permit HTTP 200; a revoked leaf and an unavailable intermediate CRL both fail certificate
verification before any HTTP request. It supplies leaf/intermediate CDPs but no issuer AIA. HTTP retrievals and
byte-exact cached CRL provenance are recorded; repeated runs reuse native caches without clearing or priming them.
Peer completion is signalled explicitly, and the server slot must drain before fixture shutdown. User/machine
key-name sets and Root/CA/My certificate hash sets are restored after natural teardown. This is server
interoperability evidence, not a portable client revocation
policy, partial-import rollback proof, or validation of another Windows baseline.

The final library must pass the root-only independent HTTPS regression in Debug and Release, wrong-root and
wrong-hostname controls, reuse, and standalone/platform checks. Keep persistent PFX partial-import ownership,
same-name replacement, interactive-user validation, deletion failure and crash recovery as separate release gates.

## Consequences

Callers supply the complete public intermediate chain in the identity. No global certificate installation or cache
priming is introduced. Normal close tests do not prove crash-safe key cleanup. The libraries remain unpublished and
experimental until the broader release and security-maintenance gates are explicitly accepted.

## Sources

- [Microsoft SCHANNEL_CRED reference](https://learn.microsoft.com/en-us/windows/win32/api/schannel/ns-schannel-schannel_cred)
- [Microsoft source flag definition](https://github.com/microsoft/msquic/blob/main/src/platform/tls_schannel.c)
- [MongoDB memory-store usage and TLS 1.3 limitation](https://github.com/mongodb/mongo/blob/master/src/mongo/util/net/ssl_manager_windows.cpp)
- [Identity normalization](tls-0012-normalize-schannel-server-identities.md)
