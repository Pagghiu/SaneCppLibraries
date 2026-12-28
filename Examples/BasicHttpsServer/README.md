# Basic HTTPS Server

A fixed-storage HTTP/1.1 server using OS TLS on Windows/macOS and a runtime-loaded
provider on Linux. It returns exactly `Hello over HTTPS\n`, has four connection
slots, and stops naturally after 30 seconds. `--seconds` accepts 1 through 3600.
At that deadline it stops accepting work and cancels remaining connections before
draining local teardown. It is not a production graceful-drain or certificate
management service.

The example uses `HttpsServer<4>::forVersion()` to select the exact TLS policy.
The PEM command accepts the same inputs on all three platforms. The
same request handler, readiness callback and stop/drain/close sequence run
on all three systems. The server and four HTTP slots live in static storage.

| Platform | TLS implementation | Identity supplied by you |
| --- | --- | --- |
| Windows | Schannel or explicit OpenSSL 3 | Schannel: existing CurrentUser Microsoft Software KSP RSA signing key plus matching PEM or DER. OpenSSL: PEM pair only |
| macOS (tested on 27.2.1, Apple Silicon) | Network.framework by default; Secure Transport for pinned 1.2 | RSA PEM pair or PKCS#12 file, imported into memory only |
| Linux | GnuTLS or OpenSSL 3 | PEM certificate chain and unencrypted PEM private key |

The default (`--tls-version=1.2-1.3`) prefers TLS 1.3 and accepts TLS 1.2
on the same port. This requires a provider supporting both versions.
Use `--tls-version=1.2` for a TLS 1.2-only listener or `--tls-version=1.3`
to reject TLS 1.2 clients. Windows uses Schannel
message mode when the platform supports it. macOS uses the Network.framework
listener for 1.3. The native Windows/macOS paths need no external TLS library, provider
headers, `.mm` source or TLS link flags.

## Build

Run from the repository root:

```sh
./SC.sh build configure BasicHttpsServer
./SC.sh build compile BasicHttpsServer Debug
./SC.sh build run BasicHttpsServer Debug -- --help
```

Use `SC.bat` instead of `./SC.sh` on Windows. Replace `Debug` with `Release` to
build and run that configuration. `build run` is not a replacement for compiling.

## Same PEM files, same arguments

Use a leaf-first PEM chain and an unencrypted RSA PKCS#8 `PRIVATE KEY`.
On Windows replace `./SC.sh` with `.\SC.bat`.

```sh
./SC.sh build run BasicHttpsServer Debug -- --certificate=certificate.pem --private-key=private-key.pem --identity-name=MyApplication.Server.v1 --existing-only
```

| PEM policy | Linux and macOS | Windows (experimental) |
| --- | --- | --- |
| No name or policy flags | In memory | Unsupported |
| `--identity-name=NAME --existing-only` | In memory | Verify and borrow NAME |
| `--identity-name=NAME --allow-persistence` | In memory | Same as existing-only; the listener never creates keys |

The PEM branch calls `options.setPemIdentity(credentials, chain, key, provision)`
once before starting. The listener selects the backend. Keep the credentials
and PEM buffers alive and unchanged through drain and discard all staged
options before reusing the credentials, including after a failed bind.

Neither flag creates a key. For first-time Windows setup, see the separate
[WindowsPemProvision](../WindowsPemProvision/README.md) utility. It must run
under the server account before startup. Windows needs a matching, non-exportable,
signing-only CurrentUser Microsoft Software KSP RSA key of at least 2048 bits.
The example checks the supplied private key against the leaf in memory, then
checks the named key. A missing key or mismatched pair stops startup before
the server listens. On Windows 11 ARM64, the same PEM files and
`--existing-only` served six verified requests per run with four slots
under both TLS 1.2 and TLS 1.3 in Debug and Release.

Use a trusted name of 1-255 ASCII letters, digits, dots, underscores or hyphens,
starting with a letter or digit. Do not combine these flags with `--key-name`.
If you don't have the private key file on Windows, use the DER instructions below.

## Linux

Provide your server's PEM chain and private key. At runtime the library tries
`libgnutls.so.30`, then OpenSSL 3 (`libssl.so.3` and `libcrypto.so.3`). A minimal
distribution may not install either: setup then reports an error. No provider is
downloaded or built by this example.

```sh
./SC.sh build run BasicHttpsServer Debug -- \
  --certificate certificate.pem --private-key private-key.pem --seconds 30
```

Use `--backend gnutls` or `--backend openssl` to require a particular installed
provider. There is no fallback to a different provider for those explicit choices.

For TLS 1.3 only, add `--tls-version 1.3`. For example:

```sh
./SC.sh build run BasicHttpsServer Debug -- --tls-version 1.3 --backend gnutls \
  --certificate certificate.pem --private-key private-key.pem --seconds 30
curl --noproxy '*' --tlsv1.3 --tls-max 1.3 --cacert trusted-root.pem https://localhost:8443/
```

