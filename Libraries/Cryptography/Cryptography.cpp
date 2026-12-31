// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#include "Cryptography.h"

#include <stdint.h>
#include <string.h>

#include "../Common/CompilerMacrosType.h"
#include "../Common/CompilerMinMax.h"
#include "../Common/Deferred.h"
#include "../Common/PlacementNew.h"
#include "../Common/PlatformMacrosType.h"

#if SC_PLATFORM_LINUX
#define SC_CRYPTOGRAPHY_LINUX_AF_ALG 1
#else
#define SC_CRYPTOGRAPHY_LINUX_AF_ALG 0
#endif

#if SC_PLATFORM_APPLE || SC_PLATFORM_WINDOWS || SC_PLATFORM_LINUX || SC_PLATFORM_NETBSD || SC_PLATFORM_FREEBSD ||      \
    SC_PLATFORM_OPENBSD
#define SC_CRYPTOGRAPHY_OPENSSL3 1
#else
#define SC_CRYPTOGRAPHY_OPENSSL3 0
#endif

#if SC_PLATFORM_APPLE || SC_PLATFORM_WINDOWS || SC_CRYPTOGRAPHY_LINUX_AF_ALG || SC_CRYPTOGRAPHY_OPENSSL3
#define SC_CRYPTOGRAPHY_SYMMETRIC_BACKEND 1
#else
#define SC_CRYPTOGRAPHY_SYMMETRIC_BACKEND 0
#endif

#if SC_PLATFORM_APPLE
#include <CommonCrypto/CommonCryptor.h>
#include <CommonCrypto/CommonDigest.h>
#include <CommonCrypto/CommonHMAC.h>
#include <CommonCrypto/CommonRandom.h>
#elif SC_PLATFORM_WINDOWS
#define WIN32_LEAN_AND_MEAN
#include <Windows.h>
#include <bcrypt.h>

// ntstatus.h defines hundreds of STATUS_* macros that clash with fallback
// constexpr definitions in other libraries, so only define what's needed.
#ifndef STATUS_AUTH_TAG_MISMATCH
#define STATUS_AUTH_TAG_MISMATCH 0xC000A002
#endif

#if SC_COMPILER_MSVC || SC_COMPILER_CLANG_CL
#pragma comment(lib, "bcrypt.lib")
#endif
#elif SC_PLATFORM_LINUX
#include <errno.h>
#include <sys/random.h>
#if SC_CRYPTOGRAPHY_LINUX_AF_ALG
#include <linux/if_alg.h>
#include <sys/socket.h>
#include <unistd.h>
#endif
#elif SC_PLATFORM_NETBSD || SC_PLATFORM_FREEBSD || SC_PLATFORM_OPENBSD
#include <errno.h>
#include <unistd.h>
#endif

#if SC_CRYPTOGRAPHY_OPENSSL3
#include "Internal/OpenSSL3Backend.h"
#if SC_PLATFORM_APPLE
#include "Internal/OpenSSL3LoaderApple.h"
#elif SC_PLATFORM_WINDOWS
#include "Internal/OpenSSL3LoaderWindows.h"
#else
#include "Internal/OpenSSL3LoaderPosix.h"
#endif
#endif

namespace SC
{
namespace
{

static constexpr size_t AESBlockSize = 16;
#if SC_CRYPTOGRAPHY_SYMMETRIC_BACKEND
static constexpr size_t GCMNonceSize = 12;
static constexpr size_t GCMTagSize   = 16;
#endif

static size_t digestSize(Cryptography::HashType type)
{
    switch (type)
    {
    case Cryptography::HashType::SHA256: return 32;
    case Cryptography::HashType::SHA384: return 48;
    }
    return 0;
}

static bool isValid(Cryptography::HashType type) { return digestSize(type) != 0; }

static bool isValid(Cryptography::AeadType type)
{
    switch (type)
    {
    case Cryptography::AeadType::AES128GCM:
    case Cryptography::AeadType::AES256GCM: return true;
    }
    return false;
}

static bool isValid(Cryptography::CipherType type)
{
    switch (type)
    {
    case Cryptography::CipherType::AES128CBCPKCS7:
    case Cryptography::CipherType::AES256CBCPKCS7: return true;
    }
    return false;
}

static bool isValid(Cryptography::Cipher::Operation operation)
{
    switch (operation)
    {
    case Cryptography::Cipher::Operation::Encrypt:
    case Cryptography::Cipher::Operation::Decrypt: return true;
    }
    return false;
}

#if SC_CRYPTOGRAPHY_SYMMETRIC_BACKEND
static ResultCryptography withRequiredBytes(CryptographyError error, CryptographyErrorDetail detail, size_t bytes)
{
    if (bytes <= static_cast<size_t>(0xffffffffu))
        return ResultCryptography::withRequiredBytes(error, detail, static_cast<uint32_t>(bytes));
    return {error, detail};
}
#endif

static ResultCryptography withMaximumBytes(CryptographyError error, CryptographyErrorDetail detail, size_t bytes)
{
    if (bytes <= static_cast<size_t>(0xffffffffu))
        return ResultCryptography::withMaximumBytes(error, detail, static_cast<uint32_t>(bytes));
    return {error, detail};
}

#if SC_CRYPTOGRAPHY_SYMMETRIC_BACKEND || SC_PLATFORM_LINUX
static ResultCryptography withActualBytes(CryptographyError error, CryptographyErrorDetail detail, size_t bytes)
{
    if (bytes <= static_cast<size_t>(0xffffffffu))
        return ResultCryptography::withActualBytes(error, detail, static_cast<uint32_t>(bytes));
    return {error, detail};
}
#endif

static size_t keySize(Cryptography::AeadType type)
{
    switch (type)
    {
    case Cryptography::AeadType::AES128GCM: return 16;
    case Cryptography::AeadType::AES256GCM: return 32;
    }
    return 0;
}

static size_t keySize(Cryptography::CipherType type)
{
    switch (type)
    {
    case Cryptography::CipherType::AES128CBCPKCS7: return 16;
    case Cryptography::CipherType::AES256CBCPKCS7: return 32;
    }
    return 0;
}

static ResultCryptography validateKeySize(size_t actual, size_t expected, CryptographyErrorDetail detail)
{
    if (actual != expected)
        return ResultCryptography::withExpectedBytes(CryptographyError::InvalidKeySize, detail,
                                                     static_cast<uint32_t>(expected));
    return ResultCryptography(true);
}

#if SC_CRYPTOGRAPHY_SYMMETRIC_BACKEND
static bool spansExactlyOverlap(Span<const uint8_t> input, Span<uint8_t> output)
{
    return input.data() == output.data() and input.sizeInBytes() == output.sizeInBytes();
}

static bool spansOverlap(Span<const uint8_t> input, Span<uint8_t> output)
{
    if (input.empty() or output.empty())
        return false;

    auto inputBegin  = reinterpret_cast<uintptr_t>(input.data());
    auto inputEnd    = inputBegin + input.sizeInBytes();
    auto outputBegin = reinterpret_cast<uintptr_t>(output.data());
    auto outputEnd   = outputBegin + output.sizeInBytes();
    return inputBegin < outputEnd and outputBegin < inputEnd;
}

static ResultCryptography validateOutputNoPartialOverlap(Span<const uint8_t> input, Span<uint8_t> output,
                                                         CryptographyErrorDetail detail)
{
    if (spansOverlap(input, output) and not spansExactlyOverlap(input, output))
        return {CryptographyError::BufferOverlap, detail};
    return ResultCryptography(true);
}

static ResultCryptography validateOutputNoOverlap(Span<const uint8_t> input, Span<uint8_t> output,
                                                  CryptographyErrorDetail detail)
{
    if (spansOverlap(input, output))
        return {CryptographyError::BufferOverlap, detail};
    return ResultCryptography(true);
}

#endif

static void secureClear(Span<uint8_t> bytes)
{
    volatile uint8_t* current = bytes.data();
    for (size_t idx = 0; idx < bytes.sizeInBytes(); ++idx)
        current[idx] = 0;
}

#if SC_CRYPTOGRAPHY_SYMMETRIC_BACKEND
} // namespace

struct CipherStreamState
{
    Cryptography::Cipher::Operation operation = Cryptography::Cipher::Operation::Encrypt;

    uint8_t pending[16] = {0};
    size_t  pendingSize = 0;

