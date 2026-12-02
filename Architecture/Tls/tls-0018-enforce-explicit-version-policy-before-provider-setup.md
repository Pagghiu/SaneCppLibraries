# TLS-0018 - Enforce Explicit Version Policy Before Provider Setup

Status: Accepted for the experimental branch; publication is not authorized
Date: 2026-10-29

## Context

Linux already implements TLS 1.3 through runtime providers. Extending Schannel
must not turn a requested protocol floor into best-effort negotiation or confuse
compiled adapter features with runtime OS policy. Provider-specific validation
currently makes malformed ranges produce different errors depending on identity
and option processing order.

## Decision

Keep TLS 1.2 as the default minimum. Client and server minimum versions must be
TLS 1.2 or TLS 1.3. Maximum versions may additionally be Unknown, meaning no
caller-specified ceiling above the provider's implemented and permitted versions.
An explicit maximum below the minimum is rejected by the common connection
preflight before entering provider setup. Invalid ranges leave an idle connection
idle and produce no handshake output. The new common range error is appended to
the error enum; existing numeric error identities remain unchanged.

The backend-selection minimum is a required implemented protocol floor, not an
implicit connection minimum. Callers specify a TLS-1.3-only connection with
minimumVersion and maximumVersion both TLS13. Each accepted connection must honor
its supplied bounds. Unsupported provider options may fail explicitly; no
fallback may weaken a minimum or replace explicit provider selection. A valid
range does not promise that its provider, OS policy, credentials or peer can
complete a handshake.

Maintain three distinct observations:

1. capabilitiesOf() and canSatisfy() describe the adapter features compiled for
   the target, without loading libraries or probing OS policy.
2. Successful backend initialization and getCapabilities() describe the selected
   runtime provider and required available symbols. This does not guarantee that
   every system policy permits a handshake.
3. Established connection metadata reports the actual negotiated version/cipher
   and available ALPN result. Unknown metadata before negotiation is not evidence
   of TLS 1.2 or TLS 1.3 support.

Schannel TLS 1.3 capability is not enabled by this ADR or by an SDK constant. It
requires modern credentials, correct protocol masks, post-handshake continuation
and native runtime evidence. Secure Transport remains a TLS 1.2 provider; the
private Network.framework prototype is not promoted into the byte-pump API.
Authentication capability redesign, new trust modes and resumption APIs are not
prerequisites of this version-policy work.

## Confirmation

Test common invalid minimum, invalid maximum and inverted range rejection in
both roles before supplying identities. Verify unchanged idle state and empty
encrypted output. Test explicit unsupported version/provider selection without
fallback. Retain existing forced Linux TLS 1.2/1.3 and mixed-version tests, then
extend the bounded interoperability matrix for Linux and Schannel separately.

## Related Decisions

- [TLS-0001 - Runtime provider capabilities](tls-0001-runtime-load-providers-and-report-usable-capabilities.md)
- [TLS-0003 - Authentication without silent downgrade](tls-0003-authenticate-peers-without-silent-downgrade.md)
- [TLS-0017 - Initial Draft boundary](tls-0017-bound-the-first-draft-support-contract.md)
