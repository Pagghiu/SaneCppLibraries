// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT

// Transient provider state only. The published identity contains public DER and
// a name, never a provider handle or authority to import a persistent key.
struct TlsSchannelProvision
{
#if SC_TLS_ENABLE_TEST_HOOKS
    bool failProviderRelease = false;
#endif
    void* crypto = loadLibrary("crypt32.dll");
    void* cng    = loadLibrary("ncrypt.dll");

    decltype(&::CertCreateCertificateContext) createCert =
        tlsFunction<decltype(createCert)>(loadSymbol(crypto, "CertCreateCertificateContext"));
    decltype(&::CertFreeCertificateContext) freeCert =
        tlsFunction<decltype(freeCert)>(loadSymbol(crypto, "CertFreeCertificateContext"));
    decltype(&::CryptExportPublicKeyInfo) exportPublic =
        tlsFunction<decltype(exportPublic)>(loadSymbol(crypto, "CryptExportPublicKeyInfo"));
    decltype(&::CertComparePublicKeyInfo) comparePublic =
        tlsFunction<decltype(comparePublic)>(loadSymbol(crypto, "CertComparePublicKeyInfo"));
    decltype(&::NCryptOpenStorageProvider) openProvider =
        tlsFunction<decltype(openProvider)>(loadSymbol(cng, "NCryptOpenStorageProvider"));
    decltype(&::NCryptImportKey)   importKey = tlsFunction<decltype(importKey)>(loadSymbol(cng, "NCryptImportKey"));
    decltype(&::NCryptOpenKey)     openKey   = tlsFunction<decltype(openKey)>(loadSymbol(cng, "NCryptOpenKey"));
    decltype(&::NCryptGetProperty) get       = tlsFunction<decltype(get)>(loadSymbol(cng, "NCryptGetProperty"));
    decltype(&::NCryptFreeObject)  release   = tlsFunction<decltype(release)>(loadSymbol(cng, "NCryptFreeObject"));

    ~TlsSchannelProvision()
    {
        closeLibrary(cng);
        closeLibrary(crypto);
    }

    bool matches(NCRYPT_KEY_HANDLE key, PCCERT_CONTEXT leaf) const
    {
        alignas(void*) BYTE storage[8192];
        DWORD               size = sizeof(storage);
        auto*               info = reinterpret_cast<PCERT_PUBLIC_KEY_INFO>(storage);
        return exportPublic(key, CERT_NCRYPT_KEY_SPEC, X509_ASN_ENCODING, info, &size) and
               comparePublic(X509_ASN_ENCODING, &leaf->pCertInfo->SubjectPublicKeyInfo, info);
    }

    bool readProperty(NCRYPT_KEY_HANDLE key, LPCWSTR name, DWORD& value) const
    {
        DWORD size = 0;
        return get(key, name, reinterpret_cast<BYTE*>(&value), sizeof(value), &size, NCRYPT_SILENT_FLAG) ==
                   ERROR_SUCCESS and
               size == sizeof(value);
    }

    bool validRsa(NCRYPT_KEY_HANDLE key) const
    {
        DWORD   size         = 0;
        wchar_t algorithm[4] = {};
        DWORD   bits         = 0;
        if (get(key, NCRYPT_ALGORITHM_PROPERTY, reinterpret_cast<BYTE*>(algorithm), sizeof(algorithm), &size,
                NCRYPT_SILENT_FLAG) != ERROR_SUCCESS or
            size != sizeof(algorithm) or memcmp(algorithm, L"RSA", sizeof(algorithm)) != 0 or
            not readProperty(key, NCRYPT_LENGTH_PROPERTY, bits) or bits < 2048)
            return false;
        return true;
    }

    enum class Lookup
    {
        Found,
        Absent,
        Failed,
    };

    struct NamedKey
    {
        TlsSchannelProvision& runtime;
        NCRYPT_KEY_HANDLE     handle = 0;

        Lookup open(NCRYPT_PROV_HANDLE provider, LPCWSTR name)
        {
            NCRYPT_KEY_HANDLE found = 0;
            // Until creation is qualified, no native error is proof of absence.
            if (runtime.openKey(provider, &found, name, 0, NCRYPT_SILENT_FLAG) != ERROR_SUCCESS)
                return Lookup::Failed;
            handle = found;
            return Lookup::Found;
        }

        bool policy(DWORD& type, DWORD& usage, DWORD& exports) const
        {
            return runtime.validRsa(handle) and runtime.readProperty(handle, NCRYPT_KEY_TYPE_PROPERTY, type) and
                   runtime.readProperty(handle, NCRYPT_KEY_USAGE_PROPERTY, usage) and
                   runtime.readProperty(handle, NCRYPT_EXPORT_POLICY_PROPERTY, exports);
        }

        bool matches(PCCERT_CONTEXT leaf) const { return runtime.matches(handle, leaf); }
        bool close() { return runtime.release(handle) == ERROR_SUCCESS; }
    };

