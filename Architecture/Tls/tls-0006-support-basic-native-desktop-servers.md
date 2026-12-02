# TLS-0006 - Support basic native desktop servers

Status: Accepted
Date: 2026-08-14
Supersedes: TLS-0004 server-role matrix

## Context

TLS-0004 limited the first Draft server contract to Linux because the Schannel and Secure Transport adapters were
client-only. The existing connection pump and async transport already separate TLS records from sockets and HTTP, so
both native providers can implement the server role without changing Http or introducing a transport-owned TLS API.

## Decision

The Draft capability matrix includes basic TLS servers on all three desktop platforms:

- Schannel on Windows: TLS 1.2 and one PKCS#12 identity;
- Secure Transport on macOS: TLS 1.2 and one PKCS#12 identity;
- GnuTLS or OpenSSL 3 on Linux: the existing PEM and advanced-policy contract.

`Auto` prefers the native provider on Windows and macOS. OpenSSL 3 remains an optional, explicitly selectable macOS
client/server backend when compatible dylibs are available through the dynamic loader. Native Windows and macOS server
ALPN, SNI identity selection, mutual TLS, and TLS 1.3 are not advertised.

## Consequences

Https can compose an HTTP/1.1 server over Tls on every supported desktop platform without adding Tls to Http. Native
servers use the HTTP/1.1 no-ALPN fallback. Applications that need one portable options object may provide both PEM and
PKCS#12 identity forms as defined by TLS-0005.

Secure Transport remains a compatibility API. Network.framework is neither designed nor implemented by this decision;
it requires a separate transport-ownership decision because it does not naturally implement the arbitrary byte-pump
contract.

## Confirmation

Provider-level tests complete native client/server handshakes and exchange records on Windows and macOS. Https tests
serve an HTTP/1.1 request and response through `Auto` native client/server transports. Provider ABI probes validate the
private declarations against platform SDK headers.

## Related

- [TLS-0004 - Publish only evidenced platform roles](tls-0004-publish-only-evidenced-platform-roles.md)
- [TLS-0005 - Accept PEM and PKCS#12 server identities](tls-0005-accept-pem-and-pkcs12-server-identities.md)
- [Tls architecture](tls-architecture.md)
