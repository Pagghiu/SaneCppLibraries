# Tls Architecture

## Purpose

`Libraries/Tls` is the Sane C++ TLS-over-reliable-byte-stream library. Its purpose is to give callers authenticated TLS
client and server state machines without requiring TLS headers or link flags at build time, while preserving caller-owned
SC state, bounded buffers, explicit `Result` failures, and public headers free of platform TLS types.

The Draft target is authenticated clients and basic servers on tested Windows, native macOS, and Linux
configurations. Advanced provider policy is not portable feature parity. The
[Draft policy](../../Documentation/Pages/TlsHttpsDraftPolicy.md) records scope, maintenance and deferments.
Capability checks describe the selected provider and its supported roles.

## Architectural Shape

Treat `Tls` as three layers:

1. `TlsBackend` discovers and runtime-loads one TLS provider, owns its library handles and function table, and reports
   capabilities that the current implementation can actually execute.
2. `TlsConnection` owns one portable handshake and record pump. It consumes and produces encrypted bytes, consumes and
   produces plaintext bytes, reports negotiated metadata, and owns no socket or event loop.
3. `TlsAsyncTransport` and the lower-level async stream adapters drive a connection over caller-owned encrypted streams
   and expose caller-owned plaintext streams. Transport-owned platform APIs may use a dedicated adapter when they cannot
   honestly implement the byte-pump contract.

The public API uses SC value types, spans, opaque storage, and backend-neutral enums. Backend ABI declarations, system
headers, library handles, provider objects, and native trust machinery remain private implementation details.

## Source layout

`Tls.cpp` owns the connection state, provider selection, shared validation and dispatch.
Its private fragments in `Internal/` group runtime symbol loading and operations by provider.
Schannel keeps message framing and record keys in separate fragments. The fragments
compile through `Tls.cpp` so standalone and normal builds use the same implementation.

## Boundaries

`Tls` owns provider discovery, role/version capability checks, TLS handshake and record state, peer authentication
options, SNI, ALPN negotiation, negotiated TLS metadata and `close_notify`.

`Tls` does not own DNS, TCP connection establishment, HTTP messages, URL parsing, application-protocol dispatch,
certificate issuance/rotation, durable key storage, browser policy, or cryptographic primitives for unrelated callers.
Each provider owns the handshake and handshake key schedule. In Schannel message mode, SC uses the
returned traffic secrets to derive record keys, form nonces and order KeyUpdate responses. Windows BCrypt performs
HMAC and authenticated encryption. Other modes delegate record protection to the provider. The library remains
independent of `Cryptography`.

Backend providers and operating-system APIs may allocate internally. SC-owned backend wrappers, connection state,
queues, and adapters must not hide dynamic allocation.

## Draft Backend Policy

- Windows clients and servers default to Schannel TLS 1.2. Exact TLS 1.3 requires a TLS 1.3 connection minimum.
  The server borrows one caller-provisioned CurrentUser software-KSP
  RSA signing key and a supplied DER chain. Windows PKCS#12 import is rejected; server ALPN, SNI identity selection
  and mutual TLS are outside the current capability.
- macOS client/server (tested on 27.2.1, Apple Silicon): native Secure Transport TLS 1.2. The server accepts one memory-only PKCS#12 identity.
  Older-system OpenSSL compatibility exists in the implementation but does not satisfy the native-only Draft claim.
  The separate [Network.framework API](tls-0032-promote-network-framework-transport.md) owns TCP and supports explicit TLS 1.3.
- Linux client and server: GnuTLS is the `Auto` preference; OpenSSL 3 is a runtime-loaded fallback. Supported sonames and
  required symbols are part of the release matrix.
- s2n-tls is deferred and has no public backend identifier in the Draft API.
- Kernel TLS handoff has no Draft API. See [TLS-0029](tls-0029-limit-the-draft-to-implemented-transports.md).

No provider is linked merely because Tls is compiled. When no runtime provider can satisfy requested options, setup
returns a precise error without leaving partially initialized state.

## Authentication Policy

Verified clients authenticate both the certificate chain and service identity. Verification is the default in Https;
`InsecureNoVerify` is an explicit caller decision and never triggers plaintext fallback. `TlsClientOptions::serverName`
is the SNI and verification identity supplied by a higher-level transport owner.

System trust and caller-provided trust are separate advertised modes. Each backend documents whether custom roots
replace or augment system trust, and a mode is supported only after deterministic success and representative failure
coverage. Backend-specific validation differences remain visible in the support matrix rather than being flattened into
a false uniform promise.

TLS 1.2 is the portable minimum. TLS 1.0 and TLS 1.1 are outside the Draft contract. TLS 1.3 is reported only by a path
whose implemented pump and tests can negotiate it.

