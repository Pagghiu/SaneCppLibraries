@page tls_https_draft_policy TLS And HTTPS Support Policy

**Tls and Https are MVP** for authenticated channels and HTTP/1.1 clients
and servers on the configurations below. MVP does not imply
browser-equivalent policy or a production support SLA.
Runtime provider discovery never weakens verification
or substitutes plaintext when setup fails.

# Supported scope

The minimum TLS use case is an authenticated channel with caller-owned SC
storage, bounded asynchronous I/O and explicit shutdown. The minimum HTTPS
use case adds a verified GET and a fixed-capacity HTTP/1.1 listener. TLS can
be evaluated independently. HTTPS additionally relies on Http for framing,
stream completion, connection reuse and cancellation. The separate HttpClient
library is not part of this stack.

Use the version factories for a predictable policy. A client requests an
exact version; the basic server accepts both versions. HTTPS clients verify
ASCII DNS names from the URL. Use a DNS name even for local tests: verified
IP literals and Unicode hostnames are outside this API. A successful start
does not imply a verified peer or a complete response.

| Platform | Provider and role | Current validation baseline |
| --- | --- | --- |
| Windows | Schannel TLS 1.2 and explicit 1.3 client/server; existing CurrentUser software-KSP RSA key. Optional app-local OpenSSL 3 with in-memory PEM | Windows 11 ARM64 user context; Windows Server x64 CI jobs |
| macOS | Secure Transport TLS 1.2; separate Network.framework TLS 1.3 client/server; memory-only RSA PEM or PKCS#12 server identity | Apple Silicon, macOS 27.2.1 for both transports |
| Linux | Runtime GnuTLS or OpenSSL 3 client/server; PEM identity; TLS 1.2/1.3 as implemented | Ubuntu 24 ARM64, GnuTLS 3.8.3 and OpenSSL 3.0.13 |

These are tested configurations, not evidence for every OS release, distribution,
execution identity or provider build. Linux still requires an installed accepted
provider. The native Windows/macOS paths do not require external TLS libraries.
BasicHttpsServer defaults to negotiating TLS 1.2 and 1.3 on one port,
preferring 1.3. Use `--tls-version=1.2` or `--tls-version=1.3` to pin a version.
The Apple transport requires Clang blocks and runtime symbols. Support covers the tested
macOS configuration only. It does not promise support for macOS 15.

On Windows, set the connection minimum to TLS 1.3 to require that version.
The handshake stays in Schannel. SC owns record ordering and uses BCrypt for protection. This mode has
narrower validation than the default. See [Tls](@ref library_tls) for limits and tested configurations.

Native clients use system trust by default. OpenSSL uses its own default paths.
Explicit PEM roots replace default anchors. Schannel accepts up to 16 and
disables issuer downloads without requesting online revocation checks on
this path. Network.framework accepts one. Hostname, expiry and trust-policy failures
remain failures even when a custom root is supplied. Applications must not disable
verification to work around provisioning or interoperability errors.

# Ownership and deployment

SC owns fixed wrapper/connection state and its native references, not persisted
private keys or system trust. Providers can allocate internally. Applications keep
borrowed buffers, Windows key access and asynchronous storage alive through
teardown, and check setup and close results. These results cover SC-reported
errors, not verified OS handle release. Rotation tracks SC borrowers only.

Windows operators provision and rotate keys outside SC. Use a new key name before
retiring an old key with live borrowers. SC does not install global certificates,
repair permissions, delete persisted keys, or use PFX as a fallback. Native macOS
server import requires memory-only support and must not fall back to persistent
keychain import.

Full-session TLS close and lossless write-half-close are different capabilities.
The native paths support terminal session close; they reject unsupported
lossless half-close. A local close is not proof that the peer sent its closing alert.

# Updates and maintenance

