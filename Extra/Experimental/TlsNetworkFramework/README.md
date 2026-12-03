# Network.framework TLS and HTTPS prototype

This folder preserves the Apple-only Network.framework TLS transport prototype, its HTTP adapters, and the tests used to evaluate them. The prototype is experimental and is excluded from the shipped libraries, the normal test target, and single-file libraries.

## Layout

- `Libraries/Tls/Internal/` contains the prototype TLS runtime, connection, listener, identity, and event-ring source.
- `Libraries/Tls/*Prototype.cpp` contains small optional translation-unit adapters for the TLS sources.
- `Libraries/Https/Internal/` contains the HTTP adapters. `Libraries/Https/HttpsNetworkFrameworkPrototype.cpp` compiles them in the same translation unit as the ordinary HTTPS implementation so they share its transport policy.
- `Tests/TlsNetworkFrameworkPrototype.inl` contains the raw Network.framework lifecycle probe.
- `Tests/*Integration.inl` contains the SCTest helpers. `Tests/*Sections.inl` registers the lifecycle, loopback, trust, and interoperability checks.

## Evaluating the prototype

The prototype requires macOS and Apple Clang with blocks enabled. From the repository root, check the three implementation adapters with:

```sh
xcrun clang++ -std=c++14 -fblocks -fsyntax-only -I . \
  Extra/Experimental/TlsNetworkFramework/Libraries/Tls/TlsNetworkFrameworkRuntimePrototype.cpp \
  Extra/Experimental/TlsNetworkFramework/Libraries/Tls/TlsAsyncStreamsPrototype.cpp \
  Extra/Experimental/TlsNetworkFramework/Libraries/Https/HttpsNetworkFrameworkPrototype.cpp
```

To run a prototype test, opt in from a local checkout:

1. In `configureTests` in `Tools/SC-build.cpp`, after the `addSaneCppLibraries` call, add these source selections. Leave the ordinary TLS implementation in the target.

   ```cpp
   SC_TRY(project.addFiles("Extra/Experimental/TlsNetworkFramework/Libraries/Tls", "*Prototype.cpp"));
   SC_TRY(project.removeFiles("Libraries/Https", "Https.cpp"));
   SC_TRY(project.addFiles("Extra/Experimental/TlsNetworkFramework/Libraries/Https", "HttpsNetworkFrameworkPrototype.cpp"));
   ```

2. In `Tests/Libraries/Tls/TlsTest.cpp`, include `Extra/Experimental/TlsNetworkFramework/Tests/TlsNetworkFrameworkTestIntegration.inl` immediately before `struct SC::TlsTest`. Include `Extra/Experimental/TlsNetworkFramework/Tests/TlsNetworkFrameworkTestSections.inl` at the start of the `TlsTest` constructor body. Follow the same pattern for `HttpsTest.cpp` with the two `HttpsNetworkFrameworkTest*.inl` files.
3. Configure and compile `SCTest`, then select a section by its exact name from the corresponding sections file.

   ```sh
   ./SC.sh build configure SCTest
   ./SC.sh build compile SCTest Debug
   ./SC.sh build run SCTest Debug -- --test HttpsTest --test-section "Network framework adapters serve HTTPS keep-alive"
   ```

Set `SC_TLS_RUN_NETWORK_FRAMEWORK_PROTOTYPE=1` for the raw lifecycle and peer-EOF probes. Set `SC_HTTPS_RUN_NETWORK_SYSTEM_TRUST_INTEROP=1` for system trust via `https://example.com/` and `SC_HTTPS_RUN_NETWORK_LIBRESSL_INTEROP=1` for the local LibreSSL server. Select each interoperability section explicitly. The curl and LibreSSL sections use the test runner's mapped ports and launch the macOS `/usr/bin/curl` and `/usr/bin/openssl` tools respectively.
