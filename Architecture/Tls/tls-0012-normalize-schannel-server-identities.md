# TLS-0012 - Normalize Schannel Server Identities

Status: Superseded by TLS-0015 for Windows server identity loading
Date: 2026-10-02

## Context

Schannel server credentials need persisted private keys across the LSASS boundary. Importing an arbitrary PKCS#12
aggregate persistently can create keys that are not tracked by the selected certificate context. In particular, a
PFX can contain an unassociated private-key bag that certificate-bound enumeration does not expose.

## Decision

Import the input ephemerally with PKCS12_NO_PERSIST_KEY, PKCS12_ALWAYS_CNG_KSP and CRYPT_EXPORTABLE. Require exactly
one certificate-bound private-key identity. Reject zero or multiple identities before any persistent import.

Build a fresh memory store from encoded certificates only, excluding imported provider/container properties.
Explicitly borrow the selected CERT_KEY_CONTEXT with CERT_STORE_NO_CRYPT_RELEASE_FLAG into its new context.
Keep the inspected store alive until the narrowed store is released. Export only this normalized store,
without extended properties, then persist the result in the requested user or machine scope using the CNG provider.
Never persist the original input aggregate. Unassociated input key bags are discarded, not treated as usable identities.

Use the connection's existing 32 KiB Schannel output storage before the handshake starts. Check export size before
writing, fail with a structured capacity error, and wipe the scratch buffer and converted password on every return.
All additional CryptoAPI functions remain runtime-loaded and private; public storage and headers do not grow.

## Consequences

Import/export work is added to server startup, not record processing. Native providers may allocate internally.
Only one usable identity is supported; multiple certificate contexts exposing keys are conservatively rejected even
if they might refer to the same key. Export normalization has a fixed capacity and does not preserve arbitrary PFX
metadata or non-certificate objects. Public certificate preservation does not itself validate the chain.

This narrows persistent-key ownership but does not eliminate import rollback or process-termination concerns.
Existing close/rollback deletion remains mandatory and must be proved against actual user/machine key containers.

## Confirmation

Windows probes cover zero/one/two-key aggregates, extra public certificates, malformed input, wrong password and an
orphan-key bag. Normalized output contains only the accepted private key. Provider key-name snapshots remain unchanged
after nonpersistent inspection. Production regression tests, authenticated peers, bounded-capacity failures and actual
persistent-container cleanup must pass before release acceptance.

## Related

- [Identity formats](tls-0005-accept-pem-and-pkcs12-server-identities.md)
- [Cleanup and lifetime](tls-0008-enforce-backend-lifetime-and-observable-cleanup.md)
