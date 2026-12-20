# HTTPS-0006: Compose an HTTPS-only client

Status: Accepted for Draft.

A portable client binds one loop and caller-owned HTTP buffers at initialization.
It exposes HTTP request options and streaming callbacks but not transport mutation.
The socket adapter rejects plain HTTP during URL preflight for this client only.
The existing mixed-scheme adapter retains its behavior.

As with HttpsServer, one union owns either a socket adapter or an explicit
Network.framework session with its runtime and queues. forVersion selects one
exact protocol without changing TlsBackend Auto. A routing override is accepted
only for Network.framework; it never replaces the URL verification name.

Stop may initiate cancellation inside a callback. After draining, close resets
HTTP outside callbacks, releases the adapter claim and only then destroys its
storage. Failure leaves storage live for retry. This avoids requiring application
code to know which adapter is active.
