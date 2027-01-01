@page library_tls Tls

@brief 🟨 Add TLS to caller-owned asynchronous byte streams

[TOC]

`Tls` adds encryption and peer authentication to a byte-stream connection. Use it when you are building a protocol
on top of TCP or already have SC asynchronous streams and want to exchange protected application data.
For HTTP/1.1 clients and servers, start with [Https](@ref library_https), which connects Tls to the HTTP message API.

For example, a custom client can connect a socket, wrap its streams in TLS, verify the server's certificate, and
then read and write its own protocol bytes. Your application still decides how messages are framed and when the
connection should finish. Tls handles the handshake and TLS records.

The API is 🟨 **MVP**. Windows and macOS use OS TLS APIs; Linux uses an installed runtime provider.
No provider headers or TLS link flags are required by consumers. Platform capabilities and limits appear later.

# How it works

TLS sits between your application protocol and the network:

@code{.text}
Application writes plaintext -> Tls encrypts -> socket sends ciphertext
Application reads plaintext  <- Tls decrypts <- socket receives ciphertext
@endcode

Before application data can flow, a handshake establishes keys and checks the peer's identity. A client normally
verifies the server against trusted certificate authorities and the expected hostname. A server supplies its own
certificate and matching private key. Handshake failure is an error, not a switch to unencrypted traffic.

The API has three main pieces:

| Type | Responsibility |
| --- | --- |
| `TlsBackend` | Loads/selects a usable provider and reports its capabilities |
| `TlsAsyncTransport` | Drives the handshake and exposes plaintext readable/writable streams over your encrypted streams |
| `TlsConnection` | The lower-level TLS engine, for applications that want to feed and drain bytes themselves |

Start with `TlsAsyncTransport` when using SC AsyncStreams. It contains its own `TlsConnection`; you do not create a
second connection for that path. You retain the backend, socket streams, buffer pool and request-queue storage.
TLS providers may allocate internally, but SC does not secretly allocate connection or queue capacity for you.

# Connect a verified client

First select a provider for the client role. These fragments belong in a function returning `Result`;
`SC_TRY` propagates setup errors. `Auto` selects a usable provider for the current platform:

@code{.cpp}
SC::TlsBackendOptions backendOptions;
backendOptions.requireClient = true;

SC::TlsBackend backend;
SC_TRY(backend.init(backendOptions));
@endcode

The following fragment assumes a connected TCP socket with initialized `socketReadable` and `socketWritable`
streams, a shared `buffersPool`, and an event loop owned by your application. The pool needs at least three reusable
writable buffers. Socket connection and stream setup are covered by [Async](@ref library_async) and
[AsyncStreams](@ref library_async_streams).

Place this code in a function returning `Result`. The objects must remain alive while asynchronous work runs:

@code{.cpp}
SC::TlsAsyncTransportStorage<4, 4> storage;
SC::TlsAsyncTransport transport;
SC::TlsAsyncTransportOptions transportOptions;
transportOptions.sendCloseNotifyOnWritableEnd = false;
SC_TRY(transport.init(backend, socketReadable, socketWritable, buffersPool, storage.queues(), transportOptions));

transport.onConnected = [&transport]()
{
    // Attach application consumers to transport.readable() and transport.writable().
};
transport.onError = [](SC::Result error)
{
    // Close the surrounding connection through the application's normal error path.
};

SC::TlsClientOptions options;
options.serverName = "example.com";
SC_TRY(transport.startClient(options));
@endcode

`startClient()` begins the handshake; it does not synchronously establish the session. Run your existing event loop
to drive it. `onConnected` is the point at which your application can start its protocol. Keep error handling active
throughout the session, including after a successful handshake.

The `serverName` is the identity you intend to authenticate, not merely the address used to reach the socket.
The default client policy verifies it using system trust. Disabling automatic alerts on writable end allows your
protocol to choose explicitly when the whole TLS session ends, including on native providers.

After `onConnected`, `transport.readable()` supplies decrypted bytes and `transport.writable()` accepts plaintext.
The encrypted streams and their socket remain owned by the caller.

