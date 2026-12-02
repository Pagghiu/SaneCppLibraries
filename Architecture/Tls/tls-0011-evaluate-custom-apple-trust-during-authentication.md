# TLS-0011 - Evaluate Custom Apple Trust During Authentication

Status: Accepted
Date: 2026-10-02

## Context

Secure Transport's deprecated SSLSetTrustedRoots does not provide a reliable custom-root verification path on the
supported Apple hosts. Disabling native verification permanently would also discard hostname and certificate policy.

## Decision

Pause client handshakes at server authentication when custom roots are configured. Copy the peer's SecTrust object,
set the caller's certificate anchors exclusively, and evaluate it with SecTrustEvaluateWithError. Preserve the SSL
policy already installed by Secure Transport, including its hostname. Resume the handshake only after successful
evaluation. Missing symbols, malformed anchors, or failed trust evaluation terminate authentication.

Accept only certificate PEM envelopes before invoking SecItemImport, with a null import keychain. Reject keys and
other input rather than allowing passphrase UI. Retain the imported certificate array until connection cleanup and
release every copied trust object and evaluation error on all paths.

System-root clients retain native automatic verification. Only explicit InsecureNoVerify skips authentication.

## Consequences

Native SSL policy also applies to explicitly trusted certificates. Test leaves must have policy-compliant validity,
SAN, and usages, and must be renewed before expiry. A long-lived trust anchor is not a license for an overly
long-lived TLS leaf. Apple trust evaluation may perform the platform's normal trust-service work.

## Confirmation

Run positive custom-root TLS and HTTPS tests, hostname/expiry/untrusted/incomplete-chain negatives, and malformed
anchor plus close/reuse tests. Probe the public provider ABI against available SDK headers. Test missing-symbol
failure separately; no success may be inferred from an absent runtime provider.
Renew Apple leaf fixtures with `Support/Scripts/GenerateTlsAppleFixtures.sh` using OpenSSL 3, then replace the emitted
constants and rerun the trust matrix. The script preserves existing test keys and prints each new validity interval.

## Related

- [Peer authentication](tls-0003-authenticate-peers-without-silent-downgrade.md)