Each request prints the selected backend, negotiated protocol and available cipher
name. The HTTP response body remains unchanged. To run the bounded independent
profile check on Linux with your existing test files:

```sh
sh Support/Scripts/CheckBasicHttpsTls13.sh Debug gnutls certificate.pem private-key.pem trusted-root.pem
```

Repeat with `openssl` and `Release` as appropriate. The check preserves its logs
under `_Build/Validation`, verifies TLS 1.3 requests around a rejected TLS 1.2
request, and waits for natural server shutdown. It does not generate or modify
identity files. Set `SC_HTTPS_BASIC_TLS13_PORT` when isolating parallel runs.

For an isolated localhost demonstration, these optional tooling commands generate
test files only. They do not install certificates or change system trust:

```sh
umask 077
mkdir -p _Build/BasicHttpsServerDemo
openssl req -x509 -newkey rsa:2048 -nodes -sha256 -days 1 \
  -subj /CN=localhost -addext subjectAltName=DNS:localhost \
  -keyout _Build/BasicHttpsServerDemo/key.pem \
  -out _Build/BasicHttpsServerDemo/certificate.pem
./SC.sh build run BasicHttpsServer Debug -- \
  --certificate _Build/BasicHttpsServerDemo/certificate.pem \
  --private-key _Build/BasicHttpsServerDemo/key.pem --seconds 30
```

Do not deploy this short-lived, self-signed test identity as a public service.

## macOS

Use the same two files as Linux: a leaf-first certificate chain and an
unencrypted RSA PKCS#8 key (`BEGIN PRIVATE KEY`, not `BEGIN RSA PRIVATE KEY`).

```sh
./SC.sh build run BasicHttpsServer Debug -- --tls-version=1.3 \
  --certificate=certificate.pem --private-key=private-key.pem
```

Alternatively use a PKCS#12 identity from your certificate tooling. The password comes from an
environment variable rather than a command-line argument:

```sh
export SC_HTTPS_IDENTITY_PASSWORD='your-identity-password'
./SC.sh build run BasicHttpsServer Debug -- --identity identity.p12 --seconds 30
unset SC_HTTPS_IDENTITY_PASSWORD
```

For the localhost test files above, package the identity with:

```sh
export SC_HTTPS_IDENTITY_PASSWORD='local-test-only'
openssl pkcs12 -export \
  -in _Build/BasicHttpsServerDemo/certificate.pem \
  -inkey _Build/BasicHttpsServerDemo/key.pem \
  -name BasicHttpsServerDemo -passout env:SC_HTTPS_IDENTITY_PASSWORD \
  -out _Build/BasicHttpsServerDemo/identity.p12
./SC.sh build run BasicHttpsServer Debug -- \
  --identity _Build/BasicHttpsServerDemo/identity.p12 --seconds 30
unset SC_HTTPS_IDENTITY_PASSWORD
```

The OpenSSL command is optional certificate packaging tooling, not a dependency
of the running macOS server. To require TLS 1.3 on Network.framework,
run this with the password environment variable set:

```sh
./SC.sh build run BasicHttpsServer Debug -- --identity identity.p12 --tls-version 1.3 --seconds 30
```

The listener defaults to 127.0.0.1 with four concurrent slots. Supply a numeric
address via `--interface` to change the binding. If native TLS is unavailable,
it does not fall back to external TLS dylibs. It requires the memory-only import
API and must not add the identity to a persistent keychain or request signing UI.
Treat an unexpected prompt as a failure to investigate, not a request to grant
blanket key access. Older native macOS configurations are outside this Draft.

## Windows

Your operator/provisioner supplies `leaf.der`, optional `intermediate.der`, and the
persisted CNG key's **KeyName**, not its UniqueName. The matching RSA signing key
must already exist in the current user's loaded profile, use Microsoft Software
Key Storage Provider, have at least 2048 bits, and be accessible without UI.
SC does not provision, import, delete or change permissions on this key.

```powershell
.\SC.bat build configure BasicHttpsServer
.\SC.bat build compile BasicHttpsServer Debug
.\SC.bat build run BasicHttpsServer Debug -- --certificate C:\certs\leaf.der `
  --intermediate C:\certs\intermediate.der --key-name 'existing-key-name' --seconds 30
```

On a Windows system with the required Schannel support, add `--tls-version 1.3`
to require TLS 1.3. The server reports an error if that policy is unavailable.

```powershell
.\SC.bat build run BasicHttpsServer Debug -- --tls-version 1.3 --certificate C:\certs\leaf.der `
  --intermediate C:\certs\intermediate.der --key-name 'existing-key-name' --seconds 30
```