    void reset()
    {
        secureClear(pending);
        pendingSize = 0;
    }
};

namespace
{
static size_t cipherEncryptUpdateSize(const CipherStreamState& state, size_t inputSize)
{
    return (state.pendingSize + inputSize) / AESBlockSize * AESBlockSize;
}

static size_t cipherDecryptUpdateSize(const CipherStreamState& state, size_t inputSize)
{
    const size_t totalSize = state.pendingSize + inputSize;
    return totalSize > AESBlockSize ? (totalSize - 1) / AESBlockSize * AESBlockSize : 0;
}

template <typename Backend>
static ResultCryptography cipherUpdateEncrypt(Backend& backend, Span<const uint8_t> input, Span<uint8_t> output,
                                              size_t& bytesWritten)
{
    CipherStreamState& state        = backend.stream;
    size_t             inputOffset  = 0;
    size_t             outputOffset = 0;

    if (state.pendingSize > 0)
    {
        const size_t toCopy = min(AESBlockSize - state.pendingSize, input.sizeInBytes());
        memcpy(state.pending + state.pendingSize, input.data(), toCopy);
        state.pendingSize += toCopy;
        inputOffset += toCopy;

        if (state.pendingSize == AESBlockSize)
        {
            size_t produced = 0;
            SC_TRY(backend.processBlocks(state.pending, output, produced));
            outputOffset += produced;
            state.pendingSize = 0;
        }
    }

    const size_t remaining = input.sizeInBytes() - inputOffset;
    const size_t fullBytes = remaining / AESBlockSize * AESBlockSize;
    if (fullBytes > 0)
    {
        size_t produced = 0;
        SC_TRY(backend.processBlocks(Span<const uint8_t>(input.data() + inputOffset, fullBytes),
                                     Span<uint8_t>(output.data() + outputOffset, output.sizeInBytes() - outputOffset),
                                     produced));
        inputOffset += fullBytes;
        outputOffset += produced;
    }

    const size_t tailSize = input.sizeInBytes() - inputOffset;
    if (tailSize > 0)
    {
        memcpy(state.pending, input.data() + inputOffset, tailSize);
        state.pendingSize = tailSize;
    }

    bytesWritten = outputOffset;
    return ResultCryptography(true);
}

template <typename Backend>
static ResultCryptography cipherUpdateDecrypt(Backend& backend, Span<const uint8_t> input, Span<uint8_t> output,
                                              size_t& bytesWritten)
{
    CipherStreamState& state        = backend.stream;
    size_t             inputOffset  = 0;
    size_t             outputOffset = 0;

    if (state.pendingSize > 0)
    {
        const size_t toCopy = min(AESBlockSize - state.pendingSize, input.sizeInBytes());
        memcpy(state.pending + state.pendingSize, input.data(), toCopy);
        state.pendingSize += toCopy;
        inputOffset += toCopy;

        if (state.pendingSize == AESBlockSize and inputOffset < input.sizeInBytes())
        {
            size_t produced = 0;
            SC_TRY(backend.processBlocks(state.pending, output, produced));
            outputOffset += produced;
            state.pendingSize = 0;
        }
    }

    const size_t remaining = input.sizeInBytes() - inputOffset;
    const size_t fullBytes = remaining > AESBlockSize ? (remaining - 1) / AESBlockSize * AESBlockSize : 0;
    if (fullBytes > 0)
    {
        size_t produced = 0;
        SC_TRY(backend.processBlocks(Span<const uint8_t>(input.data() + inputOffset, fullBytes),
                                     Span<uint8_t>(output.data() + outputOffset, output.sizeInBytes() - outputOffset),
                                     produced));
        inputOffset += fullBytes;
        outputOffset += produced;
    }

    const size_t tailSize = input.sizeInBytes() - inputOffset;
    if (tailSize > 0)
    {
        memcpy(state.pending + state.pendingSize, input.data() + inputOffset, tailSize);
        state.pendingSize += tailSize;
    }

    bytesWritten = outputOffset;
    return ResultCryptography(true);
}

template <typename Backend>
static ResultCryptography cipherUpdate(Backend& backend, Span<const uint8_t> input, Span<uint8_t> output,
                                       size_t& bytesWritten)
{
    bytesWritten = 0;
    if (not backend.initialized)
        return {CryptographyError::SessionNotInitialized, CryptographyErrorDetail::UpdateCipher};
    SC_TRY(validateOutputNoOverlap(input, output, CryptographyErrorDetail::ValidateCipherOverlap));

    const size_t required = backend.stream.operation == Cryptography::Cipher::Operation::Encrypt
                                ? cipherEncryptUpdateSize(backend.stream, input.sizeInBytes())
                                : cipherDecryptUpdateSize(backend.stream, input.sizeInBytes());
    if (output.sizeInBytes() < required)
        return withRequiredBytes(CryptographyError::OutputCapacityExceeded,
                                 CryptographyErrorDetail::ValidateCipherOutput, required);

    ResultCryptography result = backend.stream.operation == Cryptography::Cipher::Operation::Encrypt
                                    ? cipherUpdateEncrypt(backend, input, output, bytesWritten)
                                    : cipherUpdateDecrypt(backend, input, output, bytesWritten);
    if (not result)
        backend.close();
    return result;
}

template <typename Backend>
static ResultCryptography cipherFinish(Backend& backend, Span<uint8_t> output, size_t& bytesWritten)
{
    bytesWritten = 0;
    if (not backend.initialized)
        return {CryptographyError::SessionNotInitialized, CryptographyErrorDetail::FinishCipher};

    if (backend.stream.operation == Cryptography::Cipher::Operation::Encrypt)
    {
        if (output.sizeInBytes() < AESBlockSize)
            return ResultCryptography::withRequiredBytes(CryptographyError::OutputCapacityExceeded,
                                                         CryptographyErrorDetail::ValidateCipherOutput, AESBlockSize);

        uint8_t       finalBlock[16];
        const uint8_t pad = static_cast<uint8_t>(AESBlockSize - backend.stream.pendingSize);
        memcpy(finalBlock, backend.stream.pending, backend.stream.pendingSize);
        memset(finalBlock + backend.stream.pendingSize, pad, pad);
        ResultCryptography result = backend.processBlocks(finalBlock, output, bytesWritten);
        secureClear(finalBlock);
        backend.close();
        return result;
    }

    if (backend.stream.pendingSize != AESBlockSize)
    {
        backend.close();
        return {CryptographyError::InvalidCiphertext, CryptographyErrorDetail::ValidateCipherFinalBlock};
    }
    if (output.sizeInBytes() < AESBlockSize)
        return ResultCryptography::withRequiredBytes(CryptographyError::OutputCapacityExceeded,
                                                     CryptographyErrorDetail::ValidateCipherOutput, AESBlockSize);

    uint8_t            block[16];
    size_t             produced = 0;
    ResultCryptography result   = backend.processBlocks(backend.stream.pending, block, produced);
    backend.close();
    if (not result)
    {
        secureClear(block);
        return result;
    }
    if (produced != AESBlockSize)
    {
        secureClear(block);
        return withActualBytes(CryptographyError::UnexpectedOutputSize,
                               CryptographyErrorDetail::ValidateCipherFinalBlock, produced);
    }

    const uint8_t pad               = block[AESBlockSize - 1];
    uint8_t       paddingDifference = 0;
    for (size_t idx = 0; idx < AESBlockSize; ++idx)
    {
        const uint8_t mask = static_cast<uint8_t>(-static_cast<int>(idx < pad));
        paddingDifference |= static_cast<uint8_t>((block[AESBlockSize - idx - 1] ^ pad) & mask);
    }
    const bool validPadding = pad > 0 and pad <= AESBlockSize and paddingDifference == 0;
    if (not validPadding)
    {
        secureClear(block);
        return {CryptographyError::InvalidCiphertext, CryptographyErrorDetail::ValidateCipherPadding};
    }

    bytesWritten = AESBlockSize - pad;
    memcpy(output.data(), block, bytesWritten);
    secureClear(block);
    return ResultCryptography(true);
}
#endif

#if SC_PLATFORM_WINDOWS
static constexpr size_t BcryptMaxInputSize = 0xffffffffu;
#endif

#if SC_CRYPTOGRAPHY_SYMMETRIC_BACKEND
#if SC_PLATFORM_WINDOWS
static constexpr size_t AeadMaxInputSize = BcryptMaxInputSize;
#elif SC_PLATFORM_APPLE
static constexpr size_t AeadMaxInputSize = static_cast<size_t>(0xfffffffeULL) * AESBlockSize;
#else
static constexpr size_t AeadMaxInputSize = 0x7fffffffu;
#endif
#if SC_CRYPTOGRAPHY_LINUX_AF_ALG
static constexpr size_t AeadMaxAssociatedDataSize = 4096;
#endif

static ResultCryptography validateAeadArguments(Span<const uint8_t> nonce, Span<const uint8_t> aad,
                                                Span<const uint8_t> input, Span<uint8_t> output, size_t tagSize)
{
    if (nonce.sizeInBytes() != GCMNonceSize)
        return ResultCryptography::withExpectedBytes(CryptographyError::InvalidNonceSize,
                                                     CryptographyErrorDetail::ValidateAeadNonce, GCMNonceSize);
    if (tagSize != GCMTagSize)
        return ResultCryptography::withExpectedBytes(CryptographyError::InvalidTagSize,
                                                     CryptographyErrorDetail::ValidateAeadTag, GCMTagSize);
    if (aad.sizeInBytes() > AeadMaxInputSize or input.sizeInBytes() > AeadMaxInputSize or
        output.sizeInBytes() > AeadMaxInputSize)
        return withMaximumBytes(CryptographyError::SizeLimitExceeded, CryptographyErrorDetail::ValidateAeadMessageSize,
                                AeadMaxInputSize);
    if (output.sizeInBytes() < input.sizeInBytes())
        return withRequiredBytes(CryptographyError::OutputCapacityExceeded, CryptographyErrorDetail::ValidateAeadOutput,
                                 input.sizeInBytes());
    SC_TRY(validateOutputNoPartialOverlap(input, output, CryptographyErrorDetail::ValidateAeadPartialOverlap));
    return ResultCryptography(true);
}

static ResultCryptography validateAeadSealArguments(Span<const uint8_t> nonce, Span<const uint8_t> aad,
                                                    Span<const uint8_t> plaintext, Span<uint8_t> ciphertext,
                                                    Span<uint8_t> tag)
{
    SC_TRY(validateAeadArguments(nonce, aad, plaintext, ciphertext, tag.sizeInBytes()));
    if (spansOverlap(nonce, ciphertext) or spansOverlap(aad, ciphertext))
        return {CryptographyError::BufferOverlap, CryptographyErrorDetail::ValidateAeadSealCiphertextOverlap};
    if (spansOverlap(nonce, tag) or spansOverlap(aad, tag) or spansOverlap(plaintext, tag) or
        spansOverlap(Span<const uint8_t>(ciphertext.data(), ciphertext.sizeInBytes()), tag))
        return {CryptographyError::BufferOverlap, CryptographyErrorDetail::ValidateAeadSealTagOverlap};
    return ResultCryptography(true);
}

static ResultCryptography validateAeadOpenArguments(Span<const uint8_t> nonce, Span<const uint8_t> aad,
                                                    Span<const uint8_t> ciphertext, Span<const uint8_t> tag,
                                                    Span<uint8_t> plaintext)
{
    SC_TRY(validateAeadArguments(nonce, aad, ciphertext, plaintext, tag.sizeInBytes()));
    if (spansOverlap(nonce, plaintext) or spansOverlap(aad, plaintext) or spansOverlap(tag, plaintext))
        return {CryptographyError::BufferOverlap, CryptographyErrorDetail::ValidateAeadOpenPlaintextOverlap};
    return ResultCryptography(true);
}
#endif

#if SC_PLATFORM_APPLE
static void storeBigEndian64(uint8_t* destination, uint64_t value)
{
    for (size_t idx = 0; idx < sizeof(value); ++idx)
    {
        destination[sizeof(value) - idx - 1] = static_cast<uint8_t>(value);
        value >>= 8;
    }
}

static void gcmMultiply(const uint8_t left[AESBlockSize], const uint8_t right[AESBlockSize],
                        uint8_t result[AESBlockSize])
{
    uint8_t product[AESBlockSize] = {0};
    uint8_t value[AESBlockSize];
    memcpy(value, right, sizeof(value));

    for (size_t bitIndex = 0; bitIndex < AESBlockSize * 8; ++bitIndex)
    {
        const uint8_t bit  = static_cast<uint8_t>((left[bitIndex / 8] >> (7 - bitIndex % 8)) & 1);
        const uint8_t mask = static_cast<uint8_t>(0u - bit);
        for (size_t byteIndex = 0; byteIndex < AESBlockSize; ++byteIndex)
            product[byteIndex] ^= static_cast<uint8_t>(value[byteIndex] & mask);

        const uint8_t reductionMask = static_cast<uint8_t>(0u - (value[AESBlockSize - 1] & 1));
        for (size_t byteIndex = AESBlockSize - 1; byteIndex > 0; --byteIndex)
        {
            value[byteIndex] =
                static_cast<uint8_t>((value[byteIndex] >> 1) | static_cast<uint8_t>(value[byteIndex - 1] << 7));
        }
        value[0] = static_cast<uint8_t>((value[0] >> 1) ^ (0xe1u & reductionMask));
    }

    memcpy(result, product, AESBlockSize);
    secureClear(product);
    secureClear(value);
}

static void gcmHashBlock(uint8_t hash[AESBlockSize], const uint8_t block[AESBlockSize],
                         const uint8_t hashSubkey[AESBlockSize])
{
    for (size_t idx = 0; idx < AESBlockSize; ++idx)
        hash[idx] ^= block[idx];
    gcmMultiply(hash, hashSubkey, hash);
}

static void gcmHashSpan(uint8_t hash[AESBlockSize], Span<const uint8_t> input, const uint8_t hashSubkey[AESBlockSize])
{
    size_t offset = 0;
    while (input.sizeInBytes() - offset >= AESBlockSize)
    {
        gcmHashBlock(hash, input.data() + offset, hashSubkey);
        offset += AESBlockSize;
    }

    const size_t remaining = input.sizeInBytes() - offset;
    if (remaining > 0)
    {
        uint8_t finalBlock[AESBlockSize] = {0};
        memcpy(finalBlock, input.data() + offset, remaining);
        gcmHashBlock(hash, finalBlock, hashSubkey);
        secureClear(finalBlock);
    }
}

static void gcmHash(const uint8_t hashSubkey[AESBlockSize], Span<const uint8_t> aad, Span<const uint8_t> ciphertext,
                    uint8_t result[AESBlockSize])
{
    memset(result, 0, AESBlockSize);
    gcmHashSpan(result, aad, hashSubkey);
    gcmHashSpan(result, ciphertext, hashSubkey);

    uint8_t lengths[AESBlockSize];
    storeBigEndian64(lengths, static_cast<uint64_t>(aad.sizeInBytes()) * 8);
    storeBigEndian64(lengths + 8, static_cast<uint64_t>(ciphertext.sizeInBytes()) * 8);
    gcmHashBlock(result, lengths, hashSubkey);
    secureClear(lengths);
}

static void gcmInitialCounter(Span<const uint8_t> nonce, uint8_t counter[AESBlockSize])
{
    memcpy(counter, nonce.data(), GCMNonceSize);
    counter[12] = 0;
    counter[13] = 0;
    counter[14] = 0;
    counter[15] = 1;
}

static void gcmIncrementCounter(uint8_t counter[AESBlockSize])
{
    for (size_t idx = AESBlockSize; idx > GCMNonceSize; --idx)
    {
        counter[idx - 1] = static_cast<uint8_t>(counter[idx - 1] + 1);
        if (counter[idx - 1] != 0)
            break;
    }
}

static bool gcmTagsEqual(Span<const uint8_t> supplied, const uint8_t expected[AESBlockSize])
{
    volatile uint8_t difference = 0;
    for (size_t idx = 0; idx < AESBlockSize; ++idx)
        difference = static_cast<uint8_t>(difference | static_cast<uint8_t>(supplied[idx] ^ expected[idx]));
    return difference == 0;
}
#endif

#if SC_PLATFORM_WINDOWS
static bool bcryptSuccess(NTSTATUS status) { return status >= 0; }

static LPCWSTR bcryptHashName(Cryptography::HashType type)
{
    switch (type)
    {
    case Cryptography::HashType::SHA256: return BCRYPT_SHA256_ALGORITHM;
    case Cryptography::HashType::SHA384: return BCRYPT_SHA384_ALGORITHM;
    }
    return BCRYPT_SHA256_ALGORITHM;
}
#endif

#if SC_CRYPTOGRAPHY_LINUX_AF_ALG
static void closeIfValid(int& fd)
{
    if (fd != -1)
    {
        ::close(fd);
        fd = -1;
    }
}

static ResultCryptography openAlgorithmSocket(const char* algorithmType, const char* algorithmName, int& mainSocket)
{
    closeIfValid(mainSocket);

    mainSocket = ::socket(AF_ALG, SOCK_SEQPACKET, 0);
    if (mainSocket == -1)
        return ResultCryptography::withPosixErrno(CryptographyError::BackendInitializationFailed,
                                                  CryptographyErrorDetail::LinuxAFAlgCreateAlgorithmSocket, errno);

    sockaddr_alg sa;
    memset(&sa, 0, sizeof(sa));
    sa.salg_family = AF_ALG;
    strncpy(reinterpret_cast<char*>(sa.salg_type), algorithmType, sizeof(sa.salg_type) - 1);
    strncpy(reinterpret_cast<char*>(sa.salg_name), algorithmName, sizeof(sa.salg_name) - 1);

    if (::bind(mainSocket, reinterpret_cast<sockaddr*>(&sa), sizeof(sa)) == -1)
    {
        const int errorNumber = errno;
        closeIfValid(mainSocket);
        return ResultCryptography::withPosixErrno(CryptographyError::BackendInitializationFailed,
                                                  CryptographyErrorDetail::LinuxAFAlgBindAlgorithmSocket, errorNumber);
    }

    return ResultCryptography(true);
}

static ResultCryptography acceptOperationSocket(int mainSocket, int& opSocket)
{
    closeIfValid(opSocket);
    opSocket = ::accept(mainSocket, nullptr, 0);
    if (opSocket == -1)
    {
        return ResultCryptography::withPosixErrno(CryptographyError::BackendInitializationFailed,
                                                  CryptographyErrorDetail::LinuxAFAlgAcceptOperationSocket, errno);
    }
    return ResultCryptography(true);
}

static bool algorithmSupported(const char* algorithmType, const char* algorithmName)
{
    int  mainSocket = -1;
    int  opSocket   = -1;
    bool supported  = static_cast<bool>(openAlgorithmSocket(algorithmType, algorithmName, mainSocket));
    if (supported)
        supported = static_cast<bool>(acceptOperationSocket(mainSocket, opSocket));
    closeIfValid(opSocket);
    closeIfValid(mainSocket);
    return supported;
}

static ResultCryptography configureKey(int mainSocket, Span<const uint8_t> key)
{
    if (key.sizeInBytes() > 0xffffffffu)
        return ResultCryptography::withMaximumBytes(CryptographyError::SizeLimitExceeded,
                                                    CryptographyErrorDetail::LinuxAFAlgSetKey, 0xffffffffu);
    if (::setsockopt(mainSocket, SOL_ALG, ALG_SET_KEY, key.data(), static_cast<unsigned int>(key.sizeInBytes())) != 0)
        return ResultCryptography::withPosixErrno(CryptographyError::BackendConfigurationFailed,
                                                  CryptographyErrorDetail::LinuxAFAlgSetKey, errno);
    return ResultCryptography(true);
}

static int setAeadAuthenticationSize(int mainSocket)
{
    // AF_ALG reads the tag size from optlen; Fil-C still requires a valid optval pointer.
    uint8_t optionValue[GCMTagSize] = {};
    return ::setsockopt(mainSocket, SOL_ALG, ALG_SET_AEAD_AUTHSIZE, optionValue, GCMTagSize);
}

static bool aeadSupported(size_t requestedKeySize)
{
    uint8_t key[32]    = {0};
    int     mainSocket = -1;
    int     opSocket   = -1;

    bool supported = requestedKeySize <= sizeof(key) and openAlgorithmSocket("aead", "gcm(aes)", mainSocket);
    if (supported and not configureKey(mainSocket, Span<const uint8_t>(key, requestedKeySize)))
        supported = false;
    if (supported)
        supported = setAeadAuthenticationSize(mainSocket) == 0;
    if (supported)
        supported = static_cast<bool>(acceptOperationSocket(mainSocket, opSocket));

    closeIfValid(opSocket);
    closeIfValid(mainSocket);
    return supported;
}

static void configureAeadMessage(msghdr& message, char* control, size_t controlSize, uint32_t operation,
                                 Span<const uint8_t> nonce, size_t associatedDataSize)
{
    memset(&message, 0, sizeof(message));
    memset(control, 0, controlSize);
    message.msg_control    = control;
    message.msg_controllen = controlSize;

    cmsghdr* cmsg    = CMSG_FIRSTHDR(&message);
    cmsg->cmsg_level = SOL_ALG;
    cmsg->cmsg_type  = ALG_SET_OP;
    cmsg->cmsg_len   = CMSG_LEN(sizeof(operation));
    memcpy(CMSG_DATA(cmsg), &operation, sizeof(operation));

    cmsg             = CMSG_NXTHDR(&message, cmsg);
    cmsg->cmsg_level = SOL_ALG;
    cmsg->cmsg_type  = ALG_SET_IV;
    cmsg->cmsg_len   = CMSG_LEN(sizeof(af_alg_iv) + GCMNonceSize);
    af_alg_iv* iv    = reinterpret_cast<af_alg_iv*>(CMSG_DATA(cmsg));
    iv->ivlen        = GCMNonceSize;
    memcpy(iv->iv, nonce.data(), GCMNonceSize);

    const uint32_t associatedLength = static_cast<uint32_t>(associatedDataSize);
    cmsg                            = CMSG_NXTHDR(&message, cmsg);
    cmsg->cmsg_level                = SOL_ALG;
    cmsg->cmsg_type                 = ALG_SET_AEAD_ASSOCLEN;
    cmsg->cmsg_len                  = CMSG_LEN(sizeof(associatedLength));
    memcpy(CMSG_DATA(cmsg), &associatedLength, sizeof(associatedLength));
}
#endif

#if SC_CRYPTOGRAPHY_OPENSSL3
using detail::OpenSSL3API;
using detail::openSSL3API;
using detail::OpenSSL3Cipher;
using detail::OpenSSL3CipherCtx;
using detail::OpenSSL3ErrorScope;
using detail::OpenSSL3Mac;
using detail::OpenSSL3MacCtx;
using detail::OpenSSL3Param;

static const char* openSSL3CipherName(Cryptography::AeadType type)
{
    switch (type)
    {
    case Cryptography::AeadType::AES128GCM: return "AES-128-GCM";
    case Cryptography::AeadType::AES256GCM: return "AES-256-GCM";
    }
    return "AES-128-GCM";
}

static const char* openSSL3CipherName(Cryptography::CipherType type)
{
    switch (type)
    {
    case Cryptography::CipherType::AES128CBCPKCS7: return "AES-128-CBC";
    case Cryptography::CipherType::AES256CBCPKCS7: return "AES-256-CBC";
    }
    return "AES-128-CBC";
}

static const char* openSSL3DigestName(Cryptography::HashType type)
{
    switch (type)
    {
    case Cryptography::HashType::SHA256: return "SHA256";
    case Cryptography::HashType::SHA384: return "SHA384";
    }
    return "SHA256";
}

static void openSSL3MacParameters(Cryptography::HashType type, OpenSSL3Param (&parameters)[2], char (&digestName)[7])
{
    const char* source = openSSL3DigestName(type);
    memcpy(digestName, source, sizeof(digestName));
    parameters[0] = OpenSSL3Param{"digest", detail::OpenSSL3Utf8String, digestName, sizeof(digestName) - 1,
                                  detail::OpenSSL3Unmodified};
    parameters[1] = OpenSSL3Param{};
}

static bool openSSL3CipherSupported(const char* name, bool disablePadding)
{
    OpenSSL3API& api = openSSL3API();
    if (not api.isValid())
        return false;

    OpenSSL3ErrorScope errors(api);
    OpenSSL3Cipher*    cipher  = api.cipherFetch(nullptr, name, nullptr);
    OpenSSL3CipherCtx* context = cipher == nullptr ? nullptr : api.cipherContextNew();
    uint8_t            key[32] = {0};
    uint8_t            iv[16]  = {0};

    bool supported = context != nullptr and api.cipherInit(context, cipher, key, iv, 1, nullptr) == 1;
    if (supported and disablePadding)
        supported = api.cipherSetPadding(context, 0) == 1;

    api.cipherContextFree(context);
    api.cipherFree(cipher);
    secureClear(key);
    secureClear(iv);
    return supported;
}

static bool openSSL3MacSupported(Cryptography::HashType type)
{
    OpenSSL3API& api = openSSL3API();
    if (not api.isValid())
        return false;

    OpenSSL3ErrorScope errors(api);
    OpenSSL3Mac*       mac     = api.macFetch(nullptr, "HMAC", nullptr);
    OpenSSL3MacCtx*    context = mac == nullptr ? nullptr : api.macContextNew(mac);
    OpenSSL3Param      parameters[2];
    char               digestName[7];
    openSSL3MacParameters(type, parameters, digestName);
    uint8_t key = 0;

    const bool supported = context != nullptr and api.macInit(context, &key, sizeof(key), parameters) == 1;
    api.macContextFree(context);
    api.macFree(mac);
    key = 0;
    return supported;
}
#endif
} // namespace
} // namespace SC

