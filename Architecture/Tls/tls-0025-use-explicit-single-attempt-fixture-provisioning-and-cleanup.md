# TLS-0025 - Use Explicit Single-Attempt Fixture Provisioning And Cleanup

Status: Superseded by [TLS-0028](tls-0028-bound-test-key-ownership.md). The tooling described below has been retired.
Date: 2026-10-31

## Context

Windows TLS acceptance borrows a caller-provisioned persistent key. The public
certificate checks and metadata capture are qualified separately; neither creates
a fixture or grants permission to mutate a key store. A reusable workflow needs
one auditable ownership boundary without automatic recovery or deletion.

## Decision

Use one trusted writer, one immutable prepared manifest and one canonical attempt
directory. Every borrower must use that directory and the reviewed supervisor.
Copying a manifest does not authorize another attempt. This is an operational
ownership contract, not a security boundary against another process with the
same account's key-management rights.

Preparation is file-only. Bind the baseline and reviewed tool artifacts, select
a fresh GUID-derived name, and check both fixture/negative names against the
captured UTF-16 records. Report absence at that capture, not current absence.
Before an authorized mutation, recapture and compare scoped entries, context and
archived-certificate policy. Do not compare entire snapshot hashes: capture times
and provenance may differ even when the scoped inventories are equal.

Provide only separate `Provision` and `Cleanup` operations. They require separate
applicable authorization; no automatic finally cleanup, replacement key or retry.

### Provision

Validate the pinned manifest, context, fresh baseline and absent names. Exclusively
create and flush the canonical `ProvisionAttempted` record before calling CNG.
An existing or partial record stops the attempt. Create exactly the named
CurrentUser Microsoft Software-KSP RSA-2048 key with overwrite disabled, signing
usage only and zero export policy, setting policy before finalization.

A baseline is not a name reservation. Any provider collision ends the attempt;
never open/adopt an existing key as a creation fallback. The trusted writer must
exclude competing provisioning of this name. A random UUID reduces accidental
collisions but is not proof of atomic ownership against a competing writer.

Immediately inspect the same finalized handle and durably record name, unique
name, policy and the versioned public RSA-blob digest. Write this identity receipt
before CSR signing. Record the public CSR separately. A failure between creation
and the durable receipt is uncertain: leave evidence and require explicit audit,
not deletion by name. Releasing a handle is not cleanup of the persisted key.

### Cleanup

Close borrower admission before enumerating the complete launch ledger. The
maintainer must prevent further starts. Require every known launch to have a
successful, before-deadline completed job record with zero active members.
This includes the provisioner itself: the normal cleanup path requires its pinned
successful completion receipt, linked launch/observation hashes, matching process
identity and exact native success result. An identity receipt written before CSR
signing does not prove that provisioning exited. Uncertain provisioning requires
a separate audit/recovery disposition, not this normal cleanup path.
An explicitly recorded expected-negative result may count as success only when
its exact exit and failure classification match; a nonzero exit alone does not.
Timeout, missing completion or uncertain state blocks automated cleanup.

Under separate authorization, require inventory equal to baseline plus exactly
the recorded CurrentUser fixture key. Open that key once and validate exact
name/unique name/public digest/policy on the same handle. Flush an exclusive
`CleanupAttempted` record, then delete through that verified handle. A successful
`NCryptDeleteKey` consumes the handle; do not free or delete it again.

Keep deletion and independent baseline restoration as separate receipts/states.
If deletion succeeded but its receipt could not be written, an independent audit
may establish observed absence without issuing another delete. Missing receipts
never authorize automatic retry. Restoration means observed names/thumbprints,
not unchanged unrelated key contents, memory erasure or crash-proof recovery.

## Required Evidence

The maintained [qualification runbook](../../Support/Scripts/TlsWindowsFixture.md)
describes the explicit maintainer-run reproduction from a fresh checkout. It is
not an automated Windows CI or product TLS acceptance claim.

File/synthetic checks must show that existing/partial claims prevent creation,
collision prevents adoption, identity-receipt failure prevents signing, uncertain
borrowers or changed identity prevent deletion, and missing deletion receipts
prevent retry. Reuse qualified property/public-blob tests and supervisor checks.
Only a separately authorized native fixture run can qualify actual creation,
signing, same-handle inspection/deletion and independent restoration. Until that
passes, this contract does not complete the fixture workflow or TLS acceptance.

The native cleanup reader accepts at most 32 KiB of closure evidence. The caller
enforces that bound before launching and consuming the single-attempt claim.
Native results retain the observed deletion flag even if later receipt writing
or provider closure fails; that fact does not establish baseline restoration.

`Support/Scripts/TlsWindowsFixtureAdmission.psm1` provides pure evidence checks
for scoped inventory equality (or baseline plus exactly the fixture), absent
fixture/negative-control names, capture context and coverage, and a closed ledger
matching the predeclared jobs. Borrower results must have the exact planned exit
and adjudicated classification, before-deadline supervisor completion, zero
remaining members and distinct process identities. Its synthetic test does not
access native stores. These checks do not establish inventory freshness, validate
the classification against original output, authenticate receipts or prove that
an unrecorded launch never occurred. The reviewed caller must bind the inputs,
adjudicate output and enforce the single-writer/admission contract.

`Support/Scripts/TlsWindowsFixtureExecution.psm1` records an exclusive durable
launch claim before invoking the pinned job supervisor. It separately preserves
the supervisor observation and writes a completion receipt only after checking
before-deadline quiescence, exact success exit and native result. Existing or
partial launch state prohibits retries. Neither a timeout nor an error triggers
termination, deletion or automatic cleanup. This low-level helper records an
authorization reference; it does not grant permission or replace the caller's
manifest, inventory, identity and admission checks. Its tests supervise harmless
PowerShell children, not CNG fixture operations, and do not qualify native keys.

## References

- [Create a persisted key](https://learn.microsoft.com/en-us/windows/win32/api/ncrypt/nf-ncrypt-ncryptcreatepersistedkey)
- [Finalize a key](https://learn.microsoft.com/en-us/windows/win32/api/ncrypt/nf-ncrypt-ncryptfinalizekey)
- [Delete a key](https://learn.microsoft.com/en-us/windows/win32/api/ncrypt/nf-ncrypt-ncryptdeletekey)
