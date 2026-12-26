# TLS-0040: Verify Schannel private roots before activation

Leave automatic Schannel validation unchanged for clients without explicit
roots. For in-memory PEM, use a per-connection Crypt32 memory store and
manual credential validation. Refuse paths, insecure mode with roots and
invalid bundles. Never retry under system policy or install a certificate.

Before any transition to Connected, obtain the remote certificate from
the authenticated SSPI context. Build for serverAuth with exclusive roots
and the peer store as an additional source of intermediates. Disable AIA
and automatic root updates. Require a clean chain and successful SSL server
policy with the original ASCII hostname and no ignore flags. Failure is
terminal. Repeat validation on stream-mode handshake completion. Keep the
store until teardown using the same storage as the mutually exclusive server
identity. No online revocation or guarantee of a cold intermediate cache.

Use the same certificate-only PEM framing for OpenSSL and GnuTLS and require
the loaded count to match, so malformed trailing data cannot silently yield
a smaller trust set. File paths remain native provider inputs.

References: [exclusive trust](https://learn.microsoft.com/en-us/windows/win32/api/wincrypt/ns-wincrypt-cert_chain_engine_config),
[SSL policy](https://learn.microsoft.com/en-us/windows/win32/api/wincrypt/nf-wincrypt-certverifycertificatechainpolicy).