#if SC_PLATFORM_APPLE
struct SC::Cryptography::Aead::Internal
{
    static constexpr size_t CounterBatchBlocks = 16;

    Backend                     backend = Backend::Native;
    detail::OpenSSL3AeadBackend openSSL;
    CCCryptorRef                aesEncryptor             = nullptr;
    uint8_t                     hashSubkey[AESBlockSize] = {0};
    bool                        initialized              = false;

    ~Internal() { close(); }

    void close()
    {
        if (aesEncryptor != nullptr)
        {
            CCCryptorRelease(aesEncryptor);
            aesEncryptor = nullptr;
        }
        secureClear(hashSubkey);
        initialized = false;
    }

    void reset()
    {
        close();
        openSSL.reset();
    }

    void setBackend(Backend newBackend)
    {
        reset();
        backend = newBackend;
    }

    ResultCryptography encryptBlocks(Span<const uint8_t> input, Span<uint8_t> output)
    {
        size_t                written = 0;
        const CCCryptorStatus status  = CCCryptorUpdate(aesEncryptor, input.data(), input.sizeInBytes(), output.data(),
                                                        output.sizeInBytes(), &written);
        if (status != kCCSuccess)
            return ResultCryptography::withAppleCommonCryptoStatus(
                CryptographyError::BackendOperationFailed, CryptographyErrorDetail::AppleCommonCryptoAeadEncrypt,
                status);
        if (written != input.sizeInBytes())
            return withActualBytes(CryptographyError::UnexpectedOutputSize,
                                   CryptographyErrorDetail::AppleCommonCryptoAeadEncrypt, written);
        return ResultCryptography(true);
    }

    ResultCryptography init(AeadType type, Span<const uint8_t> key)
    {
        reset();
        if (backend == Backend::OpenSSL)
            return openSSL.init(type, key);

        const CCCryptorStatus status = CCCryptorCreate(kCCEncrypt, kCCAlgorithmAES, kCCOptionECBMode, key.data(),
                                                       key.sizeInBytes(), nullptr, &aesEncryptor);
        if (status != kCCSuccess)
        {
            close();
            return ResultCryptography::withAppleCommonCryptoStatus(CryptographyError::BackendInitializationFailed,
                                                                   CryptographyErrorDetail::AppleCommonCryptoAeadCreate,
                                                                   status);
        }

        uint8_t            zeroBlock[AESBlockSize] = {0};
        ResultCryptography result                  = encryptBlocks(zeroBlock, hashSubkey);
        secureClear(zeroBlock);
        if (not result)
        {
            close();
            return result;
        }
        initialized = true;
        return ResultCryptography(true);
    }

    ResultCryptography transform(Span<const uint8_t> nonce, Span<const uint8_t> input, Span<uint8_t> output)
    {
        uint8_t counter[AESBlockSize];
        uint8_t counterBlocks[CounterBatchBlocks * AESBlockSize];
        uint8_t keyStream[CounterBatchBlocks * AESBlockSize];
        gcmInitialCounter(nonce, counter);

        size_t offset = 0;
        while (offset < input.sizeInBytes())
        {
            const size_t remaining   = input.sizeInBytes() - offset;
            const size_t blockCount  = min(CounterBatchBlocks, (remaining + AESBlockSize - 1) / AESBlockSize);
            const size_t counterSize = blockCount * AESBlockSize;
            for (size_t blockIndex = 0; blockIndex < blockCount; ++blockIndex)
            {
                gcmIncrementCounter(counter);
                memcpy(counterBlocks + blockIndex * AESBlockSize, counter, AESBlockSize);
            }

            ResultCryptography result =
                encryptBlocks(Span<const uint8_t>(counterBlocks, counterSize), Span<uint8_t>(keyStream, counterSize));
            if (not result)
            {
                secureClear(counter);
                secureClear(counterBlocks);
                secureClear(keyStream);
                return result;
            }

            const size_t bytesToProcess = min(remaining, counterSize);
            for (size_t idx = 0; idx < bytesToProcess; ++idx)
                output[offset + idx] = static_cast<uint8_t>(input[offset + idx] ^ keyStream[idx]);
            offset += bytesToProcess;
        }

        secureClear(counter);
        secureClear(counterBlocks);
        secureClear(keyStream);
        return ResultCryptography(true);
    }

    ResultCryptography calculateTag(Span<const uint8_t> nonce, Span<const uint8_t> aad, Span<const uint8_t> ciphertext,
                                    uint8_t tag[AESBlockSize])
    {
        uint8_t counter[AESBlockSize];
        uint8_t encryptedCounter[AESBlockSize];
        gcmInitialCounter(nonce, counter);
        ResultCryptography result = encryptBlocks(counter, encryptedCounter);
        if (result)
        {
            gcmHash(hashSubkey, aad, ciphertext, tag);
            for (size_t idx = 0; idx < AESBlockSize; ++idx)
                tag[idx] ^= encryptedCounter[idx];
        }
        secureClear(counter);
        secureClear(encryptedCounter);
        return result;
    }

    ResultCryptography seal(Span<const uint8_t> nonce, Span<const uint8_t> aad, Span<const uint8_t> plaintext,
                            Span<uint8_t> ciphertext, Span<uint8_t> tag, size_t& bytesWritten)
    {
        if (backend == Backend::OpenSSL)
            return openSSL.seal(nonce, aad, plaintext, ciphertext, tag, bytesWritten);
        if (not initialized)
            return {CryptographyError::SessionNotInitialized, CryptographyErrorDetail::SealAead};
        SC_TRY(validateAeadSealArguments(nonce, aad, plaintext, ciphertext, tag));

        ResultCryptography result = transform(nonce, plaintext, ciphertext);
        if (result)
        {
            result =
                calculateTag(nonce, aad, Span<const uint8_t>(ciphertext.data(), plaintext.sizeInBytes()), tag.data());
        }
        if (not result)
        {
            secureClear(ciphertext);
            secureClear(tag);
            return result;
        }
        bytesWritten = plaintext.sizeInBytes();
        return ResultCryptography(true);
    }

    ResultCryptography open(Span<const uint8_t> nonce, Span<const uint8_t> aad, Span<const uint8_t> ciphertext,
                            Span<const uint8_t> tag, Span<uint8_t> plaintext, size_t& bytesWritten)
    {
        if (backend == Backend::OpenSSL)
            return openSSL.open(nonce, aad, ciphertext, tag, plaintext, bytesWritten);
        if (not initialized)
            return {CryptographyError::SessionNotInitialized, CryptographyErrorDetail::OpenAead};
        SC_TRY(validateAeadOpenArguments(nonce, aad, ciphertext, tag, plaintext));

        uint8_t            expectedTag[AESBlockSize];
        ResultCryptography result = calculateTag(nonce, aad, ciphertext, expectedTag);
        if (not result or not gcmTagsEqual(tag, expectedTag))
        {
            secureClear(expectedTag);
            secureClear(plaintext);
            return result
                       ? ResultCryptography(CryptographyError::AuthenticationFailed, CryptographyErrorDetail::OpenAead)
                       : result;
        }
        secureClear(expectedTag);

        result = transform(nonce, ciphertext, plaintext);
        if (not result)
        {
            secureClear(plaintext);
            return result;
        }
        bytesWritten = ciphertext.sizeInBytes();
        return ResultCryptography(true);
    }
};

constexpr size_t SC::Cryptography::Aead::Internal::CounterBatchBlocks;

struct SC::Cryptography::Cipher::Internal
{
    Backend                       backend = Backend::Native;
    detail::OpenSSL3CipherBackend openSSL;
    CCCryptorRef                  cryptor = nullptr;
    CipherStreamState             stream;
    bool                          initialized = false;

    ~Internal() { close(); }

    void close()
    {
        if (cryptor)
        {
            CCCryptorRelease(cryptor);
            cryptor = nullptr;
        }
        stream.reset();
        initialized = false;
    }

    void reset()
    {
        close();
        openSSL.reset();
    }

    void setBackend(Backend newBackend)
    {
        reset();
        backend = newBackend;
    }

    ResultCryptography start(CipherType type, Operation operation, Span<const uint8_t> key, Span<const uint8_t> iv)
    {
        reset();
        if (backend == Backend::OpenSSL)
            return openSSL.start(type, operation, key, iv);

        CCCryptorStatus status =
            CCCryptorCreate(operation == Operation::Encrypt ? kCCEncrypt : kCCDecrypt, kCCAlgorithmAES, 0, key.data(),
                            key.sizeInBytes(), iv.data(), &cryptor);
        if (status != kCCSuccess)
            return ResultCryptography::withAppleCommonCryptoStatus(
                CryptographyError::BackendInitializationFailed, CryptographyErrorDetail::AppleCommonCryptoCipherCreate,
                status);

        stream.operation = operation;
        initialized      = true;
        return ResultCryptography(true);
    }

    ResultCryptography processBlocks(Span<const uint8_t> input, Span<uint8_t> output, size_t& bytesWritten)
    {
        bytesWritten = 0;
        if (input.sizeInBytes() % AESBlockSize != 0)
            return {CryptographyError::InvalidBlockInputSize, CryptographyErrorDetail::ValidateCipherBlockInput};
        if (output.sizeInBytes() < input.sizeInBytes())
            return withRequiredBytes(CryptographyError::OutputCapacityExceeded,
                                     CryptographyErrorDetail::ValidateCipherOutput, input.sizeInBytes());

        CCCryptorStatus status = CCCryptorUpdate(cryptor, input.data(), input.sizeInBytes(), output.data(),
                                                 output.sizeInBytes(), &bytesWritten);
        if (status != kCCSuccess)
            return ResultCryptography::withAppleCommonCryptoStatus(
                CryptographyError::BackendOperationFailed, CryptographyErrorDetail::AppleCommonCryptoCipherUpdate,
                status);
        if (bytesWritten != input.sizeInBytes())
            return withActualBytes(CryptographyError::UnexpectedOutputSize,
                                   CryptographyErrorDetail::AppleCommonCryptoCipherUpdate, bytesWritten);
        return ResultCryptography(true);
    }

    ResultCryptography update(Span<const uint8_t> input, Span<uint8_t> output, size_t& bytesWritten)
    {
        if (backend == Backend::OpenSSL)
            return openSSL.update(input, output, bytesWritten);
        return cipherUpdate(*this, input, output, bytesWritten);
    }

    ResultCryptography finish(Span<uint8_t> output, size_t& bytesWritten)
    {
        return backend == Backend::OpenSSL ? openSSL.finish(output, bytesWritten)
                                           : cipherFinish(*this, output, bytesWritten);
    }
};

struct SC::Cryptography::Hmac::Internal
{
    Backend                     backend = Backend::Native;
    detail::OpenSSL3HmacBackend openSSL;
    HashType                    type = HashType::SHA256;
    CCHmacContext               context;
    bool                        initialized = false;

    ~Internal() { secureClear(Span<uint8_t>(reinterpret_cast<uint8_t*>(&context), sizeof(context))); }

    void reset()
    {
        openSSL.reset();
        secureClear(Span<uint8_t>(reinterpret_cast<uint8_t*>(&context), sizeof(context)));
        initialized = false;
    }

    void setBackend(Backend newBackend)
    {
        reset();
        backend = newBackend;
    }

    ResultCryptography setType(HashType newType)
    {
        if (backend == Backend::OpenSSL)
            return openSSL.setType(newType);
        secureClear(Span<uint8_t>(reinterpret_cast<uint8_t*>(&context), sizeof(context)));
        type        = newType;
        initialized = false;
        return ResultCryptography(true);
    }

    ResultCryptography setKey(Span<const uint8_t> key)
    {
        if (backend == Backend::OpenSSL)
            return openSSL.setKey(key);
        secureClear(Span<uint8_t>(reinterpret_cast<uint8_t*>(&context), sizeof(context)));
        CCHmacAlgorithm algorithm = type == HashType::SHA256 ? kCCHmacAlgSHA256 : kCCHmacAlgSHA384;
        CCHmacInit(&context, algorithm, key.data(), key.sizeInBytes());
        initialized = true;
        return ResultCryptography(true);
    }

    ResultCryptography add(Span<const uint8_t> data)
    {
        if (backend == Backend::OpenSSL)
            return openSSL.add(data);
        if (not initialized)
            return {CryptographyError::KeyNotSet, CryptographyErrorDetail::AddHmacData};
        CCHmacUpdate(&context, data.data(), data.sizeInBytes());
        return ResultCryptography(true);
    }

    ResultCryptography getMac(MacResult& result)
    {
        if (backend == Backend::OpenSSL)
            return openSSL.getMac(result);
        if (not initialized)
            return {CryptographyError::KeyNotSet, CryptographyErrorDetail::FinalizeHmac};
        result.size = digestSize(type);
        CCHmacFinal(&context, result.bytes);
        secureClear(Span<uint8_t>(reinterpret_cast<uint8_t*>(&context), sizeof(context)));
        initialized = false;
        return ResultCryptography(true);
    }
};

#elif SC_PLATFORM_WINDOWS
struct SC::Cryptography::Aead::Internal
{
    Backend                     backend = Backend::Native;
    detail::OpenSSL3AeadBackend openSSL;
    BCRYPT_ALG_HANDLE           algorithm       = nullptr;
    BCRYPT_KEY_HANDLE           key             = nullptr;
    ULONG                       keyObjectLength = 0;
    UCHAR                       keyObject[4096] = {0};
    bool                        initialized     = false;

    ~Internal() { close(); }

    void close()
    {
        if (key)
        {
            BCryptDestroyKey(key);
            key = nullptr;
        }
        if (algorithm)
        {
            BCryptCloseAlgorithmProvider(algorithm, 0);
            algorithm = nullptr;
        }
        secureClear(keyObject);
        keyObjectLength = 0;
        initialized     = false;
    }

    void reset()
    {
        close();
        openSSL.reset();
    }

    void setBackend(Backend newBackend)
    {
        reset();
        backend = newBackend;
    }

    ResultCryptography init(AeadType type, Span<const uint8_t> keyBytes)
    {
        reset();
        if (backend == Backend::OpenSSL)
            return openSSL.init(type, keyBytes);

        NTSTATUS status = BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_AES_ALGORITHM, nullptr, 0);
        if (not bcryptSuccess(status))
            return ResultCryptography::withWindowsNtStatus(CryptographyError::BackendInitializationFailed,
                                                           CryptographyErrorDetail::WindowsBCryptAeadOpenAlgorithm,
                                                           static_cast<uint32_t>(status));

        status = BCryptSetProperty(algorithm, BCRYPT_CHAINING_MODE,
                                   reinterpret_cast<PUCHAR>(const_cast<wchar_t*>(BCRYPT_CHAIN_MODE_GCM)),
                                   sizeof(BCRYPT_CHAIN_MODE_GCM), 0);
        if (not bcryptSuccess(status))
        {
            close();
            return ResultCryptography::withWindowsNtStatus(CryptographyError::BackendConfigurationFailed,
                                                           CryptographyErrorDetail::WindowsBCryptAeadSetGcmMode,
                                                           static_cast<uint32_t>(status));
        }

