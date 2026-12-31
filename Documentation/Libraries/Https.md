@page library_https Https

@brief 🟨 Build HTTP/1.1 clients and servers over TLS

[TOC]

`Https` adds encrypted, authenticated connections to the SC [Http](@ref library_http) client and server.
Use it to serve an HTTPS endpoint or make `https://` requests while keeping Http's request/response API,
asynchronous streams, and caller-owned connection storage.

For example, an application can expose a small HTTPS service with four connection slots, handle each request
with `HttpConnection`, and send a response with `sendText()`. Https handles the TLS connection underneath;
your request handler continues to work with HTTP messages.

The API is 🟨 **MVP**, with a bounded support scope covering Windows, macOS, and Linux. Start with the
example below; the platform requirements and detailed ownership rules follow the tutorials.

# How it works

An HTTPS connection carries ordinary HTTP messages inside a TLS session. The three libraries divide that work:

| Layer | What it does |
| --- | --- |
| Your application | Chooses requests, handles endpoints, and produces or consumes bodies |
| [Http](@ref library_http) | Parses and writes HTTP/1.1 messages and manages TCP connections |
| `Https` | Attaches TLS to an Http client or server and delays HTTP until the handshake succeeds |
| [Tls](@ref library_tls) | Authenticates the peer and encrypts/decrypts bytes using an OS or runtime provider |

On a client, Https takes the server name from the URL and verifies its certificate. On a server, you supply a
certificate and access to its matching private key. A certificate identifies the server; the client must trust its
issuer and the certificate must match the requested hostname.

You supply the event loop and HTTP connection storage. Use `HttpsServer<N>` for a fixed-capacity server,
or attach the lower-level transport adapters to an existing Http client or server.

Windows and macOS default to OS TLS APIs. Linux loads an installed GnuTLS or OpenSSL 3 provider at runtime. Consumers do
not need provider headers or TLS link flags. Platform-specific certificate formats are described below.

# Try the basic HTTPS server

`Examples/BasicHttpsServer/BasicHttpsServer.cpp` is a complete fixed-storage server, not a test fixture. From the
repository root:

@code{.sh}
./SC.sh build configure BasicHttpsServer
./SC.sh build compile BasicHttpsServer Debug
./SC.sh build run BasicHttpsServer Debug -- --help
@endcode

Try the same leaf-first PEM certificate chain and unencrypted RSA PKCS#8 private key:

@code{.sh}
./SC.sh build run BasicHttpsServer Debug -- --certificate=certificate.pem --private-key=private-key.pem --identity-name=MyApplication.Server.v1 --existing-only
@endcode

Use `SC.bat` on Windows. **Schannel also needs an existing matching key** named
`MyApplication.Server.v1` in the current user's Microsoft Software Key Storage
Provider. The example verifies the PEM pair against that key before listening.
Linux and macOS use only the two files. No command here installs a key.

For memory-only Windows startup, deploy the [OpenSSL 3 DLL pair](@ref library_tls)
beside the executable and select it explicitly:

@code{.sh}
SC.bat build run BasicHttpsServer Debug -- --backend=openssl --certificate=certificate.pem --private-key=private-key.pem --tls-version=1.3
@endcode

The explicit OpenSSL command above does not use Schannel. For native
Schannel on Windows, use the existing named key configuration shown earlier.

The server returns `Hello over HTTPS` and stops after 30 seconds. See the
[example README](../../Examples/BasicHttpsServer/README.md) for verified-client
instructions and other identity formats.

# Make an HTTPS request

Run [BasicHttpsClient](../../Examples/BasicHttpsClient/BasicHttpsClient.cpp) from the repository root.
Use `SC.bat` on Windows. The example prints the HTTP status to stderr and streams the body to stdout.

~~~sh
./SC.sh build compile BasicHttpsClient Debug
./SC.sh build run BasicHttpsClient Debug -- https://example.com/
~~~

For a private server, append the path to its PEM root after the URL. The example
accepts a file smaller than 16 KiB and keeps it alive through close. To test
locally without installing a root or contacting a public site, run
`python3 Support/Scripts/CheckBasicHttpsClient.py Debug` with TLS 1.3-capable Python.
After generating the single-file libraries, add `--standalone` to exercise
both the TLS handshake pump and the HTTPS client from the generated headers.

