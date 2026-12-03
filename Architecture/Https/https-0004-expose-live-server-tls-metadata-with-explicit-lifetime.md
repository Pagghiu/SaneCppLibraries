# HTTPS-0004 - Expose Live Server TLS Metadata With Explicit Lifetime

Status: Accepted for the experimental branch
Date: 2026-10-31

## Context

HTTPS request handlers need the selected TLS provider, negotiated version and
available cipher/ALPN information without reaching into caller-provided TLS slots
or adding a TLS dependency to Http. Numeric HTTP slot IDs alone do not identify
which server owns a connection.

## Decision

Expose `HttpsServerTransport::getTlsInfo(const HttpConnection&) const` as a
nullable borrowed view. Check attachment, slot bounds, the exact bound HTTP
connection address, active HTTPS acceptance and current TLS connectivity.
Set the accepted flag only after HTTP/1.1 negotiation validation succeeds, before
invoking the HTTP setup completion callback. Clear it before teardown, TLS error
notification or a real pending-handshake timeout callback.

The query belongs on the server loop. It is unavailable before acceptance and
after TLS failure/closing/close; it does not make concurrent access safe. Its
pointer and string spans must not be retained across those boundaries or slot
reuse. A fresh query on a reused HTTP slot describes the new peer, not the prior
generation. Copying `TlsBackendInfo` alone does not retain its strings.

Return provider information without synthesizing missing fields. Empty ALPN
remains valid for the existing HTTP/1.1 policy; Secure Transport currently omits
the cipher name. Metadata presence is not evidence of client-certificate
authentication unless the separately selected TLS policy requires it.

Keep the basic example's TLS 1.2 default and add an explicit `--tls-version 1.3`
profile setting both bounds and the provider minimum. Unsupported native policy
fails before identity loading, with no lower-version or alternate-native-provider
fallback. This does not enable or qualify the still-gated Schannel TLS 1.3 path.

## Confirmation

Verified HTTPS scenarios inspect server metadata, reject foreign storage with
the same ID and out-of-range IDs, and verify unavailability before acceptance,
from failure/timeout callbacks and after close. Native shutdown-during-handshake
checks negotiation-time unavailability. Independent TLS 1.3 peers use the public
query rather than direct slot inspection. The Linux basic-profile check verifies
requests before and after TLS 1.2 rejection and natural teardown for each provider.
The one-slot lifecycle regression checks metadata through keepalive requests,
intentional abort and quiescence, then a fresh peer with a different TLS version.
Native Windows TLS 1.3 acceptance remains a separate required qualification gate.