        ULONG bytesCopied = 0;
        status = BCryptGetProperty(algorithm, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&keyObjectLength),
                                   sizeof(keyObjectLength), &bytesCopied, 0);
        if (not bcryptSuccess(status))
        {
            close();
            return ResultCryptography::withWindowsNtStatus(CryptographyError::BackendConfigurationFailed,
                                                           CryptographyErrorDetail::WindowsBCryptAeadQueryObjectLength,
                                                           static_cast<uint32_t>(status));
        }

        if (keyObjectLength > sizeof(keyObject))
        {
            const ULONG required = keyObjectLength;
            close();
            return ResultCryptography::withRequiredBytes(CryptographyError::InternalCapacityExceeded,
                                                         CryptographyErrorDetail::WindowsBCryptAeadKeyObjectCapacity,
                                                         required);
        }

        status = BCryptGenerateSymmetricKey(algorithm, &key, keyObject, keyObjectLength,
                                            reinterpret_cast<PUCHAR>(const_cast<uint8_t*>(keyBytes.data())),
                                            static_cast<ULONG>(keyBytes.sizeInBytes()), 0);
        if (not bcryptSuccess(status))
        {
            close();
            return ResultCryptography::withWindowsNtStatus(CryptographyError::BackendInitializationFailed,
                                                           CryptographyErrorDetail::WindowsBCryptAeadGenerateKey,
                                                           static_cast<uint32_t>(status));
        }

        initialized = true;
        return ResultCryptography(true);
    }

    ResultCryptography seal(Span<const uint8_t> nonce, Span<const uint8_t> aad, Span<const uint8_t> plaintext,
                            Span<uint8_t> ciphertext, Span<uint8_t> tag, size_t& bytesWritten)
    {
        bytesWritten = 0;
        if (backend == Backend::OpenSSL)
            return openSSL.seal(nonce, aad, plaintext, ciphertext, tag, bytesWritten);
        if (not initialized)
            return {CryptographyError::SessionNotInitialized, CryptographyErrorDetail::SealAead};
        SC_TRY(validateAeadSealArguments(nonce, aad, plaintext, ciphertext, tag));

        BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO authInfo;
        BCRYPT_INIT_AUTH_MODE_INFO(authInfo);
        authInfo.pbNonce    = reinterpret_cast<PUCHAR>(const_cast<uint8_t*>(nonce.data()));
        authInfo.cbNonce    = static_cast<ULONG>(nonce.sizeInBytes());
        authInfo.pbAuthData = reinterpret_cast<PUCHAR>(const_cast<uint8_t*>(aad.data()));
        authInfo.cbAuthData = static_cast<ULONG>(aad.sizeInBytes());
        authInfo.pbTag      = reinterpret_cast<PUCHAR>(tag.data());
        authInfo.cbTag      = static_cast<ULONG>(tag.sizeInBytes());

        ULONG    written = 0;
        NTSTATUS status  = BCryptEncrypt(key, reinterpret_cast<PUCHAR>(const_cast<uint8_t*>(plaintext.data())),
                                         static_cast<ULONG>(plaintext.sizeInBytes()), &authInfo, nullptr, 0,
                                         reinterpret_cast<PUCHAR>(ciphertext.data()),
                                         static_cast<ULONG>(ciphertext.sizeInBytes()), &written, 0);
        if (not bcryptSuccess(status))
            return ResultCryptography::withWindowsNtStatus(CryptographyError::BackendOperationFailed,
                                                           CryptographyErrorDetail::WindowsBCryptAeadEncrypt,
                                                           static_cast<uint32_t>(status));

        bytesWritten = written;
        return ResultCryptography(true);
    }

    ResultCryptography open(Span<const uint8_t> nonce, Span<const uint8_t> aad, Span<const uint8_t> ciphertext,
                            Span<const uint8_t> tag, Span<uint8_t> plaintext, size_t& bytesWritten)
    {
        bytesWritten = 0;
        if (backend == Backend::OpenSSL)
            return openSSL.open(nonce, aad, ciphertext, tag, plaintext, bytesWritten);
        if (not initialized)
            return {CryptographyError::SessionNotInitialized, CryptographyErrorDetail::OpenAead};
        SC_TRY(validateAeadOpenArguments(nonce, aad, ciphertext, tag, plaintext));

        BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO authInfo;
        BCRYPT_INIT_AUTH_MODE_INFO(authInfo);
        authInfo.pbNonce    = reinterpret_cast<PUCHAR>(const_cast<uint8_t*>(nonce.data()));
        authInfo.cbNonce    = static_cast<ULONG>(nonce.sizeInBytes());
        authInfo.pbAuthData = reinterpret_cast<PUCHAR>(const_cast<uint8_t*>(aad.data()));
        authInfo.cbAuthData = static_cast<ULONG>(aad.sizeInBytes());
        authInfo.pbTag      = reinterpret_cast<PUCHAR>(const_cast<uint8_t*>(tag.data()));
        authInfo.cbTag      = static_cast<ULONG>(tag.sizeInBytes());

        ULONG    written = 0;
        NTSTATUS status  = BCryptDecrypt(key, reinterpret_cast<PUCHAR>(const_cast<uint8_t*>(ciphertext.data())),
                                         static_cast<ULONG>(ciphertext.sizeInBytes()), &authInfo, nullptr, 0,
                                         reinterpret_cast<PUCHAR>(plaintext.data()),
                                         static_cast<ULONG>(plaintext.sizeInBytes()), &written, 0);
        if (not bcryptSuccess(status))
        {
            secureClear(plaintext);
            if (status == STATUS_AUTH_TAG_MISMATCH)
                return ResultCryptography::withWindowsNtStatus(CryptographyError::AuthenticationFailed,
                                                               CryptographyErrorDetail::WindowsBCryptAeadDecrypt,
                                                               static_cast<uint32_t>(status));
            return ResultCryptography::withWindowsNtStatus(CryptographyError::BackendOperationFailed,
                                                           CryptographyErrorDetail::WindowsBCryptAeadDecrypt,
                                                           static_cast<uint32_t>(status));
        }

        bytesWritten = written;
        return ResultCryptography(true);
    }
};

struct SC::Cryptography::Cipher::Internal
{
    Backend                       backend = Backend::Native;
    detail::OpenSSL3CipherBackend openSSL;
    BCRYPT_ALG_HANDLE             algorithm       = nullptr;
    BCRYPT_KEY_HANDLE             key             = nullptr;
    ULONG                         keyObjectLength = 0;
    UCHAR                         keyObject[4096] = {0};
    uint8_t                       currentIV[16]   = {0};
    CipherStreamState             stream;
    bool                          initialized = false;

    ~Internal() { close(); }

    void close()
    {
        if (key)
        {
            BCryptDestroyKey(key);
            key = nullptr;
        }
        if (algorithm)
        {
            BCryptCloseAlgorithmProvider(algorithm, 0);
            algorithm = nullptr;
        }
        secureClear(keyObject);
        secureClear(currentIV);
        stream.reset();
        keyObjectLength = 0;
        initialized     = false;
    }

    void reset()
    {
        close();
        openSSL.reset();
    }

    void setBackend(Backend newBackend)
    {
        reset();
        backend = newBackend;
    }

    ResultCryptography start(CipherType type, Operation newOperation, Span<const uint8_t> keyBytes,
                             Span<const uint8_t> iv)
    {
        reset();
        if (backend == Backend::OpenSSL)
            return openSSL.start(type, newOperation, keyBytes, iv);

        NTSTATUS status = BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_AES_ALGORITHM, nullptr, 0);
        if (not bcryptSuccess(status))
            return ResultCryptography::withWindowsNtStatus(CryptographyError::BackendInitializationFailed,
                                                           CryptographyErrorDetail::WindowsBCryptCipherOpenAlgorithm,
                                                           static_cast<uint32_t>(status));

        status = BCryptSetProperty(algorithm, BCRYPT_CHAINING_MODE,
                                   reinterpret_cast<PUCHAR>(const_cast<wchar_t*>(BCRYPT_CHAIN_MODE_CBC)),
                                   sizeof(BCRYPT_CHAIN_MODE_CBC), 0);
        if (not bcryptSuccess(status))
        {
            close();
            return ResultCryptography::withWindowsNtStatus(CryptographyError::BackendConfigurationFailed,
                                                           CryptographyErrorDetail::WindowsBCryptCipherSetCbcMode,
                                                           static_cast<uint32_t>(status));
        }

        ULONG bytesCopied = 0;
        status = BCryptGetProperty(algorithm, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&keyObjectLength),
                                   sizeof(keyObjectLength), &bytesCopied, 0);
        if (not bcryptSuccess(status))
        {
            close();
            return ResultCryptography::withWindowsNtStatus(
                CryptographyError::BackendConfigurationFailed,
                CryptographyErrorDetail::WindowsBCryptCipherQueryObjectLength, static_cast<uint32_t>(status));
        }

        if (keyObjectLength > sizeof(keyObject))
        {
            const ULONG required = keyObjectLength;
            close();
            return ResultCryptography::withRequiredBytes(CryptographyError::InternalCapacityExceeded,
                                                         CryptographyErrorDetail::WindowsBCryptCipherKeyObjectCapacity,
                                                         required);
        }

        status = BCryptGenerateSymmetricKey(algorithm, &key, keyObject, keyObjectLength,
                                            reinterpret_cast<PUCHAR>(const_cast<uint8_t*>(keyBytes.data())),
                                            static_cast<ULONG>(keyBytes.sizeInBytes()), 0);
        if (not bcryptSuccess(status))
        {
            close();
            return ResultCryptography::withWindowsNtStatus(CryptographyError::BackendInitializationFailed,
                                                           CryptographyErrorDetail::WindowsBCryptCipherGenerateKey,
                                                           static_cast<uint32_t>(status));
        }

        memcpy(currentIV, iv.data(), sizeof(currentIV));
        stream.operation = newOperation;
        initialized      = true;
        return ResultCryptography(true);
    }

    ResultCryptography processBlocks(Span<const uint8_t> input, Span<uint8_t> output, size_t& bytesWritten)
    {
        bytesWritten = 0;
        if (input.empty())
            return ResultCryptography(true);

        if (input.sizeInBytes() % AESBlockSize != 0)
            return {CryptographyError::InvalidBlockInputSize, CryptographyErrorDetail::ValidateCipherBlockInput};
        if (input.sizeInBytes() > BcryptMaxInputSize)
            return withMaximumBytes(CryptographyError::SizeLimitExceeded,
                                    CryptographyErrorDetail::ValidateCipherBlockInput, BcryptMaxInputSize);
        if (output.sizeInBytes() < input.sizeInBytes())
            return withRequiredBytes(CryptographyError::OutputCapacityExceeded,
                                     CryptographyErrorDetail::ValidateCipherOutput, input.sizeInBytes());

        ULONG    written = 0;
        NTSTATUS status;
        if (stream.operation == Operation::Encrypt)
        {
            status = BCryptEncrypt(key, reinterpret_cast<PUCHAR>(const_cast<uint8_t*>(input.data())),
                                   static_cast<ULONG>(input.sizeInBytes()), nullptr, currentIV, sizeof(currentIV),
                                   reinterpret_cast<PUCHAR>(output.data()), static_cast<ULONG>(input.sizeInBytes()),
                                   &written, 0);
        }
        else
        {
            status = BCryptDecrypt(key, reinterpret_cast<PUCHAR>(const_cast<uint8_t*>(input.data())),
                                   static_cast<ULONG>(input.sizeInBytes()), nullptr, currentIV, sizeof(currentIV),
                                   reinterpret_cast<PUCHAR>(output.data()), static_cast<ULONG>(input.sizeInBytes()),
                                   &written, 0);
        }
        if (not bcryptSuccess(status))
            return ResultCryptography::withWindowsNtStatus(CryptographyError::BackendOperationFailed,
                                                           stream.operation == Operation::Encrypt
                                                               ? CryptographyErrorDetail::WindowsBCryptCipherEncrypt
                                                               : CryptographyErrorDetail::WindowsBCryptCipherDecrypt,
                                                           static_cast<uint32_t>(status));
        bytesWritten = written;

        if (input.sizeInBytes() >= AESBlockSize)
        {
            if (stream.operation == Operation::Encrypt)
                memcpy(currentIV, output.data() + bytesWritten - AESBlockSize, AESBlockSize);
            else
                memcpy(currentIV, input.data() + input.sizeInBytes() - AESBlockSize, AESBlockSize);
        }
        return ResultCryptography(true);
    }

    ResultCryptography update(Span<const uint8_t> input, Span<uint8_t> output, size_t& bytesWritten)
    {
        if (backend == Backend::OpenSSL)
            return openSSL.update(input, output, bytesWritten);
        return cipherUpdate(*this, input, output, bytesWritten);
    }

    ResultCryptography finish(Span<uint8_t> output, size_t& bytesWritten)
    {
        return backend == Backend::OpenSSL ? openSSL.finish(output, bytesWritten)
                                           : cipherFinish(*this, output, bytesWritten);
    }
};

struct SC::Cryptography::Hmac::Internal
{
    Backend                     backend = Backend::Native;
    detail::OpenSSL3HmacBackend openSSL;
    HashType                    type               = HashType::SHA256;
    BCRYPT_ALG_HANDLE           algorithm          = nullptr;
    BCRYPT_HASH_HANDLE          hash               = nullptr;
    ULONG                       objectLength       = 0;
    UCHAR                       objectBuffer[2048] = {0};
    bool                        initialized        = false;

    ~Internal() { close(); }

    void close()
    {
        if (hash)
        {
            BCryptDestroyHash(hash);
            hash = nullptr;
        }
        if (algorithm)
        {
            BCryptCloseAlgorithmProvider(algorithm, 0);
            algorithm = nullptr;
        }
        secureClear(objectBuffer);
        objectLength = 0;
        initialized  = false;
    }

    void reset()
    {
        close();
        openSSL.reset();
    }

    void setBackend(Backend newBackend)
    {
        reset();
        backend = newBackend;
    }

    ResultCryptography setType(HashType newType)
    {
        if (backend == Backend::OpenSSL)
            return openSSL.setType(newType);
        close();
        type = newType;
        return ResultCryptography(true);
    }

    ResultCryptography setKey(Span<const uint8_t> key)
    {
        if (backend == Backend::OpenSSL)
            return openSSL.setKey(key);
        close();
        if (key.sizeInBytes() > BcryptMaxInputSize)
            return withMaximumBytes(CryptographyError::SizeLimitExceeded, CryptographyErrorDetail::SetHmacKey,
                                    BcryptMaxInputSize);

        NTSTATUS status =
            BCryptOpenAlgorithmProvider(&algorithm, bcryptHashName(type), nullptr, BCRYPT_ALG_HANDLE_HMAC_FLAG);
        if (not bcryptSuccess(status))
            return ResultCryptography::withWindowsNtStatus(CryptographyError::BackendInitializationFailed,
                                                           CryptographyErrorDetail::WindowsBCryptHmacOpenAlgorithm,
                                                           static_cast<uint32_t>(status));

        ULONG bytesCopied = 0;
        status            = BCryptGetProperty(algorithm, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&objectLength),
                                              sizeof(objectLength), &bytesCopied, 0);
        if (not bcryptSuccess(status))
        {
            close();
            return ResultCryptography::withWindowsNtStatus(CryptographyError::BackendConfigurationFailed,
                                                           CryptographyErrorDetail::WindowsBCryptHmacQueryObjectLength,
                                                           static_cast<uint32_t>(status));
        }

        if (objectLength > sizeof(objectBuffer))
        {
            const ULONG required = objectLength;
            close();
            return ResultCryptography::withRequiredBytes(CryptographyError::InternalCapacityExceeded,
                                                         CryptographyErrorDetail::WindowsBCryptHmacObjectCapacity,
                                                         required);
        }

        status = BCryptCreateHash(algorithm, &hash, objectBuffer, objectLength,
                                  reinterpret_cast<PUCHAR>(const_cast<uint8_t*>(key.data())),
                                  static_cast<ULONG>(key.sizeInBytes()), 0);
        if (not bcryptSuccess(status))
        {
            close();
            return ResultCryptography::withWindowsNtStatus(CryptographyError::BackendInitializationFailed,
                                                           CryptographyErrorDetail::WindowsBCryptHmacCreate,
                                                           static_cast<uint32_t>(status));
        }

        initialized = true;
        return ResultCryptography(true);
    }

    ResultCryptography add(Span<const uint8_t> data)
    {
        if (backend == Backend::OpenSSL)
            return openSSL.add(data);
        if (not initialized)
            return {CryptographyError::KeyNotSet, CryptographyErrorDetail::AddHmacData};
        size_t offset = 0;
        while (offset < data.sizeInBytes())
        {
            const size_t chunkSize = min(BcryptMaxInputSize, data.sizeInBytes() - offset);
            NTSTATUS status = BCryptHashData(hash, reinterpret_cast<PUCHAR>(const_cast<uint8_t*>(data.data() + offset)),
                                             static_cast<ULONG>(chunkSize), 0);
            if (not bcryptSuccess(status))
                return ResultCryptography::withWindowsNtStatus(CryptographyError::BackendOperationFailed,
                                                               CryptographyErrorDetail::WindowsBCryptHmacUpdate,
                                                               static_cast<uint32_t>(status));
            offset += chunkSize;
        }
        return ResultCryptography(true);
    }

    ResultCryptography getMac(MacResult& result)
    {
        if (backend == Backend::OpenSSL)
            return openSSL.getMac(result);
        if (not initialized)
            return {CryptographyError::KeyNotSet, CryptographyErrorDetail::FinalizeHmac};
        result.size     = digestSize(type);
        NTSTATUS status = BCryptFinishHash(hash, result.bytes, static_cast<ULONG>(result.size), 0);
        close();
        if (not bcryptSuccess(status))
        {
            secureClear(result.bytes);
            result.size = 0;
            return ResultCryptography::withWindowsNtStatus(CryptographyError::BackendOperationFailed,
                                                           CryptographyErrorDetail::WindowsBCryptHmacFinalize,
                                                           static_cast<uint32_t>(status));
        }
        return ResultCryptography(true);
    }
};