    // The library only borrows keys. The separate enrollment utility supplies
    // its own journal and creation operations through the overload below.
    static Result createMissing(NamedKey&, TlsProvisionReport&, PCCERT_CONTEXT)
    {
        return Result::Error(TlsResultCategory, TlsError::ServerProvisionUnsupported);
    }

    template <typename Key>
    static Result createMissing(Key& named, TlsProvisionReport& report, PCCERT_CONTEXT leaf)
    {
        // A completed record permits verified reuse, never recreation of a missing key.
        SC_TRY(checkTls(named.mayCreate(), TlsError::ServerProvisionPending));
        report.phase = TlsProvisionPhase::RecordIntent;
        SC_TRY(checkTls(named.recordIntent(), TlsError::ServerProvisionJournal));
        report.phase       = TlsProvisionPhase::Create;
        report.disposition = TlsProvisionDisposition::PossiblePersistence;
        SC_TRY(checkTls(named.createExclusive(), TlsError::ServerProvisionCreate));
        const auto prepareKey = [&]() -> Result
        {
            report.phase = TlsProvisionPhase::Restrict;
            SC_TRY(checkTls(named.restrictUsage() and named.restricted(), TlsError::ServerProvisionPolicy));
            report.phase = TlsProvisionPhase::Import;
            SC_TRY(checkTls(named.supplyBlob(), TlsError::ServerProvisionKey));
            SC_TRY(checkTls(named.restricted(), TlsError::ServerProvisionPolicy));
            report.phase = TlsProvisionPhase::Finalize;
            SC_TRY(checkTls(named.finalize(), TlsError::ServerProvisionFinalize));
            report.disposition = TlsProvisionDisposition::CreatedUnverified;
            report.phase       = TlsProvisionPhase::VerifyCreated;
            SC_TRY(checkTls(named.restricted(), TlsError::ServerProvisionPolicy));
            return checkTls(named.matches(leaf), TlsError::ConnectionSchannelBorrowedIdentityMismatch);
        };
        const Result primary = prepareKey();
        report.cleanup       = checkTls(named.close(), TlsError::ServerProvisionRelease);
        return primary;
    }

    bool matchesBinding(const TlsProvisionBinding& binding, const char* name, PCCERT_CONTEXT leaf) const
    {
        BYTE fingerprint[32];
        if (binding.name.getEncoding() == StringEncoding::Utf16 or binding.name.sizeInBytes() != strlen(name) or
            memcmp(binding.name.bytesWithoutTerminator(), name, binding.name.sizeInBytes()) != 0 or
            binding.leafSha256.sizeInBytes() != sizeof(fingerprint))
            return false;

        const auto hash = tlsFunction<decltype(&::CryptHashCertificate2)>(loadSymbol(crypto, "CryptHashCertificate2"));
        DWORD      length = sizeof(fingerprint);
        return hash and
               hash(BCRYPT_SHA256_ALGORITHM, 0, nullptr, leaf->pbCertEncoded, leaf->cbCertEncoded, fingerprint,
                    &length) and
               length == sizeof(fingerprint) and
               memcmp(fingerprint, binding.leafSha256.data(), sizeof(fingerprint)) == 0;
    }

    static bool reconciled(NamedKey&) { return true; }
    template <typename Key>
    static bool reconciled(Key& named)
    {
        return named.reconciled();
    }

    static bool complete(NamedKey&) { return false; }
    template <typename Key>
    static bool complete(Key& named)
    {
        return named.recordCompletion();
    }