## Storage And Lifetime

One `TlsBackend` owns one loaded-provider function table and may initialize multiple sequential or concurrent
`TlsConnection` objects according to the caller's storage layout. Every connection owns independent handshake and record
state. Certificate, private-key, trust-anchor, SNI-table, and ALPN spans are borrowed for the connection lifetime unless
an individual backend documents a shorter copy boundary.

Each initialized connection borrows its backend. `TlsBackend::close()` rejects premature unload while any connection is
attached; an idle connection releases that borrow when explicitly closed or destroyed. The backend itself must still
outlive every borrowing connection because destruction cannot report a lifetime error.

Async adapters borrow the backend, connection, encrypted streams, buffer pool, and fixed request queues supplied during
initialization. They must remove callbacks and stop producing data before any borrowed storage is reclaimed. Closing a
connection or adapter is explicit and idempotent where the public contract says so; provider cleanup must also handle
partial initialization.

Lossless write-half-close is an explicit capability implemented by OpenSSL 3/GnuTLS, not Schannel/Secure Transport.
Terminal `closeSession`/`shutdownSession` drains accepted output but may discard incoming data. Local `SessionClosed`
is not proof of peer alert receipt. Consuming an actual peer `close_notify` records inbound closure and permits a
reciprocal alert; explicit `close()` remains local provider-resource teardown. See TLS-0016 for the state contract.

## Similarities With Other Libraries

Tls follows the same runtime integration philosophy as Plugin and HttpClient: use stable native facilities when they fit,
runtime-load deployment-provided libraries where necessary, expose capability checks, and fail rather than silently
weaken unsupported policy. Like AsyncStreams, its data path is incremental and bounded by caller-provided queues and
buffers.

## Differences From Other Libraries

Unlike `Socket`, Tls does not own native socket lifetime. Unlike `Http`, it knows nothing about message framing or URL
semantics. Unlike `HttpClient`, it exposes a portable TLS byte-stream transport rather than delegating an entire HTTP
operation to a native high-level API. Unlike `Cryptography`, it does not expose general-purpose algorithms or keys.

## Inspirations

The design takes its provider semantics from Schannel, Apple's Security/Network frameworks, GnuTLS, and OpenSSL, while
its ownership and flow-control shape follows Sane C++ fixed storage and AsyncStreams. The runtime loader deliberately
resembles other SC integrations that avoid mandatory build dependencies.

## Anti-Inspirations

Do not turn Tls into a new TLS implementation, a lowest-common-denominator facade that ignores provider policy, a
heap-owning connection wrapper, or a header mirror for every provider API. Do not report theoretical OS/provider
features as capabilities until the corresponding SC path is implemented and evidenced.

## Architectural Choices

- Runtime-load providers and keep their ABI declarations private.
- Report executable capabilities, not probe success or provider theory.
- Keep the portable connection core as an encrypted/plaintext pump independent of sockets.
- Layer AsyncStreams transport over the pump; allow a transport-owned adapter for APIs that cannot implement it honestly.
- Keep authentication enabled by default at the HTTPS composition layer and never silently downgrade policy.
- Delegate record protection to the provider except for Schannel message mode, which uses BCrypt.
- Preserve explicit caller ownership for all SC connection, queue, and option storage.

## Explicitly Excluded Targets

The Draft library is not a TLS implementation, a certificate authority, a secret store, an ACME client, a browser trust
engine, a DTLS/QUIC stack, or a guarantee of identical native policy. HTTP/2/3, early data, ticket/resumption policy,
renegotiation, OCSP stapling, pinning, automatic certificate rotation, portable mTLS parity,
automatic TLS 1.3 negotiation on Windows, macOS TLS 1.3 over existing sockets, advanced native server policy, s2n-tls and kTLS
handoff remain outside the first Draft contract.

## Sources

