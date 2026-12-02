# TLS-0024 - Bind Public Fixture Certificates With An Offline Supplied-Anchor Policy

Status: Superseded by [TLS-0028](tls-0028-bound-test-key-ownership.md). The tooling described below has been retired.
Date: 2026-10-31

## Context

The fixture workflow needs to bind the generated leaf certificate to the observed
borrowed key and qualify the supplied chain/name before starting TLS acceptance.
An SPKI/certificate digest is not the auditor's versioned public RSA blob digest.
These checks must not silently install certificates or enable URL retrieval.

## Decision

Use a separate `--audit-certificate` mode in the fixture identity helper.
It reads three bounded public certificate files and an independently supplied
public-key digest. It never opens a persisted private key or signs. Import the
leaf's public key into a volatile BCrypt handle, export the same public RSA blob
format used by key inspection, hash it with OS SHA-256 and destroy that handle.

Use Crypt32 rather than custom path-validation or signature code. Build one exact
leaf/intermediate/root chain with a dedicated engine: memory-only exclusive root
and empty exclusive TrustedPeople. All restricted-store handles must be null in
exclusive mode, as required by the SDK; supply the intermediate through the
chain-build call's additional store. Do not set restricted Root to a private root. Disable AIA,
URL retrieval and automatic root updates; do not enable revocation checking.
Require zero trust errors, the exact three supplied certificates in order, and
successful server SSL policy with no ignore flags and zero policy error.

Require unique modern fixture KU/EKU/SAN/basic-constraints extensions, explicit
digitalSignature/serverAuth, a non-CA leaf and CA issuers. The fixture profile
requires an exact case-insensitive DNS SAN, not wildcard or CN fallback. This is
not a replacement production certificate validator. Capture validation time,
hostname and hashes of the same file bytes that were parsed in a success record.

Reject ambiguous relative, device, alternate-stream and observed reparse paths.
Use absolute drive or UNC file paths; UNC reads explicitly access the caller's
share. Disable certificate URL retrieval, not all network filesystem access.
Path checks cannot prevent intermediate-directory replacement races or establish
remote-share integrity. Parse one bounded complete outer ASN.1 SEQUENCE frame
before Windows decoding; this is not proof of canonical DER throughout.

No code explicitly opens or modifies a system certificate store. Nevertheless,
Crypt32 may internally consult native trust metadata; do not promise zero internal
store reads. Only stores created by this helper are guaranteed memory-only.
Release chain before engine before stores. This mode does not prove revocation,
system trust, private-key usability, TLS interoperability or cleanup eligibility.

## Qualification Gate

Compilation and synthetic framing/path/hash tests do not qualify the native
certificate mode. Obtain applicable authorization before its bounded public-file
tests. Required controls include valid matching chain, wrong public key/name,
wrong/missing issuer, expiry, invalid usage and trailing data, with classified
failures and input/result hashes. Native fixture integration and immutable receipt
binding remain separate work. Keep the mode unqualified until those results exist.

On 2026-10-31, all 14 cases passed in both Debug and Release on Windows 11 build
26300 ARM64, with the x64 MSVC helper. Every supervised process completed with its
expected exit code and zero active members. The first attempt failed at engine
creation because it combined exclusive and restricted handles; the SDK explicitly
forbids that combination. The diagnosed correction retained exclusive trust and
offline flags, and the original failed evidence was preserved. This qualification
does not cover the key-audit mode, revocation or actual TLS connections.

## Reproduction Inputs

`GenerateTlsWindowsPublicCertificateFixtures.sh` requires OpenSSL and Node.js. It
reuses already-public repository test keys in a temporary directory, retains public
certificates only and does not access native key stores. Node's X509/JWK APIs form
an independent versioned public-blob digest; OpenSSL checks valid, wildcard and
CN-only controls plus classified expiry, purpose, name and issuer failures.
Never use these known-public test keys as application credentials.

`TestTlsWindowsPublicCertificates.ps1` defaults to preparation only. Pin its source,
binary receipts, public-key digest and generator-record digest. It requires all
nine DER role hashes to match that record. Retain the resulting prepared-plan
digest independently. `-ValidatePreparedPlanOnly` checks this binding without
native certificate calls. After applicable authorization, execution additionally
requires the pinned prepared plan and reviewed supervisor digest; it must not
silently adopt a fresh batch. A switch is execution intent, not authorization.

The fixed 14-case matrix runs in Debug/Release only when explicitly enabled.
Success requires completed supervision, zero remaining processes, exact child
exit/state/stage and expected native error codes or trust bits. A timeout or
uncertain wrapper cannot become a passing negative control. Preparation artifacts
and script existence alone prove neither execution nor native qualification.

## References

- [Chain engine configuration](https://learn.microsoft.com/en-us/windows/win32/api/wincrypt/ns-wincrypt-cert_chain_engine_config)
- [Chain-building flags](https://learn.microsoft.com/en-us/windows/win32/api/wincrypt/nf-wincrypt-certgetcertificatechain)
- [SSL chain policy](https://learn.microsoft.com/en-us/windows/win32/api/wincrypt/nf-wincrypt-certverifycertificatechainpolicy)
- [SDK exclusive/restricted-store rule](https://github.com/microsoft/win32metadata/blob/main/generation/WinSDK/RecompiledIdlHeaders/um/wincrypt.h#L17938)
