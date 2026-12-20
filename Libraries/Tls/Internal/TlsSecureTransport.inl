// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT

namespace
{
static Result loadSecureTransport(void*& primary)
{
    primary = loadLibrary("/System/Library/Frameworks/Security.framework/Security");
    SC_TRY(checkTls(primary != nullptr, TlsError::BackendSecurityFrameworkUnavailable));
    SC_TRY(checkTls(hasSymbol(primary, "SSLCreateContext"), TlsError::BackendSecureTransportSymbolMissing));
    SC_TRY(checkTls(hasSymbol(primary, "SSLHandshake"), TlsError::BackendSecureTransportHandshakeSymbolMissing));
    SC_TRY(checkTls(hasSymbol(primary, "SSLSetIOFuncs"), TlsError::BackendSecureTransportIOSymbolMissing));
    SC_TRY(checkTls(hasSymbol(primary, "SSLSetConnection"), TlsError::BackendSecureTransportConnectionSymbolMissing));
    return Result(true);
}

using SecureTransportContextRef    = void*;
using SecureTransportConnectionRef = const void*;
using SecureTransportReadFunction  = int32_t (*)(SecureTransportConnectionRef, void*, size_t*);
using SecureTransportWriteFunction = int32_t (*)(SecureTransportConnectionRef, const void*, size_t*);

enum : int32_t
{
    SecureTransportNoErr                    = 0,
    SecureTransportWouldBlock               = -9803,
    SecureTransportClosedGraceful           = -9805,
    SecureTransportCertChainInvalid         = -9807,
    SecureTransportBadCert                  = -9808,
    SecureTransportUnknownRootCert          = -9812,
    SecureTransportCertExpired              = -9814,
    SecureTransportPeerHandshakeFail        = -9824,
    SecureTransportServerAuthCompleted      = -9841,
    SecureTransportHostNameMismatch         = -9843,
    SecureTransportBadCertStatusResponse    = -9862,
    SecureTransportServerSide               = 0,
    SecureTransportClientSide               = 1,
    SecureTransportStreamType               = 0,
    SecureTransportSessionBreakOnServerAuth = 0,
    SecureTransportProtocolUnknown          = 0,
    SecureTransportProtocolTLS12            = 8,
    CoreFoundationStringEncodingUTF8        = 0x08000100,
};

using SecureTransportCreateContextFunction = SecureTransportContextRef (*)(void*, int32_t, int32_t);
using SecureTransportSetIOFuncsFunction    = int32_t (*)(SecureTransportContextRef, SecureTransportReadFunction,
                                                      SecureTransportWriteFunction);
using SecureTransportSetConnectionFunction = int32_t (*)(SecureTransportContextRef, SecureTransportConnectionRef);

using SecureTransportSetPeerDomainNameFunction  = int32_t (*)(SecureTransportContextRef, const char*, size_t);
using SecureTransportSetSessionOptionFunction   = int32_t (*)(SecureTransportContextRef, int32_t, unsigned char);
using SecureTransportSetProtocolVersionFunction = int32_t (*)(SecureTransportContextRef, int32_t);
using SecureTransportCopyPeerTrustFunction      = int32_t (*)(SecureTransportContextRef, void**);
using SecureTransportSetCertificateFunction     = int32_t (*)(SecureTransportContextRef, const void*);

using SecurityTrustSetAnchorsFunction     = int32_t (*)(void*, const void*);
using SecurityTrustSetAnchorsOnlyFunction = int32_t (*)(void*, unsigned char);
using SecurityTrustEvaluateFunction       = bool (*)(void*, const void**);
using CoreFoundationErrorGetCodeFunction  = long (*)(const void*);

using SecureTransportHandshakeFunction   = int32_t (*)(SecureTransportContextRef);
using SecureTransportReadRecordFunction  = int32_t (*)(SecureTransportContextRef, void*, size_t, size_t*);
using SecureTransportWriteRecordFunction = int32_t (*)(SecureTransportContextRef, const void*, size_t, size_t*);
using SecureTransportCloseFunction       = int32_t (*)(SecureTransportContextRef);
using SecureTransportGetVersionFunction  = int32_t (*)(SecureTransportContextRef, int32_t*);

using CoreFoundationDataCreateFunction         = const void* (*)(const void*, const unsigned char*, long);
using CoreFoundationStringCreateFunction       = const void* (*)(const void*, const unsigned char*, long, uint32_t,
                                                           unsigned char);
using CoreFoundationDictionaryCreateFunction   = const void* (*)(const void*, const void**, const void**, long,
                                                               const void*, const void*);
using CoreFoundationArrayCreateMutableFunction = void* (*)(const void*, long, const void*);
using CoreFoundationArrayAppendValueFunction   = void (*)(void*, const void*);
using CoreFoundationArrayGetCountFunction      = long (*)(const void*);
using CoreFoundationArrayGetValueFunction      = const void* (*)(const void*, long);
using CoreFoundationDictionaryGetValueFunction = const void* (*)(const void*, const void*);
using CoreFoundationReleaseFunction            = void (*)(const void*);
using SecurityItemImportFunction   = int32_t (*)(const void*, const void*, uint32_t*, uint32_t*, uint32_t, const void*,
                                               void*, const void**);
using SecurityPkcs12ImportFunction = int32_t (*)(const void*, const void*, const void**);

enum : uint32_t
{
    SecurityFormatPEMSequence = 10,
    SecurityItemTypeAggregate = 5,
};

static void updateSecureTransportConnectionInfo(TlsBackendInfo& info, SecureTransportContextRef context,
                                                void* getVersionSymbol)
{
    if (getVersionSymbol == nullptr)
    {
        return;
    }
    int32_t protocol = SecureTransportProtocolUnknown;
    if (tlsFunction<SecureTransportGetVersionFunction>(getVersionSymbol)(context, &protocol) != SecureTransportNoErr)
    {
        return;
    }
    switch (protocol)
    {
    case SecureTransportProtocolTLS12:
        info.negotiatedVersion  = TlsVersion::TLS12;
        info.negotiatedProtocol = "TLSv1.2";
        break;
    default: break;
    }
}

static TlsError secureTransportHandshakeError(int32_t status, TlsError fallback)
{
    switch (status)
    {
    case SecureTransportCertChainInvalid:
    case SecureTransportUnknownRootCert: return TlsError::ConnectionSecureTransportPeerCertificateNotTrusted;
    case SecureTransportBadCert: return TlsError::ConnectionSecureTransportPeerCertificateInvalid;
    case SecureTransportCertExpired: return TlsError::ConnectionSecureTransportPeerCertificateExpired;
    case SecureTransportHostNameMismatch: return TlsError::ConnectionSecureTransportPeerCertificateNameMismatch;
    case SecureTransportBadCertStatusResponse:
        return TlsError::ConnectionSecureTransportPeerCertificateStatusResponseInvalid;
    case SecureTransportPeerHandshakeFail: return TlsError::ConnectionSecureTransportPeerHandshakeFailed;
    default: return fallback;
    }
}

// Restrict the envelope before SecItemImport: keys can otherwise trigger passphrase UI.
// Security.framework remains responsible for Base64/DER and certificate validation.
template <size_t Begin, size_t End>
static size_t countApplePemItems(Span<const char>  certificates, const char (&begin)[Begin], const char (&end)[End],
                                 Span<const char>* body = nullptr)
{

    size_t offset = 0;
    size_t count  = 0;

    auto skipWhitespace = [&]
    {
        while (offset < certificates.sizeInBytes())
        {
            const char value = certificates[offset];
            if (value != ' ' and value != '\t' and value != '\r' and value != '\n')
                break;
            ++offset;
        }
    };
    skipWhitespace();
    while (offset < certificates.sizeInBytes())
    {
        if (certificates.sizeInBytes() - offset < sizeof(begin) - 1 or
            memcmp(certificates.data() + offset, begin, sizeof(begin) - 1) != 0)
            return false;
        offset += sizeof(begin) - 1;
        const size_t start = offset;
        while (offset < certificates.sizeInBytes() and certificates[offset] != '-')
        {
            const char value = certificates[offset++];
            if (not((value >= 'A' and value <= 'Z') or (value >= 'a' and value <= 'z') or
                    (value >= '0' and value <= '9') or value == '+' or value == '/' or value == '=' or value == ' ' or
                    value == '\t' or value == '\r' or value == '\n'))
                return false;
        }
        if (certificates.sizeInBytes() - offset < sizeof(end) - 1 or
            memcmp(certificates.data() + offset, end, sizeof(end) - 1) != 0)
            return false;
        if (body)
            *body = {certificates.data() + start, offset - start};
        offset += sizeof(end) - 1;
        ++count;
        skipWhitespace();
    }
    return count;
}

static bool isCertificatePemSequence(Span<const char> certificates)
{
    return countApplePemItems(certificates, "-----BEGIN CERTIFICATE-----", "-----END CERTIFICATE-----") != 0;
}

template <typename Runtime>
static Result importSecureTransportTrustedRoots(Span<const char> certificates, void*& roots, Runtime& symbols)
{
    const auto dataCreateSymbol = symbols.pCoreFoundationDataCreate;
    const auto itemImportSymbol = symbols.pSecurityItemImport;
    const auto releaseSymbol    = symbols.pCoreFoundationRelease;
    const auto arrayCountSymbol = symbols.pCoreFoundationArrayGetCount;
    SC_TRY(checkTls(not certificates.empty(), TlsError::ConnectionSecureTransportCABufferEmpty));
    SC_TRY(
        checkTls(isCertificatePemSequence(certificates), TlsError::ConnectionSecureTransportCACertificateImportFailed));
    const long certificatesLength = static_cast<long>(certificates.sizeInBytes());
    SC_TRY(checkTls(static_cast<size_t>(certificatesLength) == certificates.sizeInBytes(),
                    TlsError::ConnectionSecureTransportCABufferTooLarge));
    SC_TRY(checkTls(dataCreateSymbol != nullptr, TlsError::ConnectionCoreFoundationDataSymbolMissing));
    SC_TRY(checkTls(itemImportSymbol != nullptr, TlsError::ConnectionSecurityCertificateImportSymbolMissing));
    SC_TRY(checkTls(releaseSymbol != nullptr, TlsError::ConnectionCoreFoundationReleaseSymbolMissing));
    SC_TRY(checkTls(arrayCountSymbol != nullptr, TlsError::ConnectionSecureTransportCustomTrustSymbolsMissing));

    const auto dataCreate = tlsFunction<CoreFoundationDataCreateFunction>(dataCreateSymbol);
    const auto itemImport = tlsFunction<SecurityItemImportFunction>(itemImportSymbol);
    const auto release    = tlsFunction<CoreFoundationReleaseFunction>(releaseSymbol);

    const void* certificateData =
        symbols.failsForTest(7)
            ? nullptr
            : dataCreate(nullptr, reinterpret_cast<const unsigned char*>(certificates.data()), certificatesLength);
    SC_TRY(checkTls(certificateData != nullptr, TlsError::ConnectionSecureTransportCADataAllocationFailed));

    uint32_t    format    = SecurityFormatPEMSequence;
    uint32_t    itemType  = SecurityItemTypeAggregate;
    const void* rootItems = nullptr;
    int32_t importStatus = symbols.secureTransportCall(14, itemImport, certificateData, nullptr, &format, &itemType, 0u,
                                                       nullptr, nullptr, &rootItems);
#if SC_TLS_ENABLE_TEST_HOOKS
    if (symbols.failsForTest(15) and importStatus == SecureTransportNoErr and rootItems != nullptr)
    {
        ++symbols.importedRootsForTest;
        importStatus = -50;
    }
#endif
    release(certificateData);
    if (importStatus != SecureTransportNoErr or rootItems == nullptr or
        tlsFunction<CoreFoundationArrayGetCountFunction>(arrayCountSymbol)(rootItems) == 0)
    {
        if (rootItems != nullptr)
        {
            release(rootItems);
#if SC_TLS_ENABLE_TEST_HOOKS
            if (symbols.failsForTest(15))
                ++symbols.releasedRootsForTest;
#endif
        }
        return Result::Error(TlsResultCategory, TlsError::ConnectionSecureTransportCACertificateImportFailed);
    }

    roots = const_cast<void*>(rootItems);
    return Result(true);
}

static const TlsConnectionVTable SecureTransportConnectionVTable = {
    &TlsConnectionPrivate::closeSecureTransport,
    &TlsConnectionPrivate::startSecureTransportClient,
    &TlsConnectionPrivate::startSecureTransportServer,
    &TlsConnectionPrivate::consumeSecureTransportEncrypted,
    &TlsConnectionPrivate::produceSecureTransportEncrypted,
    &TlsConnectionPrivate::consumeSecureTransportPlaintext,
    &TlsConnectionPrivate::produceSecureTransportPlaintext,
    &TlsConnectionPrivate::closeSecureTransportNotify,
};
} // namespace