The client uses the native transport for TLS 1.3, including Network.framework
on macOS. Inside the example's `Download` object, after creating the loop:

@code{.cpp}
auto options = SC::HttpsClient::forVersion(SC::TlsVersion::TLS13);
SC_TRY(client.init(loop, storage, options));
client.onResponse.bind<Download, &Download::onResponse>(*this);
client.onError.bind<Download, &Download::finish>(*this);
SC_TRY(client.get("https://example.com/"));
SC_TRY(loop.run());
SC_TRY(client.stop());
SC_TRY(loop.run());
SC_TRY(client.close());
@endcode

Use `get(url, true)` to request keep-alive or `sendRequest(request)` with
`HttpsClient::RequestOptions` for headers and streaming uploads. Both reject plain HTTP.
Keep the storage and any CA buffers alive through close. To mix HTTP and HTTPS on
an existing `HttpAsyncClient`, attach `HttpsClientTransport` instead.

`get()` starts the asynchronous request; `loop.run()` drives connection setup, TLS and HTTP callbacks.
`Download::onResponse` installs data and end listeners on the [Http](@ref library_http) body stream.
`onData` reads each chunk from the buffer pool during the callback. `onEnd` marks the response complete.
An error or deadline stops the request without marking the body complete.

Certificate and hostname verification are enabled by default. Https derives SNI and the verification identity from the
URL; callers cannot silently authenticate a different host.

Sequential requests to the same scheme, host, and port can reuse the established TLS connection. A different origin
creates a new connection and fresh TLS state.

# Build your own HTTPS server

Load both files into byte spans as in [BasicHttpsServer](../../Examples/BasicHttpsServer/BasicHttpsServer.cpp).
Choose the backend first. This example serves both TLS versions on one port
with the same code on all three platforms:

@code{.cpp}
static SC::TlsServerCredentials credentials;
auto options = SC::HttpsServer<4>::forNegotiation();
auto provision = SC::TlsProvisionOptions::existingKey("MyApplication.Server.v1");
SC_TRY(options.setPemIdentity(credentials, certificatePem, privateKeyPem, provision));
@endcode

Schannel checks an existing CurrentUser key with that name. It never creates
one. Linux and macOS use the PEM bytes in memory. For memory-only operation
omit the fourth argument. On Windows supply the runtime DLLs and select
`server.forNegotiation(SC::TlsBackendKind::OpenSSL3)` when creating the options.

Keep the credentials and both buffers stable through shutdown and discard
all option copies before closing or reusing the credentials. Stop on any
error: a failed replacement leaves the old identity selected. For an existing
Windows key without a private key file, or a macOS PKCS#12 archive, use
`TlsServerIdentity` instead. See [Tls](@ref library_tls).

Include `SaneCppHttps.h`. The server reserves TLS storage for four simultaneous clients.
Each HTTP slot can be reused by later clients. Start with the prepared options:

@code{.cpp}
using ServerConnection = SC::HttpAsyncConnection<4, 6, 8 * 1024, 8 * 1024>;

static ServerConnection serverConnections[4];
static SC::HttpsServer<4> server;

server.onError = [](SC::Result error)
{
    // Report the error. A failure before readiness requires stopping the listener.
    if (not server.isReady() and server.isStarted())
        (void)server.stop();
};
server.onRequest = [](SC::HttpConnection& connection)
{
    (void)connection.response.sendText(200, "Hello over HTTPS");
};

SC_TRY(server.start(loop, serverConnections, "127.0.0.1", 8443, options));
@endcode

Set both handlers and use a nonzero port. Install `onReady` before starting if you need to announce the
address. It can run during `start()` or later on the loop. Use `TLS12` instead for exact TLS 1.2.
After `server.start()`, drive `loop.run()` to accept clients and invoke `onRequest`. Arrange a timer or another
application event to call `server.stop()` when you want to finish, as the runnable example does. Check the `sendText()`
result in your handler and report failures through your application's error path.

## Inspect the connection

Inside `onRequest`, use the HTTPS adapter to inspect the negotiated TLS session:

@code{.cpp}
const SC::TlsBackendInfo* info = server.getTlsInfo(connection);
if (info != nullptr)
{
    console.print("{} / {}\n", info->negotiatedProtocol, info->cipherName);
}
@endcode