Run the local check with a TLS 1.3-capable curl. It uses the repository's Windows
credential fixture, verifies the localhost server against the fixture root,
checks that a TLS 1.2-only handshake fails, and verifies a second TLS 1.3 request
on the same server. It disables Schannel's certificate revocation checks for the
local fixture. Leave loopback port 8443 free during this check.

```powershell
.\Support\Scripts\CheckBasicHttpsTls13.ps1 -Configuration Debug
```

Omit `--intermediate` for a directly trusted leaf. The example accepts one
intermediate in this DER mode; the full library API accepts up to four.
Windows PKCS#12 imports are unsupported. LocalMachine keys, services and other KSPs are
outside this Draft's validated scope.

If your operator has already associated the key with a certificate in
`Cert:\CurrentUser\My`, this read/export recipe can obtain its name and public DER.
Replace the thumbprint. This opens the existing private-key object to read its
properties, but does not provision a key, sign data or export private material.
The existing key must also be accessible to this tooling without UI:

```powershell
$certificate = Get-Item 'Cert:\CurrentUser\My\YOUR_CERTIFICATE_THUMBPRINT'
$rsa = [System.Security.Cryptography.X509Certificates.RSACertificateExtensions]::GetRSAPrivateKey($certificate)
try {
    if ($rsa -isnot [System.Security.Cryptography.RSACng] -or
        $rsa.Key.IsMachineKey -or $rsa.Key.IsEphemeral -or $rsa.KeySize -lt 2048 -or
        $rsa.Key.Provider.Provider -ne 'Microsoft Software Key Storage Provider' -or
        ($rsa.Key.KeyUsage -band [System.Security.Cryptography.CngKeyUsages]::Signing) -eq 0) {
        throw 'A persisted CurrentUser software-KSP RSA signing key is required'
    }
    $keyName = $rsa.Key.KeyName
    [IO.File]::WriteAllBytes("$PWD\leaf.der", $certificate.Export([System.Security.Cryptography.X509Certificates.X509ContentType]::Cert))
} finally {
    if ($null -ne $rsa) { $rsa.Dispose() }
}
.\SC.bat build run BasicHttpsServer Debug -- --certificate "$PWD\leaf.der" --key-name $keyName --seconds 30
```