// SecKeyCreateWithData expects PKCS#1. Accept only the unencrypted RSA
// PrivateKeyInfo wrapper, version zero, with no trailing attributes.
static bool appleRsaPayload(Span<const char> body, Span<unsigned char> storage, Span<const unsigned char>& payload)
{
    unsigned bits    = 0;
    unsigned pending = 0;
    unsigned padding = 0;
    size_t   size    = 0;
    for (char c : body)
    {
        if (c == ' ' or c == '\t' or c == '\n' or c == '\r')
            continue;
        if (c == '=')
        {
            if (++padding > 2)
                return false;
            continue;
        }
        if (padding)
            return false;
        const int value = c >= 'A' and c <= 'Z'   ? c - 'A'
                          : c >= 'a' and c <= 'z' ? c - 'a' + 26
                          : c >= '0' and c <= '9' ? c - '0' + 52
                          : c == '+'              ? 62
                          : c == '/'              ? 63
                                                  : -1;
        if (value < 0)
            return false;
        bits = (bits << 6) | static_cast<unsigned>(value);
        pending += 6;
        if (pending >= 8)
        {
            if (size == storage.sizeInBytes())
                return false;
            pending -= 8;
            storage[size++] = static_cast<unsigned char>(bits >> pending);
        }
    }
    if (pending != padding * 2 or (bits & ((1u << pending) - 1)) != 0)
        return false;

    size_t     offset = 0;
    const auto unwrap = [&](unsigned char tag)
    {
        // RSA-2048 and larger keys use two length octets in both wrappers.
        if (size - offset < 4 or storage[offset] != tag or storage[offset + 1] != 0x82)
            return false;
        const size_t length = static_cast<size_t>(storage[offset + 2]) * 256 + storage[offset + 3];
        offset += 4;
        return length >= 256 and length == size - offset;
    };
    static constexpr unsigned char rsa[] = {2, 1, 0, 0x30, 13, 6, 9, 0x2a, 0x86, 0x48, 0x86, 0xf7, 13, 1, 1, 1, 5, 0};
    if (not unwrap(0x30) or size - offset < sizeof(rsa) or memcmp(storage.data() + offset, rsa, sizeof(rsa)) != 0)
        return false;
    offset += sizeof(rsa);
    if (not unwrap(4))
        return false;
    payload = {storage.data() + offset, size - offset};
    return unwrap(0x30);
}

