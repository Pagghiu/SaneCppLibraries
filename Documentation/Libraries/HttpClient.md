@page library_http_client Http Client

@brief 🟨 Streaming HTTP client with caller-owned buffers and native backends

[TOC]

[SaneCppHttpClient.h](https://github.com/Pagghiu/SaneCppLibraries/releases/latest/download/SaneCppHttpClient.h)
provides HTTP requests without making an HTTP stack another dependency of the application. It wraps
`NSURLSession` on Apple platforms, WinHTTP on Windows, and libcurl on Linux, NetBSD, FreeBSD, and OpenBSD
behind one request and streaming-response model. All BSD support belongs to the lower experimental platform tier.

# Dependencies
- Dependencies: *(none)*
- All dependencies: *(none)*

![Dependency Graph](HttpClient.svg)


# Is HttpClient the right layer?

Choose HttpClient when an application needs outbound HTTP or HTTPS on a supported platform, wants
native transport integration, and can budget memory before starting a request. The
library is particularly suited to tools, agents, and embedded-style applications where an implicit
heap-owned response, cookie jar, or worker object would be undesirable.

It is not a byte-for-byte portable HTTP implementation. The operating system still owns DNS, TLS,
connection pooling, and protocol negotiation, so observable transport behavior can differ between
platforms. `HttpClient::getCapabilities()` makes policy differences queryable, and
request startup fails when a requested protocol, TLS, or proxy policy is unsupported; it does not
quietly weaken an explicit requirement.

The core API is 🟨 **MVP** on macOS, Windows and Linux. It covers HTTP and verified HTTPS requests,
fixed and streamed uploads, bounded blocking responses, and poll-driven downloads. Applications can
inspect the final response, cancel a transfer and reuse an operation after terminal delivery.
Native timeouts, proxy controls and protocol selection vary by backend as described below.

The optional session, scheduler and async stream adapters remain outside the core MVP scope.
BSD support remains experimental. Native transports can allocate internally.

The neighboring [Http](@ref library_http) library solves a different problem: it implements HTTP/1.1
parsing, servers, WebSockets, and an `AsyncStreams` client over caller-selected socket transports.
Use that client when control over the HTTP/1.1 connection and stream pipeline matters. Use HttpClient
when native HTTPS, native proxy behavior, and HTTP/2 negotiation matter more than identical transport
internals. HttpClient itself has no SC library dependency; its optional Async adapter composes with
[Async](@ref library_async) and [AsyncStreams](@ref library_async_streams) in application code.

# The request is a description; the operation owns the conversation

The core has three distinct lifetimes:

1. `HttpClient` initializes the platform backend and may be shared by multiple operations.
2. `HttpClientRequest` describes one request using non-owning views. Starting an operation copies the
   description, not the URL, headers, inline body, option strings, or body provider behind those views.
3. `HttpClientOperation` carries one in-flight request and delivers response events from `poll()`.
   Its queues, response chunks, raw headers, metadata, and backend scratch all come from
   `HttpClientOperationMemory` supplied by the caller.

One operation carries at most one request at a time. Concurrency means creating multiple operations
against the same client, each with separate memory. `poll()` invokes a listener with a response head,
zero or more body spans, and completion or error. A body span is borrowed only for that callback;
copy it or consume it before returning. By contrast, response header and effective-URL views point
into operation memory and remain valid until reuse or release of that storage. The head describes
the final response. A 404 or 500 is an HTTP result. A truncated fixed-length body is a transfer
failure even if a successful status and some bytes have already arrived. Apple can report the
negotiated protocol as unknown until terminal delivery.

Keep the client open until all its operations are closed. Serialize start, poll, cancel and close
on the owning thread. The response object, listener, request views and provider must stay alive
through terminal delivery or until close returns. Providers and notifiers run on backend threads.
Use a notifier only to wake the polling thread and return promptly. Do not poll or close from it.
Keep the notifier alive until close. A terminal listener can start the next core request.

`cancel()` requests cancellation. Continue polling to receive a terminal event, or call `close()`
to discard pending events and wait for backend access to stop. A blocked native call can delay
cancellation. Use a finite request timeout and ensure a custom provider can return promptly.
The timeout covers the transfer on libcurl and native waits on WinHTTP and NSURLSession. Zero
leaves native defaults in effect. The poll wait is independent of the transport timeout.

This excerpt is compiled as part of `HttpClientPollSession`. It shows the real amount of storage and
coordination needed for a single poll-driven request; the fixed sizes are application policy, not
library constants.

@snippet Examples/HttpClientPollSession/HttpClientPollSession.cpp HttpClientPollRequestSnippet

The listener in that example copies body chunks into another fixed buffer. An application can instead
parse, hash, decompress, or write each chunk as it arrives. A full event queue or busy response buffers
block the producer until polling releases space or close wakes it. Insufficient header, metadata
or scratch space fails the operation. Native transports can buffer additional bytes internally.

# Request bodies and response metadata

An outgoing body has explicit framing:

- `FixedSize` borrows an inline byte span.
- `SizedStream` repeatedly calls a `HttpClientRequestBodyProvider` and requires the declared byte
  count to match what the provider produces.
- `ChunkedStream` pulls from the provider without a declared length.

A supplied `Content-Length` must occur once, match the fixed or sized body, and be absent for
chunked streams. Prefer letting the transport set it. Streamed uploads reject automatic redirects.
The provider has no rewind operation. Its `canReplay` hint applies to application-managed retries.
`Transfer-Encoding` belongs to the framing policy and must not also be supplied as a raw request
header. Request validation rejects malformed HTTP(S) URLs, invalid method/header data, CR/LF/NUL in
header values, and inconsistent body descriptions before backend setup.

`HttpClientResponse::headers` contains the final fields as exposed by the backend. Apple reconstructs
fields from its header dictionary. Iterators and convenience functions inspect repeated headers,
content length, content type, encodings, transfer codings, redirects and authentication challenges
without building a map. The SC core adds no content decoder. Native backends can normalize fields
and handle content coding. Check what the backend delivered before using a caller-owned transform
such as an `AsyncStreams` gzip/deflate pipeline.

For a small synchronous request, `HttpClient::executeBlocking()` drives the same operation model and
copies into a caller-provided body span. The span is a hard limit: overflow is an error, and
`bodyLength` reports how many bytes were copied before it was detected. The helper still needs an
`HttpClientOperationMemory`; it is convenience for control flow, not hidden storage.

# Optional state and event-loop layers

The transport core deliberately does not own durable policy. Three optional helpers cover common
application shapes while preserving caller ownership:

- `HttpClientSession` prepares cookie and exact-origin `Authorization` headers, captures response
  cookies, and tracks retry attempts in caller-provided slots and scratch spans. It is a small
  transport helper, not a browser cookie store: cookie matching is intentionally limited and only
  Basic authentication challenge helpers are provided. Basic-auth usernames reject the credential
  separator colon; IP-literal cookie hosts require exact domains; HTTP responses cannot create or
  replace `Secure` cookie slots; malformed cookie names and values are ignored; malformed `Path`
  attributes fall back to the request URL default path. Cookie and authorization updates preflight
  all copied fields, so a state-scratch capacity error does not consume scratch or expose a partially
  written session slot. A prepared request borrows the session's header workspace, so keep that workspace unchanged
  through terminal delivery or close.
- `HttpClientOperationScheduler` installs the operation notifier and records readiness in one
  caller-provided byte per registered operation. It avoids scanning every operation, but owns no
  operation, starts no request, and does not change the one-request-per-operation rule.
- `HttpClientAsyncT<AsyncEventLoop, AsyncStreams>` translates response callbacks into an
  `AsyncReadableStream` and streamed uploads into an `AsyncWritableStream`. Its stream buffers and
  queues are additional caller-owned memory. It is an adapter over `HttpClientOperation`, not a
  second transport implementation. An exhausted async pool or a refused push cancels the transfer.
  Use the core poll interface for consumer-paced downloads. A finite request timeout also bounds
  waiting for the next async upload buffer.

Retries remain an application decision. Before retrying, consider the method, whether the body
provider can replay its data, the transport result, and any response status. The session helper can
bookkeep that policy but never hides the original `Result` or restarts an operation by itself.

# Backend policy and current limits

Defaults let the native backend choose where possible. Stronger policies should be checked through
`HttpClientCapabilities::supportsRequestOptions()` or allowed to fail during `start()`:

- `Http2Required` rejects a backend that cannot enforce HTTP/2 and rejects an HTTP/1.1 negotiation;
  `Http2Preferred` permits fallback. Apple currently cannot force HTTP/1.1 or require HTTP/2 through
  this API shape.
- Peer verification is enabled by default. A custom CA path or disabling verification fails on a
  backend that cannot honor it.
- The default proxy mode preserves system behavior. Explicit no-proxy and HTTP-proxy policies are
  backend capabilities; Apple currently rejects non-default proxy policy. Use
  `options.proxy.authorization` for proxy credentials. Raw `Proxy-Authorization` is rejected.
  WinHTTP accepts this option only for HTTP targets without bypass lists or automatic redirects.
  libcurl uses a separate proxy header list. An explicit proxy overrides environment bypass rules.
- Redirects are off by default. Following redirects is constrained by method policy and a caller-set
  maximum. A limit of zero disables following. Keep automatic redirects disabled for requests
  with sensitive origin headers unless every destination is trusted.
- Native backend APIs may allocate internally. The allocation-free guarantee is that HttpClient does
  not add heap containers, owned strings, cookie/auth stores, or decompression state around them.
- Chunked request trailers, non-Basic authentication policy, HTTP/3, pluggable backend selection, and
  uniform advanced TLS customization are not provided.

Capability fields describe what this build can request from its backend, not what a remote server
will negotiate. Applications with a hard deployment requirement can pass required backend/features
to `HttpClient::init()` and fail before accepting work.

On Linux, NetBSD, FreeBSD, and OpenBSD, libcurl is loaded at runtime. The dynamic loader must be able to find
`libcurl.so.4` or `libcurl.so` with all required symbols. The loader tries each name in that order.
The reported backend identifies the compiled transport. Initialization returns `RequiredBackendUnavailable`
when neither candidate can be loaded with the required symbols.
HTTP/2 and TLS policy capabilities come from the loaded libcurl build and are cached on the first
capability query. If that probe cannot load libcurl, those runtime-dependent features are reported as
unsupported for the lifetime of the process.

# Testing the generated header

Run `python3 Tests/Libraries/HttpClient/run-single-file.py` from the repository root in a configured
build environment. It generates and builds a Release consumer, tests a loopback GET and overflow,
and checks rejection of an untrusted localhost certificate without installing a root.
Pass `--trusted-url` with a trusted HTTPS endpoint serving a small stable HTTP 200 response to
exercise successful native verification. To isolate hostname verification, also pass
`--wrong-host-url` with a different DNS name serving the same trusted leaf. The independent Python
probe requires identical certificates and a hostname mismatch before the consumer rejection counts.
The wrong-host request must fail without delivering status, headers or body. Only the probe inspects
the chain separately from the name. The client always uses native verification defaults.

The following opt-in test contacts two public endpoints. It depends on their certificates and
availability, and on the Python environment trusting the issuing CA.

```sh
python3 Tests/Libraries/HttpClient/run-single-file.py \
    --trusted-url https://badssl.com/robots.txt \
    --wrong-host-url https://wrong.host.badssl.com/robots.txt
```

# Where to look next

- `Examples/HttpClientPollSession` is the complete poll-driven example used above, including the
  session and scheduler layers.
- `Examples/HttpClientAsyncGet` shows the `AsyncStreams` adapter and its extra queues and buffers.
- `Tests/Libraries/HttpClient/HttpClientTest.cpp` exercises blocking, poll-driven, concurrent,
  scheduled, streamed-upload, Async, validation, and policy-failure paths against a local server.
- The [March 2026](https://pagghiu.github.io/site/blog/2026-03-31-SaneCppLibrariesUpdate.html),
  [May 2026](https://pagghiu.github.io/site/blog/2026-05-31-SaneCppLibrariesUpdate.html), and
  [June 2026](https://pagghiu.github.io/site/blog/2026-06-30-SaneCppLibrariesUpdate.html) updates record
  the design's recent evolution.

For API signatures and per-member contracts, see @ref group_http_client. The public headers separate
the layers explicitly: `HttpClient.h` for the core, `HttpClientSession.h` for state,
`HttpClientScheduler.h` for readiness coordination, and `HttpClientAsync.h` for stream integration.

# Blog

- [September 2026 Update](https://pagghiu.github.io/site/blog/2026-09-30-SaneCppLibrariesUpdate.html)
- [October 2026 Update](https://pagghiu.github.io/site/blog/2026-10-31-SaneCppLibrariesUpdate.html)
- [November 2026 Update](https://pagghiu.github.io/site/blog/2026-11-30-SaneCppLibrariesUpdate.html)
- [December 2026 Update](https://pagghiu.github.io/site/blog/2026-12-31-SaneCppLibrariesUpdate.html)

# Statistics
LOC counts exclude comments. Library counts files physically under `Libraries/HttpClient`.
Single File counts
`SaneCppHttpClient.h`.
Standalone counts `SaneCppHttpClientStandalone.h` and intentionally includes dependency
payloads.

| Metric      | Header | Source | Sum   |
|-------------|--------|--------|-------|
| Library     | 1748		| 5068		| 6816	|
| Single File | 2738		| 5199		| 7937	|
| Standalone  | 2738		| 5199		| 7937	|
