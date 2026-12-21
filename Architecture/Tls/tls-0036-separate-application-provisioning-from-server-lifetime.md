# TLS-0036: Separate application provisioning from server lifetime

Status: Application-owned enrollment accepted by Stefano after the isolated
Windows trial. Supersedes TLS-0035, not TLS-0015. The separate utility accepts
the limits below. No library-owned Windows key creation or deletion.

## Decision

The application owns the named identity, its provisioning decision, rotation
and eventual retirement. SC implements portable provisioning, not removal.
Never delete a persisted key, including on failure, close or destruction.
Never import on listener start, preflight or connection setup. Use the same
leaf-first PEM chain and unencrypted RSA PKCS#8 private key on all hosts.

    TlsProvisionOptions provision;
    provision.name = "MyApplication.Server.v1";
    provision.persistence = TlsPersistence::ExistingOnly;
    SC_TRY(credentials.provision(chain, key, provision));
    SC_TRY(options.tls.setIdentity(credentials));

Use an explicit noncopyable TlsServerCredentials object and a copyable
TlsServerOptions snapshot with no authority to provision. Follow the existing
caller-borrow contract: immutable input storage and credentials must outlive
all snapshots, listeners and connections. Close only after draining them;
do not reuse old options after close. No live key handles in copyable options.
Keep the existing raw identity API unchanged. Reject re-provision while ready,
unknown policies, invalid names, empty required input and use before success.
Discard or replace every copy including staged HTTPS options after a failed
start and before close or rotation. No stale-copy detection. Check every
setIdentity result: failure preserves the previous identity.
Failure never publishes partial credentials. Repeat close is harmless.

| Policy | Linux and Apple | Windows |
|---|---|---|
| MemoryOnly (default) | Borrow PEM | Reject before key access |
| ExistingOnly | Borrow PEM | Verify the named key, never create |
| AllowIfRequired | Borrow PEM | Same read-only check as ExistingOnly |

Use a trusted ASCII application name for the two named policies: 1 to 255
letters, digits, dots, underscores or hyphens, first character alphanumeric.
Preserve spelling and reserve case variants for the same application.
Neither policy authorizes creation. A name alone grants no permission.
Reject names in MemoryOnly.
Linux and Apple do not write or look up a key. Their selected native backend
validates the pair on TLS setup as today. On Windows prepare DER and UTF-16
name in stable credential-owned storage and pass a TLS-0015 borrowed identity.
No new files, keychain UI, global certificate installation, ACL changes,
machine keys, private export, provider fallback or new link dependencies.

## Windows boundary

Require CurrentUser Microsoft Software KSP in the service user's loaded
profile. The application controls the namespace and serializes provisioning,
rotation and retirement across processes; no hostile same-account writers.
Before any possible write require a durable application-configured name,
strict bounded input (one version-zero unencrypted RSA PKCS#8 without optional
attributes, RSA >= 2048), leaf match via ephemeral import, and all symbols.
Check the full supplied chain encoding. Use silent APIs. Clear private scratch.
Require explicit authorization to use an existing matching key, verify scope,
provider, RSA size, signing-only usage, non-export policy and public identity.
Check these on both creation and reuse. The application must keep the binding
and policy immutable until all borrowers drain. No continuous verification.
Never heal, replace or adopt a mismatch. Do not retry a collision. Only a
definite absence permits creation. Open and inspect the finalized key again.

No overwrite flags. Establish and verify policy before supplying the blob.
Only the separate utility accepts the storage limitations below. Track failed
import, unfinalized handles, finalization and post-write verification distinctly.
An interrupted or uncertain attempt can leave a persistent key. Retain the
configured name and expose disposition separately from the primary error;
require operator inspection before retry. Never clean up by deleting a key.
The application must durably record pending intent before possible creation,
and reconcile unresolved attempts before another call, including on restart.
Matching key material alone cannot distinguish an interrupted attempt.
Require caller-owned reporting before enabling native writes: phase, scope,
provider, name, primary and release errors, no secrets. Distinguish no write,
verified reuse, verified creation, possible persistence and creation with
failed verification. Release only documented valid transient handles, respect
caller-free flags, and report provisioning release failures independently of
close. This does not change legacy connection teardown or imply its success.
Rotation uses a fresh name and drains old users.
The application handles retirement outside TLS; close is not retirement.

## Application-managed reuse

For managed Windows identities the application supplies a non-null
`TlsProvisionOptions::binding` on every call under its cross-process lock.
The application checks the protected journal against an independent enrollment
record (profile, provider, policy, canonical name and attempt ID). Only a
completed, reconciled entry supplies the exact ASCII name and SHA-256 of the
leaf DER. An unresolved entry supplies an empty binding or stops before calling
SC. Do not initialize either field from the request being checked.

SC checks the supplied binding after pair validation but before named lookup.
Neither policy may create with a binding, even on definite absence. A new
certificate, including renewal with the same public key, needs a new application
authorization. A binding is borrowed through provision only; it is not proof
of a live lock or journal durability. Null selects the legacy direct lookup
contract; it must never be used as recovery from a missing record.
Linux and Apple have no named lookup and ignore the binding on named policies.

## Separate enrollment utility