The query returns null during negotiation, after TLS failure/close, or for another
server's connection. It is a live view, not a snapshot: query on the server loop
and copy strings into your own storage if retaining them beyond this connection.
A fresh query on a reused slot describes its current peer. Provider-dependent
fields can be empty; native Schannel and Secure Transport currently omit the
cipher name.

The basic example uses `forNegotiation()` when the version flag is omitted:

| BasicHttpsServer flag | Server options | Accepted peers |
|---|---|---|
| `--tls-version=1.2-1.3` | `forNegotiation()` | Both versions on the same port, preferring 1.3 |
| `--tls-version=1.2` | `forVersion(TlsVersion::TLS12)` | TLS 1.2 only |
| `--tls-version=1.3` | `forVersion(TlsVersion::TLS13)` | TLS 1.3 only |

Use the runtime-version server for negotiation. On Apple this selects Network.framework
for both versions and requires blocks support. Windows requires a TLS 1.3-capable
Schannel runtime or explicit OpenSSL 3. No failed handshake is retried at a lower version.

## Replace a certificate without stopping

On the server loop, prepare a **different** credential owner with the same
provider policy you used at startup. Keep both owners and their inputs alive.

```cpp
SC_TRY(next.provision(newChain, newKey, provisionOptions));
SC_TRY(server.replaceIdentity(next));
```

New TLS setups now use `next`. Existing connections, including handshakes
in progress, keep their original identity. If replacement fails the previous
configuration stays active. Provider setup checks the key and certificate;
it does not establish that clients will trust the new certificate.

After a successful switch, wait for `server.hasPreviousIdentityPeers()` to
be false before retiring the old inputs. Discard any other copies of the old
options first. Another switch while old peers remain returns
`ServerPreviousIdentityBusy`. This check counts SC slots only. Neither preflight
nor slot drain verifies every native handle release. A named Windows key remains
application-owned; do not delete it based on this check alone.

For example, after discarding all other references to `previous`, check on a
later loop iteration. Do not block the loop waiting for old peers to finish.

~~~cpp
if (retirementPending and not server.hasPreviousIdentityPeers())
{
    SC_TRY(previous.close());
    retirementPending = false; // The old PEM buffers can now be reused.
}
~~~

This works on socket listeners. Network.framework (including the default
macOS example) and servers with SNI tables return `ServerRotationUnsupported`.
No listener is restarted. On macOS an explicit OpenSSL 3 socket listener
can combine TLS 1.3 with rotation.

## macOS TLS 1.3

Use the separate network adapters with Apple Clang blocks enabled. They own TCP;
they cannot upgrade an existing socket. This path was tested on macOS 27.2.1 on Apple Silicon.

**Client:** initialize the [TLS channel](@ref library_tls) with the HTTP client's
`httpStorage.buffersPool`. Let the adapter start the connection from the URL:

@code{.cpp}
SC::HttpsNetworkClientTransport transport;
SC::HttpsNetworkClientOptions options;
options.tls.minimumVersion = SC::TlsVersion::TLS13;
transport.setOptions(options);
SC_TRY(transport.init(client, channel));
@endcode

Use the usual HTTP request API. After the exchange, close the client, drain
pending callbacks, close the adapter, then shut down the channel.

**Lower-level server:** when using an existing `HttpAsyncServer` instead of
`HttpsServer<N>`, initialize the TLS listener with two slots, each using its matching
HTTP connection's buffer pool. Keep the mappings alive alongside the server:

@code{.cpp}
SC::HttpsNetworkServerConnection mappings[2];
for (int i = 0; i < 2; ++i)
    mappings[i].setStorage(connections[i], slots[i]);

SC::HttpsNetworkServerTransport transport;
SC::HttpsNetworkServerOptions options;
options.tls.minimumVersion = SC::TlsVersion::TLS13;
transport.setOptions(options);
SC_TRY(transport.init(server, listener, mappings));
SC_TRY(transport.start(loop, 8443, identity));
@endcode

Install the HTTP request handler and transport readiness/error handlers before
starting. Each busy peer occupies one slot. Call `transport.stop()`, drain the
loop, close the server, listener and adapter, then shut down the listener and
channels. See `Examples/BasicHttpsServer` for the complete four-slot version.

## Windows TLS 1.3

To require TLS 1.3 in a Windows application, set the minimum on `HttpsClientOptions`
or `HttpsServerOptions` before initializing the transport.

@code{.cpp}
options.tls.minimumVersion = SC::TlsVersion::TLS13;
@endcode