Queue exhaustion, missing providers and verification failures are errors. Setup methods return a `Result`; failures
during asynchronous work reach `onError`. Tls does not grow hidden storage or weaken policy to continue.

# Accept a TLS client

## Prepare the same PEM files

For a leaf-first certificate chain and an unencrypted RSA PKCS#8 private key,
use the same configuration on every host:

@code{.cpp}
SC::TlsServerCredentials credentials;
SC::TlsProvisionReport outcome;
auto provision = SC::TlsProvisionOptions::existingKey("MyApplication.Server.v1");
provision.report = &outcome; // optional

SC_TRY(credentials.provision(certificatePem, privateKeyPem, provision));
SC::TlsServerOptions options;
SC_TRY(options.setIdentity(credentials));
@endcode

| Policy | Linux, macOS or explicit OpenSSL 3 | Windows Auto / Schannel |
|--------|-----------------|------------------------|
| MemoryOnly (default, omit name) | Borrow PEM | Unsupported |
| ExistingOnly | Borrow PEM | Require a matching named key |
| AllowIfRequired | Borrow PEM | Same as ExistingOnly for now; no creation |

For a Windows OpenSSL 3 listener, set `provision.backend = SC::TlsBackendKind::OpenSSL3`
and omit the name and persistence fields. No key store is involved.

For Schannel the application must already own the matching non-exportable,
signing-only RSA key (at least 2048 bits) in the CurrentUser Microsoft Software
Key Storage Provider. `ExistingOnly` was tested with Schannel on Windows 11
ARM64, including reuse after a process restart and after server shutdown.
The application controls enrollment, rotation and retirement. SC never
creates or deletes the named key during TLS provisioning. For a separate,
explicit import step see [WindowsPemProvision](../../Examples/WindowsPemProvision/README.md).

## Optional application startup enrollment

Prefer the separate utility when the serving process should be read-only. To
automate enrollment during application startup, build the TLS implementation
and callers with `SC_TLS_ENABLE_MANAGED_PEM=1`. This does not change ordinary
`provision()`. Use a dedicated account and the same [profile, RSA-2048 and
journal requirements](../../Examples/WindowsPemProvision/README.md) as the utility.

@code{.cpp}
SC::TlsManagedPem operation;
operation.name = "MyApplication.Server.v1";
operation.attempt = attemptId; // 32 lowercase hex digits, retained across restarts
operation.admission = admission; // from the application's protected deployment record

SC::TlsManagedPem::Outcome outcome;
SC::TlsServerCredentials credentials;
SC::TlsCertificateChain pem;
pem.pemCertificateChain = certificatePem;
pem.pemPrivateKey = privateKeyPem;
SC_TRY(operation.prepare(credentials, pem, options.backend.backend, outcome));
// Record successful enrollment durably before serving.
SC_TRY(options.tls.setIdentity(credentials));
@endcode

For Windows Schannel, hold exclusive control of the name and profile:

1. **First start:** durably mark the unique attempt spent outside the profile
   before granting `Admission::EnrollOnce`. Never derive this decision from a
   missing key or file. The extension records intent, imports once and reopens
   the key to check its identity and policy.
2. **Restart:** grant `Admission::VerifyCompleted` only after independently
   recording success for the same attempt, account, name and leaf fingerprint.
   A missing key or mismatched journal is an error, never a request to recreate.
3. **Interrupted or failed:** keep `Admission::Unresolved`. Preserve the report
   and journal for manual reconciliation. Never retry enrollment automatically.

Memory-only providers ignore admission and borrow the PEM buffers. Keep all
credentials and inputs alive through drain. Rotation uses a fresh name and
attempt. The application alone retires keys.

Check the result even when the report says VerifiedReuse. The report separates
the primary error from a failure to release temporary resources. On Linux and
macOS, provisioning borrows the buffers; the backend checks the pair at startup.
Keep the buffers and credentials alive and unchanged through shutdown. Discard
all option copies, including staged HTTPS options, before closing credentials.

## Check a Windows enrollment record

If your application journals enrollment, hold its cross-process lock and
check the account, provider, policy and attempt ID against trusted configuration.
Pass the **completed record's** exact ASCII key name and 32-byte SHA-256
fingerprint of the leaf DER, not values calculated from the incoming files:

