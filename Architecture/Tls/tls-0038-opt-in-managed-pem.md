# TLS-0038: Optional application startup enrollment

Supersedes the utility-only restriction of TLS-0036 for explicitly enabled
applications. Schannel remains a borrower. Ordinary credentials, backend
selection and listener startup never authorize a persistent write.

An application compiled with SC_TLS_ENABLE_MANAGED_PEM=1 can invoke the same
enrollment operation as WindowsPemProvision before setting listener options.
It supplies a reserved name and fresh attempt ID under exclusive ownership,
and must durably spend the attempt before granting EnrollOnce. VerifyCompleted
is for subsequent starts only after independently recording success. Unresolved
state, including lost success acknowledgment, requires operator reconciliation.
The application must preserve its own admission across journal loss or rollback.
Never infer freshness from the absence of a local file or key.

Keep the utility's private profile journal format. Require exclusive create,
definitive absence, flushed pending record before named creation, restrictive
policy and public identity checks on both handles, and checked releases before
completion. A closed journal and successful operation are required before use.
Restart requires matching pending and completed records and unique-name digest.
No replacement, adoption, deletion or retry. Rotate with a new name. The owner
keeps the binding immutable through drain and retires keys independently.

Assume a protected local user profile, no impersonation, serialized writers and
a private namespace. The journal cannot establish crash-atomic KSP behavior or
defend against same-user replacement. Microsoft Software KSP only. Other
backends use ordinary memory PEM; they never run Windows enrollment.