Result importApplePem(void* security, void* foundation, const TlsCertificateChain& input, const void*& identity,
                      const void*& chain)
{
    const auto count =
        countApplePemItems(input.pemCertificateChain, "-----BEGIN CERTIFICATE-----", "-----END CERTIFICATE-----");
    SC_TRY(checkTls(count != 0, TlsError::ApplePemCertificateInvalid));
    Span<const char> body;
    SC_TRY(checkTls(
        countApplePemItems(input.pemPrivateKey, "-----BEGIN PRIVATE KEY-----", "-----END PRIVATE KEY-----", &body) == 1,
        TlsError::ApplePemKeyInvalid));

    using CreateIdentity = const void* (*)(const void*, const void*, const void*);
    using GetType        = unsigned long (*)(const void*);
    using TypeID         = unsigned long (*)();
    const auto create    = tlsFunction<CreateIdentity>(loadSymbol(security, "SecIdentityCreate"));
    const auto import    = tlsFunction<SecurityItemImportFunction>(loadSymbol(security, "SecItemImport"));
    using CreateKey      = const void* (*)(const void*, const void*, const void**);
    const auto keyCreate = tlsFunction<CreateKey>(loadSymbol(security, "SecKeyCreateWithData"));
    const auto dictionary =
        tlsFunction<CoreFoundationDictionaryCreateFunction>(loadSymbol(foundation, "CFDictionaryCreate"));
    const auto certType = tlsFunction<TypeID>(loadSymbol(security, "SecCertificateGetTypeID"));
    const auto type     = tlsFunction<GetType>(loadSymbol(foundation, "CFGetTypeID"));
    const auto data     = tlsFunction<CoreFoundationDataCreateFunction>(loadSymbol(foundation, "CFDataCreate"));
    const auto release  = tlsFunction<CoreFoundationReleaseFunction>(loadSymbol(foundation, "CFRelease"));
    const auto length   = tlsFunction<CoreFoundationArrayGetCountFunction>(loadSymbol(foundation, "CFArrayGetCount"));
    const auto at = tlsFunction<CoreFoundationArrayGetValueFunction>(loadSymbol(foundation, "CFArrayGetValueAtIndex"));
    SC_TRY(checkTls(create and import and keyCreate and dictionary and certType and type and data and release and
                        length and at,
                    TlsError::ApplePemSymbolsMissing));

    // Restrict both PEM envelopes before asking Security to decode. A null
    // keychain keeps the returned objects in memory; no passphrase UI is requested.
    const auto decode = [&](Span<const char> pem, const void*& items) -> bool
    {
        const auto bytes =
            data(nullptr, reinterpret_cast<const unsigned char*>(pem.data()), static_cast<long>(pem.sizeInBytes()));
        if (not bytes)
            return false;
        uint32_t   format = SecurityFormatPEMSequence;
        uint32_t   kind   = SecurityItemTypeAggregate;
        const auto status = import(bytes, nullptr, &format, &kind, 0, nullptr, nullptr, &items);
        release(bytes);
        return status == 0 and items != nullptr;
    };
    const void* certificates = nullptr;
    const auto  cleanup      = MakeDeferred(
        [&]
        {
            if (certificates)
                release(certificates);
        });
    SC_TRY(
        checkTls(decode(input.pemCertificateChain, certificates) and length(certificates) == static_cast<long>(count),
                 TlsError::ApplePemCertificateInvalid));
    for (long i = 0; i < length(certificates); ++i)
    {
        SC_TRY(checkTls(type(at(certificates, i)) == certType(), TlsError::ApplePemCertificateInvalid));
    }
    const auto attribute = [&](const char* name) -> const void*
    {
        const auto symbol = loadSymbol(security, name);
        return symbol ? *static_cast<const void* const*>(symbol) : nullptr;
    };
    const void* names[]  = {attribute("kSecAttrKeyType"), attribute("kSecAttrKeyClass")};
    const void* values[] = {attribute("kSecAttrKeyTypeRSA"), attribute("kSecAttrKeyClassPrivate")};
    SC_TRY(checkTls(names[0] and names[1] and values[0] and values[1], TlsError::ApplePemSymbolsMissing));
    const auto attributes = dictionary(nullptr, names, values, 2, nullptr, nullptr);
    SC_TRY(checkTls(attributes != nullptr, TlsError::ApplePemKeyInvalid));
    const auto    releaseAttributes = MakeDeferred([&] { release(attributes); });
    unsigned char storage[8192];
    const auto    wipe = MakeDeferred(
        [&]
        {
            volatile unsigned char* bytes = storage;
            for (size_t i = 0; i < sizeof(storage); ++i)
                bytes[i] = 0;
        });
    Span<const unsigned char> payload;
    SC_TRY(checkTls(appleRsaPayload(body, storage, payload), TlsError::ApplePemKeyInvalid));
    const auto der = data(nullptr, payload.data(), static_cast<long>(payload.sizeInBytes()));
    SC_TRY(checkTls(der != nullptr, TlsError::ApplePemKeyInvalid));
    const auto key = keyCreate(der, attributes, nullptr);
    release(der);
    SC_TRY(checkTls(key != nullptr, TlsError::ApplePemKeyInvalid));
    identity = create(nullptr, at(certificates, 0), key);
    release(key);
    SC_TRY(checkTls(identity != nullptr, TlsError::ApplePemIdentityInvalid));
    chain        = certificates;
    certificates = nullptr;
    return Result(true);
}