Keep the normal server identity and client verification settings. The connection requires TLS 1.3 and
fails if the platform or peer cannot provide it. See [Tls](@ref library_tls) for the tested Windows build,
cipher suites and buffer limits.

## Stop the server

For `HttpsServer<N>`, request a stop, then finish cleanup after the event loop drains:

@code{.cpp}
// In the application stop event (for example, the lifetime timer):
SC_TRY(server.stop());

// After loop.run() returns, outside callbacks:
SC_TRY(server.close());
@endcode

After a synchronous start failure, drain and close without calling stop. Keep the server, HTTP slots
and borrowed identity alive through this sequence and callback return. Check every
close result. A timed server stop cancels remaining connections; it is not an unlimited graceful-drain service policy.

# Choose the right HTTP layer

Use Https when you want the existing SC HTTP/1.1 parser, streams, keep-alive behavior, and fixed connection storage over
TLS.

| Need | Library |
|------|---------|
| Plain HTTP/1.1 client or server | [Http](@ref library_http) |
| The SC HTTP/1.1 stack over TLS | `Https` |
| Native proxy handling, redirects, or HTTP/2 | [HttpClient](@ref library_http_client) |
| TLS for a non-HTTP protocol | [Tls](@ref library_tls) |

Attaching Https to an `HttpAsyncClient` does not disable plain HTTP. `http://` continues directly over the socket;
`https://` performs a TLS handshake first.

# Platform support and identities

| Platform | HTTPS client | HTTPS server | Default TLS backend |
|----------|--------------|--------------|---------------------|
| Windows | Yes; system or private roots | Yes; named key or explicit OpenSSL 3 with PEM | OS Schannel, TLS 1.2 by default, explicit 1.3 |
| macOS | Yes; system or custom trust | Yes; memory-only RSA PEM or PKCS#12 | Secure Transport 1.2 or explicit Network.framework 1.3 |
| Linux | Yes | Yes | GnuTLS or OpenSSL 3, TLS 1.2/1.3 |

HTTPS uses full-session TLS close only after an exchange that will not reuse the connection. This drains accepted
output but does not wait for further peer data. It is not a lossless write-half-close. See [Tls](@ref library_tls).

The verified Windows server path uses DER certificates and an existing CurrentUser RSA signing key in Microsoft Software Key Storage
Provider. Root-only, hostname-verified OpenSSL peers receive HTTPS responses and reuse a server slot in Debug and
Release in the tested Windows 11 user context. This remains experimental and limited to that user context; services,
LocalMachine keys and older Windows versions are not established support. Windows PKCS#12 imports are unsupported.
Do not disable certificate verification to work around a failure.

The macOS MVP covers Apple Silicon on macOS 27.2.1 only. Linux validation includes Ubuntu 24 ARM64 with GnuTLS 3.8.3 and OpenSSL 3.0.13.

In plain terms:

- You can make verified HTTP/1.1 HTTPS requests on all three desktop platforms.
- You can create a basic HTTP/1.1 HTTPS server on Windows, macOS, and Linux.
- Schannel borrows one caller-provisioned CNG key. Explicit Windows OpenSSL 3 takes PEM directly. macOS accepts RSA PEM or PKCS#12.
- Linux servers use PEM identities and can also enable ALPN, mutual TLS, and TLS 1.3.
- Linux needs an accepted GnuTLS or OpenSSL 3 shared library at runtime; setup returns an error when neither is present.

`https.init()` requires a stopped, currently unattached HTTP server. It loads the selected provider and validates the
server identity, protocol bounds, ALPN policy, client-auth policy, and SNI configuration before attaching to Http or
accepting a connection. Unsupported policy and malformed or mismatched identities therefore fail before the listener
starts. Calling `setOptions()` while attached stages policy for the next `init()`; active connections continue using
the validated snapshot.

The raw Windows identity requires an already provisioned RSA signing key of at least 2048 bits, accessible without UI in
the current user's loaded profile. `identity.keyName` is a null-terminated UTF-16 span; `identity.intermediates` is a
read-only span of DER certificate spans. Do not combine this identity with PEM or PKCS#12 fields on Schannel.
The experimental PEM path converts the certificate chain to DER and checks the named key before server startup.

