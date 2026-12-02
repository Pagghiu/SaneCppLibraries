# TLS-0023 - Audit Borrowed Fixture Identity Without Conferring Cleanup Permission

Status: Superseded by [TLS-0028](tls-0028-bound-test-key-ownership.md). The tooling described below has been retired.
Date: 2026-10-31

## Context

The maintained Windows acceptance workflow must distinguish a fixture's exact
identity from its name. It must not adopt an unrelated key, confuse an inaccessible
key with an absent one, or treat a successful read-only audit as deletion permission.

## Decision

Keep identity inspection separate from process supervision and prepared manifests.
`TlsWindowsFixtureIdentity.cpp` opens an existing private-key handle for read-only
property and public-key inspection. This key-inspection mode never provisions,
signs, exports private material, deletes a key or accesses a certificate store. Opening a real key still
requires applicable native-operation authorization; compilation and synthetic
self-tests do not confer that authorization.

Open only the Microsoft Software KSP with CurrentUser scope, legacy key spec zero
and silent mode. Do not retry with another provider, machine scope or enabled UI.
On one opened handle, require exact name/unique-name matches, RSA algorithm/group,
2048 bits, key type zero, signing-only usage and export policy zero. Validate native
string lengths/termination and exact DWORD lengths before comparison. Close key
and provider successfully before reporting identity consistency.

Export only the public RSA blob. Validate the public header, bounded exponent,
256-byte modulus, absent private-prime fields and exact total size before hashing
with OS SHA-256. This is a structural check, not proof of mathematical RSA validity
or signing usability. Define its digest format as
`BCRYPT_RSAPUBLIC_BLOB-SHA256-v1`; do not silently accept historical GenericPublicBlob
hashes as equivalent. Certificate/SPKI digests are different representations.
Later certificate binding must compare normalized public components or explicitly
convert to the same representation.

Distinguish native unavailability from identity mismatch. Preserve BCrypt failure
stage/status separately from layout failures, and report NCrypt return statuses,
not GetLastError. Identity consistency proves only agreement with independently
supplied expected values at inspection time. It does not prove ownership,
authorization, private signing usability, certificate validity, chain delivery,
process quiescence or cleanup eligibility. The helper has no deletion operation.

## Confirmation

Compile and run synthetic checks only with:

```powershell
& Support\Scripts\TestTlsWindowsFixtureIdentity.ps1 -RepositoryRoot $PWD `
  -EvidenceDirectory (Join-Path $env:TEMP ('SC-Tls-Identity-' + [guid]::NewGuid()))
```

The runner compiles Debug/Release with warnings as errors and invokes only
`--self-test`. The same decoders, blob-layout checks, hash path and comparison
functions reject malformed lengths, terminators, policy bits and changed identity.
A fixed independently calculated SHA-256 answer and changed payload check avoid
a self-derived expected digest. Its zero-payload blob is synthetic layout data,
not an RSA key. Source/runner hashes are captured before compilation and checked
afterward; binary hashes are captured before execution and checked afterward.

These tests open no persisted key. The real key-audit entrypoint, negative native
key controls and actual fixture lifecycle remain separate acceptance gates. The
public-certificate mode has separate evidence under TLS-0024; it does not qualify
persisted-key inspection. Never infer native acceptance from a synthetic result.

## References

- [NCryptOpenKey](https://learn.microsoft.com/en-us/windows/win32/api/ncrypt/nf-ncrypt-ncryptopenkey)
- [Key storage properties](https://learn.microsoft.com/en-us/windows/win32/seccng/key-storage-property-identifiers)
- [Public RSA blob layout](https://learn.microsoft.com/en-us/windows/win32/api/bcrypt/ns-bcrypt-bcrypt_rsakey_blob)