Result TlsBackend::Internal::loadSecureTransportRuntime()
{
    SC_TRY(loadSecureTransport(primaryLibrary));
    secondaryLibrary        = loadLibrary("/System/Library/Frameworks/CoreFoundation.framework/CoreFoundation");
    const auto loadSecurity = [this](const char* name)
    { return findProviderSymbol(TlsBackendKind::SecureTransport, primaryLibrary, name); };
    const auto loadFoundation = [this](const char* name)
    { return findProviderSymbol(TlsBackendKind::SecureTransport, secondaryLibrary, name); };
    const auto readObject = [](const void* symbol) -> const void*
    { return symbol == nullptr ? nullptr : *static_cast<const void* const*>(symbol); };

    pSecureTransportCreateContext           = loadSecurity("SSLCreateContext");
    pSecureTransportSetIOFuncs              = loadSecurity("SSLSetIOFuncs");
    pSecureTransportSetConnection           = loadSecurity("SSLSetConnection");
    pSecureTransportSetPeerDomainName       = loadSecurity("SSLSetPeerDomainName");
    pSecureTransportSetSessionOption        = loadSecurity("SSLSetSessionOption");
    pSecureTransportSetProtocolVersionMin   = loadSecurity("SSLSetProtocolVersionMin");
    pSecureTransportSetProtocolVersionMax   = loadSecurity("SSLSetProtocolVersionMax");
    pSecureTransportCopyPeerTrust           = loadSecurity("SSLCopyPeerTrust");
    pSecureTransportSetCertificate          = loadSecurity("SSLSetCertificate");
    pSecurityTrustSetAnchors                = loadSecurity("SecTrustSetAnchorCertificates");
    pSecurityTrustSetAnchorsOnly            = loadSecurity("SecTrustSetAnchorCertificatesOnly");
    pSecurityTrustEvaluate                  = loadSecurity("SecTrustEvaluateWithError");
    pCoreFoundationErrorGetCode             = loadFoundation("CFErrorGetCode");
    pSecureTransportHandshake               = loadSecurity("SSLHandshake");
    pSecureTransportRead                    = loadSecurity("SSLRead");
    pSecureTransportWrite                   = loadSecurity("SSLWrite");
    pSecureTransportClose                   = loadSecurity("SSLClose");
    pSecureTransportGetVersion              = loadSecurity("SSLGetNegotiatedProtocolVersion");
    pCoreFoundationDataCreate               = loadFoundation("CFDataCreate");
    pCoreFoundationStringCreate             = loadFoundation("CFStringCreateWithBytes");
    pCoreFoundationDictionaryCreate         = loadFoundation("CFDictionaryCreate");
    pCoreFoundationDictionaryGetValue       = loadFoundation("CFDictionaryGetValue");
    pCoreFoundationArrayCreateMutable       = loadFoundation("CFArrayCreateMutable");
    pCoreFoundationArrayAppendValue         = loadFoundation("CFArrayAppendValue");
    pCoreFoundationArrayGetCount            = loadFoundation("CFArrayGetCount");
    pCoreFoundationArrayGetValue            = loadFoundation("CFArrayGetValueAtIndex");
    pCoreFoundationRelease                  = loadFoundation("CFRelease");
    pCoreFoundationArrayCallbacks           = loadFoundation("kCFTypeArrayCallBacks");
    pCoreFoundationDictionaryKeyCallbacks   = loadFoundation("kCFTypeDictionaryKeyCallBacks");
    pCoreFoundationDictionaryValueCallbacks = loadFoundation("kCFTypeDictionaryValueCallBacks");
    pCoreFoundationBooleanTrue              = readObject(loadFoundation("kCFBooleanTrue"));
    pSecurityItemImport                     = loadSecurity("SecItemImport");
    pSecurityPkcs12Import                   = loadSecurity("SecPKCS12Import");
    pSecurityImportPassphrase               = readObject(loadSecurity("kSecImportExportPassphrase"));
    pSecurityImportToMemoryOnly             = readObject(loadSecurity("kSecImportToMemoryOnly"));
    pSecurityImportIdentity                 = readObject(loadSecurity("kSecImportItemIdentity"));
    pSecurityImportCertificateChain         = readObject(loadSecurity("kSecImportItemCertChain"));

    SC_TRY(checkTls(pSecureTransportCreateContext != nullptr, TlsError::BackendSecureTransportContextSymbolMissing));
    SC_TRY(checkTls(pSecureTransportSetIOFuncs != nullptr, TlsError::BackendSecureTransportIOSymbolMissing));
    SC_TRY(checkTls(pSecureTransportSetConnection != nullptr, TlsError::BackendSecureTransportConnectionSymbolMissing));
    SC_TRY(checkTls(pSecureTransportSetProtocolVersionMin != nullptr,
                    TlsError::BackendSecureTransportMinimumVersionSymbolMissing));
    SC_TRY(checkTls(pSecureTransportSetProtocolVersionMax != nullptr,
                    TlsError::BackendSecureTransportMaximumVersionSymbolMissing));
    SC_TRY(checkTls(pSecureTransportHandshake != nullptr, TlsError::BackendSecureTransportHandshakeSymbolMissing));
    SC_TRY(checkTls(pSecureTransportRead != nullptr, TlsError::BackendSecureTransportReadSymbolMissing));
    SC_TRY(checkTls(pSecureTransportWrite != nullptr, TlsError::BackendSecureTransportWriteSymbolMissing));
    SC_TRY(checkTls(pSecureTransportClose != nullptr, TlsError::BackendSecureTransportCloseSymbolMissing));
    SC_TRY(checkTls(pSecureTransportGetVersion != nullptr, TlsError::BackendSecureTransportVersionSymbolMissing));
    SC_TRY(checkTls(pCoreFoundationRelease != nullptr, TlsError::BackendCoreFoundationReleaseSymbolMissing));
    SC_TRY(
        checkTls(pSecureTransportSetCertificate != nullptr, TlsError::BackendSecureTransportCertificateSymbolMissing));
    SC_TRY(checkTls(pCoreFoundationDataCreate != nullptr, TlsError::BackendCoreFoundationDataSymbolMissing));
    SC_TRY(checkTls(pCoreFoundationStringCreate != nullptr, TlsError::BackendCoreFoundationStringSymbolMissing));
    SC_TRY(
        checkTls(pCoreFoundationDictionaryCreate != nullptr, TlsError::BackendCoreFoundationDictionarySymbolMissing));
    SC_TRY(checkTls(pCoreFoundationDictionaryGetValue != nullptr,
                    TlsError::BackendCoreFoundationDictionaryLookupSymbolMissing));
    SC_TRY(checkTls(pCoreFoundationArrayCreateMutable != nullptr,
                    TlsError::BackendCoreFoundationArrayCreationSymbolMissing));
    SC_TRY(
        checkTls(pCoreFoundationArrayAppendValue != nullptr, TlsError::BackendCoreFoundationArrayAppendSymbolMissing));
    SC_TRY(checkTls(pCoreFoundationArrayGetCount != nullptr, TlsError::BackendCoreFoundationArrayCountSymbolMissing));
    SC_TRY(checkTls(pCoreFoundationArrayGetValue != nullptr, TlsError::BackendCoreFoundationArrayValueSymbolMissing));
    SC_TRY(checkTls(pCoreFoundationArrayCallbacks != nullptr, TlsError::BackendCoreFoundationArrayCallbacksMissing));
    SC_TRY(checkTls(pCoreFoundationDictionaryKeyCallbacks != nullptr and
                        pCoreFoundationDictionaryValueCallbacks != nullptr,
                    TlsError::BackendCoreFoundationDictionaryCallbacksMissing));
    SC_TRY(checkTls(pSecurityPkcs12Import != nullptr, TlsError::BackendSecurityPKCS12ImportSymbolMissing));
    SC_TRY(checkTls(pSecurityImportPassphrase != nullptr and pSecurityImportIdentity != nullptr and
                        pSecurityImportCertificateChain != nullptr,
                    TlsError::BackendSecurityPKCS12KeySymbolsMissing));
    return Result(true);
}

int32_t TlsBackend::Internal::secureTransportHandshake(void* context) const
{
    if (failsForTest(5))
        return SecureTransportNoErr;
    const int32_t status = tlsFunction<SecureTransportHandshakeFunction>(pSecureTransportHandshake)(context);
    return failsForTest(4) and status == SecureTransportServerAuthCompleted ? SecureTransportNoErr : status;
}

int32_t TlsConnectionPrivate::secureTransportReadCallback(const void* transport, void* data, size_t* dataLength)
{
    TlsConnection* connection = reinterpret_cast<TlsConnection*>(const_cast<void*>(transport));
    if (connection == nullptr or data == nullptr or dataLength == nullptr)
    {
        return SecureTransportWouldBlock;
    }
    const size_t requested = *dataLength;
    *dataLength            = 0;
    if (requested == 0)
    {
        return SecureTransportWouldBlock;
    }
    const size_t available =
        connection->internal.get().buffered().inputSize - connection->internal.get().buffered().inputOffset;
    if (available == 0)
    {
        return SecureTransportWouldBlock;
    }
    const size_t toCopy = available < requested ? available : requested;
    memcpy(data, connection->internal.get().buffered().inputStorage + connection->internal.get().buffered().inputOffset,
           toCopy);
    connection->internal.get().buffered().inputOffset += toCopy;
    if (connection->internal.get().buffered().inputOffset >= connection->internal.get().buffered().inputSize)
    {
        connection->internal.get().buffered().inputOffset = 0;
        connection->internal.get().buffered().inputSize   = 0;
    }
    *dataLength = toCopy;
    return toCopy == requested ? SecureTransportNoErr : SecureTransportWouldBlock;
}