#elif SC_CRYPTOGRAPHY_LINUX_AF_ALG
namespace SC
{
namespace CryptographyAFAlgDetail
{
using AeadType   = Cryptography::AeadType;
using CipherType = Cryptography::CipherType;
using HashType   = Cryptography::HashType;
using MacResult  = Cryptography::MacResult;
using Operation  = Cryptography::Cipher::Operation;

struct AFAlgAeadBackend
{
    int  mainSocket  = -1;
    int  opSocket    = -1;
    bool initialized = false;

    ~AFAlgAeadBackend() { close(); }

    void close()
    {
        closeIfValid(opSocket);
        closeIfValid(mainSocket);
        initialized = false;
    }

    void reset() { close(); }

    ResultCryptography init(AeadType, Span<const uint8_t> key)
    {
        close();
        SC_TRY(openAlgorithmSocket("aead", "gcm(aes)", mainSocket));
        auto deferClose = MakeDeferred([&] { close(); });
        SC_TRY(configureKey(mainSocket, key));
        if (setAeadAuthenticationSize(mainSocket) != 0)
            return ResultCryptography::withPosixErrno(CryptographyError::BackendConfigurationFailed,
                                                      CryptographyErrorDetail::LinuxAFAlgSetAeadAuthenticationSize,
                                                      errno);
        initialized = true;
        deferClose.disarm();
        return ResultCryptography(true);
    }

    ResultCryptography seal(Span<const uint8_t> nonce, Span<const uint8_t> aad, Span<const uint8_t> plaintext,
                            Span<uint8_t> ciphertext, Span<uint8_t> tag, size_t& bytesWritten)
    {
        bytesWritten = 0;
        if (not initialized)
            return {CryptographyError::SessionNotInitialized, CryptographyErrorDetail::SealAead};
        SC_TRY(validateAeadSealArguments(nonce, aad, plaintext, ciphertext, tag));
        if (aad.sizeInBytes() > AeadMaxAssociatedDataSize)
            return withMaximumBytes(CryptographyError::SizeLimitExceeded,
                                    CryptographyErrorDetail::ValidateAeadMessageSize, AeadMaxAssociatedDataSize);
        if (plaintext.sizeInBytes() > AeadMaxInputSize - GCMTagSize or
            aad.sizeInBytes() > AeadMaxInputSize - plaintext.sizeInBytes())
            return withMaximumBytes(CryptographyError::SizeLimitExceeded,
                                    CryptographyErrorDetail::ValidateAeadMessageSize, AeadMaxInputSize);
        SC_TRY(acceptOperationSocket(mainSocket, opSocket));
        auto deferClose = MakeDeferred([&] { closeIfValid(opSocket); });

        iovec inputIov[2];
        inputIov[0].iov_base = const_cast<uint8_t*>(aad.data());
        inputIov[0].iov_len  = aad.sizeInBytes();
        inputIov[1].iov_base = const_cast<uint8_t*>(plaintext.data());
        inputIov[1].iov_len  = plaintext.sizeInBytes();

        char   control[CMSG_SPACE(sizeof(uint32_t)) + CMSG_SPACE(sizeof(af_alg_iv) + GCMNonceSize) +
                     CMSG_SPACE(sizeof(uint32_t))];
        msghdr inputMessage;
        configureAeadMessage(inputMessage, control, sizeof(control), ALG_OP_ENCRYPT, nonce, aad.sizeInBytes());
        inputMessage.msg_iov    = inputIov;
        inputMessage.msg_iovlen = 2;

        const size_t  inputSize = aad.sizeInBytes() + plaintext.sizeInBytes();
        const ssize_t sent      = ::sendmsg(opSocket, &inputMessage, 0);
        if (sent < 0)
            return ResultCryptography::withPosixErrno(CryptographyError::BackendOperationFailed,
                                                      CryptographyErrorDetail::LinuxAFAlgAeadSealSend, errno);
        if (sent != static_cast<ssize_t>(inputSize))
            return withActualBytes(CryptographyError::UnexpectedOutputSize,
                                   CryptographyErrorDetail::LinuxAFAlgAeadSealSend, static_cast<size_t>(sent));

        uint8_t associatedDataOutput[AeadMaxAssociatedDataSize];
        iovec   outputIov[3];
        outputIov[0].iov_base = associatedDataOutput;
        outputIov[0].iov_len  = aad.sizeInBytes();
        outputIov[1].iov_base = ciphertext.data();
        outputIov[1].iov_len  = plaintext.sizeInBytes();
        outputIov[2].iov_base = tag.data();
        outputIov[2].iov_len  = tag.sizeInBytes();

        msghdr outputMessage;
        memset(&outputMessage, 0, sizeof(outputMessage));
        outputMessage.msg_iov    = outputIov;
        outputMessage.msg_iovlen = 3;

        const size_t  outputSize = aad.sizeInBytes() + plaintext.sizeInBytes() + GCMTagSize;
        const ssize_t received   = ::recvmsg(opSocket, &outputMessage, 0);
        if (received != static_cast<ssize_t>(outputSize))
        {
            const int errorNumber = errno;
            secureClear(tag);
            if (received < 0)
                return ResultCryptography::withPosixErrno(CryptographyError::BackendOperationFailed,
                                                          CryptographyErrorDetail::LinuxAFAlgAeadSealReceive,
                                                          errorNumber);
            return withActualBytes(CryptographyError::UnexpectedOutputSize,
                                   CryptographyErrorDetail::LinuxAFAlgAeadSealReceive, static_cast<size_t>(received));
        }

        bytesWritten = plaintext.sizeInBytes();
        return ResultCryptography(true);
    }

    ResultCryptography open(Span<const uint8_t> nonce, Span<const uint8_t> aad, Span<const uint8_t> ciphertext,
                            Span<const uint8_t> tag, Span<uint8_t> plaintext, size_t& bytesWritten)
    {
        bytesWritten = 0;
        if (not initialized)
            return {CryptographyError::SessionNotInitialized, CryptographyErrorDetail::OpenAead};
        SC_TRY(validateAeadOpenArguments(nonce, aad, ciphertext, tag, plaintext));
        if (aad.sizeInBytes() > AeadMaxAssociatedDataSize)
            return withMaximumBytes(CryptographyError::SizeLimitExceeded,
                                    CryptographyErrorDetail::ValidateAeadMessageSize, AeadMaxAssociatedDataSize);
        if (ciphertext.sizeInBytes() > AeadMaxInputSize - GCMTagSize or
            aad.sizeInBytes() > AeadMaxInputSize - ciphertext.sizeInBytes() - GCMTagSize)
            return withMaximumBytes(CryptographyError::SizeLimitExceeded,
                                    CryptographyErrorDetail::ValidateAeadMessageSize, AeadMaxInputSize);
        SC_TRY(acceptOperationSocket(mainSocket, opSocket));
        auto deferClose = MakeDeferred([&] { closeIfValid(opSocket); });

        iovec inputIov[3];
        inputIov[0].iov_base = const_cast<uint8_t*>(aad.data());
        inputIov[0].iov_len  = aad.sizeInBytes();
        inputIov[1].iov_base = const_cast<uint8_t*>(ciphertext.data());
        inputIov[1].iov_len  = ciphertext.sizeInBytes();
        inputIov[2].iov_base = const_cast<uint8_t*>(tag.data());
        inputIov[2].iov_len  = tag.sizeInBytes();

        char   control[CMSG_SPACE(sizeof(uint32_t)) + CMSG_SPACE(sizeof(af_alg_iv) + GCMNonceSize) +
                     CMSG_SPACE(sizeof(uint32_t))];
        msghdr inputMessage;
        configureAeadMessage(inputMessage, control, sizeof(control), ALG_OP_DECRYPT, nonce, aad.sizeInBytes());
        inputMessage.msg_iov    = inputIov;
        inputMessage.msg_iovlen = 3;

        const size_t  inputSize = aad.sizeInBytes() + ciphertext.sizeInBytes() + GCMTagSize;
        const ssize_t sent      = ::sendmsg(opSocket, &inputMessage, 0);
        if (sent != static_cast<ssize_t>(inputSize))
        {
            const int errorNumber = errno;
            secureClear(plaintext);
            if (sent < 0)
                return ResultCryptography::withPosixErrno(CryptographyError::BackendOperationFailed,
                                                          CryptographyErrorDetail::LinuxAFAlgAeadOpenSend, errorNumber);
            return withActualBytes(CryptographyError::UnexpectedOutputSize,
                                   CryptographyErrorDetail::LinuxAFAlgAeadOpenSend, static_cast<size_t>(sent));
        }

        uint8_t associatedDataOutput[AeadMaxAssociatedDataSize];
        uint8_t emptyPlaintextOutput = 0;
        iovec   outputIov[2];
        outputIov[0].iov_base = associatedDataOutput;
        outputIov[0].iov_len  = aad.sizeInBytes();
        outputIov[1].iov_base = ciphertext.sizeInBytes() == 0 ? &emptyPlaintextOutput : plaintext.data();
        // A zero-capacity recvmsg returns before AF_ALG authenticates an empty message. One scratch byte makes the
        // kernel execute the operation; valid empty plaintext still returns zero bytes and an invalid tag returns
        // EBADMSG.
        outputIov[1].iov_len = ciphertext.sizeInBytes() == 0 and aad.sizeInBytes() == 0 ? 1 : ciphertext.sizeInBytes();

        msghdr outputMessage;
        memset(&outputMessage, 0, sizeof(outputMessage));
        outputMessage.msg_iov    = outputIov;
        outputMessage.msg_iovlen = 2;

        const ssize_t received = ::recvmsg(opSocket, &outputMessage, 0);
        if (received != static_cast<ssize_t>(aad.sizeInBytes() + ciphertext.sizeInBytes()))
        {
            const int errorNumber = errno;
            secureClear(plaintext);
            if (received == -1 and errorNumber == EBADMSG)
                return ResultCryptography::withPosixErrno(CryptographyError::AuthenticationFailed,
                                                          CryptographyErrorDetail::LinuxAFAlgAeadOpenReceive,
                                                          errorNumber);
            if (received < 0)
                return ResultCryptography::withPosixErrno(CryptographyError::BackendOperationFailed,
                                                          CryptographyErrorDetail::LinuxAFAlgAeadOpenReceive,
                                                          errorNumber);
            return withActualBytes(CryptographyError::UnexpectedOutputSize,
                                   CryptographyErrorDetail::LinuxAFAlgAeadOpenReceive, static_cast<size_t>(received));
        }

        bytesWritten = ciphertext.sizeInBytes();
        return ResultCryptography(true);
    }
};

struct AFAlgCipherBackend
{
    int               mainSocket    = -1;
    int               opSocket      = -1;
    uint8_t           currentIV[16] = {0};
    CipherStreamState stream;
    bool              initialized = false;

    ~AFAlgCipherBackend() { close(); }

    void close()
    {
        closeIfValid(opSocket);
        closeIfValid(mainSocket);
        secureClear(currentIV);
        stream.reset();
        initialized = false;
    }

    void reset() { close(); }

    ResultCryptography start(CipherType, Operation newOperation, Span<const uint8_t> key, Span<const uint8_t> iv)
    {
        close();
        SC_TRY(openAlgorithmSocket("skcipher", "cbc(aes)", mainSocket));
        auto deferClose = MakeDeferred([&] { close(); });
        SC_TRY(configureKey(mainSocket, key));
        SC_TRY(acceptOperationSocket(mainSocket, opSocket));
        memcpy(currentIV, iv.data(), sizeof(currentIV));
        stream.operation = newOperation;
        initialized      = true;
        deferClose.disarm();
        return ResultCryptography(true);
    }

    ResultCryptography processBlocks(Span<const uint8_t> input, Span<uint8_t> output, size_t& bytesWritten)
    {
        bytesWritten = 0;
        if (input.empty())
            return ResultCryptography(true);

        if (input.sizeInBytes() % AESBlockSize != 0)
            return {CryptographyError::InvalidBlockInputSize, CryptographyErrorDetail::ValidateCipherBlockInput};
        if (output.sizeInBytes() < input.sizeInBytes())
            return withRequiredBytes(CryptographyError::OutputCapacityExceeded,
                                     CryptographyErrorDetail::ValidateCipherOutput, input.sizeInBytes());

        char control[CMSG_SPACE(sizeof(uint32_t)) + CMSG_SPACE(sizeof(af_alg_iv) + 16)];
        memset(control, 0, sizeof(control));

        iovec iov;
        iov.iov_base = const_cast<uint8_t*>(input.data());
        iov.iov_len  = input.sizeInBytes();

        msghdr message;
        memset(&message, 0, sizeof(message));
        message.msg_iov        = &iov;
        message.msg_iovlen     = 1;
        message.msg_control    = control;
        message.msg_controllen = sizeof(control);

        cmsghdr* cmsg    = CMSG_FIRSTHDR(&message);
        cmsg->cmsg_level = SOL_ALG;
        cmsg->cmsg_type  = ALG_SET_OP;
        cmsg->cmsg_len   = CMSG_LEN(sizeof(uint32_t));
        *reinterpret_cast<uint32_t*>(CMSG_DATA(cmsg)) =
            stream.operation == Operation::Encrypt ? ALG_OP_ENCRYPT : ALG_OP_DECRYPT;

        cmsg             = CMSG_NXTHDR(&message, cmsg);
        cmsg->cmsg_level = SOL_ALG;
        cmsg->cmsg_type  = ALG_SET_IV;
        cmsg->cmsg_len   = CMSG_LEN(sizeof(af_alg_iv) + sizeof(currentIV));
        af_alg_iv* iv    = reinterpret_cast<af_alg_iv*>(CMSG_DATA(cmsg));
        iv->ivlen        = sizeof(currentIV);
        memcpy(iv->iv, currentIV, sizeof(currentIV));

        ssize_t sent = ::sendmsg(opSocket, &message, 0);
        if (sent < 0)
            return ResultCryptography::withPosixErrno(CryptographyError::BackendOperationFailed,
                                                      CryptographyErrorDetail::LinuxAFAlgCipherSend, errno);
        if (sent != static_cast<ssize_t>(input.sizeInBytes()))
            return withActualBytes(CryptographyError::UnexpectedOutputSize,
                                   CryptographyErrorDetail::LinuxAFAlgCipherSend, static_cast<size_t>(sent));

        ssize_t received = ::recv(opSocket, output.data(), input.sizeInBytes(), 0);
        if (received < 0)
            return ResultCryptography::withPosixErrno(CryptographyError::BackendOperationFailed,
                                                      CryptographyErrorDetail::LinuxAFAlgCipherReceive, errno);
        if (received != static_cast<ssize_t>(input.sizeInBytes()))
            return withActualBytes(CryptographyError::UnexpectedOutputSize,
                                   CryptographyErrorDetail::LinuxAFAlgCipherReceive, static_cast<size_t>(received));
        bytesWritten = input.sizeInBytes();

        if (stream.operation == Operation::Encrypt)
            memcpy(currentIV, output.data() + bytesWritten - AESBlockSize, AESBlockSize);
        else
            memcpy(currentIV, input.data() + input.sizeInBytes() - AESBlockSize, AESBlockSize);
        return ResultCryptography(true);
    }

    ResultCryptography update(Span<const uint8_t> input, Span<uint8_t> output, size_t& bytesWritten)
    {
        return cipherUpdate(*this, input, output, bytesWritten);
    }

    ResultCryptography finish(Span<uint8_t> output, size_t& bytesWritten)
    {
        return cipherFinish(*this, output, bytesWritten);
    }
};

struct AFAlgHmacBackend
{
    HashType type        = HashType::SHA256;
    int      mainSocket  = -1;
    int      opSocket    = -1;
    bool     initialized = false;

    ~AFAlgHmacBackend() { close(); }

    void close()
    {
        closeIfValid(opSocket);
        closeIfValid(mainSocket);
        initialized = false;
    }

    void reset() { close(); }

    const char* algorithmName() const
    {
        switch (type)
        {
        case HashType::SHA256: return "hmac(sha256)";
        case HashType::SHA384: return "hmac(sha384)";
        }
        return "hmac(sha256)";
    }

    ResultCryptography setType(HashType newType)
    {
        close();
        type = newType;
        return ResultCryptography(true);
    }

    ResultCryptography setKey(Span<const uint8_t> key)
    {
        close();
        SC_TRY(openAlgorithmSocket("hash", algorithmName(), mainSocket));
        auto deferClose = MakeDeferred([&] { close(); });
        SC_TRY(configureKey(mainSocket, key));
        SC_TRY(acceptOperationSocket(mainSocket, opSocket));
        initialized = true;
        deferClose.disarm();
        return ResultCryptography(true);
    }