    template <typename Key>
    Result prepare(TlsServerCredentials& owner, Span<const char> chain, Span<const char> key,
                   TlsProvisionReport& report, Key& named, TlsPersistence persistence,
                   const TlsProvisionBinding* binding = nullptr)
    {
        report.provider = "Microsoft Software Key Storage Provider";
        report.phase    = TlsProvisionPhase::ValidatePair;
        SC_TRY(checkTls(createCert and freeCert and exportPublic and comparePublic and openProvider and importKey and
                            openKey and get and release,
                        TlsError::ServerProvisionSymbols));
        Span<const char> bodies[5];
        const size_t     count =
            countTlsPemItems(chain, "-----BEGIN CERTIFICATE-----", "-----END CERTIFICATE-----", bodies);
        SC_TRY(checkTls(count != 0, TlsError::ServerProvisionCertificate));
        Span<const char> body;
        SC_TRY(
            checkTls(countTlsPemItems(key, "-----BEGIN PRIVATE KEY-----", "-----END PRIVATE KEY-----", {&body, 1}) == 1,
                     TlsError::ServerProvisionKey));

        TlsServerIdentity  candidate;
        PCCERT_CONTEXT     certs[5]  = {};
        NCRYPT_PROV_HANDLE provider  = 0;
        NCRYPT_KEY_HANDLE  temporary = 0;
        bool               acquired  = false;

        const auto validate = [&]() -> Result
        {
            for (size_t i = 0; i < count; ++i)
            {
                auto&  der  = owner.certificates[i];
                size_t size = 0;
                SC_TRY(checkTls(decodeTlsPemBody(bodies[i], der, size) and size >= 260 and der[0] == 0x30 and
                                    der[1] == 0x82 and size == 4u + 256u * der[2] + der[3],
                                TlsError::ServerProvisionCertificate));
                for (size_t j = 0; j < i; ++j)
                    SC_TRY(checkTls(certs[j]->cbCertEncoded != size or memcmp(owner.certificates[j], der, size) != 0,
                                    TlsError::ServerProvisionCertificate));
                certs[i] = createCert(X509_ASN_ENCODING, der, static_cast<DWORD>(size));
                SC_TRY(checkTls(certs[i] != nullptr, TlsError::ServerProvisionCertificate));
                auto& target = i == 0 ? candidate.certificate : owner.intermediates[i - 1];
                target       = {reinterpret_cast<const char*>(der), size};
            }
            if (count > 1)
                candidate.intermediates = {owner.intermediates, count - 1};

            BYTE       bytes[8192];
            const auto wipe = MakeDeferred([&] { SecureZeroMemory(bytes, sizeof(bytes)); });

            size_t length = 0;

            Span<const unsigned char> payload;
            SC_TRY(checkTls(decodeTlsRsaKey(body, bytes, length, payload), TlsError::ServerProvisionKey));
            NCRYPT_PROV_HANDLE opened = 0;
            SC_TRY(checkTls(openProvider(&opened, MS_KEY_STORAGE_PROVIDER, 0) == ERROR_SUCCESS,
                            TlsError::ServerProvisionLookup));
            provider = opened;
            // No parameter list: Software KSP treats this PKCS#8 import as ephemeral.
            NCRYPT_KEY_HANDLE imported = 0;
            SC_TRY(checkTls(importKey(provider, 0, NCRYPT_PKCS8_PRIVATE_KEY_BLOB, nullptr, &imported, bytes,
                                      static_cast<DWORD>(length), NCRYPT_SILENT_FLAG) == ERROR_SUCCESS,
                            TlsError::ServerProvisionKey));
            temporary = imported;
            SC_TRY(checkTls(validRsa(temporary), TlsError::ServerProvisionKey));
            SC_TRY(checkTls(matches(temporary, certs[0]), TlsError::ConnectionSchannelBorrowedIdentityMismatch));

            const size_t chars = strlen(report.name);
            for (size_t i = 0; i < chars; ++i)
                owner.keyName[i] = static_cast<wchar_t>(report.name[i]);
            owner.keyName[chars] = 0;
            candidate.keyName    = StringSpan(Span<const wchar_t>{owner.keyName, chars}, true, StringEncoding::Utf16);
            report.phase         = TlsProvisionPhase::Reconcile;
            if (binding)
                SC_TRY(checkTls(matchesBinding(*binding, report.name, certs[0]), TlsError::ServerProvisionPending));
            SC_TRY(checkTls(reconciled(named), TlsError::ServerProvisionPending));
            report.phase        = TlsProvisionPhase::Lookup;
            const Lookup lookup = named.open(provider, owner.keyName);
            const bool   creating =
                not binding and lookup == Lookup::Absent and persistence == TlsPersistence::AllowIfRequired;
            if (creating)
            {
                SC_TRY(createMissing(named, report, certs[0]));
                if (not report.cleanup)
                    return Result(true);
                acquired = named.open(provider, owner.keyName) == Lookup::Found;
            }
            else
                acquired = lookup == Lookup::Found;
            SC_TRY(checkTls(acquired, TlsError::ServerProvisionLookup));
            report.phase = creating ? TlsProvisionPhase::VerifyCreated : TlsProvisionPhase::VerifyExisting;
            DWORD type = 0, usage = 0, exports = 0;
            SC_TRY(checkTls(named.policy(type, usage, exports) and type == 0 and usage == NCRYPT_ALLOW_SIGNING_FLAG and
                                exports == 0,
                            TlsError::ServerProvisionPolicy));
            SC_TRY(checkTls(named.matches(certs[0]), TlsError::ConnectionSchannelBorrowedIdentityMismatch));
            report.disposition =
                creating ? TlsProvisionDisposition::VerifiedCreation : TlsProvisionDisposition::VerifiedReuse;
            return Result(true);
        };

        const Result primary  = validate();
        bool         released = report.cleanup;
        if (acquired and not named.close())
            released = false;
        if (temporary and release(temporary) != ERROR_SUCCESS)
            released = false;
        if (provider and release(provider) != ERROR_SUCCESS)
            released = false;
#if SC_TLS_ENABLE_TEST_HOOKS
        if (provider and failProviderRelease)
            released = false;
#endif
        for (auto cert : certs)
            if (cert and not freeCert(cert))
                released = false;
        report.cleanup = checkTls(released, TlsError::ServerProvisionRelease);
        SC_TRY(primary);
        if (not released)
            return Result(true);
        if (report.disposition == TlsProvisionDisposition::VerifiedCreation)
        {
            report.phase = TlsProvisionPhase::RecordCompletion;
            SC_TRY(checkTls(complete(named), TlsError::ServerProvisionJournal));
        }
        owner.identity = candidate;
        return Result(true);
    }
};
