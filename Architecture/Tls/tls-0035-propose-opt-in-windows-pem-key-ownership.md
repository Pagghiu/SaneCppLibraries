# TLS-0035: Explicit opt-in Windows PEM key ownership

Status: Reviewed; blocked on provider guarantees. No key-store changes authorized. TLS-0015
continues to govern production. This is not a supported feature yet.

## Contract

The same leaf-first PEM chain and unencrypted RSA PKCS#8 key must work through
native TLS 1.2 and 1.3. Linux and Apple remain memory-only. Schannel rejected
a matching ephemeral key with SEC_E_NO_CREDENTIALS (TLS-0034).

Propose a named policy on TlsServerIdentity, copied by setIdentity():

    TlsServerIdentity identity;
    identity.certificate = chain;
    identity.privateKey = key;
    identity.keyStorage = TlsKeyStorage::AllowPersistentImport;
    SC_TRY(options.tls.setIdentity(identity));

The snippet shows the proposed policy only. The caller must also supply
the durable intent hook and diagnostic record described below.
Default MemoryOnly rejects Windows PEM before any write. The option permits
persistence only where required. It does not import in setIdentity(), apply
to clients, select another provider, or change trust. Reject mixed input and
opt-in on PKCS#12 or borrowed keys. Expose --allow-persistent-import in the
example, never infer consent from file names. No LocalMachine keys, ACL
edits, keychain UI, global certificate installation or external provider.
Keep caller PEM immutable through close. An imported non-exportable copy
does not protect the original PEM file.

## One owner, many borrowers

- Tls owns a noncopyable, nonmovable prepared server identity with bounded
  inline state, not a handle in copyable options. Plain TLS callers prepare
  once and pass a generation-checked borrowed view to connections. Keep
  name and DER in stable owner storage. Reject a stale generation after
  close/reuse. A successful setIdentity clears the old view and policy;
  failure preserves the old selection. Validate direct field assignments
  at setup too, and never transfer approval to a different PEM pair.
  Raw startServer on unprepared
  Windows PEM must fail, never silently import per connection.
- HttpsServerTransport owns one such instance per listener (not per slot).
  After validating static options and obtaining exclusive HTTP ownership,
  check slot zero and prepare the active snapshot before preflightHttpsServerOptions.
  Track the HTTP claim independently, including failure to release it during
  rollback before server assignment. Both preflight and accepted
  peers borrow the same instance via the active options snapshot. Keep
  Http independent. No extra storage for Apple or Linux connection slots.
- Each TlsConnection pins the owner before first use and unpins only after
  freeing SSPI context, credentials, certificate handles and borrowed key
  handles. Preserve native caller-free flags. Reject owner close while
  borrowed. One event-loop thread, no cross-thread sharing. A second listener
  gets its own unique key even for identical PEM. Rotation starts a new owner.
- **Prerequisite:** closeSchannel currently returns void and ignores native
  releases; TlsConnection::close clears state and reports success. Change
  these and partial-setup cleanup to preserve native failures before relying
  on a borrower count. A failed or ambiguous release marks the owner
  unsafe to delete, even after the last logical borrower disappears.
  Never blindly retry a consumed context/credential handle. Fault-inject
  each release, including preflight and recovery after partial setup.
- Keep provider entry points alive independently of transient preflight
  backends. Runtime-load all required symbols before changing state. Use
  private in-memory certificate contexts; decode with bounded scratch and
  clear temporary private DER on every exit. Do not retain decoded private
  bytes or put them in logs, manifests, errors or command-line arguments.

## Lifecycle and failure boundaries

1. Empty -> validated: check version, provider, policy, sizes, PEM labels,
   complete DER and supported chain (leaf plus up to four intermediates,
   16 KiB per certificate). Require RSA >= 2048 and compare the public
   key to the leaf using an unnamed ephemeral import. Reject mismatch,
   missing profile, unsupported policy or malformed data before persistence.
   Only version-zero RSA PrivateKeyInfo without optional attributes is
   eligible; no embedded naming, key policy or trailing input.
2. Validated -> creating: generate a fresh random name with the OS RNG.
   Make the exact name available to the caller for crash diagnostics before
   the first possible write. Never adopt an existing name; no overwrite
   flags or retries. Scope: CurrentUser Microsoft Software KSP only.
3. Creating -> unfinalized -> owned: named NCryptImportKey with deferred finalization
   and silent operation. Set signing-only usage and no export permissions
   before NCryptFinalizeKey. Verify effective scope, provider, unique ID,
   policy, size and SPKI on the original handle and a separately opened
   borrower. Keep the original creation handle; never export private bytes.
   Treat import itself as potentially persistent, not only finalization.
4. Owned -> serving: reuse the existing Schannel provider/name association
   and private chain policy. Check each borrower against the original
   identity, never repair key metadata. No ready callback until preflight
   and bind succeed. Native failure is terminal, no persistent fallback.