    ResultCryptography add(Span<const uint8_t> data)
    {
        if (not initialized)
            return {CryptographyError::KeyNotSet, CryptographyErrorDetail::AddHmacData};
        size_t offset = 0;
        while (offset < data.sizeInBytes())
        {
            const size_t chunkSize = min(static_cast<size_t>(0x7fffffffu), data.sizeInBytes() - offset);
            ssize_t      sent      = ::send(opSocket, data.data() + offset, chunkSize, MSG_MORE);
            if (sent < 0)
                return ResultCryptography::withPosixErrno(CryptographyError::BackendOperationFailed,
                                                          CryptographyErrorDetail::LinuxAFAlgHmacSend, errno);
            if (sent == 0)
                return ResultCryptography::withActualBytes(CryptographyError::UnexpectedOutputSize,
                                                           CryptographyErrorDetail::LinuxAFAlgHmacSend, 0);
            offset += static_cast<size_t>(sent);
        }
        return ResultCryptography(true);
    }

    ResultCryptography getMac(MacResult& result)
    {
        if (not initialized)
            return {CryptographyError::KeyNotSet, CryptographyErrorDetail::FinalizeHmac};
        result.size           = digestSize(type);
        ssize_t   received    = ::recv(opSocket, result.bytes, result.size, 0);
        const int errorNumber = received < 0 ? errno : 0;
        close();
        if (received != static_cast<ssize_t>(result.size))
        {
            secureClear(result.bytes);
            result.size = 0;
            if (received < 0)
                return ResultCryptography::withPosixErrno(CryptographyError::BackendOperationFailed,
                                                          CryptographyErrorDetail::LinuxAFAlgHmacReceive, errorNumber);
            return withActualBytes(CryptographyError::UnexpectedOutputSize,
                                   CryptographyErrorDetail::LinuxAFAlgHmacReceive, static_cast<size_t>(received));
        }
        return ResultCryptography(true);
    }
};

} // namespace CryptographyAFAlgDetail
} // namespace SC
#endif

#if SC_CRYPTOGRAPHY_OPENSSL3
namespace SC
{
namespace
{
using AeadType   = Cryptography::AeadType;
using CipherType = Cryptography::CipherType;
using HashType   = Cryptography::HashType;
using MacResult  = Cryptography::MacResult;
using Operation  = Cryptography::Cipher::Operation;

struct OpenSSL3AeadBackendImplementation
{
    OpenSSL3Cipher*    cipher  = nullptr;
    OpenSSL3CipherCtx* context = nullptr;

    uint8_t keyBytes[32] = {0};
    bool    initialized  = false;

    ~OpenSSL3AeadBackendImplementation() { close(); }

    void close()
    {
        if (context != nullptr or cipher != nullptr)
        {
            OpenSSL3API& api = openSSL3API();
            api.cipherContextFree(context);
            api.cipherFree(cipher);
        }
        context = nullptr;
        cipher  = nullptr;
        secureClear(keyBytes);
        initialized = false;
    }

    void reset() { close(); }

    ResultCryptography init(AeadType type, Span<const uint8_t> key)
    {
        close();

        OpenSSL3API& api = openSSL3API();
        if (not api.isValid())
            return {CryptographyError::BackendUnavailable, CryptographyErrorDetail::OpenSSL3RuntimeUnavailable};
        OpenSSL3ErrorScope errors(api);
        auto               deferClose = MakeDeferred([&] { close(); });

        cipher = api.cipherFetch(nullptr, openSSL3CipherName(type), nullptr);
        if (cipher == nullptr)
            return {CryptographyError::BackendInitializationFailed, CryptographyErrorDetail::OpenSSL3AeadFetchCipher};
        context = api.cipherContextNew();
        if (context == nullptr)
            return {CryptographyError::BackendInitializationFailed, CryptographyErrorDetail::OpenSSL3AeadCreateContext};

        uint8_t   nonce[GCMNonceSize] = {0};
        const int status              = api.cipherInit(context, cipher, key.data(), nonce, 1, nullptr);
        secureClear(nonce);
        if (status != 1)
            return {CryptographyError::BackendInitializationFailed, CryptographyErrorDetail::OpenSSL3AeadInitialize};

        memcpy(keyBytes, key.data(), key.sizeInBytes());
        initialized = true;
        deferClose.disarm();
        return ResultCryptography(true);
    }

    ResultCryptography addAssociatedData(OpenSSL3API& api, Span<const uint8_t> aad)
    {
        size_t offset = 0;
        while (offset < aad.sizeInBytes())
        {
            const size_t chunkSize = min(static_cast<size_t>(0x7fffffffu), aad.sizeInBytes() - offset);
            int          produced  = 0;
            if (api.cipherUpdate(context, nullptr, &produced, aad.data() + offset, static_cast<int>(chunkSize)) != 1)
                return {CryptographyError::BackendOperationFailed,
                        CryptographyErrorDetail::OpenSSL3AeadAssociatedDataUpdate};
            offset += chunkSize;
        }
        return ResultCryptography(true);
    }

    ResultCryptography transform(OpenSSL3API& api, Span<const uint8_t> input, Span<uint8_t> output,
                                 size_t& bytesWritten)
    {
        size_t inputOffset  = 0;
        size_t outputOffset = 0;
        while (inputOffset < input.sizeInBytes())
        {
            const size_t chunkSize = min(static_cast<size_t>(0x7fffffffu), input.sizeInBytes() - inputOffset);
            int          produced  = 0;
            if (api.cipherUpdate(context, output.data() + outputOffset, &produced, input.data() + inputOffset,
                                 static_cast<int>(chunkSize)) != 1)
                return {CryptographyError::BackendOperationFailed, CryptographyErrorDetail::OpenSSL3AeadPayloadUpdate};
            if (produced < 0 or static_cast<size_t>(produced) > output.sizeInBytes() - outputOffset)
                return produced < 0 ? ResultCryptography(CryptographyError::UnexpectedOutputSize,
                                                         CryptographyErrorDetail::OpenSSL3AeadPayloadUpdate)
                                    : withActualBytes(CryptographyError::UnexpectedOutputSize,
                                                      CryptographyErrorDetail::OpenSSL3AeadPayloadUpdate,
                                                      static_cast<size_t>(produced));
            inputOffset += chunkSize;
            outputOffset += static_cast<size_t>(produced);
        }
        bytesWritten = outputOffset;
        return ResultCryptography(true);
    }

    ResultCryptography seal(Span<const uint8_t> nonce, Span<const uint8_t> aad, Span<const uint8_t> plaintext,
                            Span<uint8_t> ciphertext, Span<uint8_t> tag, size_t& bytesWritten)
    {
        bytesWritten = 0;
        if (not initialized)
            return {CryptographyError::SessionNotInitialized, CryptographyErrorDetail::SealAead};
        SC_TRY(validateAeadSealArguments(nonce, aad, plaintext, ciphertext, tag));

        OpenSSL3API&       api = openSSL3API();
        OpenSSL3ErrorScope errors(api);
        ResultCryptography result = api.cipherInit(context, cipher, keyBytes, nonce.data(), 1, nullptr) == 1
                                        ? addAssociatedData(api, aad)
                                        : ResultCryptography(CryptographyError::BackendInitializationFailed,
                                                             CryptographyErrorDetail::OpenSSL3AeadInitialize);
        if (result)
            result = transform(api, plaintext, ciphertext, bytesWritten);

        uint8_t finalOutput[AESBlockSize] = {0};
        int     finalSize                 = 0;
        if (result and api.cipherFinal(context, finalOutput, &finalSize) != 1)
            result = {CryptographyError::BackendOperationFailed, CryptographyErrorDetail::OpenSSL3AeadSealFinalize};
        if (result and finalSize != 0)
            result = withActualBytes(CryptographyError::UnexpectedOutputSize,
                                     CryptographyErrorDetail::OpenSSL3AeadSealFinalize, static_cast<size_t>(finalSize));
        secureClear(finalOutput);

        OpenSSL3Param tagParameters[2];
        tagParameters[0] =
            OpenSSL3Param{"tag", detail::OpenSSL3OctetString, tag.data(), GCMTagSize, detail::OpenSSL3Unmodified};
        tagParameters[1] = OpenSSL3Param{};
        if (result and api.cipherGetParams(context, tagParameters) != 1)
            result = {CryptographyError::BackendOperationFailed,
                      CryptographyErrorDetail::OpenSSL3AeadGetAuthenticationTag};

        if (not result or bytesWritten != plaintext.sizeInBytes())
        {
            const size_t actualBytes = bytesWritten;
            bytesWritten             = 0;
            secureClear(ciphertext);
            secureClear(tag);
            return result ? withActualBytes(CryptographyError::UnexpectedOutputSize,
                                            CryptographyErrorDetail::OpenSSL3AeadPayloadUpdate, actualBytes)
                          : result;
        }
        return ResultCryptography(true);
    }

    ResultCryptography open(Span<const uint8_t> nonce, Span<const uint8_t> aad, Span<const uint8_t> ciphertext,
                            Span<const uint8_t> tag, Span<uint8_t> plaintext, size_t& bytesWritten)
    {
        bytesWritten = 0;
        if (not initialized)
            return {CryptographyError::SessionNotInitialized, CryptographyErrorDetail::OpenAead};
        SC_TRY(validateAeadOpenArguments(nonce, aad, ciphertext, tag, plaintext));

        OpenSSL3API&       api = openSSL3API();
        OpenSSL3ErrorScope errors(api);
        ResultCryptography result = api.cipherInit(context, cipher, keyBytes, nonce.data(), 0, nullptr) == 1
                                        ? addAssociatedData(api, aad)
                                        : ResultCryptography(CryptographyError::BackendInitializationFailed,
                                                             CryptographyErrorDetail::OpenSSL3AeadInitialize);
        if (result)
            result = transform(api, ciphertext, plaintext, bytesWritten);

        OpenSSL3Param tagParameters[2];
        tagParameters[0] = OpenSSL3Param{"tag", detail::OpenSSL3OctetString, const_cast<uint8_t*>(tag.data()),
                                         GCMTagSize, detail::OpenSSL3Unmodified};
        tagParameters[1] = OpenSSL3Param{};
        if (result and api.cipherSetParams(context, tagParameters) != 1)
            result = {CryptographyError::BackendOperationFailed,
                      CryptographyErrorDetail::OpenSSL3AeadSetAuthenticationTag};

        uint8_t finalOutput[AESBlockSize] = {0};
        int     finalSize                 = 0;
        if (result and api.cipherFinal(context, finalOutput, &finalSize) != 1)
            result = {CryptographyError::AuthenticationFailed, CryptographyErrorDetail::OpenSSL3AeadOpenFinalize};
        if (result and finalSize != 0)
            result = withActualBytes(CryptographyError::UnexpectedOutputSize,
                                     CryptographyErrorDetail::OpenSSL3AeadOpenFinalize, static_cast<size_t>(finalSize));
        secureClear(finalOutput);

        if (not result or bytesWritten != ciphertext.sizeInBytes())
        {
            const size_t actualBytes = bytesWritten;
            bytesWritten             = 0;
            secureClear(plaintext);
            return result ? withActualBytes(CryptographyError::UnexpectedOutputSize,
                                            CryptographyErrorDetail::OpenSSL3AeadPayloadUpdate, actualBytes)
                          : result;
        }
        return ResultCryptography(true);
    }
};

struct OpenSSL3CipherBackendImplementation
{
    OpenSSL3Cipher*    cipher  = nullptr;
    OpenSSL3CipherCtx* context = nullptr;

    CipherStreamState stream;
    bool              initialized = false;

    ~OpenSSL3CipherBackendImplementation() { close(); }

    void close()
    {
        if (context != nullptr or cipher != nullptr)
        {
            OpenSSL3API& api = openSSL3API();
            api.cipherContextFree(context);
            api.cipherFree(cipher);
        }
        context = nullptr;
        cipher  = nullptr;
        stream.reset();
        initialized = false;
    }

    void reset() { close(); }

    ResultCryptography start(CipherType type, Operation newOperation, Span<const uint8_t> key, Span<const uint8_t> iv)
    {
        close();

        OpenSSL3API& api = openSSL3API();
        if (not api.isValid())
            return {CryptographyError::BackendUnavailable, CryptographyErrorDetail::OpenSSL3RuntimeUnavailable};
        OpenSSL3ErrorScope errors(api);
        auto               deferClose = MakeDeferred([&] { close(); });

        cipher = api.cipherFetch(nullptr, openSSL3CipherName(type), nullptr);
        if (cipher == nullptr)
            return {CryptographyError::BackendInitializationFailed, CryptographyErrorDetail::OpenSSL3CipherFetch};
        context = api.cipherContextNew();
        if (context == nullptr)
            return {CryptographyError::BackendInitializationFailed,
                    CryptographyErrorDetail::OpenSSL3CipherCreateContext};
        if (api.cipherInit(context, cipher, key.data(), iv.data(), newOperation == Operation::Encrypt, nullptr) != 1)
            return {CryptographyError::BackendInitializationFailed, CryptographyErrorDetail::OpenSSL3CipherInitialize};
        if (api.cipherSetPadding(context, 0) != 1)
            return {CryptographyError::BackendConfigurationFailed, CryptographyErrorDetail::OpenSSL3CipherSetPadding};

        stream.operation = newOperation;
        initialized      = true;
        deferClose.disarm();
        return ResultCryptography(true);
    }

    ResultCryptography processBlocks(Span<const uint8_t> input, Span<uint8_t> output, size_t& bytesWritten)
    {
        bytesWritten = 0;
        if (input.empty())
            return ResultCryptography(true);

        if (input.sizeInBytes() % AESBlockSize != 0)
            return {CryptographyError::InvalidBlockInputSize, CryptographyErrorDetail::ValidateCipherBlockInput};
        if (output.sizeInBytes() < input.sizeInBytes())
            return withRequiredBytes(CryptographyError::OutputCapacityExceeded,
                                     CryptographyErrorDetail::ValidateCipherOutput, input.sizeInBytes());

        OpenSSL3API&       api = openSSL3API();
        OpenSSL3ErrorScope errors(api);
        size_t             offset = 0;
        while (offset < input.sizeInBytes())
        {
            const size_t chunkSize = min(static_cast<size_t>(0x7ffffff0u), input.sizeInBytes() - offset);
            int          produced  = 0;
            if (api.cipherUpdate(context, output.data() + offset, &produced, input.data() + offset,
                                 static_cast<int>(chunkSize)) != 1)
                return {CryptographyError::BackendOperationFailed, CryptographyErrorDetail::OpenSSL3CipherUpdate};
            if (produced != static_cast<int>(chunkSize))
                return produced < 0 ? ResultCryptography(CryptographyError::UnexpectedOutputSize,
                                                         CryptographyErrorDetail::OpenSSL3CipherUpdate)
                                    : withActualBytes(CryptographyError::UnexpectedOutputSize,
                                                      CryptographyErrorDetail::OpenSSL3CipherUpdate,
                                                      static_cast<size_t>(produced));
            offset += chunkSize;
        }
        bytesWritten = offset;
        return ResultCryptography(true);
    }

    ResultCryptography update(Span<const uint8_t> input, Span<uint8_t> output, size_t& bytesWritten)
    {
        return cipherUpdate(*this, input, output, bytesWritten);
    }

    ResultCryptography finish(Span<uint8_t> output, size_t& bytesWritten)
    {
        return cipherFinish(*this, output, bytesWritten);
    }
};

struct OpenSSL3HmacBackendImplementation
{
    OpenSSL3Mac*    mac     = nullptr;
    OpenSSL3MacCtx* context = nullptr;

    HashType type        = HashType::SHA256;
    bool     initialized = false;

    ~OpenSSL3HmacBackendImplementation() { close(); }

    void close()
    {
        if (context != nullptr or mac != nullptr)
        {
            OpenSSL3API& api = openSSL3API();
            api.macContextFree(context);
            api.macFree(mac);
        }
        context     = nullptr;
        mac         = nullptr;
        initialized = false;
    }

    void reset() { close(); }

    ResultCryptography setType(HashType newType)
    {
        close();
        type = newType;
        return ResultCryptography(true);
    }

    ResultCryptography setKey(Span<const uint8_t> key)
    {
        close();

        OpenSSL3API& api = openSSL3API();
        if (not api.isValid())
            return {CryptographyError::BackendUnavailable, CryptographyErrorDetail::OpenSSL3RuntimeUnavailable};
        OpenSSL3ErrorScope errors(api);
        auto               deferClose = MakeDeferred([&] { close(); });

        mac = api.macFetch(nullptr, "HMAC", nullptr);
        if (mac == nullptr)
            return {CryptographyError::BackendInitializationFailed, CryptographyErrorDetail::OpenSSL3HmacFetch};
        context = api.macContextNew(mac);
        if (context == nullptr)
            return {CryptographyError::BackendInitializationFailed, CryptographyErrorDetail::OpenSSL3HmacCreateContext};

        OpenSSL3Param parameters[2];
        char          digestName[7];
        openSSL3MacParameters(type, parameters, digestName);
        uint8_t        emptyKey = 0;
        const uint8_t* keyData  = key.empty() ? &emptyKey : key.data();
        if (api.macInit(context, keyData, key.sizeInBytes(), parameters) != 1)
            return {CryptographyError::BackendInitializationFailed, CryptographyErrorDetail::OpenSSL3HmacInitialize};
        emptyKey = 0;

        initialized = true;
        deferClose.disarm();
        return ResultCryptography(true);
    }

