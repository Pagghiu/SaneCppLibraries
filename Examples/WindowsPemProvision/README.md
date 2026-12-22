# Windows PEM enrollment

This experimental Windows-only command imports the same PEM pair used by
[BasicHttpsServer](../BasicHttpsServer/README.md) into a **persistent**
CurrentUser Microsoft Software Key Storage Provider signing key. Enrollment
is a separate deployment step, never a side effect of starting TLS or HTTPS.
Neither the utility nor the libraries delete or replace keys.

Applications that need to automate this step can opt into
[TlsManagedPem](../../Documentation/Libraries/Tls.md#optional-application-startup-enrollment).
The utility and the extension share the same journal and admission rules.
Do not enroll twice. Use verify-only admission after a recorded successful import.

Use only a dedicated Windows account with a loaded, protected local profile.
Run both programs as that user. The application must exclusively control the
key name, its case variants, the PEM files and the journal through shutdown.
Do not use a shared namespace or a profile subject to rollback. Windows does
not guarantee crash-atomic import or intermediate on-disk policy here. An
interruption may leave a key. If those limits are unacceptable, use an
independently provisioned key instead.

## Prepare

From a Visual Studio Developer PowerShell in the repository root:

```powershell
.\SC.bat build configure WindowsPemProvision
.\SC.bat build compile WindowsPemProvision Release
.\SC.bat build configure BasicHttpsServer
.\SC.bat build compile BasicHttpsServer Release
```

Use a leaf-first PEM chain (up to five certificates, 32 KiB total) and a
matching, unencrypted RSA-2048 PKCS#8 private key with exponent 65537.
Protect the source key: the Windows copy is non-exportable but the original
PEM is still readable. Use regular local files, not links.

## Enroll once

Reserve a fresh trusted name (1–96 ASCII letters, digits, dots, underscores or
hyphens, beginning with a letter or digit). Generate a fresh attempt ID:

```powershell
$name = 'MyApplication.Server.v1'
$attempt = [guid]::NewGuid().ToString('N')
```

**Before launch**, durably record that this attempt is spent in your protected
deployment system outside the profile. Record the user SID, provider, name,
attempt, expected leaf DER SHA-256 and signing-only policy. Serialize all
operations for the name. Never configure a retry.

```powershell
.\SC.bat build run WindowsPemProvision Release -- enroll --allow-persistence $name $attempt C:\Server\chain.pem C:\Server\key.pem
if ($LASTEXITCODE) { throw 'Stop and reconcile enrollment' }
```

Retain the successful exit and the matching `Enrolled` line independently.
Check the name, attempt and leaf fingerprint against your deployment record.
Only after all checks pass may you authorize this binding for reuse.

## Verify and serve

On restart load the exact name and attempt from the successful deployment
record. Do not generate another ID. Verify before starting the server:

```powershell
.\SC.bat build run WindowsPemProvision Release -- verify $name $attempt C:\Server\chain.pem C:\Server\key.pem
if ($LASTEXITCODE) { throw 'Do not start HTTPS' }
.\SC.bat build run BasicHttpsServer Release -- --certificate=C:\Server\chain.pem --private-key=C:\Server\key.pem --identity-name=$name --existing-only --tls-version=1.3
```

`verify` does not install a key. It checks the completed journal, key identity,
policy and supplied pair. The server independently checks the pair and named
key; it does not read the journal. Keep the binding unchanged until all users
drain. For in-process checks use `TlsProvisionOptions::binding` with the
recorded name and fingerprint.

## Interrupted or failed attempt

Stop on missing evidence, nonzero exit, conflicting name or any uncertainty.
Preserve the output and the profile-local file
`%USERPROFILE%\AppData\Local\SC.Pem.<lowercase-name>.journal`.
The utility reserves this file exclusively, flushes intent before attempting
creation, and appends completion after reopen, verification and release.
An empty or incomplete file is not authorization to try again.

Have the application owner reconcile the attempt, journal and CurrentUser
key inventory. Do not rerun enrollment, delete a file to reset state, adopt a
key by name, or treat a later successful lookup as proof of the original exit.
Rotate under a new name. The owner alone handles retirement after drain.
