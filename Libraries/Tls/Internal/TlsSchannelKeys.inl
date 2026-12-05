// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#pragma once

// Included by Tls.cpp after the Windows SDK headers, inside namespace SC.
struct TlsSchannelKeys
{
    static constexpr size_t HeaderSize   = 5;
    static constexpr size_t TagSize      = 16;
    static constexpr size_t MaxInnerSize = (1u << 14) + 1; // Includes content type and padding (RFC 9846 section 5.4).
    // Conservative bound below the AES-GCM limit in RFC 9846 section 5.5.
    static constexpr uint32_t RecordLimit = 1u << 24;
    // RFC 9846 section 4.7.3 limits only the sender's application traffic epoch.
    static constexpr uint64_t MaxWriteEpoch = (uint64_t(1) << 48) - 1;

    [[nodiscard]] bool open()
    {
        if (library != nullptr)
        {
            return true;
        }
        library = LoadLibraryExW(L"bcrypt.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (library == nullptr)
        {
            return false;
        }
        hash        = reinterpret_cast<decltype(hash)>(GetProcAddress(library, "BCryptHash"));
        generateKey = reinterpret_cast<decltype(generateKey)>(GetProcAddress(library, "BCryptGenerateSymmetricKey"));
        destroyKey  = reinterpret_cast<decltype(destroyKey)>(GetProcAddress(library, "BCryptDestroyKey"));
        encrypt     = reinterpret_cast<decltype(encrypt)>(GetProcAddress(library, "BCryptEncrypt"));
        decrypt     = reinterpret_cast<decltype(decrypt)>(GetProcAddress(library, "BCryptDecrypt"));
        if (hash == nullptr or generateKey == nullptr or destroyKey == nullptr or encrypt == nullptr or
            decrypt == nullptr)
        {
            close();
            return false;
        }
        return true;
    }

    void close()
    {
        if (library != nullptr)
        {
            for (auto& key : keys)
            {
                if (key.handle != nullptr)
                {
                    (void)destroyKey(key.handle);
                }
            }
            FreeLibrary(library);
        }
        SecureZeroMemory(this, sizeof(*this));
    }

    // A provider can report an installed key again when it describes another part of a flight.
    // Reinstalling it would reset the sequence number. Only accept two distinct keys per direction.
    enum class Transition
    {
        Invalid,
        Repeated,
        Next
    };
    [[nodiscard]] Transition classify(bool sending, const SEC_TRAFFIC_SECRETS& secret, Span<const UCHAR> material) const
    {
        if (not supported(secret) or material.sizeInElements() != secret.TrafficSecretSize or
            (secretSize and secretSize != secret.TrafficSecretSize))
            return Transition::Invalid;
        const auto& key = keys[sending];
        if (not key.handle)
            return Transition::Next;
        unsigned int difference = 0;
        for (size_t i = 0; i < secretSize; ++i)
            difference |= key.secret[i] ^ material[i];
        if (difference == 0)
            return Transition::Repeated;
        return application[sending] ? Transition::Invalid : Transition::Next;
    }

    // Install only material classified as Next.
    [[nodiscard]] bool install(bool sending, Span<const UCHAR> material)
    {
        secretSize           = static_cast<ULONG>(material.sizeInElements());
        application[sending] = active(sending);
        return replace(keys[sending], material.data());
    }

    [[nodiscard]] bool ready() const { return application[0] and application[1]; }

    [[nodiscard]] bool active(bool sending) const { return keys[sending].handle != nullptr; }

    [[nodiscard]] bool canUpdateWrite() const { return ready() and writeEpoch < MaxWriteEpoch; }

    [[nodiscard]] bool advance(bool sending)
    {
        if (not(sending ? canUpdateWrite() : ready()))
            return false;
        auto&      key      = keys[sending];
        UCHAR      next[48] = {};
        const auto clear    = MakeDeferred([&] { SecureZeroMemory(next, sizeof(next)); });
        if (not expand(key.secret, "tls13 traffic upd", next, secretSize) or not replace(key, next))
            return false;
        if (sending)
            ++writeEpoch;
        return true;
    }

    // The data span must have room for the tag immediately after size bytes.
    [[nodiscard]] bool crypt(bool sending, char* header, char* data, size_t size)
    {
        auto& key = keys[sending];
        if (key.handle == nullptr or key.sequence >= RecordLimit or size == 0 or size > MaxInnerSize)
        {
            return false;
        }
        const auto recordHeader = reinterpret_cast<PUCHAR>(header);
        if (recordHeader[0] != 23 or recordHeader[1] != 3 or recordHeader[2] != 3 or
            (static_cast<size_t>(recordHeader[3]) << 8 | recordHeader[4]) != size + TagSize)
        {
            return false;
        }

        UCHAR nonce[sizeof(key.iv)];
        memcpy(nonce, key.iv, sizeof(nonce));
        // The sequence number occupies the low 32 bits because RecordLimit is below 2^32.
        for (size_t i = 0; i < sizeof(key.sequence); ++i)
        {
            nonce[sizeof(nonce) - 1 - i] ^= static_cast<UCHAR>(key.sequence >> (8 * i));
        }
        BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO mode;
        BCRYPT_INIT_AUTH_MODE_INFO(mode);
        mode.pbNonce           = nonce;
        mode.cbNonce           = sizeof(nonce);
        mode.pbAuthData        = recordHeader;
        mode.cbAuthData        = HeaderSize;
        mode.pbTag             = reinterpret_cast<PUCHAR>(data + size);
        mode.cbTag             = TagSize;
        ULONG       resultSize = 0;
        auto        bytes      = reinterpret_cast<PUCHAR>(data);
        const ULONG length     = static_cast<ULONG>(size);
        // A failed operation is terminal for this connection. Never reuse its nonce.
        ++key.sequence;
        return (sending ? encrypt : decrypt)(key.handle, bytes, length, &mode, nullptr, 0, bytes, length, &resultSize,
                                             0) >= 0 and
               resultSize == length;
    }

  private:
#if SC_TLS_ENABLE_TEST_HOOKS
    friend struct TlsSchannelKeyTest;
#endif
    struct Key
    {
        BCRYPT_KEY_HANDLE handle;
        uint32_t          sequence;
        UCHAR             secret[48];
        UCHAR             iv[12];
    };

    template <size_t Size, size_t Length>
    static bool isAlgorithm(const wchar_t (&id)[Size], const wchar_t (&name)[Length])
    {
        static_assert(Length <= Size, "SSPI traffic secret algorithm ID is too small");
        return memcmp(id, name, sizeof(name)) == 0;
    }

    static bool supported(const SEC_TRAFFIC_SECRETS& secret)
    {
        return secret.IvSize == 12 and isAlgorithm(secret.SymmetricAlgId, BCRYPT_AES_ALGORITHM) and
               isAlgorithm(secret.ChainingMode, BCRYPT_CHAIN_MODE_GCM) and
               ((secret.KeySize == 16 and secret.TrafficSecretSize == 32 and
                 isAlgorithm(secret.HashAlgId, BCRYPT_SHA256_ALGORITHM)) or
                (secret.KeySize == 32 and secret.TrafficSecretSize == 48 and
                 isAlgorithm(secret.HashAlgId, BCRYPT_SHA384_ALGORITHM)));
    }

    template <size_t Size>
    bool expand(const UCHAR* secret, const char (&label)[Size], UCHAR* output, ULONG length) const
    {
        // HKDF-Expand-Label with an empty context and a single HMAC block (RFC 9846 section 7.1).
        UCHAR input[Size + 4] = {0, static_cast<UCHAR>(length), static_cast<UCHAR>(Size - 1)};
        memcpy(input + 3, label, Size - 1);
        input[Size + 3]       = 1;
        UCHAR      digest[48] = {};
        const auto clear      = MakeDeferred([&] { SecureZeroMemory(digest, sizeof(digest)); });
        const auto algorithm  = secretSize == 32 ? BCRYPT_HMAC_SHA256_ALG_HANDLE : BCRYPT_HMAC_SHA384_ALG_HANDLE;
        if (hash(algorithm, const_cast<PUCHAR>(secret), secretSize, input, sizeof(input), digest, secretSize) < 0)
        {
            return false;
        }
        memcpy(output, digest, length);
        return true;
    }

    bool replace(Key& key, const UCHAR* secret)
    {
        if (library == nullptr)
        {
            return false;
        }
        Key        next         = {};
        UCHAR      material[32] = {};
        const auto clear        = MakeDeferred(
            [&]
            {
                SecureZeroMemory(material, sizeof(material));
                SecureZeroMemory(&next, sizeof(next));
            });
        const ULONG keySize = secretSize == 32 ? 16 : 32;
        if (not expand(secret, "tls13 key", material, keySize) or
            not expand(secret, "tls13 iv", next.iv, sizeof(next.iv)) or
            generateKey(BCRYPT_AES_GCM_ALG_HANDLE, &next.handle, nullptr, 0, material, keySize, 0) < 0)
        {
            return false;
        }
        if (key.handle != nullptr and destroyKey(key.handle) < 0)
        {
            (void)destroyKey(next.handle);
            return false;
        }
        memcpy(next.secret, secret, secretSize);
        SecureZeroMemory(&key, sizeof(key));
        key = next;
        return true;
    }

    HMODULE                               library;
    decltype(&BCryptHash)                 hash;
    decltype(&BCryptGenerateSymmetricKey) generateKey;
    decltype(&BCryptDestroyKey)           destroyKey;
    decltype(&BCryptEncrypt)              encrypt;
    decltype(&BCryptDecrypt)              decrypt;
    Key                                   keys[2];

    uint64_t writeEpoch;
    ULONG    secretSize;
    bool     application[2];
};