int32_t TlsConnectionPrivate::secureTransportWriteCallback(const void* transport, const void* data, size_t* dataLength)
{
    TlsConnection* connection = reinterpret_cast<TlsConnection*>(const_cast<void*>(transport));
    if (connection == nullptr or data == nullptr or dataLength == nullptr)
    {
        return SecureTransportWouldBlock;
    }
    const size_t requested = *dataLength;
    *dataLength            = 0;
    if (requested == 0)
    {
        return SecureTransportNoErr;
    }
    compactTlsQueue(connection->internal.get().buffered().outputStorage,
                    connection->internal.get().buffered().outputOffset,
                    connection->internal.get().buffered().outputSize);
    const size_t available = GnuTLSOutputStorageSize - connection->internal.get().buffered().outputSize;
    if (available == 0)
    {
        return SecureTransportWouldBlock;
    }
    const size_t toCopy = available < requested ? available : requested;
    memcpy(connection->internal.get().buffered().outputStorage + connection->internal.get().buffered().outputSize, data,
           toCopy);
    connection->internal.get().buffered().outputSize += toCopy;
    *dataLength = toCopy;
    return toCopy == requested ? SecureTransportNoErr : SecureTransportWouldBlock;
}

void TlsConnectionPrivate::closeSecureTransport()
{
    if (backendSession != nullptr and backend->internal.get().pSecureTransportClose != nullptr)
    {
        (void)tlsFunction<SecureTransportCloseFunction>(backend->internal.get().pSecureTransportClose)(
            static_cast<SecureTransportContextRef>(backendSession));
    }
    if (backendSession != nullptr and backend->internal.get().pCoreFoundationRelease != nullptr)
    {
        tlsFunction<CoreFoundationReleaseFunction>(backend->internal.get().pCoreFoundationRelease)(backendSession);
    }
    if (backendContext != nullptr and backend->internal.get().pCoreFoundationRelease != nullptr)
    {
        tlsFunction<CoreFoundationReleaseFunction>(backend->internal.get().pCoreFoundationRelease)(backendContext);
    }
}

Result TlsConnectionPrivate::verifySecureTransportPeer()
{
    if (internal.get().buffered().verificationDisabled)
        return Result(true);

    bool       verified    = false;
    const auto markFailure = MakeDeferred(
        [&]
        {
            if (not verified)
                state = TlsConnectionState::Error;
        });
    SC_TRY(checkTls(internal.get().buffered().customTrustRequired and backendContext != nullptr,
                    TlsError::ConnectionSecureTransportAuthenticationNotVerified));
    const auto&   symbols    = backend->internal.get();
    const auto    release    = tlsFunction<CoreFoundationReleaseFunction>(symbols.pCoreFoundationRelease);
    void*         trust      = nullptr;
    const int32_t copyStatus = symbols.secureTransportCall(
        1, tlsFunction<SecureTransportCopyPeerTrustFunction>(symbols.pSecureTransportCopyPeerTrust),
        static_cast<SecureTransportContextRef>(backendSession), &trust);
    const auto releaseTrust = MakeDeferred(
        [&]
        {
            if (trust != nullptr)
                release(trust);
        });
    SC_TRY(checkTls(copyStatus == SecureTransportNoErr and trust != nullptr,
                    TlsError::ConnectionSecureTransportPeerTrustCopyFailed));
    SC_TRY(checkTls(
        symbols.secureTransportCall(2, tlsFunction<SecurityTrustSetAnchorsFunction>(symbols.pSecurityTrustSetAnchors),
                                    trust, backendContext) == 0,
        TlsError::ConnectionSecureTransportTrustedRootsSetupFailed));
    SC_TRY(checkTls(symbols.secureTransportCall(
                        3, tlsFunction<SecurityTrustSetAnchorsOnlyFunction>(symbols.pSecurityTrustSetAnchorsOnly),
                        trust, true) == 0,
                    TlsError::ConnectionSecureTransportTrustedRootsSetupFailed));
    const void* error   = nullptr;
    const bool  trusted = tlsFunction<SecurityTrustEvaluateFunction>(symbols.pSecurityTrustEvaluate)(trust, &error);
    const auto  releaseError = MakeDeferred(
        [&]
        {
            if (error != nullptr)
                release(error);
        });
    if (not trusted)
    {
        const long code =
            error == nullptr
                ? 0
                : tlsFunction<CoreFoundationErrorGetCodeFunction>(symbols.pCoreFoundationErrorGetCode)(error);
        TlsError failure = TlsError::ConnectionSecureTransportPeerCertificateNotTrusted;
        if (code == -67602 or code == SecureTransportHostNameMismatch)
            failure = TlsError::ConnectionSecureTransportPeerCertificateNameMismatch;
        else if (code == -67818 or code == SecureTransportCertExpired)
            failure = TlsError::ConnectionSecureTransportPeerCertificateExpired;
        else if (code == -67819)
            failure = TlsError::ConnectionSecureTransportPeerCertificateNotYetValid;
        return Result::Error(TlsResultCategory, failure);
    }
    verified                                      = true;
    internal.get().buffered().customTrustVerified = true;
    return Result(true);
}

Result TlsConnectionPrivate::createSecureTransportContext(bool server)
{
    const auto&   symbols = backend->internal.get();
    const auto    create  = tlsFunction<SecureTransportCreateContextFunction>(symbols.pSecureTransportCreateContext);
    const int32_t side    = server ? SecureTransportServerSide : SecureTransportClientSide;
    backendSession        = symbols.failsForTest(6) ? nullptr : create(nullptr, side, SecureTransportStreamType);
    if (backendSession == nullptr)
    {
        state = TlsConnectionState::Error;
        return Result::Error(TlsResultCategory, server ? TlsError::ConnectionSecureTransportServerContextCreationFailed
                                                       : TlsError::ConnectionSecureTransportContextCreationFailed);
    }
    return Result(true);
}

Result TlsConnectionPrivate::setupSecureTransportIO(TlsError ioError, TlsError connectionError)
{
    const auto& symbols      = backend->internal.get();
    const auto  context      = static_cast<SecureTransportContextRef>(backendSession);
    const auto  setIO        = tlsFunction<SecureTransportSetIOFuncsFunction>(symbols.pSecureTransportSetIOFuncs);
    const auto setConnection = tlsFunction<SecureTransportSetConnectionFunction>(symbols.pSecureTransportSetConnection);
    SC_TRY(checkTls(symbols.secureTransportCall(8, setIO, context, secureTransportReadCallback,
                                                secureTransportWriteCallback) == SecureTransportNoErr,
                    ioError));
    return checkTls(symbols.secureTransportCall(9, setConnection, context, connection) == SecureTransportNoErr,
                    connectionError);
}