@code{.cpp}
SC::TlsProvisionBinding binding;
if (recordIsComplete)
{
    binding.name       = recordedName;
    binding.leafSha256 = recordedLeafSha256;
}
provision.binding = &binding;
SC_TRY(credentials.provision(certificatePem, privateKeyPem, provision));
@endcode

Use this in place of the earlier provision call. On Windows, an empty or
mismatched binding stops both named policies before lookup. A null pointer
means direct reuse without this check, **not** a missing record. Linux and
macOS do not look up named keys. SC does not store or lock the journal.

## Use a backend-specific identity

Alternatively, choose a raw identity for the selected backend:

| Backend | Identity |
|---------|----------|
| Schannel | DER leaf/intermediates and the name of an existing CurrentUser software-KSP RSA signing key |
| Secure Transport / Network.framework | RSA PEM pair or PKCS#12 bytes and password |
| GnuTLS / OpenSSL 3 | PEM certificate chain and unencrypted private key |

PEM private keys must be unencrypted, for both servers and client identities. Password-protected PEM keys return
a setup error without prompting. Load one `TlsServerIdentity` from configuration. For example, with PEM files:

@code{.cpp}
SC::TlsServerIdentity identity;
identity.certificate = certificatePem;
identity.privateKey  = privateKeyPem;
@endcode

For the same files on macOS and Linux, use a leaf-first PEM certificate chain
and an unencrypted RSA PKCS#8 key (`BEGIN PRIVATE KEY`). The Apple path
accepts the version-zero RSA wrapper without optional attributes, up to 8 KiB
decoded. It does not import the key into a Keychain.

For PKCS#12 set `pkcs12` and optionally `password` instead. For a provisioned key set
`certificate` (DER leaf), `keyName` (null-terminated UTF-16), and optionally `intermediates`
(DER spans). The same TLS 1.2 setup then works for all three configurations:

@code{.cpp}
SC::TlsBackendOptions backendOptions;
backendOptions.requireClient = false;
backendOptions.requireServer = true;
SC::TlsBackend backend;
SC_TRY(backend.init(backendOptions));

SC::TlsServerOptions options;
options.maximumVersion = SC::TlsVersion::TLS12;
SC_TRY(options.setIdentity(identity));

SC::TlsAsyncTransportStorage<4, 4> storage;
SC::TlsAsyncTransport transport;
SC::TlsAsyncTransportOptions transportOptions;
transportOptions.sendCloseNotifyOnWritableEnd = false;
SC_TRY(transport.init(backend, socketReadable, socketWritable, buffersPool, storage.queues(), transportOptions));
SC_TRY(transport.startServer(options));
@endcode

A server uses the same stream adapter, but calls `startServer()` on an accepted socket's streams. Install
`transport.onConnected` and `transport.onError` before starting it, just as for the client. Start application reads and
writes only after the handshake callback. Tls does not listen for or accept sockets itself.

The identity variables above stand for caller-owned data loaded before setup. Keep that data and the adapter's
backend, queues and streams alive through cleanup. For a complete application showing identity loading and an
accept loop, see the `BasicHttpsServer` example linked from [Https](@ref library_https).

# Finish an exchange and close

Choose whether the protocol needs to keep reading after its final write:

| Operation | Keeps reading peer data | Providers |
|-----------|-------------------------|-----------|
| `shutdownWritable()` / pump `closeNotify()` | Yes, lossless write-half-close | OpenSSL 3, GnuTLS |
| `shutdownSession()` / pump `closeSession()` | No, terminal session close | All supported providers |
| `close()` | Local cleanup only; no output-drain promise | All supported providers |

For terminal closure after the application's final exchange:

@code{.cpp}
SC_TRY(transport.shutdownSession([](SC::Result result)
{
    // On success, accepted writes and the final alert reached the encrypted writable.
    // Now close the caller-owned socket through its normal async lifecycle.
}));
@endcode

Session close may discard further incoming data. `SessionClosed` means local TLS shutdown, not peer acknowledgement.
`hasReceivedCloseNotify()` remains true only when a peer closing alert was actually consumed.

