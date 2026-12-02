# TLS-0003 - Authenticate peers by default without silent downgrade

Status: Accepted
Date: 2026-08-12

## Context

Encryption without service authentication does not provide normal HTTPS security. Provider trust APIs differ, but those
differences cannot justify accepting an untrusted or wrong-name peer, silently disabling verification, or falling back
to plaintext when requested TLS policy is unsupported.

## Decision

The Https client defaults to certificate-chain and service-identity verification. The URL authority supplies the SNI and
verification identity. `InsecureNoVerify` is explicit. Unsupported trust, identity, version, or ALPN policy fails before
HTTP data is sent. System trust and custom trust are advertised separately, with per-backend replace/augment semantics
and evidence.

## Consequences

Backends may expose different supported trust sources, and some apparently valid configurations fail early. The
portable contract remains honest and secure by default instead of silently finding a weaker common denominator.

## Confirmation

Each advertised backend has trusted success, untrusted-chain, wrong-name, expired, malformed-chain, and
missing-intermediate evidence at the public HTTPS seam. Tests prove that verification is the Https default and that TLS
failure never continues as plaintext HTTP.

## Related

- [Tls architecture](tls-architecture.md)
- [HTTPS-0003 - Bind HTTPS identity to the URL and negotiate only HTTP/1.1](../Https/https-0003-bind-url-identity-and-http11-alpn.md)