Result TlsConnectionPrivate::setupSecureTransportVersions(TlsError minimumError, TlsError maximumError)
{
    const auto& symbols = backend->internal.get();
    const auto  context = static_cast<SecureTransportContextRef>(backendSession);
    const auto  setMin =
        tlsFunction<SecureTransportSetProtocolVersionFunction>(symbols.pSecureTransportSetProtocolVersionMin);
    const auto setMax =
        tlsFunction<SecureTransportSetProtocolVersionFunction>(symbols.pSecureTransportSetProtocolVersionMax);
    SC_TRY(
        checkTls(symbols.secureTransportCall(11, setMin, context, SecureTransportProtocolTLS12) == SecureTransportNoErr,
                 minimumError));
    return checkTls(symbols.secureTransportCall(12, setMax, context, SecureTransportProtocolTLS12) ==
                        SecureTransportNoErr,
                    maximumError);
}

Result TlsConnectionPrivate::startSecureTransportClient(const TlsClientOptions& options)
{
    SC_TRY(checkTls(state == TlsConnectionState::Idle, TlsError::ConnectionConnectionAlreadyStarted));
    if (options.verifyMode != TlsVerifyMode::InsecureNoVerify and options.serverName.isEmpty())
    {
        state = TlsConnectionState::Error;
        return Result::Error(TlsResultCategory, TlsError::ConnectionSecureTransportVerifiedClientRequiresServerName);
    }
    SC_TRY(checkTls(options.serverName.isEmpty() or options.serverName.getEncoding() != StringEncoding::Utf16,
                    TlsError::ConnectionSecureTransportServerNameNotUTF16));
    SC_TRY(checkTls(options.serverName.isEmpty() or options.serverName.isNullTerminated(),
                    TlsError::ConnectionSecureTransportServerNameNullTerminated));
    SC_TRY(checkTls(options.caCertificatesPath.isEmpty(),
                    TlsError::ConnectionSecureTransportCAFilePathsAreNotImplementedYet));
    SC_TRY(checkTls(options.certificate.pemCertificateChain.empty() and options.certificate.pemPrivateKey.empty(),
                    TlsError::ConnectionSecureTransportClientCertificatesAreNotImplementedYet));
    SC_TRY(checkTls(options.alpnProtocols.empty(), TlsError::ConnectionSecureTransportALPNNotImplementedYet));
    SC_TRY(checkTls(options.minimumVersion == TlsVersion::TLS12,
                    TlsError::ConnectionSecureTransportMinimumTLSVersionNotSupported));
    SC_TRY(checkTls(options.maximumVersion == TlsVersion::Unknown or options.maximumVersion == TlsVersion::TLS12,
                    TlsError::ConnectionSecureTransportMaximumTLSVersionNotSupported));

    auto&      symbols = backend->internal.get();
    const auto release = tlsFunction<CoreFoundationReleaseFunction>(symbols.pCoreFoundationRelease);
    SC_TRY(createSecureTransportContext(false));
    const auto context = static_cast<SecureTransportContextRef>(backendSession);

    bool       started        = false;
    const auto cleanupFailure = MakeDeferred(
        [&]
        {
            if (started)
                return;
            state = TlsConnectionState::Error;
            if (backendSession != nullptr)
                release(backendSession);
            if (backendContext != nullptr)
                release(backendContext);
            backendSession = nullptr;
            backendContext = nullptr;
        });

    SC_TRY(setupSecureTransportIO(TlsError::ConnectionSecureTransportIOSetupFailed,
                                  TlsError::ConnectionSecureTransportConnectionSetupFailed));
    if (not options.serverName.isEmpty())
    {
        SC_TRY(checkTls(symbols.pSecureTransportSetPeerDomainName != nullptr,
                        TlsError::ConnectionSecureTransportServerNameSymbolMissing));
        const int32_t status = symbols.secureTransportCall(
            10, tlsFunction<SecureTransportSetPeerDomainNameFunction>(symbols.pSecureTransportSetPeerDomainName),
            context, options.serverName.bytesWithoutTerminator(), options.serverName.sizeInBytes());
        if (status != SecureTransportNoErr)
        {
            return Result::Error(TlsResultCategory, TlsError::ConnectionSecureTransportServerNameSetupFailed);
        }
    }
    internal.get().buffered().verificationDisabled = options.verifyMode == TlsVerifyMode::InsecureNoVerify;
    if (not options.caCertificates.empty() and not internal.get().buffered().verificationDisabled)
    {
        SC_TRY(checkTls(
            symbols.pSecureTransportCopyPeerTrust != nullptr and symbols.pSecurityTrustSetAnchors != nullptr and
                symbols.pSecurityTrustSetAnchorsOnly != nullptr and symbols.pSecurityTrustEvaluate != nullptr and
                symbols.pCoreFoundationErrorGetCode != nullptr,
            TlsError::ConnectionSecureTransportCustomTrustSymbolsMissing));
        SC_TRY(importSecureTransportTrustedRoots(options.caCertificates, backendContext, symbols));
        internal.get().buffered().customTrustRequired = true;
    }
    if (internal.get().buffered().verificationDisabled or internal.get().buffered().customTrustRequired)
    {
        SC_TRY(checkTls(symbols.pSecureTransportSetSessionOption != nullptr,
                        TlsError::ConnectionSecureTransportSessionOptionSymbolMissing));
        const int32_t status = symbols.secureTransportCall(
            13, tlsFunction<SecureTransportSetSessionOptionFunction>(symbols.pSecureTransportSetSessionOption), context,
            SecureTransportSessionBreakOnServerAuth, true);
        if (status != SecureTransportNoErr)
        {
            return Result::Error(TlsResultCategory, TlsError::ConnectionSecureTransportVerificationSetupFailed);
        }
    }
    SC_TRY(setupSecureTransportVersions(TlsError::ConnectionSecureTransportMinimumVersionSetupFailed,
                                        TlsError::ConnectionSecureTransportMaximumVersionSetupFailed));

    state = TlsConnectionState::Handshaking;

    int32_t status = symbols.secureTransportHandshake(context);
    if (status == SecureTransportServerAuthCompleted)
    {
        SC_TRY(verifySecureTransportPeer());
        status = symbols.secureTransportHandshake(context);
    }
    if (status == SecureTransportNoErr)
    {
        if (internal.get().buffered().customTrustRequired and not internal.get().buffered().customTrustVerified)
        {
            state = TlsConnectionState::Error;
            return Result::Error(TlsResultCategory, TlsError::ConnectionSecureTransportAuthenticationNotVerified);
        }
        state = TlsConnectionState::Connected;
        updateSecureTransportConnectionInfo(info, context, symbols.pSecureTransportGetVersion);
    }
    else if (status != SecureTransportWouldBlock)
    {
        return Result::Error(TlsResultCategory, secureTransportHandshakeError(
                                                    status, TlsError::ConnectionSecureTransportClientHandshakeFailed));
    }
    started = true;
    return Result(true);
}

