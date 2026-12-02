# TLS-0005 - Accept PEM and PKCS#12 server identities

Status: Accepted
Date: 2026-08-13

## Context

GnuTLS and OpenSSL consume PEM certificate chains and private keys naturally. Schannel and Secure Transport instead
consume native certificate identities that include an associated private key. Converting PEM private keys inside Tls
would add parsing, cryptographic format, and secret-lifetime responsibilities unrelated to the TLS transport pump.

## Decision

`TlsServerOptions` accepts both the existing PEM certificate chain and a caller-owned, in-memory PKCS#12 identity with
its password. GnuTLS and OpenSSL select PEM. Schannel and Secure Transport initially select PKCS#12. A caller may supply
both forms in one options value for portable backend selection. Providers reject a missing usable identity and all
unsupported policy before starting a handshake.

## Consequences

Portable servers can prepare one options object for native and dynamically loaded providers without Tls parsing private
keys. Applications remain responsible for loading credentials, protecting their buffers and passwords, and rotating
identities. Provider-created identity handles may allocate internally and remain owned by the connection until close.

Schannel cannot always use a `PKCS12_NO_PERSIST_KEY` identity because its TLS work may run in LSASS, where an
in-process CNG key handle cannot be marshalled. The Windows backend therefore imports a temporary persisted key
container, discovers its provider metadata from the certificate, and deletes the container when setup fails or the
connection closes. Failure to delete that container is reported by `TlsConnection::close()`. Current-user storage is
the default. Callers running as a Windows service or in another context without a loaded user profile can explicitly
select local-machine storage; Tls never broadens the key scope automatically.

Secure Transport imports PKCS#12 identities with `kSecImportToMemoryOnly` so caller credentials never enter the
default keychain or trigger key-access authorization UI. This option is available from macOS 15. Until an evidenced
ephemeral-keychain fallback exists, Secure Transport server startup reports the missing runtime capability on older
macOS versions instead of implicitly persisting the identity.

## Confirmation

Public headers expose no provider certificate types. Native server tests use in-memory PKCS#12 and prove malformed or
missing identities fail before handshake bytes are emitted. PEM server tests continue to cover GnuTLS and OpenSSL.

## Related

- [Tls architecture](tls-architecture.md)
- [TLS-0001 - Runtime-load TLS providers](tls-0001-runtime-load-providers-and-report-usable-capabilities.md)
