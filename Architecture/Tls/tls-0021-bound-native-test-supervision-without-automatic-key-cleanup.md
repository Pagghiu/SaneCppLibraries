# TLS-0021 - Bound Native Test Supervision Without Automatic Key Cleanup

Status: Superseded by [TLS-0028](tls-0028-bound-test-key-ownership.md). The tooling described below has been retired.
Date: 2026-10-30

## Context

Windows native-server validation borrows an externally provisioned persistent key.
A test timeout is not permission to kill borrowers, delete that key, retry with a
replacement, or turn eventual completion into a passing attempt. Executable-name
checks and root-wrapper exit do not prove descendant quiescence.

## Decision

Use a dedicated Windows test helper, outside the libraries, to create each command
in a fresh named job through the documented process-creation job-list attribute.
Pass only its explicit standard handles. Reject existing job names and log files.
Do not enable breakaway or kill-on-close. Success requires observed zero active
job processes and the root process's successful exit before the deadline.
The helper encodes ordinary executable argv, not shell escaping. CMD entry uses
a separately tested fixed wrapper with normalized paths and rejected shell
metacharacters; it must not forward arbitrary commands through this encoder.

At a deadline or inspection failure, report failure/uncertainty, retain evidence,
and leave borrowers and any fixture untouched. Child-owned command wrappers must
retain their own shared-folder mapping until natural completion. Do not launch
borrowers through services or other brokers outside the job tree.

The job name may disappear when the last handle closes although processes remain.
A later failed OpenJobObject is therefore unknown, never proof of cleanup
eligibility. This first implementation has no handle custodian or automatic
recovery from an interrupted attempt. Such attempts require separate read-only
investigation and explicit maintainer disposition; they cannot enter automated
fixture cleanup. Enclosing jobs and external termination remain environmental
constraints, not guarantees supplied by this helper.
Inspection exit status alone is not cleanup eligibility: a successful query can
observe active processes. The launch manifest binds job name, session, command
and subsequent results. Default job security is not an isolation boundary
against processes running as the same account.

Keep fixture creation, exact-key identity checks, test execution, deletion and
independent clean verification as separate workflow states. TestsPassed never
implies VerifiedClean. No library or supervisor may delete a persistent key.

## Confirmation

Run `Support/Scripts/TestTlsWindowsTestTool.ps1` with a fresh evidence directory.
For example, in a Windows PowerShell session at the repository root:

```powershell
$evidence = Join-Path $env:TEMP ('SC-Tls-Supervisor-' + [guid]::NewGuid())
& Support\Scripts\TestTlsWindowsTestTool.ps1 -RepositoryRoot $PWD -EvidenceDirectory $evidence
```

Its Debug/Release checks use harmless processes only: successful/failed roots,
stdout/stderr, a descendant outliving a successful root, a bounded timeout with
natural child release, fail-closed missing job names, and refused log overwrite.
These are supervisor tests, not TLS, authentication or fixture-cleanup acceptance.
The helper's optional key-name inventory is separately read-only and bounded;
it does not inspect identity or establish that unrelated key contents are unchanged.

## References

- [Process-creation attributes](https://learn.microsoft.com/en-us/windows/win32/api/processthreadsapi/nf-processthreadsapi-updateprocthreadattribute)
- [Job object lifetime](https://learn.microsoft.com/en-us/windows/win32/api/jobapi2/nf-jobapi2-createjobobjectw)
- [Temporary object names](https://learn.microsoft.com/en-us/windows-hardware/drivers/kernel/life-cycle-of-an-object)
- [Nested jobs](https://learn.microsoft.com/en-us/windows/win32/procthread/nested-jobs)
