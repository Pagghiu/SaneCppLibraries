# TLS-0001 - Runtime-load TLS providers and report usable capabilities

Status: Accepted
Date: 2026-08-12

## Context

Sane C++ avoids requiring users to provide TLS headers and link configuration merely to compile an optional transport.
Windows and macOS provide system facilities, while Linux deployments commonly provide GnuTLS or OpenSSL shared
libraries. A library being present or an operating system theoretically supporting a feature does not prove that the SC
adapter can execute it.

## Decision

Tls runtime-loads the selected provider through a private, minimal ABI declaration. `TlsBackendCapabilities` reports
roles, versions, and features implemented by the current SC path, not probe success or provider theory. `Auto` considers
only implemented candidates that satisfy requested options. Explicit unavailable or incapable selection returns a
precise runtime error and cleans up partial state.

## Consequences

Applications compile without TLS link dependencies and can treat TLS as a deployment capability. ABI maintenance,
provider-version policy, negative loader tests, and runtime CI become ongoing release obligations. Placeholder providers
cannot be advertised early merely because their libraries can be opened.

## Confirmation

Public headers contain no provider/system TLS headers. Loader tests cover missing libraries and symbols. Capability tests
prove that `Auto` skips unimplemented roles and that explicit selection fails without partial initialization. The release
matrix names supported provider versions and sonames.

## Related

- [Tls architecture](tls-architecture.md)
- [SC-0008 - Prefer native OS APIs over third-party dependencies](../Global/sc-0008-prefer-native-os-apis-over-third-party-dependencies.md)
- [SC-0009 - Isolate platform-specific implementations behind internal code](../Global/sc-0009-isolate-platform-specific-implementations-behind-internal-code.md)