Native Windows and macOS servers support TLS 1.2, one default identity, and HTTP/1.1
fallback without ALPN. Explicit Secure Transport selection accepts memory-only PEM or PKCS#12 and does
not silently substitute an external provider. Older-macOS OpenSSL compatibility is outside this native MVP scope.

Schannel does not create, import, replace or delete the persisted key. The application owns its provisioning,
permissions and rotation; keep the key accessible until all borrowing server/connection state has drained. Use a
new key name for rotation rather than replacing a live borrowed key. Setup checks the certificate/key match and
returns an error rather than changing permissions or selecting a different key scope.

Every accepted connection on this listener uses TLS. A server does not mix plain HTTP and HTTPS on one port.
Certificates, private keys, passwords, CA data, ALPN strings, and SNI mappings in the validated options are borrowed;
keep them valid and unchanged until `HttpsServerTransport::close()`, including periods with no active connection.

# Configure trust and backend selection

Set options before starting the request that should use them:

@code{.cpp}
SC::HttpsClientOptions options;
options.tls.caCertificates = privateCaPem;
options.handshakeTimeout   = SC::TimeMs{10000};

https.setOptions(options);
@endcode

A custom CA PEM buffer replaces the default roots for that connection. It does not disable hostname checks.
Schannel accepts up to 16 roots and does not request online revocation checks with private roots.
Network.framework accepts one anchor. OpenSSL uses its own default trust paths, not the Windows root store.
See [Tls](@ref library_tls) for backend limits.

`https.getTlsInfo()` exposes available negotiated backend, TLS version, cipher, and ALPN information while the HTTPS
connection is active.

Changing options while a TLS connection is active marks its policy stale. Close the client before making another HTTPS
request under the new policy; the old authenticated session is never silently reused.

# Provider-specific options

Linux adapters also expose TLS 1.3, ALPN and mutual TLS;
see the [Tls capability table](@ref library_tls) before enabling them. Https accepts only `http/1.1` ALPN and rejects
`h2`, `h3`, or other protocols rather than negotiating something Http cannot parse.

# Errors, memory, and lifetimes

Only one transport adapter may attach to an Http client or server. A competing attachment fails without replacing
the current adapter's hooks. Release occurs after Http and native transport cancellation have completed; `close()`
may return a quiescence error while socket requests are still cancelling. Drain those requests on the owning loop
and retry close, keeping both Http and Https storage alive through callback return.

Handshake timeout, unavailable backend, certificate rejection, ALPN mismatch, queue exhaustion, and record errors flow
through the normal Http `Result` and error paths. HTTP does not send or parse bytes until TLS setup succeeds.

Errors retain their originating category: HTTP errors remain `HttpError`, TLS errors remain `TlsError`, and HTTPS policy
errors use `HttpsError`. Inspect identities rather than comparing diagnostic text:

@code{.cpp}
if (result.isError(SC::HttpsResultCategory, SC::HttpsError::ClientTransportInvalidDNSHostname))
{
    // Reject the request authority before attempting a connection.
}
@endcode

For human-readable diagnostics, explicitly include `Libraries/Https/HttpsErrorFormatter.h` and call
`SC::formatHttpsError(result, diagnosticBuffer)`. It formats HTTPS-owned errors only; use the corresponding Tls or Http
formatter for those categories. All formatters write to caller-provided storage without allocation.

Client and server adapter `close()` operations attempt local teardown and return the first error reported by SC components.
Failures raised inside Http's transport-close callback are retained until the explicit Https adapter `close()` call.

The portable server embeds the TLS slots. The example uses static storage to avoid large stack frames.
These are measured ARM64 Debug sizes in bytes, excluding identities and provider allocations:

| Platform | HTTP slot (example) | Additional HTTPS slot | Entire `HttpsServer<4>` without HTTP slots |
| --- | ---: | ---: | ---: |
| Windows (Schannel) | 24,000 | 88,112 | 353,672 |
| macOS | 23,920 | 39,152 | 157,496 |
| Linux (GnuTLS or OpenSSL 3) | 23,920 | 38,856 | 156,432 |