Result TlsConnectionPrivate::startSecureTransportServer(const TlsServerOptions& options)
{
    SC_TRY(checkTls(state == TlsConnectionState::Idle, TlsError::ConnectionConnectionAlreadyStarted));
    SC_TRY(checkTls(options.minimumVersion == TlsVersion::TLS12,
                    TlsError::ConnectionSecureTransportMinimumTLSVersionNotSupported));
    SC_TRY(checkTls(options.maximumVersion == TlsVersion::Unknown or options.maximumVersion == TlsVersion::TLS12,
                    TlsError::ConnectionSecureTransportMaximumTLSVersionNotSupported));
    const bool pem =
        not options.certificate.pemCertificateChain.empty() or not options.certificate.pemPrivateKey.empty();
    SC_TRY(checkTls(pem or not options.pkcs12Identity.data.empty(),
                    TlsError::ConnectionSecureTransportPKCS12IdentityEmpty));
    SC_TRY(checkTls(not pem or (options.pkcs12Identity.data.empty() and options.pkcs12Identity.password.isEmpty()),
                    TlsError::ServerIdentityInvalid));
    SC_TRY(checkTls(options.pkcs12Identity.password.getEncoding() != StringEncoding::Utf16,
                    TlsError::ConnectionSecureTransportPKCS12PasswordNotUTF16));
    SC_TRY(checkTls(options.alpnProtocols.empty(), TlsError::ConnectionSecureTransportServerALPNNotImplementedYet));
    SC_TRY(checkTls(options.caCertificates.empty() and options.caCertificatesPath.isEmpty(),
                    TlsError::ConnectionSecureTransportServerCustomCACertificatesAreNotImplementedYet));
    SC_TRY(checkTls(options.serverNameCertificates.empty(),
                    TlsError::ConnectionSecureTransportSNICertificateSelectionNotImplementedYet));
    SC_TRY(checkTls(options.verifyMode != TlsVerifyMode::VerifyPeer,
                    TlsError::ConnectionSecureTransportClientCertificateVerificationNotImplementedYet));
    const auto& symbols = backend->internal.get();
    SC_TRY(checkTls(symbols.pSecurityImportToMemoryOnly != nullptr and symbols.pCoreFoundationBooleanTrue != nullptr,
                    TlsError::ConnectionSecureTransportMemoryPKCS12ImportUnavailable));

    const auto arrayCreate =
        tlsFunction<CoreFoundationArrayCreateMutableFunction>(symbols.pCoreFoundationArrayCreateMutable);
    const auto arrayAppend =
        tlsFunction<CoreFoundationArrayAppendValueFunction>(symbols.pCoreFoundationArrayAppendValue);
    const auto arrayCount = tlsFunction<CoreFoundationArrayGetCountFunction>(symbols.pCoreFoundationArrayGetCount);
    const auto arrayValue = tlsFunction<CoreFoundationArrayGetValueFunction>(symbols.pCoreFoundationArrayGetValue);
    const auto setCertificate =
        tlsFunction<SecureTransportSetCertificateFunction>(symbols.pSecureTransportSetCertificate);
    const auto release = tlsFunction<CoreFoundationReleaseFunction>(symbols.pCoreFoundationRelease);

    const void* importedItems    = nullptr;
    const void* identity         = nullptr;
    const void* certificateChain = nullptr;
    if (pem)
    {
        SC_TRY(importApplePem(symbols.primaryLibrary, symbols.secondaryLibrary, options.certificate, identity,
                              certificateChain));
    }
    else
    {
        const long identityLength = static_cast<long>(options.pkcs12Identity.data.sizeInBytes());
        SC_TRY(checkTls(static_cast<size_t>(identityLength) == options.pkcs12Identity.data.sizeInBytes(),
                        TlsError::ConnectionSecureTransportPKCS12IdentityTooLarge));
        const long passwordLength = static_cast<long>(options.pkcs12Identity.password.sizeInBytes());
        SC_TRY(checkTls(static_cast<size_t>(passwordLength) == options.pkcs12Identity.password.sizeInBytes(),
                        TlsError::ConnectionSecureTransportPKCS12PasswordTooLarge));

        const auto dataCreate   = tlsFunction<CoreFoundationDataCreateFunction>(symbols.pCoreFoundationDataCreate);
        const auto stringCreate = tlsFunction<CoreFoundationStringCreateFunction>(symbols.pCoreFoundationStringCreate);
        const auto dictionaryCreate =
            tlsFunction<CoreFoundationDictionaryCreateFunction>(symbols.pCoreFoundationDictionaryCreate);
        const auto dictionaryValue =
            tlsFunction<CoreFoundationDictionaryGetValueFunction>(symbols.pCoreFoundationDictionaryGetValue);
        const auto  pkcs12Import = tlsFunction<SecurityPkcs12ImportFunction>(symbols.pSecurityPkcs12Import);
        const void* identityData =
            symbols.failsForTest(7)
                ? nullptr
                : dataCreate(nullptr, reinterpret_cast<const unsigned char*>(options.pkcs12Identity.data.data()),
                             identityLength);
        SC_TRY(checkTls(identityData != nullptr, TlsError::ConnectionSecureTransportPKCS12DataAllocationFailed));

        static constexpr unsigned char EmptyPassword[] = "";
        const unsigned char*           passwordBytes =
            options.pkcs12Identity.password.isEmpty()
                          ? EmptyPassword
                          : reinterpret_cast<const unsigned char*>(options.pkcs12Identity.password.bytesWithoutTerminator());
        const void* passwordString =
            stringCreate(nullptr, passwordBytes, passwordLength, CoreFoundationStringEncodingUTF8, false);
        if (passwordString == nullptr)
        {
            release(identityData);
            return Result::Error(TlsResultCategory, TlsError::ConnectionSecureTransportPKCS12PasswordAllocationFailed);
        }

        const void* keys[]   = {symbols.pSecurityImportPassphrase, symbols.pSecurityImportToMemoryOnly};
        const void* values[] = {passwordString, symbols.pCoreFoundationBooleanTrue};
        const void* importOptions =
            dictionaryCreate(nullptr, keys, values, 2, symbols.pCoreFoundationDictionaryKeyCallbacks,
                             symbols.pCoreFoundationDictionaryValueCallbacks);
        if (importOptions == nullptr)
        {
            release(passwordString);
            release(identityData);
            return Result::Error(TlsResultCategory, TlsError::ConnectionSecureTransportPKCS12OptionsAllocationFailed);
        }

        const int32_t importStatus = pkcs12Import(identityData, importOptions, &importedItems);
        release(importOptions);
        release(passwordString);
        release(identityData);
        if (importStatus != SecureTransportNoErr or importedItems == nullptr or arrayCount(importedItems) == 0)
        {
            if (importedItems != nullptr)
            {
                release(importedItems);
            }
            return Result::Error(TlsResultCategory, TlsError::ConnectionSecureTransportPKCS12IdentityImportFailed);
        }

        const void* importedItem = arrayValue(importedItems, 0);
        identity                 = dictionaryValue(importedItem, symbols.pSecurityImportIdentity);
        if (identity == nullptr)
        {
            release(importedItems);
            return Result::Error(TlsResultCategory, TlsError::ConnectionSecureTransportPKCS12IdentityHasNoPrivateKey);
        }

        certificateChain = dictionaryValue(importedItem, symbols.pSecurityImportCertificateChain);
    }
    const auto releaseItems = MakeDeferred(
        [&]
        {
            if (pem)
            {
                release(identity);
                release(certificateChain);
            }
            else
                release(importedItems);
        });
    const long certificateCount = certificateChain == nullptr ? 0 : arrayCount(certificateChain);
    void*      certificates     = arrayCreate(nullptr, certificateCount, symbols.pCoreFoundationArrayCallbacks);
    if (certificates == nullptr)
    {

        return Result::Error(TlsResultCategory, TlsError::ConnectionSecureTransportCertificateArrayAllocationFailed);
    }
    arrayAppend(certificates, identity);
    for (long idx = 1; idx < certificateCount; ++idx)
    {
        arrayAppend(certificates, arrayValue(certificateChain, idx));
    }

    const Result created = createSecureTransportContext(true);
    if (not created)
    {
        release(certificates);
        return created;
    }
    backendContext     = certificates;
    const auto context = static_cast<SecureTransportContextRef>(backendSession);

    bool       started        = false;
    const auto cleanupFailure = MakeDeferred(
        [&]
        {
            if (started)
                return;
            state = TlsConnectionState::Error;
            release(context);
            release(certificates);
            backendSession = nullptr;
            backendContext = nullptr;
        });
    constexpr auto setupError = TlsError::ConnectionSecureTransportServerSetupFailed;
    SC_TRY(setupSecureTransportIO(setupError, setupError));
    SC_TRY(checkTls(setCertificate(context, certificates) == SecureTransportNoErr, setupError));
    SC_TRY(setupSecureTransportVersions(setupError, setupError));

    state = TlsConnectionState::Handshaking;

    const int32_t status = symbols.secureTransportHandshake(context);
    if (status == SecureTransportNoErr)
    {
        state = TlsConnectionState::Connected;
        updateSecureTransportConnectionInfo(info, context, symbols.pSecureTransportGetVersion);
    }
    else if (status != SecureTransportWouldBlock)
    {
        return Result::Error(TlsResultCategory, secureTransportHandshakeError(
                                                    status, TlsError::ConnectionSecureTransportServerHandshakeFailed));
    }
    started = true;
    return Result(true);
}