`WindowsPemProvision` is a Windows-only executable. Only its explicit
`enroll --allow-persistence` command may import. The application reserves a
fresh name and independently records a random attempt ID before invocation.
Use one trusted local profile, exclusive control over the name including
case aliases, and no competing writers. The utility exclusively locks a
profile-local journal for the operation. Verification never creates files
or keys. Controllers must retain the successful exit independently before
authorizing reuse. Missing evidence, uncertain exits and pending attempts
require manual reconciliation, not another enrollment. Never delete or
restore the journal to retry. Keep the name immutable through server drain.

The operator accepts that Windows does not document crash-atomic storage,
intermediate on-disk policy or competing finalizers. A failed operation may
leave a key. This relaxation applies only to the separate application utility.
It is not a guarantee about interrupted writes and does not change library
behavior. Do not deploy where these assumptions are unacceptable.

## Import order

Prefer the [property-first CNG import procedure](https://learn.microsoft.com/en-us/windows/win32/seccng/key-import-and-export)
to a named NCryptImportKey call that receives private bytes before restrictions.
The explicit test "Schannel unnamed policy before PEM import" exercises this
order with a public fixture and a null key name only:

1. Decode the PKCS#1 payload with CryptDecodeObjectEx and
   CNG_RSA_PRIVATE_KEY_BLOB. Require BCRYPT_RSAPRIVATE_MAGIC. Wipe both
   private buffers on every exit.
2. Create an empty RSA object with [NCryptCreatePersistedKey](https://learn.microsoft.com/en-us/windows/win32/api/ncrypt/nf-ncrypt-ncryptcreatepersistedkey).
   A null name selects an ephemeral object. Never specify overwrite.
3. Set signing-only usage and zero export flags. Read both back before
   supplying any private bytes. Stop on any failure or unexpected value.
4. Supply BCRYPT_RSAPRIVATE_BLOB via NCryptSetProperty. Verify both restrictions
   again before and after NCryptFinalizeKey and match the leaf public key.

The unnamed result establishes API compatibility, not persisted behavior.
For a named object, durable intent must precede step 2, not step 4. A failure
may leave a named object even if the private bytes were never supplied.
Do not infer exclusive finalization, on-disk policy or restart safety from
the null-name test. A collision, uncertain outcome or failed verification
must never cause a replacement, deletion or a second creation attempt.

## Recovery protocol

The utility records intent and completion in a new, exclusively opened file
under the local profile. TLS itself only opens existing keys. Simulated
journal states in tests are not durable storage.
The application must serialize all attempts and supply durable storage outside
TLS before enabling creation. An unavailable journal is not an empty journal.

| Last operation | Disposition | Recovery |
|---|---|---|
| Lookup or intent refused | NoWrite | No create call; reconcile any earlier pending record |
| Exclusive create attempted, including collision or finalize error | PossiblePersistence | Preserve intent; do not retry or remove the object |
| Finalize succeeded, policy or reopen not verified | CreatedUnverified | Inspect the binding before reuse |
| Reopened and matched; release or journal completion failed | VerifiedCreation | Do not publish credentials; reconcile the durable record |
| Completion durably recorded and all releases succeeded | VerifiedCreation | Publish borrowed identity; subsequent verified opens are reuse |

After an unresolved attempt the next process must consult pending intent
before opening any named key, even under ExistingOnly. A separate report for
the new attempt must not replace the original evidence. Simulated failures
exercise the refusal; application-side crash durability remains unverified.

Serialize the entire operation across processes, including lookup and reuse.
Bind the protected record to user/profile, provider, scope and canonical name,
retaining exact spelling. Only initial enrollment permits an empty journal.
Missing state after enrollment, corruption or unreadable storage blocks lookup.
Record a unique attempt ID, expected public fingerprint and policy with intent.
Complete only that ID, after matching both the original and reopened handles
and releasing all transient resources. Never log private material.

An acknowledgment can be lost after a successful durable write. Return failure
and withhold credentials. Require explicit reconciliation under the same lock
using a fresh read: pending blocks both policies; a verified completed record
permits verified reuse only, never automatic recreation. NoWrite describes
key-store effects, not whether an intent record exists.

## Trial boundary

The original review covered only the disposable public-fixture trial, not
distribution of the utility. For live qualification require an isolated
profile, a single reserved name, a protected external coordinator implementing
the above protocol, and baseline accounting. Resolve symbols and predecode
the bounded blob before intent. Accept only confirmed absence in the expected
profile, not an arbitrary open failure. Never retry a collision. Check exact
inventory delta, independent restart without writes and survival after drain.
Only the separate fixture owner may retire the verified test key under explicit
authorization. Stop on uncertainty. Do not exercise replacement or crashes in
a real store. An uncontended trial cannot establish crash atomicity, intermediate
on-disk policy or competing-finalizer behavior.

## Verification

Library-owned writes remain excluded. For the utility require exclusive
application control, no overwrite flags, policy readback before supplying
private material and again after import and finalization. Fake provider tests
precede native trials. Cover policy gates, wrong keys,
malformed material, collision, uncertain operations, release failure, restart
and reuse. Independently review before a separately authorized Windows trial.
Verify both protocol versions with independent peers, concurrent slot reuse,
shutdown and no writes on restart. Check that the designated key survives
close and only the independent fixture owner retires it. Do not count
import success as a working Schannel server.