Closing a TLS adapter removes its notifications but does not cancel I/O in the caller-owned encrypted streams. Keep
those streams and their buffer pool alive until their own close/cancellation completion permits reclamation.
Stream events snapshot their listeners. Closing from a notification is allowed, but reclaiming or reinitializing the
adapter must wait until the complete notification dispatch returns.

- Keep `TlsBackend` alive until all connections created from it are closed. `TlsBackend::close()` returns an error while
  any initialized connection still borrows it.
- Keep encrypted streams, buffer pools, queue storage, and borrowed option spans alive until transport close.
- Automatic alerts on plaintext writable end require `supportsWriteHalfClose`. Native providers reject that default
  configuration before changing an existing transport. Disable it as in the examples and use `shutdownSession()`.
- Receiving the peer's `close_notify` leaves the connection in `Closing` until this side can send its reciprocal alert;
  `hasReceivedCloseNotify()` reports the peer's alert. The connection becomes `Closed` after both alerts.
- `TlsAsyncTransport::close()` attempts local teardown and returns the first error reported by its SC components.
  Success does not certify that the OS released every resource. In particular, Schannel handle releases are best effort.
- Check close results before reclaiming provider and transport storage; Windows borrowed keys remain caller-owned.
- Provider APIs may allocate internally; SC-owned connection and queue state remains fixed or caller-provided.

With ordinary writable-end alerts disabled, `restartWritable()` reopens an application message boundary without
closing TLS. `shutdownWritable()` instead ends only writes on a capable provider; unsupported half-close is rejected
without closing either direction. Both shutdown operations finish accepted writes and complete once encrypted output
drains. Neither reopens application writes after shutdown begins; repeated shutdown is rejected.
HTTPS uses session close only when the HTTP connection will not be reused. See
`Architecture/Tls/tls-0016-distinguish-session-close-from-write-half-close.md` for the shutdown decision.

# Choose the right layer

Use `Tls` when you already have encrypted `AsyncReadableStream` and `AsyncWritableStream` instances and need plaintext
streams. It owns the handshake, certificate policy, records, and `close_notify`; it does not create sockets, resolve
DNS, or understand HTTP.

| Need | Library |
|------|---------|
| TLS over your own async transport | `Tls` |
| HTTP/1.1 messages without TLS | [Http](@ref library_http) |
| `HttpAsyncClient` or `HttpAsyncServer` over TLS | [Https](@ref library_https) |
| Native high-level HTTP, proxies, redirects, or HTTP/2 | [HttpClient](@ref library_http_client) |

# Platform support and provider selection

| Platform | Client | Server | `Auto` backend | TLS versions |
|----------|--------|--------|----------------|--------------|
| Windows | Yes | Yes; named key for Schannel or PEM for explicit OpenSSL 3 | OS Schannel | TLS 1.2 by default, explicit 1.3 |
| macOS | Yes | Yes; memory-only RSA PEM or PKCS#12 | OS Secure Transport | TLS 1.2; separate Network.framework transport for 1.3 |
| Linux | Yes | Yes | GnuTLS, then OpenSSL 3 | TLS 1.2 and 1.3 |

Use explicit full-session close when no further peer data is needed.
Lossless write-half-close is rejected on Schannel and Secure Transport; it is supported by OpenSSL 3 and GnuTLS.

Windows and macOS use APIs supplied by the operating system. Linux loads `libgnutls.so.30`, or `libssl.so.3` and
`libcrypto.so.3`, at runtime. If no installed provider can satisfy the requested role and protocol version,
`TlsBackend::init()` returns an error.

Windows servers require a caller-provisioned CurrentUser RSA signing key in Microsoft Software Key Storage Provider,
plus DER leaf/intermediate certificates. SC never creates or deletes that persisted key. Authenticated HTTPS and
credential rollback/reuse pass in Debug and Release in the tested Windows 11 user context. Services, LocalMachine keys
and older Windows versions are not established support. PKCS#12 imports on Windows return an error.
Do not disable client verification to work around a failure.

The socket-independent `TlsConnection` providers differ as follows:

| Feature | Schannel | Secure Transport | GnuTLS | OpenSSL 3 |
|---------|----------|------------------|---------|-----------|
| Verified client | Yes | Yes | Yes | Yes |
| Basic server | Yes | Yes | Yes | Yes |
| Default roots | Windows | Apple | System | OpenSSL paths |
| Custom CA PEM | Yes | Yes | Yes | Yes |
| Client certificate | No | No | Yes | Yes |
| Server ALPN | No | No | Yes | Yes |
| TLS 1.3 | Explicit minimum | No | Yes | Yes |

## Native TLS 1.3 on macOS

Use `SaneCppTls.h` with Apple Clang blocks enabled (`-fblocks`). No Objective-C++
file is needed. Network.framework opens its own TCP connection. If you already
own the socket, keep using the byte pump; choosing NetworkFramework in
`TlsBackend` does not convert it into a socket adapter.

The runtime requires Apple's ALPN copy API (macOS 15.5 or later). If the
symbol is missing, initialization fails without falling back to TLS 1.2.

With an initialized event loop and buffer pool, keep this state in your session:

@code{.cpp}
SC::TlsNetworkRuntime runtime;
SC::TlsNetworkConnectionStorage scratch;
SC::TlsNetworkConnection channel;

SC_TRY(runtime.init());
SC_TRY(scratch.init(channel, runtime, loop, pool));
SC::TlsClientOptions options;
options.serverName = "example.com";
options.minimumVersion = SC::TlsVersion::TLS13;
SC_TRY(channel.startClient("example.com", 443, options));
@endcode

Set `onReady`, `onError` and `onClosed` before starting. On readiness, inspect
`getInfo()` and use `readable()` and `writable()` for plaintext. System trust
is the default. A single PEM certificate in `caCertificates` replaces system
anchors for this connection; hostname checks still apply.

For a server, initialize one channel and pool per slot. The listener borrows
the pointer array, event storage and slots through `shutdown()`.

@code{.cpp}
SC::TlsNetworkIdentity identity;
SC::TlsNetworkEvent events[16];
SC::TlsNetworkConnection* slots[] = {&first, &second};
SC::TlsNetworkListener listener;
SC_TRY(identity.initPem(runtime, {certificatePem, privateKeyPem}));
SC_TRY(listener.init(runtime, loop, slots, events));
SC::TlsServerOptions policy;
policy.minimumVersion = SC::TlsVersion::TLS13;
SC_TRY(listener.start(8443, identity, policy));
@endcode

Set `onAccepted` before start to install per-channel callbacks before TLS
readiness. Binding defaults to IPv4 loopback; pass a numeric address as the
fourth argument to change it. Excess peers are closed when all slots are busy.
For HTTP/1.1 use [Https](@ref library_https) instead of installing callbacks yourself.

**Lifetime:** use one event-loop thread. Cancel the listener and active channels,
drive the loop until callbacks return and `canClose()` is true, then `close()`
each channel and the listener. Closing a channel makes its slot reusable.
For final teardown call `shutdown()` on the listener before the channels,
then close the identity and runtime. Cancellation is not a write-half-close.
Do not destroy or relocate storage inside callbacks.

## Requiring TLS 1.3 on Windows

Windows defaults to TLS 1.2. To require TLS 1.3, set the connection minimum. Set the same
minimum during backend selection if you want initialization to fail early on unsupported systems.

@code{.cpp}
SC::TlsBackendOptions selection;
selection.backend = SC::TlsBackendKind::Schannel;
selection.minimumVersion = SC::TlsVersion::TLS13;

SC::TlsBackend backend;
SC_TRY(backend.init(selection));
SC::TlsConnection connection;
SC_TRY(connection.init(backend));

SC::TlsClientOptions client;
client.serverName = "example.com";
client.minimumVersion = SC::TlsVersion::TLS13;
SC_TRY(connection.startClient(client));
@endcode

Continue with the same byte pump shown earlier. For a server, set `selection.requireServer = true` before
initialization, supply the existing borrowed Windows identity, and set the same minimum on `TlsServerOptions`.

