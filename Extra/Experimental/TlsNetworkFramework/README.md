# Network.framework TLS and HTTPS validation

Only the opt-in test harness lives here. It builds against the ordinary
[TLS](../../../Libraries/Tls/TlsNetwork.h) and
[HTTPS](../../../Libraries/Https/HttpsNetwork.h) APIs. No additional
implementation sources are required by applications.

## Layout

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
test peer only. The tests bind IPv4 loopback. Set
`SC_TEST_NETWORK_OFFSET` to change the default port offset of 4100.
Set `SC_HTTPS_NETWORK_REPEAT=1` to run 100 fresh connections for each
client/server close and keep-alive combination. The first failure stops the
run. Node checks TLS 1.3 and HTTP/1.1 at handshake time, independently of
whether it receives an HTTP request.

- The native pair checks TLS 1.3 and ALPN, rejects an incorrect hostname and
  an untrusted leaf, fills and drains the write queue, and exercises shutdown
  and cancellation. The HTTPS pair also tests keep-alive.
- The independent peer receives the public test certificate on stdin. It
  checks the chain, hostname, protocol, ALPN and HTTP response, then requires
  a protocol-version alert for TLS 1.2 and repeats the successful request.
  Two simultaneous clients keep separate sessions across saturation, a failed
  handshake and slot reuse. The test stops the listener with peers still live.
- In the reverse direction, Node imports the repository's public PKCS#12 test
  identity directly in memory. It starts the SC client only once listening,
  checks SNI, ALPN and the HTTP request, and returns a fixed response body
  that the SC client verifies over an authenticated TLS 1.3 connection.
- The stress section checks 2,000 fresh exchanges, samples server RSS every
  500 exchanges, fills 16 slots and checks distinct responses over the same
  sessions. It stops with 15 live peers and one unfinished TLS handshake.
  RSS is diagnostic, not a portable leak threshold.
- Server identities are imported in memory only. Do not work around a missing
  import capability by using a persistent keychain.

To isolate a section without the external peer:

```sh
./SC.sh build compile SCTlsNetworkTest Debug
./SC.sh build run SCTlsNetworkTest Debug -- --test TlsTest --test-section "Network.framework private transport exchanges plaintext"
```

See [TLS-0032](../../../Architecture/Tls/tls-0032-promote-network-framework-transport.md)
for the ownership boundary and the limits of these results.
