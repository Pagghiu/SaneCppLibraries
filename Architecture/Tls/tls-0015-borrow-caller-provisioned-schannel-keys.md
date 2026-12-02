# TLS-0015 - Borrow Caller-Provisioned Schannel Keys

Status: Accepted contract for experimental implementation; implementation and publication acceptance remain open
Date: 2026-10-15

The later [TLS-0017](tls-0017-bound-the-first-draft-support-contract.md) narrows the first-Draft acceptance scope,
including deferral of actual denied-ACL experiments. The ownership contract below remains accepted.

## Context

Successful Windows PKCS#12 import cleanup does not prove transactional rollback
after partial import, safe ownership under key-name replacement or crash recovery.
The library should not create persistent private keys as a side effect of loading
a server certificate. A caller-provisioned key permits native HTTPS without making
SC responsible for native key persistence and deletion.

## Decision

The first Windows Draft server identity contract uses an existing CurrentUser RSA
signing key in Microsoft Software Key Storage Provider. The caller supplies a
UTF-16 key name and DER leaf/intermediates. SC constructs fresh certificate contexts
in a private memory store and associates explicit provider/name/scope metadata.
Acquire silently, CNG-only and without healing or inherited cached key handles;
compare public keys independently. Require RSA signing and at least 2048 bits.

SC owns only its contexts, credentials and acquired handles. It never provisions,
deletes, overwrites, exports private material or repairs access to the persisted
key. Respect native handle-ownership flags. The caller keeps input buffers immutable
and the key/access available through all borrowing server/connection use and drained
credential teardown. Rotate to a new name before retiring old borrowers. Concurrent
external name replacement is not protected by this contract.

Reject unsupported scopes/providers and conflicting identity sources explicitly;
do not fall back to PFX, another scope, provider or plaintext. Windows persistent
PFX server imports are deferred from the first Draft and must be rejected before
import. Apple PFX and other backends'
PEM behavior remain unchanged. This decision supersedes Windows persistence choices
in TLS-0012, not TLS-0013's private-memory chain delivery.

## Confirmation

A standalone native proof reopened one non-exportable RSA-2048 signing key from
two separate server processes after provisioning handles closed. Independent
root-only peers authenticated localhost, negotiated TLS 1.2 ECDHE_RSA and received
the exact HTTP response. Mismatch/name/scope/DER rejection and exact fixture cleanup
were audited. Evidence is limited to the recorded Windows 11 ARM64/x64 elevated
CurrentUser SSH context; it is not product acceptance.

Require actual SC handshake/reuse/rollback, input/source/capacity tests, denied-access
coverage, lifecycle validation and independent review before claiming a supported
Draft. Services, LocalMachine, other KSPs/algorithms and publication are not approved
by this proof. Keep native key provisioning and exact fixture cleanup outside TLS.

Windows native-server tests require an externally provisioned fixture. The test
helper reads `SC_TLS_BORROWED_KEY_NAME`, `SC_TLS_BORROWED_LEAF_DER`,
`SC_TLS_BORROWED_INTERMEDIATE_DER`, `SC_TLS_BORROWED_WRONG_DER` and
`SC_TLS_BORROWED_ROOT_PEM`; it does not provision keys. Missing fixture input is a
test failure, not evidence that the backend lacks server support. Run both default
suites and the explicit native integration cases when accepting this path.

## Consequences

Windows applications must provision identities independently. This is more explicit
than a PFX convenience import and avoids library-created persistent-key orphans.
It does not eliminate deployment, ACL, rotation or operating-system maintenance.