The recipe uses the documented [RSA certificate accessor](https://learn.microsoft.com/en-us/dotnet/api/system.security.cryptography.x509certificates.rsacertificateextensions.getrsaprivatekey?view=netframework-4.8.1)
and [CNG key properties](https://learn.microsoft.com/en-us/dotnet/api/system.security.cryptography.cngkey?view=netframework-4.8.1).
Keep the certificate/key available until all borrowing servers have stopped.
This is not permission to create, delete or replace an unrelated credential.

## Verify And Stop

In a second terminal, an independent curl client with PEM CA support can verify a
localhost test identity without installing a global root:

```sh
curl --noproxy '*' --cacert _Build/BasicHttpsServerDemo/certificate.pem https://localhost:8443/
```

For an issued identity use its trusted root bundle instead. The URL hostname must
match the certificate. Do not use `-k`/`--insecure` or disable revocation checks to
hide a trust failure. Native clients may apply additional platform trust policies.

To test from another machine, choose a specific reachable listening address with
`--interface` and use curl's `--resolve localhost:8443:SERVER_ADDRESS` for the
localhost fixture. This does not change DNS or trust stores. Choose a free `--port`
when running multiple instances.

The server exits naturally after `--seconds` and prints request/peer-error counts.
Use `--handshake-ms` to set a positive per-peer handshake deadline (default 30,000 ms).
Plain HTTP on the TLS port and rejected TLS peers may increment peer errors; a
subsequent valid request should still work. No stdin or signal handler is needed.
Keep test files private, retain them until the server exits, then remove only your
own temporary files. The Windows persisted key remains the operator's property.

## Verify the portable PEM pair

On Linux or macOS, run `python3 Support/Scripts/CheckPortablePem.py Debug`.
On Linux, append `--backend gnutls` or `--backend openssl` to select a provider.
On macOS the independent client requires Node.js. Repeat with `Release` for the
optimized build. Add `--policy existing-only` or `--policy allow-persistence`
to check the named CLI modes. The runner refuses named tests on Windows.

For each TLS version the script first checks that the server rejects an
unrelated private key before listening. It then replaces the key and starts
the server again on the same port. Both platforms use the same public RSA
test key and leaf-first chain. Only the server receives the intermediate. The independent
client trusts just the fixture root and verifies `localhost`, the exact leaf,
and six responses each for TLS 1.2, TLS 1.3 and the mixed listener.
The pinned TLS 1.3 listener must reject TLS 1.2 before serving valid peers.
Three successive pairs of live connections force slot reuse. Nothing is installed globally.
The test chain expires on 2036-01-01. Never deploy this public test key.

## Capacity and recovery

For an optional longer run on Linux, use
`python3 Support/Scripts/CheckPortablePem.py Release --backend openssl --endurance`.
Allow about six minutes. This starts the server twice on the same port, with
50,000 fresh authenticated connections per process, split equally between
TLS 1.2 and 1.3. Each run includes the overload and abort cases below and
samples descriptors and RSS every 5,000 connections. A slow host may exceed
the 155-second listener deadline. This is separate from the default CI jobs.

Run from the repository root, picking one command for the target platform:

```sh
python3 Support/Scripts/CheckPortablePem.py Release --soak --backend gnutls
python3 Support/Scripts/CheckPortablePem.py Release --soak --backend openssl
python3 Support/Scripts/CheckPortablePem.py Release --soak  # macOS
python Support/Scripts/CheckWindowsOpenSSL.py Release --soak
```

The Windows command needs an x64 MSVC environment and a clean Native output
directory. It downloads a digest-pinned MinGit archive for its OpenSSL 3 DLLs;
pass `--archive PATH` for the same archive offline. No keys are enrolled.

The 25-second run fills four slots with incomplete handshakes and opens a
fifth connection. Excess peers can be closed or queued, not guaranteed service.
After the one-second deadlines, twelve peers disconnect mid-handshake.
Five batches must then serve a total of 240 authenticated requests, half
at each version. The server must stop naturally. This passed on macOS ARM64
Network.framework, Windows x64 OpenSSL under ARM64 emulation, and both
Linux ARM64 providers. It does not measure throughput or maximum load.

Linux Release loopback samples after 48 and 240 requests, in KiB:

| Provider | Two live peers: RSS | Idle RSS | Provider mappings, live / idle |
| --- | ---: | ---: | ---: |
| GnuTLS | 6,288 to 6,292 | 3,220 to 3,224 | 1,780 / 0 |
| OpenSSL 3 | 7,500 to 7,504 | 7,500 to 7,504 | 4,356 / 4,356 |

Both servers returned from eight open descriptors to six after every batch.
The Linux check requires stable idle descriptor counts and at most 2 MiB
idle RSS variation after warmup. Provider mappings are resident pages of
libgnutls or libssl and libcrypto from `/proc/PID/smaps`, included in total
RSS. They do not isolate provider heap usage. These observations are not
a leak proof or a memory guarantee on another system.

### Measuring larger listeners on Linux

In a disposable checkout, change only `BasicHttpsServerExample::Capacity`
from 4 to 1000. Leave the normal example at four slots.

```sh
ulimit -n 4096
./SC.sh build configure BasicHttpsServer
./SC.sh build compile BasicHttpsServer Release
python3 Support/Scripts/BenchmarkHttps.py
```

The driver uses the public test chain, verifies localhost with the fixture
root, pins the client to TLS 1.3 and disables Nagle on the peer. It starts
with 100 serial connections. It then opens fresh connections **sequentially**
and holds all of them open before sending one GET per peer. Handshake times
exclude TCP connect. Response rates include sending requests, Python parsing,
body verification and receiving clean TLS EOF. These are not parallel
handshake rates or production capacity estimates.

One Ubuntu 24 ARM64 VM run (epoll, Release, 1,000 slots in both trials):

| Backend | Live peers | Handshake p50 / p95 (ms) | Established requests/s | Live / drained RSS (KiB) |
| --- | ---: | ---: | ---: | ---: |
| GnuTLS | 100 | 1.95 / 2.69 | 31,844 | 59,876 / 56,824 |
| GnuTLS | 1,000 | 1.89 / 2.37 | 36,625 | 98,100 / 95,172 |
| OpenSSL 3 | 100 | 1.22 / 1.32 | 25,755 | 62,956 / 62,972 |
| OpenSSL 3 | 1,000 | 1.20 / 1.51 | 26,465 | 120,628 / 120,768 |

Fixed HTTP and HTTPS storage was 23,920 and 39,256 bytes per slot.
Both returned to six descriptors after each batch, but RSS remained
above the initial 52,528 and 56,504 KiB respectively. Resident pages
can include touched static storage and provider or allocator caches.
Serial rates including fresh connections were 380 and 685 requests/s.
Repeat locally before choosing a provider or sizing a process.

## Limits And Maintenance

Identity file storage is bounded: Windows 16 KiB per DER certificate, macOS 64 KiB
PKCS#12, 32 KiB PEM chain and 16 KiB PEM key (8 KiB decoded on macOS and Windows). Oversized files fail instead
of being truncated. The library's own per-certificate limits still apply.
There are no uploads, routing, certificate issuance/reload, HTTP/2 or proxy features.

Further reading in the repository: `Documentation/Libraries/Tls.md`,
`Documentation/Libraries/Https.md`, and `Documentation/Pages/TlsHttpsDraftPolicy.md`.
