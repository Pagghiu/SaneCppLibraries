# CRYPTOGRAPHY-0013 - Bound the functional MVP

Status: Proposed
Date: 2026-12-30

## Context

The Draft promotion criteria include sustained use, platform coverage, documentation and maintainer review.
Since August 2026 the repository has exercised CBC and HMAC in Async Streams pipelines, alongside the direct
provider tests. This is recurring integration coverage. We found no evidence of sustained independent application
use. The project needs to distinguish this evidence from production adoption and security evaluation.

## Decision

Apply [SC-0017](../Global/sc-0017-publish-draft-and-mvp-libraries-deliberately.md) to a functional MVP on macOS,
Windows and Linux. Accept repeated in-tree integration as usage evidence for this stage, subject to maintainer
approval. Require independent usage feedback before considering a higher maturity level.

Keep OS random, HMAC and HKDF (SHA-256 and SHA-384), AES-GCM with 12-byte nonces and 16-byte tags, and legacy
unauthenticated AES-CBC with PKCS#7. AES keys are 128 or 256 bits. Preserve fixed caller storage, session lifetimes,
structured failures and explicit provider selection. OpenSSL 3 is optional, runtime-loaded and can allocate.

There has been **no formal cryptographic or side-channel audit**. MVP describes functionality only and provides
no security assurance, certification or guarantee of suitability. Keep this warning visible in the public header,
guide and README.

## Consequences

The native GCM baseline covers Windows CNG and the library's GCM composition over CommonCrypto AES on macOS.
Linux native coverage depends on the running kernel. AF_ALG GCM remains conditional, subject to its 4096-byte
AAD limit and outside this qualification. Linux GCM was exercised through explicit OpenSSL selection. BSD and
Fil-C remain experimental. No new primitives, protocols or API stability commitments follow from this decision.

## Confirmation

On ARM64 macOS, Windows and Linux, run Debug and Release with `SC_CRYPTOGRAPHY_TEST_REQUIRE_OPENSSL=1`.
Check `CryptographyTest`, `CryptographyOpenSSLTest`, `CryptographyAsyncStreamsTest` and
`CryptographyTransformStreamsTest` as well as the full suite. Inspect skips separately. Require known answers
for advertised primitives, native/OpenSSL GCM comparisons where both are available, buffer and reset checks
and both forms of the generated header. A skipped provider supplies no positive evidence.

## Related

- [Cryptography architecture](cryptography-architecture.md)
- [Async Streams adapters](../AsyncStreams/asyncstreams-0005-adapt-cryptography-through-template-only-streams.md)
- [Integration tests](../../Tests/Libraries/Cryptography/CryptographyAsyncStreamsTest.cpp)