The project maintainer identified in `CONTRIBUTING.md` owns the SC adapter code,
ABI declarations, capability matrix, examples and regressions. There is no
promised response time, long-term-support branch or unlimited provider matrix.

| Responsibility | Policy |
| --- | --- |
| Native TLS/security fixes | Deploy the OS vendor's security updates; SC does not bundle Schannel or Security.framework |
| Linux provider fixes | Use maintained distribution/provider packages; SC does not download or pin a private provider build |
| ABI compatibility | Accept only supported sonames and required symbols; setup fails when unavailable; review ABI checks when changing declarations or accepted versions |
| SC adapter fixes | Add focused regressions and validate the affected native/runtime path plus standalone compilation |
| New support claims | Record exact OS/provider/compiler context, verified positive and fail-closed controls; do not infer support from loading alone |
| Public release | Requires the project's separate release decision; successful examples or this policy do not authorize publication |

After a provider or OS update, repeat authenticated positive and negative
checks on the affected role, including hostname and private-root rejection,
protocol bounds, shutdown and cancellation. For Schannel TLS 1.3 repeat
record ordering, KeyUpdate and mixed-version checks too: the OS supplies
cryptographic primitives, but SC owns that record path. A compatible soname
alone does not establish unchanged behavior. Record versions and failures;
withhold the affected support claim until essential checks pass.

# Release checks

From the repository root, use an OpenSSL-backed Python with TLS 1.3 support
(tested with Python 3.12). On Windows use an MSVC developer shell.

```sh
python3 Support/SingleFileLibs/python/amalgamate_single_file_libs.py
python3 Support/Scripts/CheckNetworkingDistribution.py
```

The distribution check requires regular and standalone headers for Http,
HttpClient, Tls and Https. It builds standalone consumers and checks HTTP
and verified HTTPS on loopback, including wrong trust, split chunk framing
and truncated responses. Before publishing, run the same check with
`--check-only DIR` on the staged header directory to check names and banners.
This last step does not run consumers or verify uploaded assets.

Run `python3 Support/Scripts/CheckHttpsRotation.py Release` on Linux and
macOS. On Windows use the temporary CurrentUser test identity below. This
checks certificate renewal using the same key, not private-key rollover.

```powershell
. ./Support/Scripts/TlsWindowsTestFixture.ps1
Invoke-TlsWindowsTestFixture -IncludeChain -IncludeRenewal -Run {
    python Support/Scripts/CheckHttpsRotation.py Release
    if ($LASTEXITCODE) { throw "HTTPS renewal failed: $LASTEXITCODE" }
}
```

# Report security problems privately

Contact Stefano Cristiano, the maintainer listed in `CONTRIBUTING.md`, using its
listed private contact route (for example the listed Discord direct-message
contact) before publishing a security-sensitive reproducer. Ask for a private
handoff channel without disclosing the vulnerability in a public issue. No private
GitHub-reporting service or response SLA is assumed to be enabled.

Include the SC commit, OS/provider versions, selected backend and role, verification
policy, and a minimal reproducer using non-secret test material. Never send live
private keys, production PKCS#12 passwords, credential dumps or customer traffic.
Ordinary non-sensitive bugs can use the normal issue process.

# Explicitly deferred

- Older native macOS support, including the recorded macOS 13 custom-trust failure.
- Windows PFX import, LocalMachine/service identities, other KSPs/algorithms and
  automated native key provisioning/rotation.
- Actual denied-ACL/crash-recovery experiments: that coverage has not passed and
  must not be implied by missing-key or policy-rejection tests.
- Changing raw Schannel defaults, Apple TLS 1.3 on caller-owned sockets,
  kTLS, new providers, HTTP/2/3 and advanced native ALPN/SNI/mutual-TLS features.
- Exhaustive fault/fuzz/performance matrices and wider OS/provider support claims.

Deferral never permits ignoring an actual security defect in supported behavior.
If an essential check fails, fix the failure or withdraw the affected support claim.
