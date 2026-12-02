# TLS-0022 - Bind Prepared Windows Fixture Inputs Without Claiming Authorization

Status: Superseded by [TLS-0028](tls-0028-bound-test-key-ownership.md). The tooling described below has been retired.
Date: 2026-10-31

## Context

One-off mutable Windows fixture manifests mixed preparation, provisioning, native
test results and cleanup. A prepared manifest cannot contain the identity of a
key or certificates that have not been created. PowerShell 5.1 JSON conversion
also loses duplicate properties before schema validation can reject them.

## Decision

Use the small `TlsWindowsFixtureManifest.psm1` module for immutable, versioned
prepared-input declarations only. It has no provisioning, native inventory,
private-key, signing, test execution or cleanup entrypoint.

The fixed XML schema binds an attempt UUID, declared machine/SID/session, derived
fixture and negative-test names, exact CurrentUser Software-KSP RSA-2048
nonexportable signing policy, and bounded role/path/length/SHA-256 artifact records.
Purpose is always `PreparedNoKey`; provenance is always `DeclaredInputs`. Names
declare intentions: they do not establish that either key is absent. Baseline
files are opaque inputs, not qualified inventories. Future public certificates
and native identity results must be bound by separate receipts, never placeholders
or changes to this manifest.

Use .NET XML APIs, not a custom parser: strict UTF-8 without BOM, declared UTF-8
when a declaration is present, prohibited DTDs/external resolution, 64 KiB input,
depth at most two and at most 64 artifacts. Require exact elements, attributes,
order, policy and scalar syntax; reject namespaces, duplicate fields, comments,
processing instructions and mixed content. Create the manifest with `CreateNew`;
return its digest only after successful write and close. A partial file is an
incomplete attempt, not something the helper may repair or overwrite.

Readers require an independently retained expected digest, then hash and parse
the same bounded bytes. Artifact length and digest come from one opened stream.
Use absolute literal filesystem paths; reject device paths, alternate streams
and observed reparse-point components. Ordinary local and UNC paths are supported.
Reparse checks and hashes do not prevent later replacement or establish remote
share integrity. The eventual runner must validate at its consumption boundary.

An explicit context check compares current machine name, user SID and process
session ID. This is an operational mismatch guard, not durable machine/session
identity, approval or authentication. A caller can fabricate declarations or
recompute hashes; doing so does not confer authorization. Synthetic inputs and
self-test success must never be presented as native evidence, `TestsPassed`,
`VerifiedClean`, provisioning permission or cleanup eligibility.

## Confirmation

Run the key-free self-test in Windows PowerShell 5.1 with a fresh directory:

```powershell
& Support\Scripts\TestTlsWindowsFixtureManifest.ps1 `
  -EvidenceDirectory (Join-Path $env:TEMP ('SC-Tls-Manifest-' + [guid]::NewGuid()))
```

It creates synthetic files only and exercises roundtrip/hash binding, refused
overwrite, malformed/ambiguous XML, wrong policies/types, depth/size/count bounds,
invalid encodings, context mismatch and changed input artifacts. It neither reads
native key/store inventories nor proves an actual fixture or certificate chain.
Live reparse races and remote-share integrity are not qualified by these tests.

## Observed Baselines

`CaptureTlsWindowsFixtureBaseline.ps1` supplies a separately authorized read-only
metadata input. It pins the native inventory tool, requires complete supervised
execution and reconciles the bounded key-name protocol's scope counts and footer.
Names remain exact UTF-16 code-unit hex records; no private key is opened.
The six CurrentUser/LocalMachine My/Root/CA stores are opened read-only and
existing-only, including archived certificates, and only thumbprints are retained.

Record capture interval, account/session context, source/tool hashes and the
archived-entry policy. This is not an atomic snapshot and does not validate key
contents, grant provisioning permission or establish cleanup eligibility. Bind
the resulting immutable baseline file as a prepared-manifest artifact; recapture
or validate the required baseline at the actual authorized mutation boundary.
Its pure parser self-test and actual metadata capture are distinct evidence.