For four slots, add four HTTP slots to the last column. Do not add the
HTTPS slots again. The example also reserves 64 KiB of identity input and
one credentials object (82,592 bytes on Windows x64, 96 on macOS/Linux ARM64).
It prints the sizes for your build at startup. See the
[capacity and recovery check](../../Examples/BasicHttpsServer/README.md#capacity-and-recovery)
for measured process memory and connection reuse.

If you always negotiate both versions, fix the range in the server type:

@code{.cpp}
static SC::HttpsNegotiatingServer<4> server;
auto options = server.forNegotiation();
SC_TRY(options.tls.setIdentity(credentials));
@endcode

For TLS 1.3 only:

@code{.cpp}
static SC::HttpsServer<4, SC::TlsVersion::TLS13> server;
auto options = server.forVersion(SC::TlsVersion::TLS13);
SC_TRY(options.tls.setIdentity(credentials));
@endcode

On macOS both compact types use Network.framework exclusively: 7,432 bytes per TLS slot
plus shared state, or 36,136 bytes for four slots instead of 157,496.
On Windows and Linux they enforce the selected range with the usual socket storage.
Use the original `HttpsServer<4>` if you select TLS 1.2 or 1.3 at runtime,
or need an explicit OpenSSL backend on macOS.
The OS and provider can allocate additional memory per connection.

Keep these objects alive in this order:

- Keep `HttpsClientTransport` alive until its `HttpAsyncClient` has closed.
- Keep `HttpsServerTransport`, both server connection arrays, certificates, keys, and option buffers alive until the
  server and active connections have stopped.
- Keep request and response spans alive according to the normal [Http](@ref library_http) stream rules.

The default handshake timeout is 30 seconds. Transport teardown removes its timer without pumping unrelated event-loop
callbacks. After the close sequence, also wait for any in-progress stream notification dispatch to return before
destroying or reinitializing Https storage. In particular, calling `close()` from a callback does not permit freeing
the adapter inside that callback: removing listeners does not retire an already captured notification snapshot.

# Not implemented

- Native TLS 1.3 on an existing macOS socket
- Server ALPN with Secure Transport or Schannel, native SNI certificate selection or mutual TLS
- HTTP/2, HTTP/3, QUIC, redirects, retries, or native proxy integration
- Mixed HTTP and HTTPS on one listener
- Automatic certificate issuance, renewal, reload, or key rotation
- Portable server-side negotiated TLS metadata
- Verified IP-literal parity, Unicode IDNA normalization, or browser-equivalent URL policy
- Kernel TLS handoff

Use a mature reverse proxy or TLS terminator when certificate automation, HTTP/2/3, rate limiting, or broader
internet-facing hardening is required.

# Dependencies

- Dependencies: [Http](@ref library_http), [Tls](@ref library_tls)
- All dependencies: [Async](@ref library_async), [AsyncStreams](@ref library_async_streams), [File](@ref library_file), [FileSystem](@ref library_file_system), [Http](@ref library_http), [Socket](@ref library_socket), [Threading](@ref library_threading), [Tls](@ref library_tls)

![Dependency Graph](Https.svg)

# Design and test details

- [Support, updates and security reporting](@ref tls_https_draft_policy)
- `Architecture/Https/https-architecture.md`
- `Architecture/Https/https-0001-compose-http-and-tls-without-reversing-dependencies.md`
- `Architecture/Https/https-0002-defer-http-until-transport-setup-completes.md`
- `Architecture/Https/https-0003-bind-url-identity-and-http11-alpn.md`
- [Tls guide](@ref library_tls) for backend-specific capabilities
- `Tests/Libraries/Https/HttpsTest.cpp` for current end-to-end behavior

# Blog

- [December 2026 Update](https://pagghiu.github.io/site/blog/2026-12-31-SaneCppLibrariesUpdate.html)

# API reference

## HttpsClientOptions
@copydoc SC::HttpsClientOptions

## HttpsClientTransport
@copydoc SC::HttpsClientTransport

## HttpsServerOptions
@copydoc SC::HttpsServerOptions

## HttpsServerConnection
@copydoc SC::HttpsServerConnection

## HttpsServerTransport
@copydoc SC::HttpsServerTransport

# Statistics
LOC counts exclude comments. Library counts files physically under `Libraries/Https`.
Single File counts
`SaneCppHttps.h`.
Standalone counts `SaneCppHttpsStandalone.h` and intentionally includes dependency
payloads.

| Metric      | Header | Source | Sum   |
|-------------|--------|--------|-------|
| Library     | 831		| 1366		| 2197	|
| Single File | 1409		| 1344		| 2753	|
| Standalone  | 18989		| 38142		| 57131	|