Schannel uses a different record mode for each version. An omitted maximum selects the minimum.
Servers can set the minimum to TLS 1.2 and maximum to TLS 1.3. Schannel prepares both
credential modes and selects one from the first ClientHello (16 KiB message limit,
32 KiB encrypted queue). Clients still require an exact version on Schannel.
There is no retry with TLS 1.2. The static capability
table reflects SDK support. Check `getCapabilities()` after initialization for runtime support.
System policy can still prevent a handshake.

Schannel performs the handshake. Clients verify the server using Windows system trust by default. Windows
BCrypt protects records. SC frames the records and schedules a requested KeyUpdate ahead of the next application
write. No extra DLL is needed. Use a Windows SDK with SSPI message mode and a TLS 1.3-capable Windows runtime.
The TLS 1.3 exchange tests cover Windows 11 ARM64 and Windows Server 2022 and 2025 x64.
The independent OpenSSL peer exercises both roles on Windows 11 ARM64 and Server 2025 x64.

This first implementation accepts AES-128-GCM/SHA-256 and AES-256-GCM/SHA-384. A single incoming handshake
message must fit in 16 KiB, including its envelope. The 32 KiB output queue must hold the outgoing
handshake flight and its framing. A protected record can carry up to 16 KiB of content. Padding reduces that
allowance. SC discards session tickets. Each traffic key is limited to 2^24 records. Reconnect on a limit error.
After a fatal record error, the manual pump can drain any pending alert with `produceEncrypted()` before
closing the transport. Discard the connection even if there is no alert to send.
The async transport attempts to send a queued alert before reporting failure. Allow one free encrypted
buffer of at least 24 bytes and a writable queue slot. Keep your transport deadline active during this write.

Secure Transport remains limited to TLS 1.2.

The macOS MVP covers Apple Silicon on macOS 27.2.1 only.
Linux validation includes Ubuntu 24 ARM64 with GnuTLS 3.8.3 and OpenSSL 3.0.13.
See [the support policy](@ref tls_https_draft_policy) for tested scope and explicitly deferred work.

Schannel accepts one borrowed CNG identity; Secure Transport accepts one RSA PEM or PKCS#12 identity. Neither native adapter
implements server ALPN. Explicit Secure Transport server initialization fails when the memory-only import API is
missing; it never falls back to a persistent keychain import. The implementation also has an explicit OpenSSL 3
compatibility path on macOS, but requiring those dylibs is outside the native-only MVP support claim.

`Auto` tries providers in platform preference order. If every eligible runtime provider fails to load, `init()` returns
the preferred provider's concrete loading or capability error. It returns the generic `no usable TLS backend` error
only when no compiled provider can satisfy the requested role and minimum protocol version.

For a server, set `requireClient = false` and `requireServer = true`. `Auto` selects Schannel on Windows, Secure
Transport on macOS, and GnuTLS with an OpenSSL 3 fallback on Linux. An explicit `TlsBackendKind` is useful for tests or
deployments that require a specific provider.

`backend.getCapabilities()` reports what the selected SC adapter implements. It does not merely repeat theoretical
provider features.

## Windows with OpenSSL 3

Set `selection.backend = SC::TlsBackendKind::OpenSSL3` for a memory-only PEM server
or an OpenSSL client. Deploy a matching pair beside the **executable**:

| Target | SSL | Crypto |
|--------|-----|--------|
| ARM64 | `libssl-3.dll` | `libcrypto-3.dll` |
| x64 | `libssl-3-x64.dll` | `libcrypto-3-x64.dll` |

Use a trusted application directory and keep both DLLs updated together. Do not
rename them or mix distributions in the process. SC does not search PATH for the
pair. Missing DLLs fail initialization; `Auto` never switches to OpenSSL on Windows.

# Certificate trust

With no custom CA configured, native backends use system trust. OpenSSL uses its own default
verification paths; supply `caCertificates` instead of assuming Windows roots are available.
Verification is enabled by `Default` and `VerifyPeer`.
`InsecureNoVerify` must be selected explicitly and should be limited to controlled testing.

To replace system roots with a caller-provided PEM bundle:

@code{.cpp}
options.verifyMode     = SC::TlsVerifyMode::VerifyPeer;
options.caCertificates = caCertificatePem;
@endcode

Use certificate-only PEM. GnuTLS and OpenSSL also accept a CA file path.
Secure Transport accepts certificate-only PEM bundles and retains native hostname, expiry, and certificate-policy
checks even for custom roots. Supplying a root does not waive those checks.

Schannel accepts up to 16 distinct PEM roots (16 KiB DER each) and an ASCII DNS
name up to 253 bytes. Use self-signed roots. No certificate is installed. This
path uses the supplied roots exclusively, checks server usage, validity and
hostname, and disables issuer downloads. It does not request online revocation
checks. Send intermediates with the leaf; cached issuers may be available.
Without PEM, Windows uses the normal system policy, which can retrieve issuers.
Network.framework accepts a single custom anchor.

# Server identity and storage details

This basic path works on Windows, macOS, and Linux. Schannel and Secure Transport default to TLS 1.2
with one identity. GnuTLS and OpenSSL 3 additionally support ALPN and mutual TLS. OpenSSL supports selecting
different certificates by SNI; the current GnuTLS adapter accepts only the default server identity.

For Windows, provision the certificate and matching RSA signing key before starting the application. The key must
be accessible without UI in the current user's loaded profile and have at least 2048 bits. Supply a null-terminated
UTF-16 key name of at most 255 code units, a DER leaf of at most 16 KiB and up to four DER intermediates of at most
16 KiB each. Do not also supply PEM or PKCS#12 identity fields to Schannel.

SC checks the public-key match, opens credentials silently and keeps native references through teardown. The caller
owns key persistence and permissions, keeps the key available while servers/connections use it, and rotates to a new
key name before retiring the old one. SC does not change ACLs, install certificates globally or delete borrowed keys.
See `Architecture/Tls/tls-0015-borrow-caller-provisioned-schannel-keys.md` for the ownership decision.

The certificate, key, CA, ALPN, and SNI buffers are borrowed and must remain valid until all connections using them have
closed.

`TlsConnection` reserves fixed provider storage inside the object: approximately 81 KiB on Windows and 33 KiB on macOS
and Linux. This is deliberate caller-owned capacity, not a hidden allocation. Account for one connection object per
concurrent TLS session, plus any queue and data buffers selected by the application.

# Provider-specific policy

GnuTLS and OpenSSL 3 accept TLS 1.2/1.3 bounds, ALPN, custom roots, and client identities. For example:

@code{.cpp}
SC::StringSpan protocols[] = {"my-protocol"};

SC::TlsClientOptions options;
options.serverName     = "example.com";
options.minimumVersion = SC::TlsVersion::TLS12;
options.maximumVersion = SC::TlsVersion::TLS13;
options.alpnProtocols  = protocols;
options.certificate.pemCertificateChain = clientCertificatePem;
options.certificate.pemPrivateKey       = clientPrivateKeyPem;
@endcode

Unsupported options fail during setup. They are never silently ignored. `TlsBackendInfo` reports available negotiated
metadata such as backend, protocol version, cipher, and ALPN result. Provider-dependent string fields may be empty;
the native Schannel and Secure Transport adapters currently omit the cipher name.

# Drive the byte pump directly

Use `TlsConnection` directly only when your transport does not use the AsyncStreams adapter. Initialize it with a
backend, then call `startClient()` or `startServer()` with the relevant options. These start a state machine, not a
blocking network exchange.

Feed network bytes to `consumeEncrypted()` and send bytes obtained from `produceEncrypted()`. Once the connection
is established, feed application bytes to `consumePlaintext()` and deliver bytes from `producePlaintext()` to your
protocol. Honor every consumed/produced count and retain unconsumed input; a call need not process the entire buffer.
Keep pumping generated output during the handshake and shutdown as well as during application traffic.

This API performs no socket I/O. Your transport supplies scheduling, backpressure and storage. Most SC applications
can leave that work to `TlsAsyncTransport`.

# Inspect errors

Failures use the structured `Result` API. Test a TLS-owned error by identity, not by diagnostic text:

@code{.cpp}
SC::Result result = connection.init(backend);
if (result.isError(SC::TlsResultCategory, SC::TlsError::ConnectionBackendNotInitialized))
{
    // Initialize the backend before the connection.
}
@endcode

Include `Libraries/Tls/TlsErrorFormatter.h` only when human-readable diagnostics are needed:

@code{.cpp}
char diagnostic[256];
auto formatted = SC::formatTlsError(result, diagnostic);
if (formatted)
{
    // diagnostic contains the complete null-terminated message.
}
@endcode

Async, stream, and transport failures keep their original category. `formatTlsError` reports `ForeignCategory` for those
errors; use the originating library's formatter. Formatting requires caller-provided storage and does not allocate.

# Not implemented

- Native TLS 1.3 on an existing macOS socket
- Server ALPN with Secure Transport or Schannel, native SNI certificate selection or mutual TLS
- HTTP, DNS, TCP connection management, proxies, or retries
- Certificate issuance, ACME, renewal, or automatic identity reload
- An s2n-tls backend
- Kernel TLS handoff
- Uniform revocation controls, portable mTLS parity, DTLS, QUIC, or TLS early data

For a public internet service, a mature TLS terminator remains appropriate when uniform hardening, certificate
operations, rate limiting, or broader interoperability matters more than owning this bounded stream pipeline.

# Dependencies

- Dependencies: [Async](@ref library_async), [AsyncStreams](@ref library_async_streams)
- All dependencies: [Async](@ref library_async), [AsyncStreams](@ref library_async_streams), [File](@ref library_file), [FileSystem](@ref library_file_system), [Socket](@ref library_socket), [Threading](@ref library_threading)

![Dependency Graph](Tls.svg)

# Design and maintenance details

The following material is intentionally outside this getting-started guide:

- [Support, updates and security reporting](@ref tls_https_draft_policy)
- `Architecture/Tls/tls-architecture.md`
- `Architecture/Tls/tls-0001-runtime-load-providers-and-report-usable-capabilities.md`
- `Architecture/Tls/tls-0002-keep-core-as-byte-pump-with-async-adapters.md`
- `Architecture/Tls/tls-0003-authenticate-peers-without-silent-downgrade.md`
- `Architecture/Tls/tls-0004-publish-only-evidenced-platform-roles.md`
- `Architecture/Tls/tls-0005-accept-pem-and-pkcs12-server-identities.md`
- `Architecture/Tls/tls-0006-support-basic-native-desktop-servers.md`
- `Architecture/Tls/tls-0008-enforce-backend-lifetime-and-observable-cleanup.md`
- `Tests/Libraries/Tls/TlsTest.cpp` for backend and interoperability coverage
- `Support/Scripts/CheckTlsHttpsRelease.sh` and `CheckTlsHttpsRelease.ps1` for named provider release gates
- `Support/Scripts/CheckTlsProviderABI.sh` and related scripts for provider maintenance

# Blog

- [December 2026 Update](https://pagghiu.github.io/site/blog/2026-12-31-SaneCppLibrariesUpdate.html)

# API reference

## TlsBackend
@copydoc SC::TlsBackend

## TlsConnection
@copydoc SC::TlsConnection

## TlsConnectionStorage
@copydoc SC::TlsConnectionStorage

## TlsAsyncHandshakePump
@copydoc SC::TlsAsyncHandshakePump

## TlsAsyncEncryptStream
@copydoc SC::TlsAsyncEncryptStream

## TlsAsyncDecryptStream
@copydoc SC::TlsAsyncDecryptStream

## TlsAsyncTransport
@copydoc SC::TlsAsyncTransport

# Statistics
LOC counts exclude comments. Library counts files physically under `Libraries/Tls`.
Single File counts
`SaneCppTls.h`.
Standalone counts `SaneCppTlsStandalone.h` and intentionally includes dependency
payloads.

| Metric      | Header | Source | Sum   |
|-------------|--------|--------|-------|
| Library     | 1338		| 10462		| 11800	|
| Single File | 3183		| 10136		| 13319	|
| Standalone  | 14044		| 27716		| 41760	|