    ResultCryptography add(Span<const uint8_t> data)
    {
        if (not initialized)
            return {CryptographyError::KeyNotSet, CryptographyErrorDetail::AddHmacData};
        if (data.empty())
            return ResultCryptography(true);

        OpenSSL3API&       api = openSSL3API();
        OpenSSL3ErrorScope errors(api);
        if (api.macUpdate(context, data.data(), data.sizeInBytes()) != 1)
            return {CryptographyError::BackendOperationFailed, CryptographyErrorDetail::OpenSSL3HmacUpdate};
        return ResultCryptography(true);
    }

    ResultCryptography getMac(MacResult& result)
    {
        if (not initialized)
            return {CryptographyError::KeyNotSet, CryptographyErrorDetail::FinalizeHmac};
        OpenSSL3API&       api = openSSL3API();
        OpenSSL3ErrorScope errors(api);
        size_t             written  = 0;
        const size_t       expected = digestSize(type);
        const bool         success  = api.macFinal(context, result.bytes, &written, sizeof(result.bytes)) == 1;
        close();
        if (not success)
        {
            secureClear(result.bytes);
            result.size = 0;
            return {CryptographyError::BackendOperationFailed, CryptographyErrorDetail::OpenSSL3HmacFinalize};
        }
        if (written != expected)
        {
            secureClear(result.bytes);
            result.size = 0;
            return withActualBytes(CryptographyError::UnexpectedOutputSize,
                                   CryptographyErrorDetail::OpenSSL3HmacFinalize, written);
        }
        result.size = written;
        return ResultCryptography(true);
    }
};
} // namespace
} // namespace SC

static_assert(sizeof(SC::OpenSSL3AeadBackendImplementation) <= SC::detail::OpenSSL3AeadBackend::StorageSize,
              "OpenSSL AEAD storage is too small");
static_assert(alignof(SC::OpenSSL3AeadBackendImplementation) <= alignof(void*), "OpenSSL AEAD alignment is too small");
static_assert(sizeof(SC::OpenSSL3CipherBackendImplementation) <= SC::detail::OpenSSL3CipherBackend::StorageSize,
              "OpenSSL cipher storage is too small");
static_assert(alignof(SC::OpenSSL3CipherBackendImplementation) <= alignof(void*),
              "OpenSSL cipher alignment is too small");
static_assert(sizeof(SC::OpenSSL3HmacBackendImplementation) <= SC::detail::OpenSSL3HmacBackend::StorageSize,
              "OpenSSL HMAC storage is too small");
static_assert(alignof(SC::OpenSSL3HmacBackendImplementation) <= alignof(void*), "OpenSSL HMAC alignment is too small");

SC::detail::OpenSSL3AeadBackend::OpenSSL3AeadBackend()
{
    placementNew(*reinterpret_cast<OpenSSL3AeadBackendImplementation*>(storage));
}

SC::detail::OpenSSL3AeadBackend::~OpenSSL3AeadBackend()
{
    reinterpret_cast<OpenSSL3AeadBackendImplementation*>(storage)->~OpenSSL3AeadBackendImplementation();
}

void SC::detail::OpenSSL3AeadBackend::reset()
{
    reinterpret_cast<OpenSSL3AeadBackendImplementation*>(storage)->reset();
}

SC::ResultCryptography SC::detail::OpenSSL3AeadBackend::init(Cryptography::AeadType type, Span<const uint8_t> key)
{
    return reinterpret_cast<OpenSSL3AeadBackendImplementation*>(storage)->init(type, key);
}

SC::ResultCryptography SC::detail::OpenSSL3AeadBackend::seal(Span<const uint8_t> nonce, Span<const uint8_t> aad,
                                                             Span<const uint8_t> plaintext, Span<uint8_t> ciphertext,
                                                             Span<uint8_t> tag, size_t& bytesWritten)
{
    return reinterpret_cast<OpenSSL3AeadBackendImplementation*>(storage)->seal(nonce, aad, plaintext, ciphertext, tag,
                                                                               bytesWritten);
}

SC::ResultCryptography SC::detail::OpenSSL3AeadBackend::open(Span<const uint8_t> nonce, Span<const uint8_t> aad,
                                                             Span<const uint8_t> ciphertext, Span<const uint8_t> tag,
                                                             Span<uint8_t> plaintext, size_t& bytesWritten)
{
    return reinterpret_cast<OpenSSL3AeadBackendImplementation*>(storage)->open(nonce, aad, ciphertext, tag, plaintext,
                                                                               bytesWritten);
}

SC::detail::OpenSSL3CipherBackend::OpenSSL3CipherBackend()
{
    placementNew(*reinterpret_cast<OpenSSL3CipherBackendImplementation*>(storage));
}

SC::detail::OpenSSL3CipherBackend::~OpenSSL3CipherBackend()
{
    reinterpret_cast<OpenSSL3CipherBackendImplementation*>(storage)->~OpenSSL3CipherBackendImplementation();
}

void SC::detail::OpenSSL3CipherBackend::reset()
{
    reinterpret_cast<OpenSSL3CipherBackendImplementation*>(storage)->reset();
}

SC::ResultCryptography SC::detail::OpenSSL3CipherBackend::start(Cryptography::CipherType        type,
                                                                Cryptography::Cipher::Operation operation,
                                                                Span<const uint8_t> key, Span<const uint8_t> iv)
{
    return reinterpret_cast<OpenSSL3CipherBackendImplementation*>(storage)->start(type, operation, key, iv);
}

SC::ResultCryptography SC::detail::OpenSSL3CipherBackend::update(Span<const uint8_t> input, Span<uint8_t> output,
                                                                 size_t& bytesWritten)
{
    return reinterpret_cast<OpenSSL3CipherBackendImplementation*>(storage)->update(input, output, bytesWritten);
}

SC::ResultCryptography SC::detail::OpenSSL3CipherBackend::finish(Span<uint8_t> output, size_t& bytesWritten)
{
    return reinterpret_cast<OpenSSL3CipherBackendImplementation*>(storage)->finish(output, bytesWritten);
}

SC::detail::OpenSSL3HmacBackend::OpenSSL3HmacBackend()
{
    placementNew(*reinterpret_cast<OpenSSL3HmacBackendImplementation*>(storage));
}

SC::detail::OpenSSL3HmacBackend::~OpenSSL3HmacBackend()
{
    reinterpret_cast<OpenSSL3HmacBackendImplementation*>(storage)->~OpenSSL3HmacBackendImplementation();
}

void SC::detail::OpenSSL3HmacBackend::reset()
{
    reinterpret_cast<OpenSSL3HmacBackendImplementation*>(storage)->reset();
}

SC::ResultCryptography SC::detail::OpenSSL3HmacBackend::setType(Cryptography::HashType type)
{
    return reinterpret_cast<OpenSSL3HmacBackendImplementation*>(storage)->setType(type);
}

SC::ResultCryptography SC::detail::OpenSSL3HmacBackend::setKey(Span<const uint8_t> key)
{
    return reinterpret_cast<OpenSSL3HmacBackendImplementation*>(storage)->setKey(key);
}

SC::ResultCryptography SC::detail::OpenSSL3HmacBackend::add(Span<const uint8_t> data)
{
    return reinterpret_cast<OpenSSL3HmacBackendImplementation*>(storage)->add(data);
}

SC::ResultCryptography SC::detail::OpenSSL3HmacBackend::getMac(Cryptography::MacResult& result)
{
    return reinterpret_cast<OpenSSL3HmacBackendImplementation*>(storage)->getMac(result);
}
#endif

#if !SC_PLATFORM_APPLE && !SC_PLATFORM_WINDOWS
namespace SC
{
namespace CryptographyNativeDetail
{
#if SC_CRYPTOGRAPHY_LINUX_AF_ALG
using AeadBackend   = CryptographyAFAlgDetail::AFAlgAeadBackend;
using CipherBackend = CryptographyAFAlgDetail::AFAlgCipherBackend;
using HmacBackend   = CryptographyAFAlgDetail::AFAlgHmacBackend;
#else
using AeadType   = Cryptography::AeadType;
using CipherType = Cryptography::CipherType;
using Operation  = Cryptography::Cipher::Operation;
using HashType   = Cryptography::HashType;
using MacResult  = Cryptography::MacResult;

struct AeadBackend
{
    void reset() {}

    ResultCryptography init(AeadType, Span<const uint8_t>)
    {
        return {CryptographyError::OperationUnsupported, CryptographyErrorDetail::InitializeAead};
    }
    ResultCryptography seal(Span<const uint8_t>, Span<const uint8_t>, Span<const uint8_t>, Span<uint8_t>, Span<uint8_t>,
                            size_t&)
    {
        return {CryptographyError::SessionNotInitialized, CryptographyErrorDetail::SealAead};
    }
    ResultCryptography open(Span<const uint8_t>, Span<const uint8_t>, Span<const uint8_t>, Span<const uint8_t>,
                            Span<uint8_t>, size_t&)
    {
        return {CryptographyError::SessionNotInitialized, CryptographyErrorDetail::OpenAead};
    }
};

struct CipherBackend
{
    ResultCryptography start(CipherType, Operation, Span<const uint8_t>, Span<const uint8_t>)
    {
        return {CryptographyError::OperationUnsupported, CryptographyErrorDetail::StartCipher};
    }
    ResultCryptography update(Span<const uint8_t>, Span<uint8_t>, size_t&)
    {
        return {CryptographyError::SessionNotInitialized, CryptographyErrorDetail::UpdateCipher};
    }
    ResultCryptography finish(Span<uint8_t>, size_t&)
    {
        return {CryptographyError::SessionNotInitialized, CryptographyErrorDetail::FinishCipher};
    }
    void reset() {}
};

struct HmacBackend
{
    ResultCryptography setType(HashType)
    {
        return {CryptographyError::OperationUnsupported, CryptographyErrorDetail::SetHmacType};
    }
    ResultCryptography setKey(Span<const uint8_t>)
    {
        return {CryptographyError::OperationUnsupported, CryptographyErrorDetail::SetHmacKey};
    }
    ResultCryptography add(Span<const uint8_t>)
    {
        return {CryptographyError::OperationUnsupported, CryptographyErrorDetail::AddHmacData};
    }
    ResultCryptography getMac(MacResult&)
    {
        return {CryptographyError::OperationUnsupported, CryptographyErrorDetail::FinalizeHmac};
    }
    void reset() {}
};
#endif
} // namespace CryptographyNativeDetail
} // namespace SC

struct SC::Cryptography::Aead::Internal
{
    Backend backend = Backend::Native;
    union Storage
    {
        CryptographyNativeDetail::AeadBackend native;
#if SC_CRYPTOGRAPHY_OPENSSL3
        detail::OpenSSL3AeadBackend openSSL;
#endif
        Storage() {}
        ~Storage() {}
    } storage;

    Internal() { placementNew(storage.native); }
    ~Internal() { destructBackend(); }

    void destructBackend()
    {
#if SC_CRYPTOGRAPHY_OPENSSL3
        if (backend == Backend::OpenSSL)
        {
            storage.openSSL.~OpenSSL3AeadBackend();
            return;
        }
#endif
        dtor(storage.native);
    }

    void setBackend(Backend newBackend)
    {
        if (backend == newBackend)
            return;
#if SC_CRYPTOGRAPHY_OPENSSL3
        destructBackend();
        backend = newBackend;
        if (backend == Backend::OpenSSL)
            placementNew(storage.openSSL);
        else
            placementNew(storage.native);
#else
        storage.native.reset();
        backend = newBackend;
#endif
    }

    void reset()
    {
#if SC_CRYPTOGRAPHY_OPENSSL3
        if (backend == Backend::OpenSSL)
        {
            storage.openSSL.reset();
            return;
        }
#endif
        storage.native.reset();
    }

    ResultCryptography init(AeadType type, Span<const uint8_t> key)
    {
#if SC_CRYPTOGRAPHY_OPENSSL3
        if (backend == Backend::OpenSSL)
            return storage.openSSL.init(type, key);
#endif
        if (backend != Backend::Native)
            return {CryptographyError::OperationUnsupported, CryptographyErrorDetail::InitializeAead};
        return storage.native.init(type, key);
    }

    ResultCryptography seal(Span<const uint8_t> nonce, Span<const uint8_t> aad, Span<const uint8_t> plaintext,
                            Span<uint8_t> ciphertext, Span<uint8_t> tag, size_t& bytesWritten)
    {
#if SC_CRYPTOGRAPHY_OPENSSL3
        if (backend == Backend::OpenSSL)
            return storage.openSSL.seal(nonce, aad, plaintext, ciphertext, tag, bytesWritten);
#endif
        if (backend != Backend::Native)
            return {CryptographyError::OperationUnsupported, CryptographyErrorDetail::SealAead};
        return storage.native.seal(nonce, aad, plaintext, ciphertext, tag, bytesWritten);
    }

    ResultCryptography open(Span<const uint8_t> nonce, Span<const uint8_t> aad, Span<const uint8_t> ciphertext,
                            Span<const uint8_t> tag, Span<uint8_t> plaintext, size_t& bytesWritten)
    {
#if SC_CRYPTOGRAPHY_OPENSSL3
        if (backend == Backend::OpenSSL)
            return storage.openSSL.open(nonce, aad, ciphertext, tag, plaintext, bytesWritten);
#endif
        if (backend != Backend::Native)
            return {CryptographyError::OperationUnsupported, CryptographyErrorDetail::OpenAead};
        return storage.native.open(nonce, aad, ciphertext, tag, plaintext, bytesWritten);
    }
};

struct SC::Cryptography::Cipher::Internal
{
    Backend backend = Backend::Native;
    union Storage
    {
        CryptographyNativeDetail::CipherBackend native;
#if SC_CRYPTOGRAPHY_OPENSSL3
        detail::OpenSSL3CipherBackend openSSL;
#endif
        Storage() {}
        ~Storage() {}
    } storage;

    Internal() { placementNew(storage.native); }
    ~Internal() { destructBackend(); }

    void destructBackend()
    {
#if SC_CRYPTOGRAPHY_OPENSSL3
        if (backend == Backend::OpenSSL)
        {
            storage.openSSL.~OpenSSL3CipherBackend();
            return;
        }
#endif
        dtor(storage.native);
    }

    void setBackend(Backend newBackend)
    {
        if (backend == newBackend)
            return;
#if SC_CRYPTOGRAPHY_OPENSSL3
        destructBackend();
        backend = newBackend;
        if (backend == Backend::OpenSSL)
            placementNew(storage.openSSL);
        else
            placementNew(storage.native);
#else
        storage.native.reset();
        backend = newBackend;
#endif
    }

    ResultCryptography start(CipherType type, Operation operation, Span<const uint8_t> key, Span<const uint8_t> iv)
    {
#if SC_CRYPTOGRAPHY_OPENSSL3
        if (backend == Backend::OpenSSL)
            return storage.openSSL.start(type, operation, key, iv);
#endif
        if (backend != Backend::Native)
            return {CryptographyError::OperationUnsupported, CryptographyErrorDetail::StartCipher};
        return storage.native.start(type, operation, key, iv);
    }

    ResultCryptography update(Span<const uint8_t> input, Span<uint8_t> output, size_t& bytesWritten)
    {
#if SC_CRYPTOGRAPHY_OPENSSL3
        if (backend == Backend::OpenSSL)
            return storage.openSSL.update(input, output, bytesWritten);
#endif
        if (backend != Backend::Native)
            return {CryptographyError::OperationUnsupported, CryptographyErrorDetail::UpdateCipher};
        return storage.native.update(input, output, bytesWritten);
    }

    ResultCryptography finish(Span<uint8_t> output, size_t& bytesWritten)
    {
#if SC_CRYPTOGRAPHY_OPENSSL3
        if (backend == Backend::OpenSSL)
            return storage.openSSL.finish(output, bytesWritten);
#endif
        if (backend != Backend::Native)
            return {CryptographyError::OperationUnsupported, CryptographyErrorDetail::FinishCipher};
        return storage.native.finish(output, bytesWritten);
    }

    void reset()
    {
#if SC_CRYPTOGRAPHY_OPENSSL3
        if (backend == Backend::OpenSSL)
        {
            storage.openSSL.reset();
            return;
        }
#endif
        storage.native.reset();
    }
};

struct SC::Cryptography::Hmac::Internal
{
    Backend backend = Backend::Native;
    union Storage
    {
        CryptographyNativeDetail::HmacBackend native;
#if SC_CRYPTOGRAPHY_OPENSSL3
        detail::OpenSSL3HmacBackend openSSL;
#endif
        Storage() {}
        ~Storage() {}
    } storage;

