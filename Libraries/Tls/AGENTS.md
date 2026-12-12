# TLS Library Notes

This directory is for TLS transport primitives and runtime TLS backend loading.

## Constraints

- Keep public headers free of system TLS headers.
- Keep SC-owned code allocation-free.
- Use caller-provided buffers for SC state.
- Backend libraries and OS TLS APIs may allocate internally.
- Prefer runtime capability probing over build/link requirements.

## Initial backend strategy

- Windows: Schannel.
- Apple: Secure Transport for native TLS 1.2 clients and basic servers, with runtime-loaded OpenSSL 3 as the TLS 1.3
  and advanced-server fallback.
- Linux: GnuTLS first, then OpenSSL 3 fallback.
- Network.framework is an explicit macOS transport (TLS-0032), never a byte pump or Auto selection. Keep the independent peer suite opt-in. s2n-tls and kTLS are not supported Draft backends.

## Architecture

- `TlsBackend` owns runtime backend discovery and dynamic library handles.
- `TlsConnection` is the portable TLS pump API.
- Async stream adapters and HTTP integration should layer above the core pump.