5. Serving -> draining: stop acceptance, drain callbacks, close all TLS
   sessions and preflight, then release the owner. Stop alone never deletes.
   Failed preflight, callback attachment or bind must enter the same unwind
   path. Early HTTP rollback must not clear the only cleanup state. Keep
   errors observable through explicit close even when start has failed.
6. Drained -> empty: only delete a positively identified SC-created key
   with the original retained handle. Recheck scope, unique ID and SPKI;
   never delete a key by name alone. Confirm absence. Successful deletion
   consumes the handle; never free it twice. Failed deletion or uncertain
   status -> quarantine, preserve diagnostics and prevent owner reuse.
   At most one delete attempt. Never auto-reopen to delete. Borrowed
   identities never enter deletion. Repeated close and destruction cannot
   retry deletion. Waiting for borrowers and a proven transient pre-delete
   check can be retried. After successful deletion retry only observation;
   a reappearing name is never a cleanup target.

## Limits requiring a decision

The policy alone must not be the only way to observe storage effects.
Propose a caller-owned diagnostic record, required alongside opt-in on all
platforms, with bounded fields: phase, original status, cleanup status,
generated name, unique ID, public fingerprint and ownership certainty.
No native handles or secret material. It outlives failed start and final
close, not just the adapter union. Reject sharing a busy record. On Linux
and macOS report no persistent action. Before persistence, invoke a
synchronous caller hook to acknowledge durable intent (attempt ID, name,
provider, user/scope and public fingerprint); refusal aborts before import.
Guard against reentrant start/close. Logging
the name does not authorize deleting it. The example must explicitly show
both errors and retain the record when closing after a failed bind.

| Failure | Permitted action |
|---|---|
| Before import, including diagnostics refusal | Release transient objects; no delete |
| Named import reports collision | No retry, adoption or delete |
| Import fails with uncertain persistent effects | Report uncertainty; never delete by name |
| Policy or finalize fails before identity proof | Release native resources; record unresolved state; no speculative delete |
| Credential, bind or peer setup fails after ownership proof | Drain all borrowers, then normal checked cleanup |
| Deletion fails or outcome unknown | Quarantine. Free only a documented still-valid handle; never retry deletion |
| Deletion succeeds, absence check fails | Handle consumed; report unconfirmed cleanup, never delete again |

A crash, failed partial import without a returned handle, denied cleanup or
external replacement can leave a persisted private key. Return a distinct
cleanup status plus exact name, provider, scope and available public identity
metadata separately from the original failure. No prefix sweeps, automatic
adoption, restart cleanup or deletion of uncertain keys. Application-owned
durable diagnostic recording is needed to identify pre-crash attempts.
A destructor cannot guarantee or report cleanup; require explicit close.
The borrowed-key contract excludes hostile same-user name replacement.
That exclusion cannot justify destructive cleanup. A replacement using
the same PEM has the same SPKI. A check before deletion is not atomic.

## Independent review outcome

The public import contract documents collision handling and deferred
finalization. The finalize contract states that an unfinished key cannot be
used. Neither establishes that no less-restricted persisted key can exist
before policy takes effect, or that concurrent finalization cannot clobber
a replacement. The delete contract documents handle consumption but does
not specify generation binding under replacement. Require evidence for
all three properties for the Microsoft Software KSP. Until then reject
the proposed mode before import. A successful happy-path VM run would
not close these gaps. Without guarantees retain caller provisioning and
do not implement automatic persistent deletion.

## Gates before implementation or release

- Obtain independent read-only design review and user acceptance of residual
  persistence risks before any store-changing probe. Verify that native
  import policy can be enforced before persistence and that deletion by
  original handle cannot target a replacement. If not demonstrable, stop
  rather than relax ownership. Do not change the default.
- First exercise transitions with fake native operations: collision, partial
  import, finalize failure, policy mismatch, preflight/bind failure, active
  peers, close retry, replacement, denied deletion and double close. Assert
  zero writes on default, invalid input and borrowed-key paths.
- Separately authorize a bounded native trial with before/after inventories,
  one unique test identity, no global certificates, and exact audited cleanup.
  No intentional orphaning, forced crash or replacement in a real key store.
- Only then verify root-only authenticated requests with the shared fixture,
  TLS 1.2 and 1.3, concurrent peers, slot reuse, stop/restart and exact
  restoration in Debug/Release. Preserve existing borrowed-key CI. Report
  provider/profile limitations and crash recovery instructions in both guides.

References: [NCryptImportKey](https://learn.microsoft.com/en-us/windows/win32/api/ncrypt/nf-ncrypt-ncryptimportkey),
[NCryptFinalizeKey](https://learn.microsoft.com/en-us/windows/win32/api/ncrypt/nf-ncrypt-ncryptfinalizekey),
[NCryptDeleteKey](https://learn.microsoft.com/en-us/windows/win32/api/ncrypt/nf-ncrypt-ncryptdeletekey).
