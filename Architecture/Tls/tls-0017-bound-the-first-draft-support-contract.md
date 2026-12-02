# TLS-0017 - Bound The First Draft Support Contract

Status: Accepted for the experimental branch; publication is not authorized
Date: 2026-10-23

## Context

Native/runtime TLS channels and authenticated basic HTTPS servers are feasible.
An expanding hardening campaign obscured the finite first-Draft outcome and the
distinction between supported behavior and future platform work.

## Decision

Target basic HTTP/1.1 HTTPS and TLS streams on tested Windows Schannel, native
macOS 15+ Secure Transport and Linux runtime GnuTLS/OpenSSL 3 configurations.
Keep native TLS at 1.2, Windows identities borrowed CurrentUser software-KSP RSA,
and Apple server identities memory-only PKCS#12. Preserve explicit storage,
authentication, cleanup and Http/Tls separation contracts.

Complete one runnable cross-platform example, a fixed essential safety checklist,
one frozen-candidate validation matrix, independent design/security reviews and an
honest readiness packet. New features and exhaustive fault campaigns are future
objectives. Older-macOS repair and actual denied-ACL/crash-recovery experiments
are explicitly deferred, not claimed passing. This narrows the acceptance gate
in TLS-0015's Confirmation section; its borrowed-key ownership contract is unchanged.

## Consequences

The Draft has a comprehensible supported configuration rather than portable
feature parity. Deferments and lack of a support SLA are prominent. Real defects
in supported behavior still block readiness; a no-go cannot be relabeled a release.
No integration/publication follows automatically from successful validation.

## Confirmation

Guides, BasicHttpsServer README and Draft policy agree on providers, identity
formats, OS scope, verification defaults, shutdown and update/reporting duties.
Independent peers authenticate the example on all three supported platform paths.
The final candidate records exact evidence and unresolved limitations.

## Related

- [Draft policy](../../Documentation/Pages/TlsHttpsDraftPolicy.md)
- [Borrowed Schannel identities](tls-0015-borrow-caller-provisioned-schannel-keys.md)
- [Session close versus half-close](tls-0016-distinguish-session-close-from-write-half-close.md)
