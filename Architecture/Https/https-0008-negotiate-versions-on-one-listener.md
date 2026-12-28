# HTTPS-0008: Negotiate TLS versions on a single listener

The explicit HttpsServer::forNegotiation policy requests TLS 1.2 through
1.3 on one port. Select the transport by the upper bound, then configure
both bounds. In particular macOS must use Network.framework for both
versions, not a Secure Transport socket plus a second listener. Preserve
forVersion and fixed-version storage. A server unable to honor the range
must reject configuration, not retry an unsuccessful handshake or change
providers. After mixed-mode qualification the basic example now selects
forNegotiation by default. Raw TLS settings and fixed-version servers are
unchanged. Retain the explicit 1.2 pin for providers without TLS 1.3.
