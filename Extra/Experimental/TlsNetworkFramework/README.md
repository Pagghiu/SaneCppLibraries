# Network.framework TLS and HTTPS prototype

This folder preserves the Apple-only Network.framework TLS transport prototype, its HTTP adapters, and the tests used to evaluate them. The prototype is experimental and is excluded from the shipped libraries, the normal test target, and single-file libraries.

## Layout

- `Libraries/Tls/Internal/` contains the prototype TLS runtime, connection, listener, identity, and event-ring source.
- `Libraries/Tls/*Prototype.cpp` contains small optional translation-unit adapters for the TLS sources.
- `Libraries/Https/Internal/` contains the HTTP adapters. `Libraries/Https/HttpsNetworkFrameworkPrototype.cpp` compiles them in the same translation unit as the ordinary HTTPS implementation so they share its transport policy.
- `Tests/TlsNetworkFrameworkPrototype.inl` contains the raw Network.framework lifecycle probe.
- `Tests/*Integration.inl` contains the SCTest helpers. `Tests/*Sections.inl` registers the lifecycle, loopback, trust, and interoperability checks.

## Running the local TLS 1.3 matrix

From the repository root on macOS with Apple Clang, memory-only PKCS#12 import
and Node.js with TLS 1.3 on PATH:

```sh
sh Extra/Experimental/TlsNetworkFramework/CheckNetworkTls13.sh
```

This compiles the separate `SCTlsNetworkTest` target in Debug and Release.
The implementation stays in C++ with Clang blocks. Node is an independent
test peer only. The experimental listener binds IPv4 loopback. Set
`SC_TEST_NETWORK_OFFSET` to change the default port offset of 4100.

- The native pair checks TLS 1.3 and ALPN, rejects an incorrect hostname and
  an untrusted leaf, fills and drains the write queue, and exercises shutdown
  and cancellation. The HTTPS pair also tests keep-alive.
- The independent peer receives the public test certificate on stdin. It
  checks the chain, hostname, protocol, ALPN and HTTP response, then requires
  a protocol-version alert for TLS 1.2 and repeats the successful request.
  The listener stays up; the test waits for the same slot to become idle.
- Server identities are imported in memory only. Do not work around a missing
  import capability by using a persistent keychain.

To isolate a section without the external peer:

```sh
./SC.sh build compile SCTlsNetworkTest Debug
./SC.sh build run SCTlsNetworkTest Debug -- --test TlsTest --test-section "Network.framework private transport exchanges plaintext"
```

See [TLS-0031](../../../Architecture/Tls/tls-0031-keep-apple-tls13-transport-opt-in.md)
for the ownership boundary and the limits of these results.
