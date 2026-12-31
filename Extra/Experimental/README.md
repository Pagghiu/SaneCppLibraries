# Experimental code

Experimental code maintained for evaluation. APIs, layout and availability may change or be removed without
compatibility guarantees. Inclusion in this repository does not make it part of the supported library set.

- [AsyncExecution](AsyncExecution/README.md): optional C++ sender/receiver adapter over SC::Async.
- [JsonTree](JsonTree/README.md): retained JSON editing with caller-owned storage.
- [Sane C++ Live](Live/README.md): live FTLC orbit edits, native worker handoff and rendered benchmarks over Sane HTTP and WebSocket.
- [Sane Wire](Wire/README.md) explores FTLC-generated reflection and versioned panel documents in a native browser editor.
- [TLS over Network.framework](TlsNetworkFramework/README.md) preserves the macOS transport prototype and its HTTPS tests.

Experiments include their own evaluation instructions. They may depend on
core libraries; core libraries must never depend on experiments. Default SC.cpp, core dependency discovery,
supported-library documentation and normal single-file output exclude experiments. A diagnostic category may
remain reserved in the shared registry solely to prevent collisions; that reservation implies no support promise.

Keep experimental validation separate from core tests. The AsyncExecution targets require an explicitly supplied
stdexec checkout or a compatible native standard library; normal builds do not download a provider.
