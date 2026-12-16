# Windows TLS test fixtures

Run the test scripts from an interactive PowerShell session or CI. The fixture
helper creates a fresh CurrentUser signing-only RSA key in the Microsoft Software
Key Storage Provider and writes the public certificate to a fresh directory.
The tests borrow the key. After the test processes exit, the helper deletes the
key through its original handle and checks that the name is absent. Chain tests
also get an ephemeral root and intermediate. Trust is supplied to the peers as
public files, and the runner leaves Windows certificate stores alone.

## CI and release checks

```powershell
.\SC.bat build compile SCTest Debug
.\Support\Scripts\CheckSchannelTLS13.ps1 -Configuration Debug -AllTests -CheckMessages
.\Support\Scripts\CheckTlsHttpsRelease.ps1 -Configuration Debug
```

Use the same configuration for compilation and execution. `-CheckMessages`
selects the Schannel TLS 1.3 record and HTTPS checks when running the full suite.
The release script uses Git for Windows Bash and OpenSSL 3 for independent
hostname and chain verification. The local CA has no revocation service.
Strict curl revocation checks run only with a caller-provided fixture. The script
can borrow an externally prepared fixture when all five environment variables
are present. The caller retains ownership of that fixture.

| Environment variable | Fixture input |
| --- | --- |
| `SC_TLS_BORROWED_KEY_NAME` | CurrentUser Software KSP signing key name |
| `SC_TLS_BORROWED_LEAF_DER` | `localhost` certificate matching the key |
| `SC_TLS_BORROWED_INTERMEDIATE_DER` | Issuer certificate for the leaf |
| `SC_TLS_BORROWED_WRONG_DER` | Leaf certificate for a different key |
| `SC_TLS_BORROWED_ROOT_PEM` | Root certificate in PEM format |

See also the [independent KeyUpdate matrix](TlsKeyUpdate/README.md) for both roles and AES suites.

## Independent TLS 1.3 peer

The explicit Schannel client system-trust tests use an IPv4 address supplied
through `SC_TLS13_SYSTEM_TRUST_IPV4`. Resolve **each test's own endpoint**
immediately before running it: `www.cloudflare.com` for the HTTP HEAD smoke
and close checks, `wrong-host.testserver.host` for the name-mismatch check.
Reusing the first address with a different SNI can fail before certificate
validation and is not evidence of hostname verification. These optional
external checks depend on DNS, the remote certificate and Windows trust.

Compile `SCTest` first. Choose a new fixture directory and a free loopback port.
The command below serves one connection on port `19433`.

```powershell
.\Support\Scripts\CheckSchannelTLS13.ps1 -Configuration Debug `
    -IndependentPeerDirectory C:\Temp\sc-tls-peer -PortOffset 300
```

Have the Node.js peer ready in a second terminal. The Windows test writes
`ready` after it starts listening, and its accept deadline is 15 seconds from
test startup. Readiness is the contents of `ready` matching `ready-token`. A
TCP probe would consume the connection. For an independent machine, set up a
loopback tunnel before starting the server and share the public `root.pem`.

```powershell
$fixture = 'C:\Temp\sc-tls-peer'
while (-not ((Test-Path "$fixture\ready") -and
    ((Get-Content "$fixture\ready" -Raw) -ceq (Get-Content "$fixture\ready-token" -Raw)))) {
    Start-Sleep -Milliseconds 50
}
node Support/Scripts/TlsSchannelTLS13Peer.mjs 19433 "$fixture\root.pem"
```

The peer authenticates `localhost` with the supplied root, requires TLS 1.3,
and checks the response and closure. Require both the peer and Windows test to
succeed. The specified fixture directory retains public files and readiness
markers. If the runner reports uncertain process completion, retain the named
key and files until every borrower has been accounted for.
