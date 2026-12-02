# TLS-0028 - Bound Windows fixture ownership to the test process

Status: Accepted
Date: 2026-12-13

## Context

The earlier qualification workflow provisioned persistent identities in one step
and supervised borrowers in another. It required manifests, offline certificate
checks and separate approval for cleanup. Ordinary regression tests need a fresh
identity for one run and have no reason to adopt a key from an earlier attempt.

## Decision

The Windows test runner creates a unique CurrentUser signing key and keeps its
original handle until its synchronous borrowers exit. It deletes only the key
it created and checks that the name is absent. If borrower completion is
uncertain, report the key name and retain the fixture for inspection.

The release runner may instead accept a complete caller-provided fixture.
Reject partial configuration. The caller retains responsibility for that key.
Neither path modifies trust stores. Production code continues to borrow keys
under [TLS-0015](tls-0015-borrow-caller-provisioned-schannel-keys.md).

## Consequences

This replaces the tools in TLS-0021 through TLS-0025. The runner does not
resume interrupted provisioning or recover abandoned keys automatically.
Independent peers get public certificates through the test channel.

## Confirmation

Run the [fixture checks](../../Support/Scripts/TlsWindowsFixture.md) and
[KeyUpdate matrix](../../Support/Scripts/TlsKeyUpdate/README.md). Check both
successful and failing subprocess exits, preservation of caller keys and
rejection of the untrusted leaf before HTTP data reaches the server.
