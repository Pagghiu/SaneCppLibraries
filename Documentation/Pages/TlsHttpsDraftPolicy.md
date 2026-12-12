@page tls_https_draft_policy TLS And HTTPS Draft Policy

The Draft provides authenticated TLS channels and basic HTTP/1.1 HTTPS servers.
It is an experimental API, not a commitment to browser-equivalent policy or a
production support SLA. Runtime provider discovery never weakens verification
or substitutes plaintext when setup fails.

# Supported scope

| Platform | Draft provider/role | Current validation baseline |
| --- | --- | --- |
| Windows | Schannel TLS 1.2 and explicit 1.3 client/server; CurrentUser software-KSP RSA server key, supplied DER chain | Windows 11 ARM64 user context and Windows Server 2022 and 2025 x64 CI |
| macOS 15+ | Secure Transport TLS 1.2; separate Network.framework TLS 1.3 client/server; memory-only PKCS#12 server identity | Apple Silicon, Secure Transport example on 15.8.1; Network.framework tested on 27.2.1 only |
| Linux | Runtime GnuTLS or OpenSSL 3 client/server; PEM identity; TLS 1.2/1.3 as implemented | Ubuntu 24 ARM64, GnuTLS 3.8.3 and OpenSSL 3.0.13 |

These are tested configurations, not evidence for every OS release, distribution,
execution identity or provider build. Linux still requires an installed accepted
provider. The native Windows/macOS paths do not require external TLS libraries.
The basic server example defaults to TLS 1.2 on all platforms. Its TLS 1.3-only
profile is available on Linux and supported Windows and macOS configurations.
The Apple transport requires Clang blocks and runtime symbols. The new path
has not been verified on the minimum macOS 15 release.

On Windows, set the connection minimum to TLS 1.3 to require that version.
The handshake stays in Schannel. SC owns record ordering and uses BCrypt for protection. This mode has
narrower validation than the default. See [Tls](@ref library_tls) for limits and tested configurations.

Schannel clients use system trust; custom PEM roots are available on the supported
macOS/Linux paths. Certificates, hostname, expiry and native trust-policy failures
remain failures even when a custom root is supplied. Applications must not disable
verification to work around provisioning or interoperability errors.

# Ownership and deployment

SC owns fixed wrapper/connection state and its native references, not persisted
private keys or system trust. Providers can allocate internally. Applications keep
borrowed buffers, Windows key access and asynchronous storage alive through
teardown, and check setup and close results.

Windows operators provision and rotate keys outside SC. Use a new key name before
retiring an old key with live borrowers. SC does not install global certificates,
repair permissions, delete persisted keys, or use PFX as a fallback. Native macOS
server import requires memory-only support and must not fall back to persistent
keychain import.

Full-session TLS close and lossless write-half-close are different capabilities.
The native Draft paths support terminal session close; they reject unsupported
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

Applications should test their deployment's actual provider/security policy after
updates. A compatible soname does not guarantee that an OS security update leaves
all certificate or cipher policies unchanged. SC has no independent cryptographic
implementation to patch in place of its provider.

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
- Default Windows TLS 1.3 negotiation, Apple TLS 1.3 on caller-owned sockets,
  kTLS, new providers, HTTP/2/3 and advanced native ALPN/SNI/mutual-TLS features.
- Exhaustive fault/fuzz/performance matrices and wider OS/provider support claims.

Deferral never permits ignoring an actual security defect in supported behavior.
Failing essential checks must be fixed or stop the Draft readiness decision.