    Internal() { placementNew(storage.native); }
    ~Internal() { destructBackend(); }

    void destructBackend()
    {
#if SC_CRYPTOGRAPHY_OPENSSL3
        if (backend == Backend::OpenSSL)
        {
            storage.openSSL.~OpenSSL3HmacBackend();
            return;
        }
#endif
        dtor(storage.native);
    }

    void setBackend(Backend newBackend)
    {
        if (backend == newBackend)
            return;
#if SC_CRYPTOGRAPHY_OPENSSL3
        destructBackend();
        backend = newBackend;
        if (backend == Backend::OpenSSL)
            placementNew(storage.openSSL);
        else
            placementNew(storage.native);
#else
        storage.native.reset();
        backend = newBackend;
#endif
    }

    ResultCryptography setType(HashType type)
    {
#if SC_CRYPTOGRAPHY_OPENSSL3
        if (backend == Backend::OpenSSL)
            return storage.openSSL.setType(type);
#endif
        if (backend != Backend::Native)
            return {CryptographyError::OperationUnsupported, CryptographyErrorDetail::SetHmacType};
        return storage.native.setType(type);
    }

    ResultCryptography setKey(Span<const uint8_t> key)
    {
#if SC_CRYPTOGRAPHY_OPENSSL3
        if (backend == Backend::OpenSSL)
            return storage.openSSL.setKey(key);
#endif
        if (backend != Backend::Native)
            return {CryptographyError::OperationUnsupported, CryptographyErrorDetail::SetHmacKey};
        return storage.native.setKey(key);
    }

    ResultCryptography add(Span<const uint8_t> data)
    {
#if SC_CRYPTOGRAPHY_OPENSSL3
        if (backend == Backend::OpenSSL)
            return storage.openSSL.add(data);
#endif
        if (backend != Backend::Native)
            return {CryptographyError::OperationUnsupported, CryptographyErrorDetail::AddHmacData};
        return storage.native.add(data);
    }

    ResultCryptography getMac(MacResult& result)
    {
#if SC_CRYPTOGRAPHY_OPENSSL3
        if (backend == Backend::OpenSSL)
            return storage.openSSL.getMac(result);
#endif
        if (backend != Backend::Native)
            return {CryptographyError::OperationUnsupported, CryptographyErrorDetail::FinalizeHmac};
        return storage.native.getMac(result);
    }

    void reset()
    {
#if SC_CRYPTOGRAPHY_OPENSSL3
        if (backend == Backend::OpenSSL)
        {
            storage.openSSL.reset();
            return;
        }
#endif
        storage.native.reset();
    }
};
#endif

SC::ResultCryptography SC::Cryptography::queryFeatures(Features& outFeatures)
{
    return queryFeatures(Backend::Native, outFeatures);
}

SC::ResultCryptography SC::Cryptography::queryFeatures(Backend backend, Features& outFeatures)
{
    outFeatures         = {};
    outFeatures.backend = backend;

#if SC_PLATFORM_APPLE
    outFeatures.secureRandom = true;
    if (backend == Backend::Native)
    {
        outFeatures.aes128Gcm      = true;
        outFeatures.aes256Gcm      = true;
        outFeatures.aes128CbcPkcs7 = true;
        outFeatures.aes256CbcPkcs7 = true;
        outFeatures.hmacSha256     = true;
        outFeatures.hmacSha384     = true;
        outFeatures.hkdfSha256     = true;
        outFeatures.hkdfSha384     = true;
    }
#elif SC_PLATFORM_WINDOWS
    outFeatures.secureRandom = true;
    if (backend == Backend::Native)
    {
        outFeatures.aes128Gcm      = true;
        outFeatures.aes256Gcm      = true;
        outFeatures.aes128CbcPkcs7 = true;
        outFeatures.aes256CbcPkcs7 = true;
        outFeatures.hmacSha256     = true;
        outFeatures.hmacSha384     = true;
        outFeatures.hkdfSha256     = true;
        outFeatures.hkdfSha384     = true;
    }
#elif SC_PLATFORM_LINUX
    outFeatures.secureRandom = true;
#if SC_CRYPTOGRAPHY_LINUX_AF_ALG
    if (backend == Backend::Native)
    {
        outFeatures.aes128Gcm      = aeadSupported(16);
        outFeatures.aes256Gcm      = aeadSupported(32);
        outFeatures.aes128CbcPkcs7 = algorithmSupported("skcipher", "cbc(aes)");
        outFeatures.aes256CbcPkcs7 = outFeatures.aes128CbcPkcs7;
        outFeatures.hmacSha256     = algorithmSupported("hash", "hmac(sha256)");
        outFeatures.hmacSha384     = algorithmSupported("hash", "hmac(sha384)");
        outFeatures.hkdfSha256     = outFeatures.hmacSha256;
        outFeatures.hkdfSha384     = outFeatures.hmacSha384;
        if (outFeatures.aes128Gcm or outFeatures.aes256Gcm)
            outFeatures.maximumAeadAssociatedDataSize = AeadMaxAssociatedDataSize;
    }
#endif
#endif
#if SC_PLATFORM_NETBSD || SC_PLATFORM_FREEBSD || SC_PLATFORM_OPENBSD
    outFeatures.secureRandom = true;
#endif
#if SC_CRYPTOGRAPHY_OPENSSL3
    if (backend == Backend::OpenSSL)
    {
        outFeatures.aes128Gcm      = openSSL3CipherSupported("AES-128-GCM", false);
        outFeatures.aes256Gcm      = openSSL3CipherSupported("AES-256-GCM", false);
        outFeatures.aes128CbcPkcs7 = openSSL3CipherSupported("AES-128-CBC", true);
        outFeatures.aes256CbcPkcs7 = openSSL3CipherSupported("AES-256-CBC", true);
        outFeatures.hmacSha256     = openSSL3MacSupported(HashType::SHA256);
        outFeatures.hmacSha384     = openSSL3MacSupported(HashType::SHA384);
        outFeatures.hkdfSha256     = outFeatures.hmacSha256;
        outFeatures.hkdfSha384     = outFeatures.hmacSha384;
    }
#endif
    return ResultCryptography(true);
}

SC::ResultCryptography SC::Cryptography::Random::fill(Span<uint8_t> output)
{
    if (output.empty())
        return ResultCryptography(true);

#if SC_PLATFORM_APPLE
    const int status = CCRandomGenerateBytes(output.data(), output.sizeInBytes());
    if (status != kCCSuccess)
        return ResultCryptography::withAppleCommonCryptoStatus(CryptographyError::RandomGenerationFailed,
                                                               CryptographyErrorDetail::AppleCommonCryptoRandomGenerate,
                                                               status);
    return ResultCryptography(true);
#elif SC_PLATFORM_WINDOWS
    size_t offset = 0;
    while (offset < output.sizeInBytes())
    {
        const size_t chunkSize = min(BcryptMaxInputSize, output.sizeInBytes() - offset);
        NTSTATUS     status    = BCryptGenRandom(nullptr, output.data() + offset, static_cast<ULONG>(chunkSize),
                                                 BCRYPT_USE_SYSTEM_PREFERRED_RNG);
        if (not bcryptSuccess(status))
            return ResultCryptography::withWindowsNtStatus(CryptographyError::RandomGenerationFailed,
                                                           CryptographyErrorDetail::WindowsBCryptRandomGenerate,
                                                           static_cast<uint32_t>(status));
        offset += chunkSize;
    }
    return ResultCryptography(true);
#elif SC_PLATFORM_LINUX
    size_t total = 0;
    while (total < output.sizeInBytes())
    {
        ssize_t res = ::getrandom(output.data() + total, output.sizeInBytes() - total, 0);
        if (res == -1 and errno == EINTR)
            continue;
        if (res == -1)
        {
            const int errorNumber = errno;
            return ResultCryptography::withPosixErrno(CryptographyError::RandomGenerationFailed,
                                                      CryptographyErrorDetail::LinuxGetRandom, errorNumber);
        }
        if (res == 0)
            return withActualBytes(CryptographyError::RandomGenerationFailed, CryptographyErrorDetail::LinuxGetRandom,
                                   0);
        total += static_cast<size_t>(res);
    }
    return ResultCryptography(true);
#elif SC_PLATFORM_NETBSD || SC_PLATFORM_FREEBSD || SC_PLATFORM_OPENBSD
    constexpr size_t maximumEntropyChunk = 256;
    size_t           offset              = 0;
    while (offset < output.sizeInBytes())
    {
        const size_t chunkSize = min(maximumEntropyChunk, output.sizeInBytes() - offset);
        if (::getentropy(output.data() + offset, chunkSize) != 0)
        {
            const int errorNumber = errno;
            if (errorNumber == EINTR)
                continue;
            return ResultCryptography::withPosixErrno(CryptographyError::RandomGenerationFailed,
                                                      CryptographyErrorDetail::BSDGetEntropy, errorNumber);
        }
        offset += chunkSize;
    }
    return ResultCryptography(true);
#else
    (void)output;
    return {CryptographyError::OperationUnsupported, CryptographyErrorDetail::FillRandom};
#endif
}

SC::ResultCryptography SC::Cryptography::Aead::init(AeadType type, Span<const uint8_t> key)
{
    internal.get().reset();
    if (not isValid(type))
        return {CryptographyError::InvalidAeadType, CryptographyErrorDetail::InitializeAead};
    SC_TRY(validateKeySize(key.sizeInBytes(), keySize(type), CryptographyErrorDetail::ValidateAeadKey));
    return internal.get().init(type, key);
}

SC::ResultCryptography SC::Cryptography::Aead::seal(Span<const uint8_t> nonce, Span<const uint8_t> aad,
                                                    Span<const uint8_t> plaintext, Span<uint8_t> ciphertext,
                                                    Span<uint8_t> tag, size_t& bytesWritten)
{
    bytesWritten = 0;
    return internal.get().seal(nonce, aad, plaintext, ciphertext, tag, bytesWritten);
}

SC::ResultCryptography SC::Cryptography::Aead::open(Span<const uint8_t> nonce, Span<const uint8_t> aad,
                                                    Span<const uint8_t> ciphertext, Span<const uint8_t> tag,
                                                    Span<uint8_t> plaintext, size_t& bytesWritten)
{
    bytesWritten = 0;
    return internal.get().open(nonce, aad, ciphertext, tag, plaintext, bytesWritten);
}

SC::ResultCryptography SC::Cryptography::Cipher::start(CipherType type, Operation operation, Span<const uint8_t> key,
                                                       Span<const uint8_t> iv)
{
    reset();
    if (not isValid(type))
        return {CryptographyError::InvalidCipherType, CryptographyErrorDetail::StartCipher};
    if (not isValid(operation))
        return {CryptographyError::InvalidCipherOperation, CryptographyErrorDetail::StartCipher};
    SC_TRY(validateKeySize(key.sizeInBytes(), keySize(type), CryptographyErrorDetail::ValidateCipherKey));
    if (iv.sizeInBytes() != AESBlockSize)
        return ResultCryptography::withExpectedBytes(CryptographyError::InvalidInitializationVectorSize,
                                                     CryptographyErrorDetail::ValidateCipherInitializationVector,
                                                     AESBlockSize);
    return internal.get().start(type, operation, key, iv);
}

SC::ResultCryptography SC::Cryptography::Cipher::update(Span<const uint8_t> input, Span<uint8_t> output,
                                                        size_t& bytesWritten)
{
    bytesWritten = 0;
    return internal.get().update(input, output, bytesWritten);
}

SC::ResultCryptography SC::Cryptography::Cipher::finish(Span<uint8_t> output, size_t& bytesWritten)
{
    bytesWritten = 0;
    return internal.get().finish(output, bytesWritten);
}

void SC::Cryptography::Cipher::reset() { internal.get().reset(); }

SC::ResultCryptography SC::Cryptography::Hmac::setType(HashType type)
{
    reset();
    if (not isValid(type))
        return {CryptographyError::InvalidHashType, CryptographyErrorDetail::SetHmacType};
    return internal.get().setType(type);
}

SC::ResultCryptography SC::Cryptography::Hmac::setKey(Span<const uint8_t> key) { return internal.get().setKey(key); }

SC::ResultCryptography SC::Cryptography::Hmac::add(Span<const uint8_t> data) { return internal.get().add(data); }

SC::ResultCryptography SC::Cryptography::Hmac::getMac(MacResult& result)
{
    result.size = 0;
    return internal.get().getMac(result);
}

void SC::Cryptography::Hmac::reset() { internal.get().reset(); }

SC::ResultCryptography SC::Cryptography::Hkdf::derive(HashType type, Span<const uint8_t> salt, Span<const uint8_t> ikm,
                                                      Span<const uint8_t> info, Span<uint8_t> output)
{
    return derive(Backend::Native, type, salt, ikm, info, output);
}

SC::ResultCryptography SC::Cryptography::Hkdf::derive(Backend backend, HashType type, Span<const uint8_t> salt,
                                                      Span<const uint8_t> ikm, Span<const uint8_t> info,
                                                      Span<uint8_t> output)
{
    size_t hashLen = digestSize(type);
    if (hashLen == 0)
        return {CryptographyError::InvalidHashType, CryptographyErrorDetail::DeriveHkdf};
    if (output.sizeInBytes() > hashLen * 255)
        return withMaximumBytes(CryptographyError::SizeLimitExceeded, CryptographyErrorDetail::ValidateHkdfOutput,
                                hashLen * 255);
    auto clearOutputOnFailure = MakeDeferred([&] { secureClear(output); });

    uint8_t zeroSalt[48] = {0};
    if (salt.empty())
        salt = Span<const uint8_t>(zeroSalt, hashLen);

    Hmac extract(backend);
    SC_TRY(extract.setType(type));
    SC_TRY(extract.setKey(salt));
    SC_TRY(extract.add(ikm));

    MacResult prk;
    SC_TRY(extract.getMac(prk));

    uint8_t previous[48] = {0};
    auto    clearSecrets = MakeDeferred(
        [&]
        {
            secureClear(prk.bytes);
            secureClear(previous);
        });
    size_t  previousSize = 0;
    size_t  produced     = 0;
    uint8_t counter      = 1;

    while (produced < output.sizeInBytes())
    {
        Hmac expand(backend);
        SC_TRY(expand.setType(type));
        SC_TRY(expand.setKey(prk.toBytesSpan()));
        if (previousSize > 0)
            SC_TRY(expand.add(Span<const uint8_t>(previous, previousSize)));
        SC_TRY(expand.add(info));
        SC_TRY(expand.add(Span<const uint8_t>(&counter, 1)));

        MacResult block;
        auto      clearBlock = MakeDeferred([&] { secureClear(block.bytes); });
        SC_TRY(expand.getMac(block));

        size_t bytesToCopy = min(block.size, output.sizeInBytes() - produced);
        memcpy(output.data() + produced, block.bytes, bytesToCopy);
        memcpy(previous, block.bytes, block.size);
        previousSize = block.size;
        produced += bytesToCopy;
        counter += 1;
    }
    clearOutputOnFailure.disarm();
    return ResultCryptography(true);
}

template <>
void SC::Cryptography::Aead::InternalOpaque::construct(Handle& buffer)
{
    placementNew(buffer.reinterpret_as<Object>());
}

template <>
void SC::Cryptography::Aead::InternalOpaque::destruct(Object& obj)
{
    obj.~Object();
}

template <>
void SC::Cryptography::Cipher::InternalOpaque::construct(Handle& buffer)
{
    placementNew(buffer.reinterpret_as<Object>());
}

template <>
void SC::Cryptography::Cipher::InternalOpaque::destruct(Object& obj)
{
    obj.~Object();
}

template <>
void SC::Cryptography::Hmac::InternalOpaque::construct(Handle& buffer)
{
    placementNew(buffer.reinterpret_as<Object>());
}

template <>
void SC::Cryptography::Hmac::InternalOpaque::destruct(Object& obj)
{
    obj.~Object();
}

SC::Cryptography::Aead::Aead() = default;
SC::Cryptography::Aead::Aead(Backend backend) { internal.get().setBackend(backend); }
SC::Cryptography::Aead::~Aead() = default;

SC::Cryptography::Cipher::Cipher() = default;
SC::Cryptography::Cipher::Cipher(Backend backend) { internal.get().setBackend(backend); }
SC::Cryptography::Cipher::~Cipher() = default;

SC::Cryptography::Hmac::Hmac() = default;
SC::Cryptography::Hmac::Hmac(Backend backend) { internal.get().setBackend(backend); }
SC::Cryptography::Hmac::~Hmac() = default;

#undef SC_CRYPTOGRAPHY_OPENSSL3
#undef SC_CRYPTOGRAPHY_LINUX_AF_ALG
#undef SC_CRYPTOGRAPHY_SYMMETRIC_BACKEND