- [Tls documentation](../../Documentation/Libraries/Tls.md)
- [Tls public backend and connection API](../../Libraries/Tls/Tls.h)
- [Tls async transport](../../Libraries/Tls/TlsAsyncStreams.h)
- [Tls connection facade](../../Libraries/Tls/TlsConnection.h)
- [Tls tests](../../Tests/Libraries/Tls/TlsTest.cpp)
- [TLS-0001 - Runtime-load TLS providers and report usable capabilities](tls-0001-runtime-load-providers-and-report-usable-capabilities.md)
- [TLS-0002 - Keep TLS as a socket-independent byte pump with async adapters](tls-0002-keep-core-as-byte-pump-with-async-adapters.md)
- [TLS-0003 - Authenticate peers by default without silent downgrade](tls-0003-authenticate-peers-without-silent-downgrade.md)
- [TLS-0004 - Publish only an evidence-backed platform and role matrix](tls-0004-publish-only-evidenced-platform-roles.md)
- [TLS-0005 - Accept PEM and PKCS#12 server identities](tls-0005-accept-pem-and-pkcs12-server-identities.md)
- [TLS-0006 - Support basic native desktop servers](tls-0006-support-basic-native-desktop-servers.md)
- [TLS-0007 - Use Network.framework as a transport-owned provider](tls-0007-use-network-framework-as-a-transport-owned-provider.md)
- [TLS-0008 - Enforce backend lifetime and observable cleanup](tls-0008-enforce-backend-lifetime-and-observable-cleanup.md)
- [SC-0001 - Library code must not hide dynamic allocation](../Global/sc-0001-no-hidden-allocation.md)
- [SC-0003 - Keep libraries independently consumable](../Global/sc-0003-keep-libraries-independently-consumable.md)
- [SC-0008 - Prefer native OS APIs over third-party dependencies](../Global/sc-0008-prefer-native-os-apis-over-third-party-dependencies.md)
- [SC-0009 - Isolate platform-specific implementations behind internal code](../Global/sc-0009-isolate-platform-specific-implementations-behind-internal-code.md)

## Decision Log

- [TLS-0031 - Keep the Apple TLS 1.3 transport opt-in](tls-0031-keep-apple-tls13-transport-opt-in.md)
- [TLS-0032 - Promote Network.framework transport](tls-0032-promote-network-framework-transport.md)
- [TLS-0030 - Select Schannel record mode by version](tls-0030-select-schannel-record-mode-by-version.md)
- [TLS-0029 - Limit the Draft to implemented transports](tls-0029-limit-the-draft-to-implemented-transports.md)
- [TLS-0028 - Bound Windows fixture ownership to the test process](tls-0028-bound-test-key-ownership.md)
- [TLS-0027 - Delegate TLS 1.3 handshakes to Schannel in message mode](tls-0027-use-schannel-messages-for-tls13.md)
- [TLS-0026 - Qualify native TLS 1.3 through a private backend opt-in](tls-0026-qualify-native-tls13-through-a-private-backend-opt-in.md)
- [TLS-0025 - Use explicit single-attempt fixture provisioning and cleanup](tls-0025-use-explicit-single-attempt-fixture-provisioning-and-cleanup.md)

- [TLS-0017 - Bound the first Draft support contract](tls-0017-bound-the-first-draft-support-contract.md)
- [TLS-0018 - Enforce explicit version policy before provider setup](tls-0018-enforce-explicit-version-policy-before-provider-setup.md)
- [TLS-0019 - Select modern Schannel credentials without fallback](tls-0019-select-modern-schannel-credentials-without-fallback.md)
- [TLS-0020 - Keep Schannel control progress private](tls-0020-keep-schannel-control-progress-private.md)
- [TLS-0014 - Isolate fault hooks in test builds](tls-0014-isolate-fault-hooks-in-test-builds.md)
- [TLS-0015 - Borrow caller-provisioned Schannel keys](tls-0015-borrow-caller-provisioned-schannel-keys.md)
- [TLS-0013 - Read Schannel server chains from identity memory](tls-0013-read-schannel-server-chains-from-identity-memory.md)
- [TLS-0016 - Distinguish session close from write half-close](tls-0016-distinguish-session-close-from-write-half-close.md)
- [TLS-0012 - Normalize Schannel server identities](tls-0012-normalize-schannel-server-identities.md)

- [TLS-0010 - Use removable write-drain notifications](tls-0010-use-removable-write-drain-notifications.md)
- [TLS-0009 - Preserve structured error identities](tls-0009-preserve-structured-error-identities.md)
- [TLS-0001 - Runtime-load TLS providers and report usable capabilities](tls-0001-runtime-load-providers-and-report-usable-capabilities.md)
- [TLS-0002 - Keep TLS as a socket-independent byte pump with async adapters](tls-0002-keep-core-as-byte-pump-with-async-adapters.md)
- [TLS-0003 - Authenticate peers by default without silent downgrade](tls-0003-authenticate-peers-without-silent-downgrade.md)
- [TLS-0004 - Publish only an evidence-backed platform and role matrix](tls-0004-publish-only-evidenced-platform-roles.md)
- [TLS-0005 - Accept PEM and PKCS#12 server identities](tls-0005-accept-pem-and-pkcs12-server-identities.md)
- [TLS-0006 - Support basic native desktop servers](tls-0006-support-basic-native-desktop-servers.md)
- [TLS-0007 - Use Network.framework as a transport-owned provider](tls-0007-use-network-framework-as-a-transport-owned-provider.md)
- [TLS-0008 - Enforce backend lifetime and observable cleanup](tls-0008-enforce-backend-lifetime-and-observable-cleanup.md)