Result TlsConnectionPrivate::consumeSecureTransportEncrypted(Span<const char> bytes, size_t& consumed)
{
    SC_TRY(checkTls(backendSession != nullptr, TlsError::ConnectionMissingSecureTransportSession));
    compactTlsQueue(internal.get().buffered().inputStorage, internal.get().buffered().inputOffset,
                    internal.get().buffered().inputSize);
    const size_t available = GnuTLSInputStorageSize - internal.get().buffered().inputSize;
    const size_t toCopy    = available < bytes.sizeInBytes() ? available : bytes.sizeInBytes();
    if (toCopy > 0)
    {
        memcpy(internal.get().buffered().inputStorage + internal.get().buffered().inputSize, bytes.data(), toCopy);
        internal.get().buffered().inputSize += toCopy;
        consumed = toCopy;
    }
    if (state == TlsConnectionState::Handshaking)
    {
        const auto handshake = [&](SecureTransportContextRef context)
        { return backend->internal.get().secureTransportHandshake(context); };
        int32_t status = handshake(static_cast<SecureTransportContextRef>(backendSession));
        if (status == SecureTransportServerAuthCompleted)
        {
            SC_TRY(verifySecureTransportPeer());
            status = handshake(static_cast<SecureTransportContextRef>(backendSession));
        }
        if (status == SecureTransportNoErr)
        {
            if (internal.get().buffered().customTrustRequired and not internal.get().buffered().customTrustVerified)
            {
                state = TlsConnectionState::Error;
                return Result::Error(TlsResultCategory, TlsError::ConnectionSecureTransportAuthenticationNotVerified);
            }
            state = TlsConnectionState::Connected;
            updateSecureTransportConnectionInfo(info, static_cast<SecureTransportContextRef>(backendSession),
                                                backend->internal.get().pSecureTransportGetVersion);
            return Result(true);
        }
        if (status == SecureTransportWouldBlock)
        {
            return Result(true);
        }
        state = TlsConnectionState::Error;
        return Result::Error(TlsResultCategory,
                             secureTransportHandshakeError(status, TlsError::ConnectionSecureTransportHandshakeFailed));
    }
    SC_TRY(checkTls(toCopy > 0 or bytes.empty(), TlsError::ConnectionSecureTransportEncryptedInputStorageFull));
    return Result(true);
}

Result TlsConnectionPrivate::produceSecureTransportEncrypted(Span<char> output, size_t& produced)
{
    if (internal.get().buffered().outputOffset >= internal.get().buffered().outputSize or output.empty())
    {
        if (internal.get().buffered().outputOffset >= internal.get().buffered().outputSize)
        {
            internal.get().buffered().outputOffset = 0;
            internal.get().buffered().outputSize   = 0;
        }
        return Result(true);
    }
    const size_t available = internal.get().buffered().outputSize - internal.get().buffered().outputOffset;
    const size_t toCopy    = available < output.sizeInBytes() ? available : output.sizeInBytes();
    memcpy(output.data(), internal.get().buffered().outputStorage + internal.get().buffered().outputOffset, toCopy);
    internal.get().buffered().outputOffset += toCopy;
    produced = toCopy;
    if (internal.get().buffered().outputOffset >= internal.get().buffered().outputSize)
    {
        internal.get().buffered().outputOffset = 0;
        internal.get().buffered().outputSize   = 0;
    }
    return Result(true);
}

Result TlsConnectionPrivate::consumeSecureTransportPlaintext(Span<const char> bytes, size_t& consumed)
{
    SC_TRY(
        checkTls(state == TlsConnectionState::Connected, TlsError::ConnectionSecureTransportConnectionNotEstablished));
    if (bytes.empty())
    {
        return Result(true);
    }
#if SC_TLS_ENABLE_TEST_HOOKS
    if (internal.get().observeWrites != 0)
    {
        ++internal.get().observedWriteCalls;
        internal.get().observedWriteBytes += bytes.sizeInBytes();
    }
#endif
    size_t  processed = 0;
    int32_t status    = tlsFunction<SecureTransportWriteRecordFunction>(backend->internal.get().pSecureTransportWrite)(
        static_cast<SecureTransportContextRef>(backendSession), bytes.data(), bytes.sizeInBytes(), &processed);
    consumed = processed;
    if (status == SecureTransportNoErr or status == SecureTransportWouldBlock)
    {
        return Result(true);
    }
    state = TlsConnectionState::Error;
    return Result::Error(TlsResultCategory, TlsError::ConnectionSecureTransportPlaintextInputFailed);
}

Result TlsConnectionPrivate::produceSecureTransportPlaintext(Span<char> output, size_t& produced)
{
    SC_TRY(checkTls(state == TlsConnectionState::Connected or state == TlsConnectionState::Closing,
                    TlsError::ConnectionSecureTransportConnectionNotEstablished));
    if (output.empty())
    {
        return Result(true);
    }
    size_t  processed = 0;
    int32_t status    = tlsFunction<SecureTransportReadRecordFunction>(backend->internal.get().pSecureTransportRead)(
        static_cast<SecureTransportContextRef>(backendSession), output.data(), output.sizeInBytes(), &processed);
    produced = processed;
    if (status == SecureTransportNoErr or status == SecureTransportWouldBlock)
    {
        return Result(true);
    }
    if (status == SecureTransportClosedGraceful)
    {
        receivedCloseNotify = true;
        state               = sentCloseNotify ? TlsConnectionState::Closed : TlsConnectionState::Closing;
        return Result(true);
    }
    state = TlsConnectionState::Error;
    return Result::Error(TlsResultCategory, TlsError::ConnectionSecureTransportPlaintextOutputFailed);
}

Result TlsConnectionPrivate::closeSecureTransportNotify(bool& complete)
{
    (void)complete;
    if (backendSession != nullptr and backend->internal.get().pSecureTransportClose != nullptr)
    {
        const int32_t status = tlsFunction<SecureTransportCloseFunction>(backend->internal.get().pSecureTransportClose)(
            static_cast<SecureTransportContextRef>(backendSession));
        if (status != SecureTransportNoErr and status != SecureTransportWouldBlock)
        {
            state = TlsConnectionState::Error;
            return Result::Error(TlsResultCategory, TlsError::ConnectionSecureTransportCloseNotifyFailed);
        }
        complete = status == SecureTransportNoErr;
    }
    else
    {
        complete = true;
    }
    state = TlsConnectionState::Closing;
    return Result(true);
}
