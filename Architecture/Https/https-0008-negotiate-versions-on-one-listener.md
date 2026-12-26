# HTTPS-0008: Negotiate TLS versions on a single listener

The explicit HttpsServer::forNegotiation policy requests TLS 1.2 through
1.3 on one port. Select the transport by the upper bound, then configure
both bounds. In particular macOS must use Network.framework for both
versions, not a Secure Transport socket plus a second listener. Preserve
forVersion and fixed-version storage. A server unable to honor the range
must reject configuration, not retry an unsuccessful handshake or change
providers. The default example remains pinned to TLS 1.2.
