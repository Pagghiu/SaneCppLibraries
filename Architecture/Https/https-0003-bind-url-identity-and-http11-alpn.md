# HTTPS-0003 - Bind HTTPS identity to the URL and negotiate only HTTP/1.1

Status: Accepted
Date: 2026-08-12

## Context

The URL authority determines the service an HTTP client intends to contact. Allowing unrelated SNI or verification input
would split transport authentication from HTTP authority. Likewise, negotiating `h2` or another ALPN protocol is unsafe
when the attached Http stack can emit and parse only HTTP/1.1.

## Decision

`HttpsClientTransport` derives SNI and certificate verification identity from the parsed HTTPS URL. It accepts only the
authority forms covered by the portable identity contract and rejects ambiguous unsupported forms. Https offers only
`http/1.1` through ALPN and rejects any caller configuration or negotiated protocol that the attached Http stack cannot
speak.

The initial portable identity contract accepts well-formed ASCII DNS names and normalized IDNA A-labels. IPv4 literals
are accepted only with explicit insecure verification; verified IPv4, IPv6, Unicode IDNA, wildcard input, and trailing
dots remain rejected until backend-consistent verification behavior is evidenced. Http exposes a generic transport
preflight hook so Https can enforce this policy before DNS or socket activity.

## Consequences

Callers cannot override HTTPS authentication to a different name or use Https as a generic ALPN tunnel. IDNA and
IP-literal behavior require explicit portable rules and tests. HTTP/2/3 require a different protocol implementation,
not merely another ALPN string.

## Confirmation

Public HTTPS tests cover matching and wrong authorities, supported DNS/IP forms, precise rejection of unsupported
identity forms, `http/1.1` negotiation, and rejection of `h2`/unrelated ALPN configuration. No HTTP request is sent after
an identity or ALPN policy failure.

## Related

- [Https architecture](https-architecture.md)
- [TLS-0003 - Authenticate peers by default without silent downgrade](../Tls/tls-0003-authenticate-peers-without-silent-downgrade.md)
