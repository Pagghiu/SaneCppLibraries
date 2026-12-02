# TLS-0004 - Publish only an evidence-backed platform and role matrix

Status: Superseded by TLS-0006 for server roles; client and evidence policy retained
Date: 2026-08-12

Historical record: the Context, Decision, and Consequences sections below describe the matrix accepted on 2026-08-12.
They are not the current server matrix. TLS-0006 supersedes every Linux-only or native-client-only server statement;
the evidence policy remains current.

## Context

The available implementations are asymmetric: Schannel and Secure Transport are client-only, Secure Transport is
limited to TLS 1.2, Network.framework is only probed, and Linux GnuTLS/OpenSSL paths implement both roles. Calling the
library cross-platform without qualifying roles and versions would overstate support.

## Decision

The first Draft contract targets Schannel clients on Windows, Secure Transport TLS 1.2 compatibility clients on macOS,
and GnuTLS/OpenSSL 3 clients and servers on Linux. A role/version/trust mode is documented as supported only after real
runtime and independent-peer evidence. Unsupported roles fail capability checks before accepting work.

## Consequences

Draft server support is Linux-only. Network.framework, Schannel server, Secure Transport server, s2n-tls, portable mTLS
parity, and successful kTLS handoff remain outside the release claim. The support matrix may grow later without changing
the architecture.

TLS-0006 later added evidenced basic Schannel and Secure Transport servers. The Linux-only server matrix above is
historical; the requirement to advertise only exercised roles, versions, and trust modes remains in force.

## Confirmation

Capability tests and release documentation agree with the exercised platform matrix. CI installs and deliberately runs
each advertised provider; compile-only success or a backend-absence skip does not count as runtime evidence.

## Related

- [Tls architecture](tls-architecture.md)
- [HTTPS-0001 - Compose Http and Tls without reversing dependencies](../Https/https-0001-compose-http-and-tls-without-reversing-dependencies.md)
