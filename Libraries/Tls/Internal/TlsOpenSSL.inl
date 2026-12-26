// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT

namespace
{
static bool asciiDNSNameEquals(StringSpan lhs, StringSpan rhs)
{
    if (lhs.sizeInBytes() != rhs.sizeInBytes())
    {
        return false;
    }
    for (size_t idx = 0; idx < lhs.sizeInBytes(); ++idx)
    {
        char lhsCharacter = lhs.bytesWithoutTerminator()[idx];
        char rhsCharacter = rhs.bytesWithoutTerminator()[idx];
        if (lhsCharacter >= 'A' and lhsCharacter <= 'Z')
        {
            lhsCharacter = static_cast<char>(lhsCharacter - 'A' + 'a');
        }
        if (rhsCharacter >= 'A' and rhsCharacter <= 'Z')
        {
            rhsCharacter = static_cast<char>(rhsCharacter - 'A' + 'a');
        }
        if (lhsCharacter != rhsCharacter)
        {
            return false;
        }
    }
    return true;
}

#if SC_PLATFORM_WINDOWS
static bool matchesOpenSSLPath(HMODULE module, const wchar_t* expected)
{
    wchar_t     path[1024];
    const DWORD size = ::GetModuleFileNameW(module, path, 1024);
    return size != 0 and size < 1024 and ::CompareStringOrdinal(path, -1, expected, -1, TRUE) == CSTR_EQUAL;
}

static Result loadWindowsOpenSSL(void*& primary, void*& secondary)
{
    wchar_t ssl[1024];
    wchar_t crypto[1024];
    DWORD   prefix = ::GetModuleFileNameW(nullptr, ssl, 1024);
    SC_TRY(checkTls(prefix < 1024, TlsError::BackendOpenSSL3LibsslUnavailable));
    while (prefix and ssl[prefix - 1] != L'\\')
        --prefix;
    SC_TRY(checkTls(prefix != 0 and prefix + 32 <= 1024, TlsError::BackendOpenSSL3LibsslUnavailable));
    memcpy(crypto, ssl, prefix * sizeof(wchar_t));

    // Use the dependency name from the selected distribution, never a renamed DLL.
#if defined(_M_X64) || defined(__x86_64__)
    constexpr wchar_t sslName[]    = L"libssl-3-x64.dll";
    constexpr wchar_t cryptoName[] = L"libcrypto-3-x64.dll";
#else
    constexpr wchar_t sslName[]    = L"libssl-3.dll";
    constexpr wchar_t cryptoName[] = L"libcrypto-3.dll";
#endif
    memcpy(ssl + prefix, sslName, sizeof(sslName));
    memcpy(crypto + prefix, cryptoName, sizeof(cryptoName));

    // Windows may reuse an already loaded dependency by basename.
    HMODULE existing = ::GetModuleHandleW(cryptoName);
    SC_TRY(
        checkTls(not existing or matchesOpenSSLPath(existing, crypto), TlsError::BackendOpenSSL3LibcryptoUnavailable));
    HMODULE library = ::LoadLibraryExW(ssl, nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    primary         = library;
    SC_TRY(checkTls(library and matchesOpenSSLPath(library, ssl), TlsError::BackendOpenSSL3LibsslUnavailable));

    // Acquire a separate reference to the dependency, without a second DLL search.
    HMODULE dependency = nullptr;
    SC_TRY(
        checkTls(::GetModuleHandleExW(0, cryptoName, &dependency) != 0, TlsError::BackendOpenSSL3LibcryptoUnavailable));
    secondary        = dependency;
    const auto major = tlsFunction<unsigned (*)()>(loadSymbol(secondary, "OPENSSL_version_major"));
    SC_TRY(checkTls(matchesOpenSSLPath(dependency, crypto) and major and major() == 3,
                    TlsError::BackendOpenSSL3LibcryptoUnavailable));
    return Result(true);
}
#endif

static Result loadOpenSSL3(void*& primary, void*& secondary)
{
#if SC_PLATFORM_WINDOWS
    return loadWindowsOpenSSL(primary, secondary);
#elif SC_PLATFORM_LINUX || SC_PLATFORM_APPLE
    primary = loadLibrary("libssl.so.3");
#if SC_PLATFORM_APPLE
    if (primary == nullptr)
    {
        primary = loadLibrary("libssl.3.dylib");
    }
#endif
    SC_TRY(checkTls(primary != nullptr, TlsError::BackendOpenSSL3LibsslUnavailable));

    secondary = loadLibrary("libcrypto.so.3");
#if SC_PLATFORM_APPLE
    if (secondary == nullptr)
    {
        secondary = loadLibrary("libcrypto.3.dylib");
    }
#endif
    SC_TRY(checkTls(secondary != nullptr, TlsError::BackendOpenSSL3LibcryptoUnavailable));
    return Result(true);
#else
    (void)primary;
    (void)secondary;
    return Result::Error(TlsResultCategory, TlsError::BackendOpenSSL3ProbingNotEnabledThisPlatform);
#endif
}

enum : int
{
    OpenSSLWantRead             = 2,
    OpenSSLWantWrite            = 3,
    OpenSSLZeroReturn           = 6,
    OpenSSLVerifyPeer           = 1,
    OpenSSLVerifyFailNoPeerCert = 2,
    OpenSSLBioCtrlPending       = 10,
    OpenSSLTLSExtHostName       = 55,
    OpenSSLCTXAddExtraChainCert = 14,
    OpenSSLCTXSetMinProto       = 123,
    OpenSSLCTXSetMaxProto       = 124,
    OpenSSLCTXSetServerNameCB   = 53,
    OpenSSLCTXSetServerNameArg  = 54,
    OpenSSLMaxInt               = 0x7fffffff,
    OpenSSLALPNOK               = 0,
    OpenSSLALPNFatal            = 2,
    OpenSSLTlsextNameTypeHost   = 0,
    OpenSSLTlsextErrOK          = 0,
    OpenSSLTlsextErrNoAck       = 3,
};

using OpenSSLMethod                         = void;
using OpenSSLBioMethod                      = void;
using OpenSSLMethodFunction                 = const OpenSSLMethod* (*)();
using OpenSSLCTXNewFunction                 = void* (*)(const OpenSSLMethod*);
using OpenSSLCTXFreeFunction                = void (*)(void*);
using OpenSSLCTXCtrlFunction                = long (*)(void*, int, long, void*);
using OpenSSLCTXSetVerifyFunction           = void (*)(void*, int, void*);
using OpenSSLCTXDefaultVerifyPathsFunction  = int (*)(void*);
using OpenSSLCTXLoadVerifyLocationsFunction = int (*)(void*, const char*, const char*);
using OpenSSLCTXUseObjectFunction           = int (*)(void*, void*);
using OpenSSLCTXCheckPrivateKeyFunction     = int (*)(void*);
using OpenSSLCTXGetCertStoreFunction        = void* (*)(void*);
using OpenSSLX509StoreAddCertFunction       = int (*)(void*, void*);
using OpenSSLVoidFunction                   = void (*)();
using OpenSSLCTXCallbackCtrlFunction        = long (*)(void*, int, OpenSSLVoidFunction);
using OpenSSLALPNSelectCallbackFunction = int (*)(void*, const unsigned char**, unsigned char*, const unsigned char*,
                                                  unsigned int, void*);
using OpenSSLCTXSetALPNProtosFunction   = int (*)(void*, const unsigned char*, unsigned int);
using OpenSSLCTXSetALPNSelectCBFunction = void (*)(void*, OpenSSLALPNSelectCallbackFunction, void*);
using OpenSSLNewFunction                = void* (*)(void*);
using OpenSSLFreeFunction               = void (*)(void*);
using OpenSSLSetSSLCTXFunction          = void* (*)(void*, void*);
using OpenSSLGetServerNameFunction      = const char* (*)(const void*, int);
using OpenSSLSetBIOFunction             = void (*)(void*, void*, void*);
using OpenSSLSetStateFunction           = void (*)(void*);
using OpenSSLDoHandshakeFunction        = int (*)(void*);
using OpenSSLGetErrorFunction           = int (*)(void*, int);
using OpenSSLIsInitFinishedFunction     = int (*)(void*);
using OpenSSLReadFunction               = int (*)(void*, void*, int);
using OpenSSLWriteFunction              = int (*)(void*, const void*, int);
using OpenSSLShutdownFunction           = int (*)(void*);
using OpenSSLGetStringFunction          = const char* (*)(const void*);
using OpenSSLGetObjectFunction          = const void* (*)(const void*);
using OpenSSLGet0ALPNSelectedFunction   = void (*)(const void*, const unsigned char**, unsigned int*);
using OpenSSLSet1HostFunction           = int (*)(void*, const char*);
using OpenSSLCtrlFunction               = long (*)(void*, int, long, void*);
using OpenSSLBIOSMemFunction            = const OpenSSLBioMethod* (*)();
using OpenSSLBIONewFunction             = void* (*)(const OpenSSLBioMethod*);
using OpenSSLBIOReadFunction            = int (*)(void*, void*, int);
using OpenSSLBIOWriteFunction           = int (*)(void*, const void*, int);
using OpenSSLBIOCtrlFunction            = long (*)(void*, int, long, void*);
using OpenSSLBIOFreeFunction            = int (*)(void*);
using OpenSSLBIONewMemBufFunction       = void* (*)(const void*, int);
using OpenSSLPasswordCallbackFunction   = int (*)(char*, int, int, void*);
using OpenSSLPEMReadBIOObjectFunction   = void* (*)(void*, void*, OpenSSLPasswordCallbackFunction, void*);
using OpenSSLFreeObjectFunction         = void (*)(void*);
using OpenSSLServerNameCallbackFunction = int (*)(void*, int*, void*);

template <typename Function>
static OpenSSLVoidFunction openSSLCallbackFunction(Function callback)
{
    OpenSSLVoidFunction function = nullptr;
    memcpy(&function, &callback, sizeof(function));
    return function;
}

static TlsVersion opensslVersionFromString(const char* version)
{
    if (version == nullptr)
    {
        return TlsVersion::Unknown;
    }
    if (strcmp(version, "TLSv1.3") == 0)
    {
        return TlsVersion::TLS13;
    }
    if (strcmp(version, "TLSv1.2") == 0)
    {
        return TlsVersion::TLS12;
    }
    return TlsVersion::Unknown;
}

static int opensslProtocolVersion(TlsVersion version)
{
    switch (version)
    {
    case TlsVersion::TLS12: return 0x0303;
    case TlsVersion::TLS13: return 0x0304;
    case TlsVersion::Unknown: break;
    }
    return 0;
}

static void updateOpenSSLConnectionInfo(TlsBackendInfo& info, void* session, void* getVersionSymbol,
                                        void* getALPNSymbol, void* getCipherNameSymbol, void* getCurrentCipherSymbol,
                                        void* cipherGetNameSymbol)
{
    if (getVersionSymbol != nullptr)
    {
        const char* version     = tlsFunction<OpenSSLGetStringFunction>(getVersionSymbol)(session);
        info.negotiatedVersion  = opensslVersionFromString(version);
        info.negotiatedProtocol = info.negotiatedVersion == TlsVersion::Unknown
                                      ? StringSpan()
                                      : StringSpan::fromNullTerminated(version, StringEncoding::Ascii);
    }
    if (getALPNSymbol != nullptr)
    {
        const unsigned char* protocol = nullptr;
        unsigned int         length   = 0;
        tlsFunction<OpenSSLGet0ALPNSelectedFunction>(getALPNSymbol)(session, &protocol, &length);
        info.applicationProtocol =
            protocol == nullptr or length == 0
                ? StringSpan()
                : StringSpan({reinterpret_cast<const char*>(protocol), static_cast<size_t>(length)}, false,
                             StringEncoding::Ascii);
    }
    if (getCipherNameSymbol != nullptr)
    {
        info.cipherName = StringSpan::fromNullTerminated(
            tlsFunction<OpenSSLGetStringFunction>(getCipherNameSymbol)(session), StringEncoding::Ascii);
    }
    else if (getCurrentCipherSymbol != nullptr and cipherGetNameSymbol != nullptr)
    {
        const void* cipher = tlsFunction<OpenSSLGetObjectFunction>(getCurrentCipherSymbol)(session);
        if (cipher != nullptr)
        {
            info.cipherName = StringSpan::fromNullTerminated(
                tlsFunction<OpenSSLGetStringFunction>(cipherGetNameSymbol)(cipher), StringEncoding::Ascii);
        }
    }
}

static Result cleanupOpenSSLStartFailure(void*& backendContext, void*& backendSession, void*& backendReadBIO,
                                         void*& backendWriteBIO, OpenSSLCTXFreeFunction ctxFree,
                                         OpenSSLFreeFunction sslFree, OpenSSLBIOFreeFunction bioFree,
                                         bool sessionOwnsBIOs, Result failure)
{
    if (backendSession != nullptr)
    {
        sslFree(backendSession);
    }
    if (not sessionOwnsBIOs)
    {
        if (backendReadBIO != nullptr and bioFree != nullptr)
        {
            (void)bioFree(backendReadBIO);
        }
        if (backendWriteBIO != nullptr and bioFree != nullptr)
        {
            (void)bioFree(backendWriteBIO);
        }
    }
    if (backendContext != nullptr)
    {
        ctxFree(backendContext);
    }
    backendContext  = nullptr;
    backendSession  = nullptr;
    backendReadBIO  = nullptr;
    backendWriteBIO = nullptr;
    return failure;
}

static void closeOpenSSLContexts(Span<void*> contexts, OpenSSLCTXFreeFunction ctxFree)
{
    for (void*& context : contexts)
    {
        if (context != nullptr)
        {
            ctxFree(context);
            context = nullptr;
        }
    }
}

static Result addOpenSSLTrustedCertificatesFromMemory(
    void* ctx, Span<const char> certificates, OpenSSLCTXGetCertStoreFunction getCertStore,
    OpenSSLX509StoreAddCertFunction addCert, OpenSSLBIONewMemBufFunction bioNewMem, OpenSSLBIOFreeFunction bioFree,
    OpenSSLPEMReadBIOObjectFunction readX509, OpenSSLFreeObjectFunction freeX509, OpenSSLVoidFunction clearError)
{
    SC_TRY(checkTls(getCertStore != nullptr, TlsError::ConnectionOpenSSLCertificateStoreSymbolMissing));
    SC_TRY(checkTls(addCert != nullptr, TlsError::ConnectionOpenSSLCertificateStoreAddSymbolMissing));
    SC_TRY(checkTls(certificates.sizeInBytes() <= OpenSSLMaxInt, TlsError::ConnectionOpenSSLCABufferTooLarge));

    const size_t expected = countTlsPemItems(certificates, "-----BEGIN CERTIFICATE-----", "-----END CERTIFICATE-----");
    SC_TRY(checkTls(expected != 0, TlsError::ConnectionOpenSSLCACertificateParseFailed));
    void* store = getCertStore(ctx);
    SC_TRY(checkTls(store != nullptr, TlsError::ConnectionOpenSSLCertificateStoreUnavailable));

    void* certificateBIO = bioNewMem(certificates.data(), static_cast<int>(certificates.sizeInBytes()));
    SC_TRY(checkTls(certificateBIO != nullptr, TlsError::ConnectionOpenSSLCABIONewMemBufFailed));

    size_t loaded = 0;
    for (;;)
    {
        void* certificate = readX509(certificateBIO, nullptr, nullptr, nullptr);
        if (certificate == nullptr)
        {
            break;
        }
        ++loaded;
        if (addCert(store, certificate) != 1)
        {
            freeX509(certificate);
            (void)bioFree(certificateBIO);
            return Result::Error(TlsResultCategory, TlsError::ConnectionOpenSSLCACertificateSetupFailed);
        }
        freeX509(certificate);
    }
    if (clearError != nullptr)
    {
        clearError();
    }
    (void)bioFree(certificateBIO);
    SC_TRY(checkTls(loaded == expected, TlsError::ConnectionOpenSSLCACertificateParseFailed));
    return Result(true);
}

static Result configureOpenSSLContextVersions(void* ctx, TlsVersion minimumVersion, TlsVersion maximumVersion,
                                              OpenSSLCTXCtrlFunction ctxCtrl)
{
    const int minimumProtocol = opensslProtocolVersion(minimumVersion);
    if (ctxCtrl(ctx, OpenSSLCTXSetMinProto, minimumProtocol, nullptr) != 1)
    {
        return Result::Error(TlsResultCategory, TlsError::ConnectionOpenSSLMinimumTLSVersionSetupFailed);
    }
    const int maximumProtocol = opensslProtocolVersion(maximumVersion);
    if (maximumVersion != TlsVersion::Unknown and ctxCtrl(ctx, OpenSSLCTXSetMaxProto, maximumProtocol, nullptr) != 1)
    {
        return Result::Error(TlsResultCategory, TlsError::ConnectionOpenSSLMaximumTLSVersionSetupFailed);
    }
    return Result(true);
}

static int rejectOpenSSLPEMPassword(char*, int, int, void*) { return -1; }

static Result configureOpenSSLCertificateChain(
    void* ctx, const TlsCertificateChain& certificate, OpenSSLCTXCtrlFunction ctxCtrl,
    OpenSSLCTXUseObjectFunction ctxUseCertificate, OpenSSLCTXUseObjectFunction ctxUsePrivateKey,
    OpenSSLCTXCheckPrivateKeyFunction ctxCheckPrivateKey, OpenSSLBIONewMemBufFunction bioNewMem,
    OpenSSLBIOFreeFunction bioFree, OpenSSLPEMReadBIOObjectFunction readX509, OpenSSLFreeObjectFunction freeX509,
    OpenSSLPEMReadBIOObjectFunction readKey, OpenSSLFreeObjectFunction freeKey, OpenSSLVoidFunction clearError)
{
    void* certificateBIO = bioNewMem(certificate.pemCertificateChain.data(),
                                     static_cast<int>(certificate.pemCertificateChain.sizeInBytes()));
    SC_TRY(checkTls(certificateBIO != nullptr, TlsError::ConnectionOpenSSLCertificateBIONewMemBufFailed));

    void* leafCertificate = readX509(certificateBIO, nullptr, nullptr, nullptr);
    if (leafCertificate == nullptr)
    {
        (void)bioFree(certificateBIO);
        return Result::Error(TlsResultCategory, TlsError::ConnectionOpenSSLCertificateParseFailed);
    }
    if (ctxUseCertificate(ctx, leafCertificate) != 1)
    {
        freeX509(leafCertificate);
        (void)bioFree(certificateBIO);
        return Result::Error(TlsResultCategory, TlsError::ConnectionOpenSSLCertificateSetupFailed);
    }
    freeX509(leafCertificate);

    for (;;)
    {
        void* extraCertificate = readX509(certificateBIO, nullptr, nullptr, nullptr);
        if (extraCertificate == nullptr)
        {
            if (clearError != nullptr)
            {
                clearError();
            }
            break;
        }
        if (ctxCtrl(ctx, OpenSSLCTXAddExtraChainCert, 0, extraCertificate) != 1)
        {
            freeX509(extraCertificate);
            (void)bioFree(certificateBIO);
            return Result::Error(TlsResultCategory, TlsError::ConnectionOpenSSLCertificateChainSetupFailed);
        }
    }
    (void)bioFree(certificateBIO);

    void* privateKeyBIO =
        bioNewMem(certificate.pemPrivateKey.data(), static_cast<int>(certificate.pemPrivateKey.sizeInBytes()));
    SC_TRY(checkTls(privateKeyBIO != nullptr, TlsError::ConnectionOpenSSLPrivateKeyBIONewMemBufFailed));

    void* privateKey = readKey(privateKeyBIO, nullptr, rejectOpenSSLPEMPassword, nullptr);
    (void)bioFree(privateKeyBIO);
    SC_TRY(checkTls(privateKey != nullptr, TlsError::ConnectionOpenSSLPrivateKeyParseFailed));

    if (ctxUsePrivateKey(ctx, privateKey) != 1)
    {
        freeKey(privateKey);
        return Result::Error(TlsResultCategory, TlsError::ConnectionOpenSSLPrivateKeySetupFailed);
    }
    freeKey(privateKey);

    SC_TRY(checkTls(ctxCheckPrivateKey(ctx) == 1, TlsError::ConnectionOpenSSLPrivateKeyCheckFailed));
    return Result(true);
}

static Result configureOpenSSLPeerVerification(
    void* ctx, int verifyFlags, Span<const char> caCertificates, StringSpan caCertificatesPath,
    OpenSSLCTXSetVerifyFunction ctxSetVerify, OpenSSLCTXDefaultVerifyPathsFunction ctxDefaultVerify,
    OpenSSLCTXLoadVerifyLocationsFunction ctxLoadVerify, OpenSSLCTXGetCertStoreFunction ctxGetCertStore,
    OpenSSLX509StoreAddCertFunction storeAddCert, OpenSSLBIONewMemBufFunction bioNewMem, OpenSSLBIOFreeFunction bioFree,
    OpenSSLPEMReadBIOObjectFunction readX509, OpenSSLFreeObjectFunction freeX509, OpenSSLVoidFunction clearError)
{
    SC_TRY(checkTls(ctxSetVerify != nullptr, TlsError::ConnectionOpenSSLVerifySymbolMissing));
    ctxSetVerify(ctx, verifyFlags, nullptr);
    if (not caCertificates.empty())
    {
        return addOpenSSLTrustedCertificatesFromMemory(ctx, caCertificates, ctxGetCertStore, storeAddCert, bioNewMem,
                                                       bioFree, readX509, freeX509, clearError);
    }
    if (not caCertificatesPath.isEmpty())
    {
        SC_TRY(checkTls(ctxLoadVerify != nullptr, TlsError::ConnectionOpenSSLCAPathSymbolMissing));
        SC_TRY(checkTls(ctxLoadVerify(ctx, caCertificatesPath.bytesIncludingTerminator(), nullptr) == 1,
                        TlsError::ConnectionOpenSSLCAPathLoadFailed));
        return Result(true);
    }
    if (ctxDefaultVerify != nullptr)
    {
        SC_TRY(checkTls(ctxDefaultVerify(ctx) == 1, TlsError::ConnectionOpenSSLDefaultVerifyPathsFailed));
    }
    return Result(true);
}

static const TlsConnectionVTable OpenSSLConnectionVTable = {
    &TlsConnectionPrivate::closeOpenSSL,
    &TlsConnectionPrivate::startOpenSSLClient,
    &TlsConnectionPrivate::startOpenSSLServer,
    &TlsConnectionPrivate::consumeOpenSSLEncrypted,
    &TlsConnectionPrivate::produceOpenSSLEncrypted,
    &TlsConnectionPrivate::consumeOpenSSLPlaintext,
    &TlsConnectionPrivate::produceOpenSSLPlaintext,
    &TlsConnectionPrivate::closeOpenSSLNotify,
};
} // namespace

void* TlsBackend::Internal::findOpenSSLProviderSymbol(const char* name) const
{
    void* symbol = findProviderSymbol(TlsBackendKind::OpenSSL3, primaryLibrary, name);
    return symbol != nullptr ? symbol : findProviderSymbol(TlsBackendKind::OpenSSL3, secondaryLibrary, name);
}

Result TlsBackend::Internal::loadOpenSSLRuntime()
{
    SC_TRY(loadOpenSSL3(primaryLibrary, secondaryLibrary));
    const auto require = [this](void*& symbol, const char* name, TlsError failure)
    {
        symbol = findOpenSSLProviderSymbol(name);
        return checkTls(symbol != nullptr, failure);
    };
    SC_TRY(require(pTLSClientMethod, "TLS_client_method", TlsError::BackendOpenSSL3ClientMethodMissing));
    SC_TRY(require(pTLSServerMethod, "TLS_server_method", TlsError::BackendOpenSSL3ServerMethodMissing));
    SC_TRY(require(pSSLCTXNew, "SSL_CTX_new", TlsError::BackendOpenSSL3ContextSymbolMissing));
    SC_TRY(require(pSSLCTXFree, "SSL_CTX_free", TlsError::BackendOpenSSL3ContextFreeSymbolMissing));
    SC_TRY(require(pSSLCTXCtrl, "SSL_CTX_ctrl", TlsError::BackendOpenSSL3ContextControlSymbolMissing));
    SC_TRY(require(pSSLCTXSetVerify, "SSL_CTX_set_verify", TlsError::BackendOpenSSL3VerifyPolicySymbolMissing));
    SC_TRY(require(pSSLCTXSetDefaultVerifyPaths, "SSL_CTX_set_default_verify_paths",
                   TlsError::BackendOpenSSL3DefaultTrustSymbolMissing));
    SC_TRY(require(pSSLCTXLoadVerifyLocations, "SSL_CTX_load_verify_locations",
                   TlsError::BackendOpenSSL3TrustLocationSymbolMissing));
    SC_TRY(
        require(pSSLCTXUseCertificate, "SSL_CTX_use_certificate", TlsError::BackendOpenSSL3CertificateSymbolMissing));
    SC_TRY(require(pSSLCTXUsePrivateKey, "SSL_CTX_use_PrivateKey", TlsError::BackendOpenSSL3PrivateKeySymbolMissing));
    SC_TRY(require(pSSLCTXCheckPrivateKey, "SSL_CTX_check_private_key",
                   TlsError::BackendOpenSSL3PrivateKeyCheckSymbolMissing));
    SC_TRY(
        require(pSSLCTXGetCertStore, "SSL_CTX_get_cert_store", TlsError::BackendOpenSSL3CertificateStoreSymbolMissing));
    SC_TRY(
        require(pX509StoreAddCert, "X509_STORE_add_cert", TlsError::BackendOpenSSL3CertificateStoreAddSymbolMissing));
    SC_TRY(
        require(pSSLCTXCallbackCtrl, "SSL_CTX_callback_ctrl", TlsError::BackendOpenSSL3ContextCallbackSymbolMissing));
    SC_TRY(require(pSSLCTXSetAlpnProtos, "SSL_CTX_set_alpn_protos", TlsError::BackendOpenSSL3ALPNClientSymbolMissing));
    SC_TRY(require(pSSLCTXSetAlpnSelectCB, "SSL_CTX_set_alpn_select_cb",
                   TlsError::BackendOpenSSL3ALPNServerSymbolMissing));
    SC_TRY(require(pSSLNew, "SSL_new", TlsError::BackendOpenSSL3SessionSymbolMissing));
    SC_TRY(require(pSSLFree, "SSL_free", TlsError::BackendOpenSSL3FreeSymbolMissing));
    SC_TRY(require(pSSLSetSSLCTX, "SSL_set_SSL_CTX", TlsError::BackendOpenSSL3ContextSwitchSymbolMissing));
    SC_TRY(require(pSSLGetServername, "SSL_get_servername", TlsError::BackendOpenSSL3ServerNameSymbolMissing));
    SC_TRY(require(pSSLSetBIO, "SSL_set_bio", TlsError::BackendOpenSSL3BIOAttachSymbolMissing));
    SC_TRY(require(pSSLSetConnectState, "SSL_set_connect_state", TlsError::BackendOpenSSL3ClientStateSymbolMissing));
    SC_TRY(require(pSSLSetAcceptState, "SSL_set_accept_state", TlsError::BackendOpenSSL3ServerStateSymbolMissing));
    SC_TRY(require(pSSLDoHandshake, "SSL_do_handshake", TlsError::BackendOpenSSL3HandshakeSymbolMissing));
    SC_TRY(require(pSSLGetError, "SSL_get_error", TlsError::BackendOpenSSL3ErrorSymbolMissing));
    SC_TRY(require(pSSLShutdown, "SSL_shutdown", TlsError::BackendOpenSSL3ShutdownSymbolMissing));
    SC_TRY(require(pSSLGetVersion, "SSL_get_version", TlsError::BackendOpenSSL3VersionSymbolMissing));
    SC_TRY(require(pSSLGet0AlpnSelected, "SSL_get0_alpn_selected", TlsError::BackendOpenSSL3SelectedALPNSymbolMissing));
    SC_TRY(
        require(pSSLGetCurrentCipher, "SSL_get_current_cipher", TlsError::BackendOpenSSL3CurrentCipherSymbolMissing));
    SC_TRY(require(pSSLCipherGetName, "SSL_CIPHER_get_name", TlsError::BackendOpenSSL3CipherNameSymbolMissing));
    SC_TRY(require(pSSLSet1Host, "SSL_set1_host", TlsError::BackendOpenSSL3HostnameVerificationSymbolMissing));
    SC_TRY(require(pSSLCtrl, "SSL_ctrl", TlsError::BackendOpenSSL3SessionControlSymbolMissing));
    SC_TRY(require(pSSLRead, "SSL_read", TlsError::BackendOpenSSL3ReadSymbolMissing));
    SC_TRY(require(pSSLWrite, "SSL_write", TlsError::BackendOpenSSL3WriteSymbolMissing));
    SC_TRY(require(pBIOSMem, "BIO_s_mem", TlsError::BackendOpenSSL3MemoryBIOSymbolMissing));
    SC_TRY(require(pBIONew, "BIO_new", TlsError::BackendOpenSSL3BIONewSymbolMissing));
    SC_TRY(require(pBIORead, "BIO_read", TlsError::BackendOpenSSL3BIOReadSymbolMissing));
    SC_TRY(require(pBIOWrite, "BIO_write", TlsError::BackendOpenSSL3BIOWriteSymbolMissing));
    SC_TRY(require(pBIOCtrl, "BIO_ctrl", TlsError::BackendOpenSSL3BIOCtrlSymbolMissing));
    SC_TRY(require(pBIOFree, "BIO_free", TlsError::BackendOpenSSL3BIOFreeSymbolMissing));
    SC_TRY(require(pBIONewMemBuf, "BIO_new_mem_buf", TlsError::BackendOpenSSL3MemoryBufferBIOSymbolMissing));
    SC_TRY(require(pPEMReadBIOX509, "PEM_read_bio_X509", TlsError::BackendOpenSSL3PEMCertificateSymbolMissing));
    SC_TRY(require(pX509Free, "X509_free", TlsError::BackendOpenSSL3X509FreeSymbolMissing));
    SC_TRY(
        require(pPEMReadBIOPrivateKey, "PEM_read_bio_PrivateKey", TlsError::BackendOpenSSL3PEMPrivateKeySymbolMissing));
    SC_TRY(require(pEVPPKEYFree, "EVP_PKEY_free", TlsError::BackendOpenSSL3EVPPKEYFreeSymbolMissing));
    SC_TRY(require(pERRClearError, "ERR_clear_error", TlsError::BackendOpenSSL3ErrorClearSymbolMissing));
    pSSLGetCipherName = findOpenSSLProviderSymbol("SSL_get_cipher_name");
    return Result(true);
}

int TlsConnectionPrivate::openSSLSelectALPNCallback(void*, const unsigned char** output, unsigned char* outputLength,
                                                    const unsigned char* input, unsigned int inputLength,
                                                    void* argument)
{
    TlsConnection* connection = static_cast<TlsConnection*>(argument);
    if (connection == nullptr or output == nullptr or outputLength == nullptr)
    {
        return OpenSSLALPNFatal;
    }

    auto& openSSL = connection->internal.get().openSSL();

    size_t serverOffset = 0;
    while (serverOffset < openSSL.alpnStorageSize)
    {
        const unsigned char  serverLength   = openSSL.alpnStorage[serverOffset];
        const unsigned char* serverProtocol = openSSL.alpnStorage + serverOffset + 1;

        unsigned int clientOffset = 0;
        while (clientOffset < inputLength)
        {
            const unsigned int clientLength = input[clientOffset];
            if (clientOffset + clientLength + 1 > inputLength)
            {
                return OpenSSLALPNFatal;
            }
            const unsigned char* clientProtocol = input + clientOffset + 1;
            if (serverLength == clientLength and memcmp(serverProtocol, clientProtocol, serverLength) == 0)
            {
                *output       = serverProtocol;
                *outputLength = serverLength;
                return OpenSSLALPNOK;
            }
            clientOffset += clientLength + 1;
        }
        serverOffset += static_cast<size_t>(serverLength) + 1;
    }
    return OpenSSLALPNFatal;
}

int TlsConnectionPrivate::openSSLSelectServerNameCallback(void* session, int*, void* argument)
{
    TlsConnection* connection = static_cast<TlsConnection*>(argument);
    if (connection == nullptr or connection->backend == nullptr or session == nullptr)
    {
        return OpenSSLTlsextErrNoAck;
    }
    if (connection->backend->internal.get().pSSLGetServername == nullptr or
        connection->backend->internal.get().pSSLSetSSLCTX == nullptr)
    {
        return OpenSSLTlsextErrNoAck;
    }

    const auto getServerName =
        tlsFunction<OpenSSLGetServerNameFunction>(connection->backend->internal.get().pSSLGetServername);
    const char* serverName = getServerName(session, OpenSSLTlsextNameTypeHost);
    if (serverName == nullptr)
    {
        return OpenSSLTlsextErrNoAck;
    }

    const StringSpan requestedName = StringSpan::fromNullTerminated(serverName, StringEncoding::Ascii);
    const size_t     numContexts   = connection->internal.get().openSSL().serverNameCertificates.sizeInElements();
    for (size_t idx = 0; idx < numContexts; ++idx)
    {
        if (asciiDNSNameEquals(connection->internal.get().openSSL().serverNameCertificates[idx].serverName,
                               requestedName))
        {
            tlsFunction<OpenSSLSetSSLCTXFunction>(connection->backend->internal.get().pSSLSetSSLCTX)(
                session, connection->internal.get().openSSL().serverNameContexts[idx]);
            return OpenSSLTlsextErrOK;
        }
    }
    return OpenSSLTlsextErrNoAck;
}

void TlsConnectionPrivate::closeOpenSSL()
{
    if (backendSession != nullptr and backend->internal.get().pSSLFree != nullptr)
    {
        tlsFunction<OpenSSLFreeFunction>(backend->internal.get().pSSLFree)(backendSession);
    }
    if (backendContext != nullptr and backend->internal.get().pSSLCTXFree != nullptr)
    {
        tlsFunction<OpenSSLCTXFreeFunction>(backend->internal.get().pSSLCTXFree)(backendContext);
    }
    if (backend->internal.get().pSSLCTXFree != nullptr)
    {
        const auto ctxFree = tlsFunction<OpenSSLCTXFreeFunction>(backend->internal.get().pSSLCTXFree);
        closeOpenSSLContexts({internal.get().openSSL().serverNameContexts, OpenSSLServerNameContextCapacity}, ctxFree);
    }
}

static Result checkOpenSSLCertificate(const TlsCertificateChain& certificate)
{
    SC_TRY(checkTls(not certificate.pemCertificateChain.empty(), TlsError::ConnectionOpenSSLCertificateChainEmpty));
    SC_TRY(checkTls(not certificate.pemPrivateKey.empty(), TlsError::ConnectionOpenSSLPrivateKeyEmpty));
    SC_TRY(checkTls(certificate.pemCertificateChain.sizeInBytes() <= OpenSSLMaxInt,
                    TlsError::ConnectionOpenSSLCertificateChainTooLarge));
    return checkTls(certificate.pemPrivateKey.sizeInBytes() <= OpenSSLMaxInt,
                    TlsError::ConnectionOpenSSLPrivateKeyTooLarge);
}

static Result checkOpenSSLCAPath(StringSpan path)
{
    SC_TRY(checkTls(path.isEmpty() or path.getEncoding() != StringEncoding::Utf16,
                    TlsError::ConnectionOpenSSLCAPathNotUTF16));
    return checkTls(path.isEmpty() or path.isNullTerminated(), TlsError::ConnectionOpenSSLCAPathNullTerminated);
}

Result TlsConnectionPrivate::startOpenSSLClient(const TlsClientOptions& options)
{
    SC_TRY(checkTls(state == TlsConnectionState::Idle, TlsError::ConnectionConnectionAlreadyStarted));
    if (options.verifyMode != TlsVerifyMode::InsecureNoVerify and options.serverName.isEmpty())
    {
        state = TlsConnectionState::Error;
        return Result::Error(TlsResultCategory, TlsError::ConnectionOpenSSLVerifiedClientRequiresServerName);
    }
    SC_TRY(
        checkTls(options.caCertificates.sizeInBytes() <= OpenSSLMaxInt, TlsError::ConnectionOpenSSLCABufferTooLarge));
    const bool hasClientCertificate =
        not options.certificate.pemCertificateChain.empty() or not options.certificate.pemPrivateKey.empty();
    if (hasClientCertificate)
    {
        SC_TRY(checkOpenSSLCertificate(options.certificate));
    }
    SC_TRY(checkTls(options.serverName.isEmpty() or options.serverName.getEncoding() != StringEncoding::Utf16,
                    TlsError::ConnectionOpenSSLServerNameNotUTF16));
    SC_TRY(checkTls(options.serverName.isEmpty() or options.serverName.isNullTerminated(),
                    TlsError::ConnectionOpenSSLServerNameNullTerminated));
    SC_TRY(checkOpenSSLCAPath(options.caCertificatesPath));
    return startOpenSSL(&options, nullptr);
}

Result TlsConnectionPrivate::startOpenSSLServer(const TlsServerOptions& options)
{
    SC_TRY(checkTls(state == TlsConnectionState::Idle, TlsError::ConnectionConnectionAlreadyStarted));
    SC_TRY(checkOpenSSLCertificate(options.certificate));
    SC_TRY(
        checkTls(options.caCertificates.sizeInBytes() <= OpenSSLMaxInt, TlsError::ConnectionOpenSSLCABufferTooLarge));
    SC_TRY(checkOpenSSLCAPath(options.caCertificatesPath));
    SC_TRY(checkTls(options.serverNameCertificates.sizeInElements() <= OpenSSLServerNameContextCapacity,
                    TlsError::ConnectionOpenSSLSNICertificateStorageFull));
    for (const TlsServerNameCertificate& namedCertificate : options.serverNameCertificates)
    {
        SC_TRY(checkTls(not namedCertificate.serverName.isEmpty(), TlsError::ConnectionOpenSSLSNIServerNameEmpty));
        SC_TRY(checkTls(namedCertificate.serverName.getEncoding() != StringEncoding::Utf16,
                        TlsError::ConnectionOpenSSLSNIServerNameNotUTF16));
        SC_TRY(checkTls(not namedCertificate.certificate.pemCertificateChain.empty(),
                        TlsError::ConnectionOpenSSLSNICertificateChainEmpty));
        SC_TRY(checkTls(not namedCertificate.certificate.pemPrivateKey.empty(),
                        TlsError::ConnectionOpenSSLSNIPrivateKeyEmpty));
        SC_TRY(checkTls(namedCertificate.certificate.pemCertificateChain.sizeInBytes() <= OpenSSLMaxInt,
                        TlsError::ConnectionOpenSSLSNICertificateChainTooLarge));
        SC_TRY(checkTls(namedCertificate.certificate.pemPrivateKey.sizeInBytes() <= OpenSSLMaxInt,
                        TlsError::ConnectionOpenSSLSNIPrivateKeyTooLarge));
    }
    return startOpenSSL(nullptr, &options);
}

Result TlsConnectionPrivate::startOpenSSL(const TlsClientOptions* client, const TlsServerOptions* server)
{
    const auto& symbols        = backend->internal.get();
    auto&       openSSL        = internal.get().openSSL();
    const bool  isServer       = server != nullptr;
    const auto  minimumVersion = isServer ? server->minimumVersion : client->minimumVersion;
    const auto  maximumVersion = isServer ? server->maximumVersion : client->maximumVersion;
    const auto  verifyMode     = isServer ? server->verifyMode : client->verifyMode;
    const auto  caCertificates = isServer ? server->caCertificates : client->caCertificates;
    const auto  caPath         = isServer ? server->caCertificatesPath : client->caCertificatesPath;

    const auto alpnProtocols = isServer ? server->alpnProtocols : client->alpnProtocols;
    SC_TRY(encodeALPNProtocols(alpnProtocols, {openSSL.alpnStorage, ALPNStorageSize}, openSSL.alpnStorageSize));

    const auto tlsMethod =
        tlsFunction<OpenSSLMethodFunction>(isServer ? symbols.pTLSServerMethod : symbols.pTLSClientMethod);
    const auto ctxNew             = tlsFunction<OpenSSLCTXNewFunction>(symbols.pSSLCTXNew);
    const auto ctxFree            = tlsFunction<OpenSSLCTXFreeFunction>(symbols.pSSLCTXFree);
    const auto ctxCtrl            = tlsFunction<OpenSSLCTXCtrlFunction>(symbols.pSSLCTXCtrl);
    const auto ctxSetVerify       = tlsFunction<OpenSSLCTXSetVerifyFunction>(symbols.pSSLCTXSetVerify);
    const auto ctxUseCertificate  = tlsFunction<OpenSSLCTXUseObjectFunction>(symbols.pSSLCTXUseCertificate);
    const auto ctxUsePrivateKey   = tlsFunction<OpenSSLCTXUseObjectFunction>(symbols.pSSLCTXUsePrivateKey);
    const auto ctxCheckPrivateKey = tlsFunction<OpenSSLCTXCheckPrivateKeyFunction>(symbols.pSSLCTXCheckPrivateKey);
    const auto ctxDefaultVerify =
        tlsFunction<OpenSSLCTXDefaultVerifyPathsFunction>(symbols.pSSLCTXSetDefaultVerifyPaths);
    const auto ctxLoadVerify   = tlsFunction<OpenSSLCTXLoadVerifyLocationsFunction>(symbols.pSSLCTXLoadVerifyLocations);
    const auto ctxGetCertStore = tlsFunction<OpenSSLCTXGetCertStoreFunction>(symbols.pSSLCTXGetCertStore);
    const auto storeAddCert    = tlsFunction<OpenSSLX509StoreAddCertFunction>(symbols.pX509StoreAddCert);
    const auto ctxSetALPN      = tlsFunction<OpenSSLCTXSetALPNProtosFunction>(symbols.pSSLCTXSetAlpnProtos);
    const auto sslNew          = tlsFunction<OpenSSLNewFunction>(symbols.pSSLNew);
    const auto sslFree         = tlsFunction<OpenSSLFreeFunction>(symbols.pSSLFree);
    const auto setBIO          = tlsFunction<OpenSSLSetBIOFunction>(symbols.pSSLSetBIO);
    const auto bioMem          = tlsFunction<OpenSSLBIOSMemFunction>(symbols.pBIOSMem);
    const auto bioNew          = tlsFunction<OpenSSLBIONewFunction>(symbols.pBIONew);
    const auto bioFree         = tlsFunction<OpenSSLBIOFreeFunction>(symbols.pBIOFree);
    const auto bioNewMem       = tlsFunction<OpenSSLBIONewMemBufFunction>(symbols.pBIONewMemBuf);
    const auto readX509        = tlsFunction<OpenSSLPEMReadBIOObjectFunction>(symbols.pPEMReadBIOX509);
    const auto freeX509        = tlsFunction<OpenSSLFreeObjectFunction>(symbols.pX509Free);
    const auto readKey         = tlsFunction<OpenSSLPEMReadBIOObjectFunction>(symbols.pPEMReadBIOPrivateKey);
    const auto freeKey         = tlsFunction<OpenSSLFreeObjectFunction>(symbols.pEVPPKEYFree);
    const auto clearError      = tlsFunction<OpenSSLVoidFunction>(symbols.pERRClearError);

    void* ctx = ctxNew(tlsMethod());
    SC_TRY(checkTls(ctx != nullptr, TlsError::ConnectionOpenSSLSSLCTXNewFailed));
    backendContext = ctx;

    const auto setupCertificate = [&](void* context, const TlsCertificateChain& certificate)
    {
        return configureOpenSSLCertificateChain(context, certificate, ctxCtrl, ctxUseCertificate, ctxUsePrivateKey,
                                                ctxCheckPrivateKey, bioNewMem, bioFree, readX509, freeX509, readKey,
                                                freeKey, clearError);
    };
    const auto setupTrust = [&](void* context, int flags)
    {
        return configureOpenSSLPeerVerification(context, flags, caCertificates, caPath, ctxSetVerify, ctxDefaultVerify,
                                                ctxLoadVerify, ctxGetCertStore, storeAddCert, bioNewMem, bioFree,
                                                readX509, freeX509, clearError);
    };
    const auto setupServerContext = [&](void* context, const TlsCertificateChain& certificate) -> Result
    {
        SC_TRY(configureOpenSSLContextVersions(context, minimumVersion, maximumVersion, ctxCtrl));
        SC_TRY(setupCertificate(context, certificate));
        if (verifyMode == TlsVerifyMode::VerifyPeer)
            SC_TRY(setupTrust(context, OpenSSLVerifyPeer | OpenSSLVerifyFailNoPeerCert));
        if (openSSL.alpnStorageSize > 0)
        {
            tlsFunction<OpenSSLCTXSetALPNSelectCBFunction>(symbols.pSSLCTXSetAlpnSelectCB)(
                context, TlsConnectionPrivate::openSSLSelectALPNCallback, connection);
        }
        return Result(true);
    };
    const auto setupClientContext = [&]() -> Result
    {
        SC_TRY(configureOpenSSLContextVersions(ctx, minimumVersion, maximumVersion, ctxCtrl));
        if (openSSL.alpnStorageSize > 0)
        {
            SC_TRY(
                checkTls(ctxSetALPN(ctx, openSSL.alpnStorage, static_cast<unsigned int>(openSSL.alpnStorageSize)) == 0,
                         TlsError::ConnectionOpenSSLALPNSetupFailed));
        }
        if (not client->certificate.pemCertificateChain.empty())
            SC_TRY(setupCertificate(ctx, client->certificate));
        if (verifyMode != TlsVerifyMode::InsecureNoVerify)
            SC_TRY(setupTrust(ctx, OpenSSLVerifyPeer));
        return Result(true);
    };

    bool       sessionOwnsBIOs = false;
    const auto failSetup       = [&](Result failure)
    {
        state = TlsConnectionState::Error;
        return cleanupOpenSSLStartFailure(backendContext, backendSession, backendReadBIO, backendWriteBIO, ctxFree,
                                          sslFree, bioFree, sessionOwnsBIOs, failure);
    };

    const Result setup = isServer ? setupServerContext(ctx, server->certificate) : setupClientContext();
    if (not setup)
        return failSetup(setup);

    if (isServer)
    {
        const auto setupServerNames = [&]() -> Result
        {
            openSSL.serverNameCertificates = server->serverNameCertificates;
            for (size_t idx = 0; idx < server->serverNameCertificates.sizeInElements(); ++idx)
            {
                void* namedContext = ctxNew(tlsMethod());
                SC_TRY(checkTls(namedContext != nullptr, TlsError::ConnectionOpenSSLSNISSLCTXNewFailed));
                openSSL.serverNameContexts[idx] = namedContext;
                SC_TRY(setupServerContext(namedContext, server->serverNameCertificates[idx].certificate));
            }
            if (not server->serverNameCertificates.empty())
            {
                const auto ctxCallbackCtrl = tlsFunction<OpenSSLCTXCallbackCtrlFunction>(symbols.pSSLCTXCallbackCtrl);
                SC_TRY(checkTls(ctxCallbackCtrl(ctx, OpenSSLCTXSetServerNameCB,
                                                openSSLCallbackFunction(
                                                    TlsConnectionPrivate::openSSLSelectServerNameCallback)) == 1 and
                                    ctxCtrl(ctx, OpenSSLCTXSetServerNameArg, 0, connection) == 1,
                                TlsError::ConnectionOpenSSLSNICallbackSetupFailed));
            }
            return Result(true);
        };
        const Result setupNames = setupServerNames();
        if (not setupNames)
        {
            closeOpenSSLContexts({openSSL.serverNameContexts, OpenSSLServerNameContextCapacity}, ctxFree);
            return failSetup(setupNames);
        }
    }

    void* session = sslNew(ctx);
    if (session == nullptr)
        return failSetup(Result::Error(TlsResultCategory, TlsError::ConnectionOpenSSLSSLNewFailed));
    backendSession = session;

    void* readBIO   = bioNew(bioMem());
    void* writeBIO  = bioNew(bioMem());
    backendReadBIO  = readBIO;
    backendWriteBIO = writeBIO;
    if (readBIO == nullptr or writeBIO == nullptr)
        return failSetup(Result::Error(TlsResultCategory, TlsError::ConnectionOpenSSLBIONewFailed));
    setBIO(session, readBIO, writeBIO);
    sessionOwnsBIOs = true;

    if (isServer)
    {
        tlsFunction<OpenSSLSetStateFunction>(symbols.pSSLSetAcceptState)(session);
        state = TlsConnectionState::Handshaking;
        return Result(true);
    }

    if (not client->serverName.isEmpty())
    {
        const char* serverName = client->serverName.bytesIncludingTerminator();
        if (symbols.pSSLCtrl != nullptr)
        {
            tlsFunction<OpenSSLCtrlFunction>(symbols.pSSLCtrl)(session, OpenSSLTLSExtHostName, 0,
                                                               const_cast<char*>(serverName));
        }
        if (verifyMode != TlsVerifyMode::InsecureNoVerify and
            tlsFunction<OpenSSLSet1HostFunction>(symbols.pSSLSet1Host)(session, serverName) != 1)
        {
            return failSetup(
                Result::Error(TlsResultCategory, TlsError::ConnectionOpenSSLHostnameVerificationSetupFailed));
        }
    }

    tlsFunction<OpenSSLSetStateFunction>(symbols.pSSLSetConnectState)(session);
    state = TlsConnectionState::Handshaking;

    clearError();
    const int handshake = tlsFunction<OpenSSLDoHandshakeFunction>(symbols.pSSLDoHandshake)(session);
    if (handshake == 1)
    {
        state = TlsConnectionState::Connected;
        updateOpenSSLConnectionInfo(info, session, symbols.pSSLGetVersion, symbols.pSSLGet0AlpnSelected,
                                    symbols.pSSLGetCipherName, symbols.pSSLGetCurrentCipher, symbols.pSSLCipherGetName);
    }
    else
    {
        const int error = tlsFunction<OpenSSLGetErrorFunction>(symbols.pSSLGetError)(session, handshake);
        if (error != OpenSSLWantRead and error != OpenSSLWantWrite)
        {
            state = TlsConnectionState::Error;
            return Result::Error(TlsResultCategory, TlsError::ConnectionOpenSSLClientHandshakeFailed);
        }
    }
    return Result(true);
}

Result TlsConnectionPrivate::consumeOpenSSLEncrypted(Span<const char> bytes, size_t& consumed)
{
    SC_TRY(checkTls(backendReadBIO != nullptr, TlsError::ConnectionMissingOpenSSLReadBIO));
    SC_TRY(checkTls(bytes.sizeInBytes() <= OpenSSLMaxInt, TlsError::ConnectionOpenSSLEncryptedInputTooLarge));
    const int written = tlsFunction<OpenSSLBIOWriteFunction>(backend->internal.get().pBIOWrite)(
        backendReadBIO, bytes.data(), static_cast<int>(bytes.sizeInBytes()));
    SC_TRY(checkTls(written >= 0, TlsError::ConnectionOpenSSLEncryptedInputFailed));
    consumed = static_cast<size_t>(written);
    if (state == TlsConnectionState::Handshaking)
    {
        tlsFunction<OpenSSLVoidFunction>(backend->internal.get().pERRClearError)();
        const int handshake =
            tlsFunction<OpenSSLDoHandshakeFunction>(backend->internal.get().pSSLDoHandshake)(backendSession);
        if (handshake == 1)
        {
            state = TlsConnectionState::Connected;
            updateOpenSSLConnectionInfo(
                info, backendSession, backend->internal.get().pSSLGetVersion,
                backend->internal.get().pSSLGet0AlpnSelected, backend->internal.get().pSSLGetCipherName,
                backend->internal.get().pSSLGetCurrentCipher, backend->internal.get().pSSLCipherGetName);
        }
        else
        {
            const int error =
                tlsFunction<OpenSSLGetErrorFunction>(backend->internal.get().pSSLGetError)(backendSession, handshake);
            if (error != OpenSSLWantRead and error != OpenSSLWantWrite)
            {
                state = TlsConnectionState::Error;
                return Result::Error(TlsResultCategory, TlsError::ConnectionOpenSSLHandshakeFailed);
            }
        }
    }
    return Result(true);
}

Result TlsConnectionPrivate::produceOpenSSLEncrypted(Span<char> output, size_t& produced)
{
    // A preflight rejection leaves the connection idle, before BIO allocation.
    if (state == TlsConnectionState::Idle)
        return Result(true);
    SC_TRY(checkTls(backendWriteBIO != nullptr, TlsError::ConnectionMissingOpenSSLWriteBIO));
    const long pending = tlsFunction<OpenSSLBIOCtrlFunction>(backend->internal.get().pBIOCtrl)(
        backendWriteBIO, OpenSSLBioCtrlPending, 0, nullptr);
    if (pending <= 0 or output.empty())
    {
        return Result(true);
    }
    SC_TRY(checkTls(output.sizeInBytes() <= OpenSSLMaxInt, TlsError::ConnectionOpenSSLEncryptedOutputTooLarge));
    const size_t toRead =
        static_cast<size_t>(pending) < output.sizeInBytes() ? static_cast<size_t>(pending) : output.sizeInBytes();
    const int read = tlsFunction<OpenSSLBIOReadFunction>(backend->internal.get().pBIORead)(
        backendWriteBIO, output.data(), static_cast<int>(toRead));
    SC_TRY(checkTls(read >= 0, TlsError::ConnectionOpenSSLEncryptedOutputFailed));
    produced = static_cast<size_t>(read);
    return Result(true);
}

Result TlsConnectionPrivate::consumeOpenSSLPlaintext(Span<const char> bytes, size_t& consumed)
{
    SC_TRY(checkTls(state == TlsConnectionState::Connected, TlsError::ConnectionOpenSSLConnectionNotEstablished));
    SC_TRY(checkTls(bytes.sizeInBytes() <= OpenSSLMaxInt, TlsError::ConnectionOpenSSLPlaintextInputTooLarge));
    tlsFunction<OpenSSLVoidFunction>(backend->internal.get().pERRClearError)();
    const int written = tlsFunction<OpenSSLWriteFunction>(backend->internal.get().pSSLWrite)(
        backendSession, bytes.data(), static_cast<int>(bytes.sizeInBytes()));
    if (written > 0)
    {
        consumed = static_cast<size_t>(written);
        return Result(true);
    }
    const int error =
        tlsFunction<OpenSSLGetErrorFunction>(backend->internal.get().pSSLGetError)(backendSession, written);
    if (error == OpenSSLWantRead or error == OpenSSLWantWrite)
    {
        return Result(true);
    }
    state = TlsConnectionState::Error;
    return Result::Error(TlsResultCategory, TlsError::ConnectionOpenSSLPlaintextInputFailed);
}

Result TlsConnectionPrivate::produceOpenSSLPlaintext(Span<char> output, size_t& produced)
{
    SC_TRY(checkTls(state == TlsConnectionState::Connected or state == TlsConnectionState::Closing,
                    TlsError::ConnectionOpenSSLConnectionNotEstablished));
    SC_TRY(checkTls(output.sizeInBytes() <= OpenSSLMaxInt, TlsError::ConnectionOpenSSLPlaintextOutputTooLarge));
    tlsFunction<OpenSSLVoidFunction>(backend->internal.get().pERRClearError)();
    const int read = tlsFunction<OpenSSLReadFunction>(backend->internal.get().pSSLRead)(
        backendSession, output.data(), static_cast<int>(output.sizeInBytes()));
    if (read > 0)
    {
        produced = static_cast<size_t>(read);
        return Result(true);
    }
    const int error = tlsFunction<OpenSSLGetErrorFunction>(backend->internal.get().pSSLGetError)(backendSession, read);
    if (error == OpenSSLWantRead or error == OpenSSLWantWrite)
    {
        return Result(true);
    }
    if (error == OpenSSLZeroReturn)
    {
        receivedCloseNotify = true;
        state               = sentCloseNotify ? TlsConnectionState::Closed : TlsConnectionState::Closing;
        return Result(true);
    }
    state = TlsConnectionState::Error;
    return Result::Error(TlsResultCategory, TlsError::ConnectionOpenSSLPlaintextOutputFailed);
}

Result TlsConnectionPrivate::closeOpenSSLNotify(bool& complete)
{
    if (backendSession != nullptr and backend->internal.get().pSSLShutdown != nullptr)
    {
        tlsFunction<OpenSSLVoidFunction>(backend->internal.get().pERRClearError)();
        const int result = tlsFunction<OpenSSLShutdownFunction>(backend->internal.get().pSSLShutdown)(backendSession);
        if (result < 0)
        {
            const int error =
                tlsFunction<OpenSSLGetErrorFunction>(backend->internal.get().pSSLGetError)(backendSession, result);
            if (error == OpenSSLWantWrite)
            {
                state = TlsConnectionState::Closing;
                return Result(true);
            }
            if (error != OpenSSLWantRead)
            {
                state = TlsConnectionState::Error;
                return Result::Error(TlsResultCategory, TlsError::ConnectionOpenSSLCloseNotifyFailed);
            }
        }
    }
    complete = true;
    state    = TlsConnectionState::Closing;
    return Result(true);
}
