// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT

// Only the application utility and unnamed policy tests include this file.
struct TlsSchannelImport : TlsSchannelProvision::NamedKey
{
    using Lookup = TlsSchannelProvision::Lookup;
    using Base   = TlsSchannelProvision::NamedKey;
    explicit TlsSchannelImport(TlsSchannelProvision& provision) : Base{provision} {}
    ~TlsSchannelImport() { SecureZeroMemory(blob, sizeof(blob)); }

    decltype(&::CryptDecodeObjectEx) decode =
        tlsFunction<decltype(decode)>(loadSymbol(runtime.crypto, "CryptDecodeObjectEx"));
    decltype(&::NCryptCreatePersistedKey) create =
        tlsFunction<decltype(create)>(loadSymbol(runtime.cng, "NCryptCreatePersistedKey"));
    decltype(&::NCryptSetProperty) set    = tlsFunction<decltype(set)>(loadSymbol(runtime.cng, "NCryptSetProperty"));
    decltype(&::NCryptFinalizeKey) finish = tlsFunction<decltype(finish)>(loadSymbol(runtime.cng, "NCryptFinalizeKey"));

    alignas(void*) BYTE blob[8192];
    DWORD length = 0;

    NCRYPT_PROV_HANDLE provider = 0;

    bool predecode(TlsCertificateChain pem)
    {
        if (not decode or not create or not set or not finish)
            return false;
        Span<const char> body;
        BYTE             der[8192];
        size_t           size = 0;

        const auto                wipe = MakeDeferred([&] { SecureZeroMemory(der, sizeof(der)); });
        Span<const unsigned char> pkcs1;
        length = sizeof(blob);
        if (countTlsPemItems(pem.pemPrivateKey, "-----BEGIN PRIVATE KEY-----", "-----END PRIVATE KEY-----",
                             {&body, 1}) != 1 or
            not decodeTlsRsaKey(body, der, size, pkcs1) or
            not decode(X509_ASN_ENCODING, CNG_RSA_PRIVATE_KEY_BLOB, pkcs1.data(),
                       static_cast<DWORD>(pkcs1.sizeInBytes()), 0, nullptr, blob, &length) or
            length < sizeof(BCRYPT_RSAKEY_BLOB) or length > sizeof(blob))
            return false;

        // The enrollment profile accepts only RSA-2048 with exponent 65537.
        BCRYPT_RSAKEY_BLOB header;
        memcpy(&header, blob, sizeof(header));
        const BYTE exponent[] = {1, 0, 1};
        if (header.Magic != BCRYPT_RSAPRIVATE_MAGIC or header.BitLength != 2048 or
            header.cbPublicExp != sizeof(exponent) or header.cbModulus != 256 or header.cbPrime1 != 128 or
            header.cbPrime2 != 128 or length != sizeof(header) + sizeof(exponent) + 256 + 128 + 128 or
            memcmp(blob + sizeof(header), exponent, sizeof(exponent)) != 0)
            return false;

        return true;
    }

    bool restrictUsage()
    {
        DWORD signing  = NCRYPT_ALLOW_SIGNING_FLAG;
        DWORD noExport = 0;
        return set(handle, NCRYPT_KEY_USAGE_PROPERTY, reinterpret_cast<BYTE*>(&signing), sizeof(signing),
                   NCRYPT_SILENT_FLAG) == ERROR_SUCCESS and
               set(handle, NCRYPT_EXPORT_POLICY_PROPERTY, reinterpret_cast<BYTE*>(&noExport), sizeof(noExport),
                   NCRYPT_SILENT_FLAG) == ERROR_SUCCESS;
    }
    bool restricted() const
    {
        DWORD usage = 0, exports = 0;
        return runtime.readProperty(handle, NCRYPT_KEY_USAGE_PROPERTY, usage) and usage == NCRYPT_ALLOW_SIGNING_FLAG and
               runtime.readProperty(handle, NCRYPT_EXPORT_POLICY_PROPERTY, exports) and exports == 0;
    }
    bool supplyBlob() { return set(handle, BCRYPT_RSAPRIVATE_BLOB, blob, length, NCRYPT_SILENT_FLAG) == ERROR_SUCCESS; }
    bool finalize() { return finish(handle, NCRYPT_SILENT_FLAG) == ERROR_SUCCESS; }
};
