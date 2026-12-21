# TLS-0037: Explicit application-local OpenSSL 3 on Windows

Status: accepted

Schannel uses a named signing key for servers. Applications that already deploy
OpenSSL can instead choose the existing memory BIO pump and a PEM pair. Windows
Auto stays Schannel-only; no failed load changes providers or creates a key.

Load libssl by absolute executable-relative path with DLL-directory and System32
dependency search flags. Take a reference to its loaded libcrypto dependency,
check both module paths, major version and required symbols. Support the
unsuffixed ARM64 and -x64 x86-64 OpenSSL 3 pairs, not discovery via PATH.
Bound path storage; fail on truncation. No OpenSSL import library or headers.

The application must protect the executable directory, supply matching trusted
binaries, own their updates and avoid loading competing builds into the process.
Path checks are not binary authentication. OpenSSL default CA paths are not a
promise of Windows root-store integration. Use explicit CA data for repeatability.
