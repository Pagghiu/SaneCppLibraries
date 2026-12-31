@page library_cryptography Cryptography

@brief 🟨 Symmetric cryptography with caller-owned buffers (unaudited)

@warning **Unaudited.** There has been no formal cryptographic or side-channel audit. MVP describes functionality
only and provides no security assurance, certification or guarantee of suitability for any application.

Suppose your application saves a private note. You want to hide the text, but you still need to read the
file's version number before opening it. What happens if someone changes the version or alters the encrypted text?

With AES-GCM you can encrypt the note and authenticate both the note and the visible version number in one call.
When you read it back, the library checks both before you use the text. The example below lets you try this by
changing one byte.

[Download SaneCppCryptography.h](https://github.com/Pagghiu/SaneCppLibraries/releases/latest/download/SaneCppCryptography.h)
for a synchronous C++ API on macOS, Windows and Linux. You supply the buffers and choose a backend.
The same calls work across providers that support the requested operation. The API and inline storage sizes
may still change at MVP.

[TOC]

# Encrypt a note and check its version

Save this program as `note.cpp` next to `SaneCppCryptography.h`. On macOS, compile it with
`clang++ -std=c++14 note.cpp -o note`. The program keeps everything in memory and generates a fresh key for
one message. In a real application you need a way to store or obtain that key again.

- The **key** is the secret you need to encrypt and reopen the note.
- The **nonce** identifies this encryption under that key. Never reuse a nonce with the same key.
- The **associated data** (AAD) is the version byte. It stays readable and must match when you reopen the note.
- The **ciphertext** holds the encrypted text. The **tag** lets the reader check the ciphertext and associated data.

```cpp
#define SANE_CPP_IMPLEMENTATION
#include "SaneCppCryptography.h"

using namespace SC;

int main()
{
    using Crypto = SC::Cryptography;
    const auto backend = Crypto::Backend::Native;

    Crypto::Features features;
    if (not Crypto::queryFeatures(backend, features) or not features.aes256Gcm)
        return 2;

    uint8_t key[32], nonce[12];
    if (not Crypto::Random::fill(key) or not Crypto::Random::fill(nonce))
        return 1;

    Crypto::Aead session(backend);
    if (not session.init(Crypto::AeadType::AES256GCM, key))
        return 1;

    uint8_t version[] = {1};
    const uint8_t note[] = {'H', 'i'};
    uint8_t ciphertext[sizeof(note)], tag[16];
    size_t written = 0;
    if (not session.seal(nonce, version, note, ciphertext, tag, written))
        return 1;

    uint8_t text[sizeof(note)];
    auto result = session.open(nonce, version, ciphertext, tag, text, written);
    if (not result)
        return result.isError(CryptographyError::AuthenticationFailed) ? 3 : 1;

    return written == sizeof(note) and text[0] == 'H' and text[1] == 'i' ? 0 : 1;
}
```

Run `./note` followed by `echo $?` to see the exit code. You should see `0` when the program recovers
both letters. Now add `version[0] = 2;` just before `session.open()`, recompile and run it again.
The ciphertext is intact, but the version no longer matches. The program exits with `3`. On authentication
failure, `open()` sets `written` to zero and clears the whole output buffer.

Exit code `2` means the program could not confirm AES-256-GCM support. To try the optional OpenSSL 3 backend,
change `Crypto::Backend::Native` to `Crypto::Backend::OpenSSL`. This changes both the query and the session.
The library never switches providers automatically. Other failures return `1`. These exit codes belong to the example.

# Choose an operation

| What do you need to do? | API | What you get |
|:-----------------------|:----|:-------------|
| Fill a key or salt buffer | `Random::fill()` | Random bytes from the operating system |
| Keep a message private and detect changes | `Aead` | AES-GCM ciphertext and a separate authentication tag |
| Authenticate a file as you read it in chunks | `Hmac` | A keyed message authentication code (MAC). The file stays readable |
| Derive keys for different purposes from a shared secret | `Hkdf` | Key bytes specific to the context you supply |
| Read or write an existing format that requires AES-CBC | `Cipher` | Legacy CBC with PKCS#7 padding. The protocol must provide authentication |

Your application owns key management, nonce allocation and the message format. The library does not provide
password hashing, signatures, public-key cryptography, certificate validation or constant-time comparison.

# Check what the backend supports

The example checks `features.aes256Gcm` because a successful query can still report an unavailable operation.
Check the flag for the exact algorithm and key size you intend to use. Check the result of each operation too.

`Aead`, `Cipher` and `Hmac` keep the backend you select at construction. Pass the backend directly to
`Hkdf::derive()`. Omitting the backend selects `Native` for all of these calls and for `queryFeatures()`.
`Random::fill()` always uses the operating system, even when your session uses OpenSSL.

Linux native GCM depends on the running kernel and falls outside the qualified MVP baseline. If either native
GCM key size is available, `maximumAeadAssociatedDataSize` is 4096 bytes on Linux. A zero value can mean that
GCM is unavailable or that the provider has no separate AAD limit below its general message size limit.
Check the GCM flags first.

# Secure random bytes

`Random::fill()` fills the complete caller-owned span or returns an error. An empty span succeeds. Use it for secret
keys and for protocol values that are required to be random; do not use predictable counters where a specification
requires an unpredictable IV.

The remaining code excerpts come from the test suite. Each `SC_TEST_EXPECT` checks that an operation succeeded
or that its result matches a known value.

\snippet Tests/Libraries/Cryptography/CryptographyTest.cpp CryptographyRandomSnippet

Random output must not be tested for “random-looking” patterns in application code. The test's non-zero assertion is
only a smoke check that the backend wrote the buffer.

# AES-GCM authenticated encryption

`Aead` binds one AES-128 or AES-256 key with `init()`, then encrypts or decrypts independent messages with `seal()` and
`open()`. Ciphertext has the same length as plaintext. This API fixes the nonce at 12 bytes and the authentication tag
at 16 bytes. Every `init()` attempt discards the previous key, including when initialization fails.

For every message encrypted under one key:

- the nonce must be unique; nonce reuse can destroy GCM's confidentiality and authentication guarantees;
- AAD is authenticated but is not encrypted, and the same AAD must be supplied to `open()`;
- the Linux AF_ALG backend accepts at most 4096 bytes of AAD because patched kernels require an AAD-sized writable
  destination, which the allocation-free adapter provides on the stack;
- `ciphertext` needs at least `plaintext.sizeInBytes()` bytes and `tag` needs exactly 16 bytes;
- `plaintext` needs at least `ciphertext.sizeInBytes()` bytes;
- exact in-place input/output is supported by the current GCM backend, but partial overlap is rejected;
- writable outputs must not overlap nonce or AAD, and the tag must not overlap any other argument;
- `bytesWritten` is zero on every failure; validation failures leave output spans unchanged;
- after a sealing backend failure, ciphertext and tag must be treated as unusable;
- authentication or backend failure in `open()` clears the entire plaintext output span, including unused capacity.

This known-answer test shows the complete operation. Zero keys and nonces are appropriate only for test vectors—real
callers must generate and manage them according to their protocol:

\snippet Tests/Libraries/Cryptography/CryptographyTest.cpp CryptographyAeadSnippet

See [NIST SP 800-38D](https://doi.org/10.6028/NIST.SP.800-38D) for GCM requirements and usage bounds.

The Apple adapter uses CommonCrypto for every AES block operation and implements counter construction, GHASH, and tag
verification privately. It supports only the fixed nonce and tag sizes above. GHASH uses fixed-iteration multiplication
without secret-indexed lookup tables, and `open()` authenticates ciphertext before decrypting it. Shared tests include
official NIST CAVP vectors plus deterministic boundary and corruption stress for both key sizes.
The vectors come from the
[NIST GCM validation corpus](https://csrc.nist.gov/Projects/Cryptographic-Algorithm-Validation-Program/CAVP-TESTING-BLOCK-CIPHER-MODES).

# Authenticate a stream with HMAC

Suppose you receive a large file and a MAC from a sender who shares a secret key with you. You can compute
the MAC while reading the file one buffer at a time. The file stays readable. Before trusting it, compare
your result with the sender's MAC using a constant-time comparison supplied by your application.

For HMAC-SHA256 or HMAC-SHA384, use the same session for all chunks of one message.

1. Call `setType()` to select and reset the hash family. Every attempt discards any active computation, even on failure.
2. Call `setKey()` to install a key and start a fresh message.
3. Call `add()` zero or more times; chunk boundaries do not affect the MAC.
4. Call `getMac()` to finalize into `MacResult`.

`getMac()` consumes the running session. Call `setKey()` again before authenticating another message. `MacResult`
contains 48 inline bytes plus the actual size; `toBytesSpan()` borrows those bytes and must not outlive the result.
Call `reset()` to abandon an active computation without producing a MAC; it clears library-owned state while preserving
the selected hash family, so a new computation still requires `setKey()`.

\snippet Tests/Libraries/Cryptography/CryptographyTest.cpp CryptographyHmacSnippet

The key in this test comes from an RFC example. Use the key size and source your protocol requires.

# Derive keys from a shared secret with HKDF

A protocol may need separate keys for sending and receiving. The `info` input identifies the purpose of each
derived key. Both peers must use the same bytes for the same purpose. Follow the protocol’s encoding for
the version, context and key role.

`Hkdf::derive()` implements RFC 5869 extract-and-expand with HMAC-SHA256 or HMAC-SHA384. Output is written directly to
the caller span and is limited to `255 * HashLen` bytes. An empty salt means the RFC-defined `HashLen` zero octets; an
empty output span succeeds.

\snippet Tests/Libraries/Cryptography/CryptographyTest.cpp CryptographyHkdfSnippet

HKDF does not turn a low-entropy password into suitable key material. See
[RFC 5869](https://www.rfc-editor.org/rfc/rfc5869) for the construction and guidance.

# Legacy AES-CBC with PKCS#7

`Cipher` exposes AES-128-CBC and AES-256-CBC solely for compatibility with protocols that already specify CBC, PKCS#7,
IV generation, and authentication. New designs should use AEAD.

For encryption, the 16-byte IV must be unpredictable and freshly generated for each message. Reusing an IV leaks
relationships between plaintext prefixes. For decryption, do not reveal padding failures differently from other
authentication or message failures; doing so can create a padding oracle.

The streaming lifecycle is:

1. Call `start()` with the algorithm, operation, key, and a 16-byte IV. Every attempt discards the previous operation,
   even on failure.
2. Call `update()` with any chunk size. Input and output must not overlap.
3. Call `finish()` exactly once to emit or validate PKCS#7 padding.

For every `update()`, an output span of `input.sizeInBytes() + 15` bytes is sufficient regardless of buffered state.
`finish()` requires 16 output bytes. An insufficient output span fails before consuming input, so the same call can be
retried with more storage. Successful `finish()`, invalid ciphertext length, invalid padding, or a native processing
failure consumes the session; call `start()` before reuse.

Call `reset()` to abandon an operation before `finish()`. It is idempotent and releases native resources plus buffered
key, IV, block, and padding state owned by the library.

\snippet Tests/Libraries/Cryptography/CryptographyTest.cpp CryptographyCbcSnippet

Again, the zero values in this snippet are a known-answer vector, not acceptable production key or IV generation.

# Use CBC or HMAC with Async Streams

[Async Streams](@ref library_async_streams) provides header-only `AsyncCipherTransformStreamT` and
`AsyncHmacWritableStreamT` adapters. They are templates specifically so Cryptography remains synchronous and neither
library acquires a hard dependency on the other. Include both headers only in the application translation unit that
builds the pipeline.

The cipher adapter inherits all CBC warnings above. The HMAC adapter is a sink rather than a pass-through transform;
use pipeline fan-out when the same bytes must also reach a file, socket, or another destination. The Async Streams
documentation shows complete setup and buffer requirements.

There is no AES-GCM stream adapter. The one-shot `Aead` interface deliberately keeps authenticated messages explicit;
streaming it safely requires a separately specified record protocol that withholds plaintext until its tag verifies.

# Storage, allocation, and secret lifetime

All public objects hold provider state in fixed inline opaque storage. Public operations borrow input spans only for the
duration of the call and write to caller-owned output spans. The library performs no C++ heap allocation and has no STL,
exception, or RTTI dependency. The Linux AF_ALG backend uses fixed Sane storage and kernel resources and does not require
or load OpenSSL.

Selecting `Backend::OpenSSL` changes that end-to-end allocation contract. OpenSSL allocates provider, algorithm,
cipher/MAC context, process, and thread state internally; Cryptography cannot redirect or prevent those allocations.
Capability queries, session initialization, and provider operations can therefore allocate inside OpenSSL even though
Sane C++ continues to use fixed inline storage and caller-owned output buffers.

`Aead`, `Cipher`, and `Hmac` are non-copyable and non-movable because each owns live native state. Keep an active object
on one thread unless the caller provides external synchronization. Destruction releases native handles. Fixed native
key-object buffers, CBC pending blocks, HMAC contexts, and HKDF intermediate key material are cleared when their session
ends; copies held by the operating system remain governed by that platform API.

The library does not lock caller key buffers into RAM, prevent callers from copying secrets, or guarantee that every
compiler, kernel, crash dump, swap configuration, or debugger removes all historical copies. Applications with stronger
key-erasure requirements need platform-specific memory and process controls in addition to this API.

# What each backend provides

The native backend uses the operating system for random bytes and cryptographic operations. Sane manages
the session lifecycle and buffer checks, handles CBC padding and implements HKDF over the selected HMAC.
On macOS, Sane also implements the GCM construction over CommonCrypto AES. The audit warning applies to
the entire library, including this integration code.

| Platform | OS random | Native AES-CBC and AES-GCM | Native HMAC and HKDF |
|:---------|:----------|:---------------------------|:---------------------|
| macOS 13+ | CommonCrypto | CommonCrypto AES with Sane GCM | CommonCrypto HMAC |
| Windows 10+ | CNG | CNG | CNG HMAC |
| Linux | `getrandom()` | AF_ALG `cbc(aes)` and `gcm(aes)` when available | AF_ALG `hmac(sha256)` and `hmac(sha384)` when available |
| NetBSD, FreeBSD and OpenBSD (experimental) | `getentropy()` | Unavailable | Unavailable |

Both AES modes support 128-bit and 256-bit keys. HMAC and HKDF support SHA-256 and SHA-384.
On every platform in the table you can explicitly select OpenSSL 3 for these operations if it reports support.
OpenSSL can allocate memory even during a feature query.

## Linux kernel support

Linux capability reporting probes the running kernel. A Linux build can therefore compile successfully while a
particular primitive reports unavailable at runtime. AES-GCM additionally requires the kernel's AF_ALG AEAD interface
(commonly the `algif_aead` module) to be loaded or available for automatic module loading. Unsupported platforms compile
stubs that return errors and report all features as unavailable.

Use `algif_aead` only on a security-updated kernel. The interface was affected by
[CVE-2026-31431](https://ubuntu.com/security/CVE-2026-31431), and some distributions disable its module on affected
kernels. `queryFeatures()` can detect whether the interface is usable, but it cannot prove that a vendor kernel contains
all relevant security fixes.

## Finding OpenSSL at runtime

The optional OpenSSL backend loads only an OpenSSL 3 `libcrypto` ABI, requires no OpenSSL headers or link-time
`libcrypto` dependency, and probes actual provider algorithm initialization. Linux probes `libcrypto.so.3`. NetBSD and
FreeBSD try the base system's `/usr/lib/libcrypto.so` first, then `libcrypto.so.3`. OpenBSD tries `libcrypto.so.3`, the
OpenSSL 3.5 port's private library directory, and then the normal `libcrypto.so` search. macOS first
uses the dynamic loader's search paths for `libcrypto.3.dylib`, then checks the conventional Homebrew and MacPorts
locations. Windows probes the architecture-specific OpenSSL 3 DLL name and `libcrypto-3.dll` through the safe default
DLL directories. It does not search the process working directory.

The backend uses the process default OpenSSL library context without loading providers or changing policy. Missing
libraries, incomplete symbols, configuration/FIPS policy, or unavailable algorithms are reflected in that backend's
feature result and do not affect the native backend.

# Error handling

Check each `ResultCryptography` before using output. A successful `queryFeatures()` can report unavailable
algorithms. Check the individual flags as well. A later operation can still fail.

Use `result.isError(CryptographyError::OutputCapacityExceeded)` to distinguish a short buffer from other
failures. Inspect `detail` and `contextKind` on the original result for the operation and any available size or
provider diagnostics. Conversion to `Result` preserves the error identity and drops that extra information.
Keep diagnostics local and discard failed output.

# Coverage and follow-up

The tests use shared known answers and compare native and OpenSSL GCM when both support both key sizes.
The Async Streams tests exercise CBC and HMAC with real sessions. These checks do not establish production use.
NetBSD, FreeBSD, OpenBSD and Fil-C remain experimental. Further qualification needs native Linux GCM coverage
on a supported kernel, continued provider testing and feedback from applications using the API.

# Dependencies
- Dependencies: *(none)*
- All dependencies: *(none)*

![Dependency Graph](Cryptography.svg)

# Blog

Development notes and design changes are recorded in the project updates:

- [August 2026 Update](https://pagghiu.github.io/site/blog/2026-08-31-SaneCppLibrariesUpdate.html)
- [September 2026 Update](https://pagghiu.github.io/site/blog/2026-09-30-SaneCppLibrariesUpdate.html)
- [October 2026 Update](https://pagghiu.github.io/site/blog/2026-10-31-SaneCppLibrariesUpdate.html)
- [November 2026 Update](https://pagghiu.github.io/site/blog/2026-11-30-SaneCppLibrariesUpdate.html)
- [December 2026 Update](https://pagghiu.github.io/site/blog/2026-12-31-SaneCppLibrariesUpdate.html)

# Statistics
LOC counts exclude comments. Library counts files physically under `Libraries/Cryptography`.
Single File counts
`SaneCppCryptography.h`.
Standalone counts `SaneCppCryptographyStandalone.h` and intentionally includes dependency
payloads.

| Metric      | Header | Source | Sum   |
|-------------|--------|--------|-------|
| Library     | 1062		| 2912		| 3974	|
| Single File | 909		| 3398		| 4307	|
| Standalone  | 909		| 3398		| 4307	|
