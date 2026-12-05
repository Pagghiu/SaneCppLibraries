// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#pragma once

#if SC_PLATFORM_WINDOWS && defined(ISC_REQ_MESSAGES) && defined(ASC_REQ_MESSAGES) &&                                   \
    defined(SECBUFFER_TRAFFIC_SECRETS) && defined(BCRYPT_AES_GCM_ALG_HANDLE) &&                                        \
    defined(SEC_I_CONTINUE_NEEDED_MESSAGE_OK)
namespace SC
{
#include "Libraries/Tls/Internal/TlsSchannelKeys.inl"

struct TlsSchannelKeyTest
{
    // Independent Node crypto.createHmac + createCipheriv AES-GCM answers, RFC 9846 sections 5.3, 7.2 and 7.3.
    // The application secret is 00 01 ... 1f (SHA-256) or 00 01 ... 2f (SHA-384). Each answer includes the tag.
    struct Answers
    {
        char nonzero[21]; // Sequence 0x010203 exercises the nonce byte order.
        char last[21];    // Sequence 0xffffff.
        char updated[21]; // Sequence zero after one traffic update.
    };

    static bool run(bool aes256)
    {
        static constexpr Answers aes128Answers = {
            "\x51\xe2\x00\xe6\xc0\x24\x0d\x38\x77\x63\x38\xeb\x6c\xd1\x58\x91\x28\xeb\x8d\x36",
            "\x4f\x47\x08\x0e\xc5\x59\x17\x66\xe4\x89\xbf\xe6\x2d\x9f\x51\x5c\x22\x3b\x6f\x97",
            "\x89\x77\x4e\x71\x2e\xdb\x00\xbd\xbd\x7c\x43\xf4\x2d\xad\x9d\xda\x2b\x2e\x8b\xab"};
        static constexpr Answers aes256Answers = {
            "\x83\x3f\xcd\xa5\xd9\x67\xb6\x99\x55\x63\x6a\xb3\x0b\x3d\xa2\x0e\x5b\x37\x85\x09",
            "\x27\xc4\x0d\x3b\x69\x40\xda\x39\x0f\xdd\x7d\x8b\xbb\xcb\xf2\x8c\xa8\x30\x23\x3d",
            "\x7f\xd6\x82\x90\xbb\xe9\x40\xa0\x15\x3e\x44\x86\xd7\x14\x8f\x4a\x44\xb4\xd6\xb3"};
        const auto& answers = aes256 ? aes256Answers : aes128Answers;

        TlsSchannelKeys keys = {};
        if (not keys.open())
            return false;
        const auto cleanup = MakeDeferred([&] { keys.close(); });

        SEC_TRAFFIC_SECRETS secret = {};
        UCHAR               bytes[48];
        memcpy(secret.SymmetricAlgId, BCRYPT_AES_ALGORITHM, sizeof(BCRYPT_AES_ALGORITHM));
        memcpy(secret.ChainingMode, BCRYPT_CHAIN_MODE_GCM, sizeof(BCRYPT_CHAIN_MODE_GCM));
        memcpy(secret.HashAlgId, aes256 ? BCRYPT_SHA384_ALGORITHM : BCRYPT_SHA256_ALGORITHM,
               sizeof(BCRYPT_SHA256_ALGORITHM));
        secret.IvSize            = 12;
        secret.KeySize           = aes256 ? 32 : 16;
        secret.TrafficSecretSize = aes256 ? 48 : 32;

        const Span<const UCHAR> material = {bytes, secret.TrafficSecretSize};

        // Mirror the same synthetic sender on the read side to verify both directions against every answer.
        using Transition = TlsSchannelKeys::Transition;
        for (bool sending : {false, true})
        {
            memset(bytes, 0xff, material.sizeInElements());
            const Span<const UCHAR> truncated = {bytes, material.sizeInElements() - 1};
            if (keys.classify(sending, secret, truncated) != Transition::Invalid or
                keys.classify(sending, secret, material) != Transition::Next or not keys.install(sending, material) or
                keys.advance(sending))
                return false;
            for (size_t i = 0; i < material.sizeInElements(); ++i)
                bytes[i] = static_cast<UCHAR>(i);
            if (keys.classify(sending, secret, material) != Transition::Next or not keys.install(sending, material))
                return false;
            keys.keys[sending].sequence = 0x010203;
            if (keys.classify(sending, secret, material) != Transition::Repeated)
                return false;
            bytes[material.sizeInElements() - 1] ^= 1;
            if (keys.classify(sending, secret, material) != Transition::Invalid)
                return false;
        }

        char       header[] = {23, 3, 3, 0, 20};
        char       data[20] = {};
        const char plain[]  = {'S', 'C', '!', 23};
        const auto check    = [&](const char* answer)
        {
            memcpy(data, plain, sizeof(plain));
            return keys.crypt(true, header, data, sizeof(plain)) and memcmp(data, answer, sizeof(data)) == 0 and
                   keys.crypt(false, header, data, sizeof(plain)) and memcmp(data, plain, sizeof(plain)) == 0;
        };
        if (not keys.ready() or not check(answers.nonzero))
            return false;
        for (auto& key : keys.keys)
            key.sequence = TlsSchannelKeys::RecordLimit - 1;
        if (not check(answers.last) or keys.crypt(true, header, data, sizeof(plain)))
            return false;
        memcpy(data, answers.last, sizeof(data));
        keys.writeEpoch = TlsSchannelKeys::MaxWriteEpoch - 1;
        return not keys.crypt(false, header, data, sizeof(plain)) and keys.canUpdateWrite() and keys.advance(true) and
               keys.keys[false].sequence == TlsSchannelKeys::RecordLimit and not keys.canUpdateWrite() and
               not keys.advance(true) and keys.advance(false) and check(answers.updated);
    }
};
} // namespace SC
#endif
