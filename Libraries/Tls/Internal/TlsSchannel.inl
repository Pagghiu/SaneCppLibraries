// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT

namespace
{
#if SC_PLATFORM_WINDOWS and SC_TLS_ENABLE_TEST_HOOKS
static constexpr size_t SchannelCredentialAcquisitionFailureTestFlag = static_cast<size_t>(1)
                                                                       << (sizeof(size_t) * 8 - 2);
#endif

static Result loadSchannel(void*& primary)
{
    primary = loadLibrary("secur32.dll");
    SC_TRY(checkTls(primary != nullptr, TlsError::BackendSchannelSecur32DllUnavailable));
    SC_TRY(checkTls(hasSymbol(primary, "AcquireCredentialsHandleA"), TlsError::BackendSchannelSymbolMissing));
    SC_TRY(checkTls(hasSymbol(primary, "InitializeSecurityContextA"), TlsError::BackendSchannelClientSymbolMissing));
    SC_TRY(checkTls(hasSymbol(primary, "AcceptSecurityContext"), TlsError::BackendSchannelServerSymbolMissing));
    SC_TRY(checkTls(hasSymbol(primary, "EncryptMessage"), TlsError::BackendSchannelEncryptMessageMissing));
    SC_TRY(checkTls(hasSymbol(primary, "DecryptMessage"), TlsError::BackendSchannelDecryptMessageMissing));
    return Result(true);
}

static bool schannelRecordRange(const char* storage, size_t size, const SecBuffer& buffer)
{
    const uintptr_t base  = reinterpret_cast<uintptr_t>(storage);
    const uintptr_t value = reinterpret_cast<uintptr_t>(buffer.pvBuffer);
    return buffer.pvBuffer != nullptr and value >= base and value - base <= size and
           buffer.cbBuffer <= size - (value - base);
}

static bool schannelDisabledProtocols(bool server, TlsVersion minimum, TlsVersion maximum, DWORD& disabled)
{
    if (not isSupportedMinimumTlsVersion(minimum) or not isSupportedMaximumTlsVersion(maximum) or
        (maximum != TlsVersion::Unknown and not tlsVersionAtLeast(maximum, minimum)))
        return false;
    disabled = server ? SP_PROT_PCT1_SERVER | SP_PROT_SSL2_SERVER | SP_PROT_SSL3_SERVER | SP_PROT_TLS1_SERVER |
                            SP_PROT_TLS1_1_SERVER
                      : SP_PROT_PCT1_CLIENT | SP_PROT_SSL2_CLIENT | SP_PROT_SSL3_CLIENT | SP_PROT_TLS1_CLIENT |
                            SP_PROT_TLS1_1_CLIENT;
#ifdef SP_PROT_DTLS_CLIENT
    disabled |= server ? SP_PROT_DTLS_SERVER : SP_PROT_DTLS_CLIENT;
#endif
#ifdef SP_PROT_DTLS1_2_CLIENT
    disabled |= server ? SP_PROT_DTLS1_2_SERVER : SP_PROT_DTLS1_2_CLIENT;
#endif
    if (minimum == TlsVersion::TLS13)
        disabled |= server ? SP_PROT_TLS1_2_SERVER : SP_PROT_TLS1_2_CLIENT;
#ifdef SP_PROT_TLS1_3_CLIENT
    if (maximum == TlsVersion::TLS12)
        disabled |= server ? SP_PROT_TLS1_3_SERVER : SP_PROT_TLS1_3_CLIENT;
#else
    if (minimum == TlsVersion::TLS13)
        return false;
#endif
    return true;
}

static SECURITY_STATUS acquireSchannelCredentials(void* acquireSymbol, TlsSchannelCredentialRuntime runtime,
                                                  bool server, TlsVersion minimum, TlsVersion maximum, DWORD flags,
                                                  PCCERT_CONTEXT certificate, CredHandle& credentials,
                                                  TimeStamp& expiry)
{
    const auto          acquire  = tlsFunction<decltype(&::AcquireCredentialsHandleA)>(acquireSymbol);
    const unsigned long use      = server ? SECPKG_CRED_INBOUND : SECPKG_CRED_OUTBOUND;
    DWORD               disabled = 0;
    if (not schannelDisabledProtocols(server, minimum, maximum, disabled))
        return SEC_E_UNSUPPORTED_FUNCTION;
#ifdef SCH_CREDENTIALS_VERSION
    if (runtime != TlsSchannelCredentialRuntime::Legacy)
    {
        TLS_PARAMETERS parameters         = {};
        parameters.grbitDisabledProtocols = disabled;
        SCH_CREDENTIALS options           = {};
        options.dwVersion                 = SCH_CREDENTIALS_VERSION;
        options.dwFlags                   = flags;
        options.cCreds                    = certificate == nullptr ? 0 : 1;
        options.paCred                    = certificate == nullptr ? nullptr : &certificate;
        options.cTlsParameters            = 1;
        options.pTlsParameters            = &parameters;
        return acquire(nullptr, const_cast<char*>(UNISP_NAME_A), use, nullptr, &options, nullptr, nullptr, &credentials,
                       &expiry);
    }
#else
    (void)runtime;
#endif
    if (minimum != TlsVersion::TLS12)
        return SEC_E_UNSUPPORTED_FUNCTION;
    SCHANNEL_CRED options         = {};
    options.dwVersion             = SCHANNEL_CRED_VERSION;
    options.dwFlags               = flags;
    options.cCreds                = certificate == nullptr ? 0 : 1;
    options.paCred                = certificate == nullptr ? nullptr : &certificate;
    options.grbitEnabledProtocols = server ? SP_PROT_TLS1_2_SERVER : SP_PROT_TLS1_2_CLIENT;
    return acquire(nullptr, const_cast<char*>(UNISP_NAME_A), use, nullptr, &options, nullptr, nullptr, &credentials,
                   &expiry);
}

static bool schannelStatusNeedsComplete(SECURITY_STATUS status)
{
    return status == SEC_I_COMPLETE_NEEDED or status == SEC_I_COMPLETE_AND_CONTINUE;
}

static bool schannelStatusContinues(SECURITY_STATUS status)
{
    return status == SEC_I_CONTINUE_NEEDED or status == SEC_I_COMPLETE_AND_CONTINUE;
}

static TlsError schannelHandshakeError(SECURITY_STATUS status, TlsError fallback)
{
#ifdef SEC_E_UNTRUSTED_ROOT
    if (status == SEC_E_UNTRUSTED_ROOT)
    {
        return TlsError::ConnectionSchannelPeerCertificateNotTrusted;
    }
#endif
#ifdef SEC_E_WRONG_PRINCIPAL
    if (status == SEC_E_WRONG_PRINCIPAL)
    {
        return TlsError::ConnectionSchannelPeerCertificateNameMismatch;
    }
#endif
#ifdef SEC_E_CERT_EXPIRED
    if (status == SEC_E_CERT_EXPIRED)
    {
        return TlsError::ConnectionSchannelPeerCertificateExpired;
    }
#endif
#ifdef SEC_E_CERT_UNKNOWN
    if (status == SEC_E_CERT_UNKNOWN)
    {
        return TlsError::ConnectionSchannelPeerCertificateWasRejected;
    }
#endif
#ifdef SEC_E_ALGORITHM_MISMATCH
    if (status == SEC_E_ALGORITHM_MISMATCH)
    {
        return TlsError::ConnectionSchannelHandshakeAlgorithmMismatch;
    }
#endif
#ifdef SEC_E_ILLEGAL_MESSAGE
    if (status == SEC_E_ILLEGAL_MESSAGE)
    {
        return TlsError::ConnectionSchannelReceivedInvalidTLSMessage;
    }
#endif
#ifdef SEC_E_INVALID_TOKEN
    if (status == SEC_E_INVALID_TOKEN)
    {
        return TlsError::ConnectionSchannelReceivedInvalidTLSMessage;
    }
#endif
    return fallback;
}

static Result updateSchannelConnectionInfo(TlsBackendInfo& info, void* queryContextSymbol, CtxtHandle* context,
                                           uint32_t& headerSize, uint32_t& trailerSize, uint32_t& maximumMessageSize,
                                           bool requireTLS13 = false)
{
    if (requireTLS13)
    {
        info.negotiatedVersion  = TlsVersion::Unknown;
        info.negotiatedProtocol = {};
    }
    SecPkgContext_StreamSizes sizes       = {};
    const SECURITY_STATUS     queryStatus = tlsFunction<decltype(&::QueryContextAttributesA)>(queryContextSymbol)(
        context, SECPKG_ATTR_STREAM_SIZES, &sizes);
    if (queryStatus != SEC_E_OK)
    {
        return Result::Error(TlsResultCategory, TlsError::ConnectionSchannelStreamSizeQueryFailed);
    }
    headerSize         = sizes.cbHeader;
    trailerSize        = sizes.cbTrailer;
    maximumMessageSize = sizes.cbMaximumMessage;

    TlsVersion freshVersion = TlsVersion::Unknown;
    StringSpan freshProtocol;

    SecPkgContext_ConnectionInfo connectionInfo = {};
    if (tlsFunction<decltype(&::QueryContextAttributesA)>(queryContextSymbol)(context, SECPKG_ATTR_CONNECTION_INFO,
                                                                              &connectionInfo) == SEC_E_OK)
    {
#ifdef SP_PROT_TLS1_3_CLIENT
        if ((connectionInfo.dwProtocol & (SP_PROT_TLS1_3_CLIENT | SP_PROT_TLS1_3_SERVER)) != 0)
        {
            freshVersion  = TlsVersion::TLS13;
            freshProtocol = "TLSv1.3";
        }
        else
#endif
            if ((connectionInfo.dwProtocol & (SP_PROT_TLS1_2_CLIENT | SP_PROT_TLS1_2_SERVER)) != 0)
        {
            freshVersion  = TlsVersion::TLS12;
            freshProtocol = "TLSv1.2";
        }
    }
    if (requireTLS13 and freshVersion == TlsVersion::Unknown)
        return Result::Error(TlsResultCategory, TlsError::ConnectionSchannelControlVersionUnavailable);
    if (requireTLS13 and freshVersion != TlsVersion::TLS13)
        return Result::Error(TlsResultCategory, TlsError::ConnectionSchannelControlVersionChanged);
    if (freshVersion != TlsVersion::Unknown)
    {
        info.negotiatedVersion  = freshVersion;
        info.negotiatedProtocol = freshProtocol;
    }
    return Result(true);
}

static const TlsConnectionVTable SchannelConnectionVTable = {
    &TlsConnectionPrivate::closeSchannel,
    &TlsConnectionPrivate::startSchannelClient,
    &TlsConnectionPrivate::startSchannelServer,
    &TlsConnectionPrivate::consumeSchannelEncrypted,
    &TlsConnectionPrivate::produceSchannelEncrypted,
    &TlsConnectionPrivate::consumeSchannelPlaintext,
    &TlsConnectionPrivate::produceSchannelPlaintext,
    &TlsConnectionPrivate::closeSchannelNotify,
};
} // namespace

Result TlsBackend::Internal::loadSchannelRuntime()
{
    SC_TRY(loadSchannel(primaryLibrary));
    const auto loadSymbol = [this](void* library, const char* name)
    { return findProviderSymbol(TlsBackendKind::Schannel, library, name); };
#if SC_PLATFORM_WINDOWS && defined(SCH_CREDENTIALS_VERSION) && defined(SP_PROT_TLS1_3_CLIENT)
    platformLibrary1 = loadLibrary("ntdll.dll");
    const auto versionQuery =
        tlsFunction<LONG(WINAPI*)(OSVERSIONINFOEXW*)>(loadSymbol(platformLibrary1, "RtlGetVersion"));
    OSVERSIONINFOEXW version    = {};
    version.dwOSVersionInfoSize = sizeof(version);
    SC_TRY(checkTls(versionQuery != nullptr and versionQuery(&version) == 0,
                    TlsError::BackendSchannelRuntimeVersionUnavailable));
    schannelRuntime = schannelCredentialRuntime(version.dwMajorVersion, version.dwBuildNumber,
                                                version.wProductType != VER_NT_WORKSTATION);
#endif
    secondaryLibrary = loadLibrary("crypt32.dll");
    SC_TRY(checkTls(secondaryLibrary != nullptr, TlsError::BackendSchannelCrypt32DllUnavailable));
    platformLibrary2 = loadLibrary("ncrypt.dll");
    SC_TRY(checkTls(platformLibrary2 != nullptr, TlsError::BackendSchannelNcryptDllUnavailable));

    pSchannelAcquireCredentials    = loadSymbol(primaryLibrary, "AcquireCredentialsHandleA");
    pSchannelFreeCredentials       = loadSymbol(primaryLibrary, "FreeCredentialsHandle");
    pSchannelInitializeContext     = loadSymbol(primaryLibrary, "InitializeSecurityContextA");
    pSchannelAcceptContext         = loadSymbol(primaryLibrary, "AcceptSecurityContext");
    pSchannelDeleteContext         = loadSymbol(primaryLibrary, "DeleteSecurityContext");
    pSchannelQueryContext          = loadSymbol(primaryLibrary, "QueryContextAttributesA");
    pSchannelEncryptMessage        = loadSymbol(primaryLibrary, "EncryptMessage");
    pSchannelDecryptMessage        = loadSymbol(primaryLibrary, "DecryptMessage");
    pSchannelApplyControlToken     = loadSymbol(primaryLibrary, "ApplyControlToken");
    pSchannelCompleteAuthToken     = loadSymbol(primaryLibrary, "CompleteAuthToken");
    pSchannelFreeCertificate       = loadSymbol(secondaryLibrary, "CertFreeCertificateContext");
    pSchannelCloseCertificateStore = loadSymbol(secondaryLibrary, "CertCloseStore");
    pSchannelFreeCNGObject         = loadSymbol(platformLibrary2, "NCryptFreeObject");

    SC_TRY(checkTls(pSchannelAcquireCredentials != nullptr, TlsError::BackendSchannelAcquireCredentialsSymbolMissing));
    SC_TRY(checkTls(pSchannelFreeCredentials != nullptr, TlsError::BackendSchannelFreeCredentialsSymbolMissing));
    SC_TRY(checkTls(pSchannelInitializeContext != nullptr, TlsError::BackendSchannelInitializeContextSymbolMissing));
    SC_TRY(checkTls(pSchannelAcceptContext != nullptr, TlsError::BackendSchannelAcceptContextSymbolMissing));
    SC_TRY(checkTls(pSchannelDeleteContext != nullptr, TlsError::BackendSchannelDeleteContextSymbolMissing));
    SC_TRY(checkTls(pSchannelQueryContext != nullptr, TlsError::BackendSchannelQueryContextSymbolMissing));
    SC_TRY(checkTls(pSchannelEncryptMessage != nullptr, TlsError::BackendSchannelEncryptSymbolMissing));
    SC_TRY(checkTls(pSchannelDecryptMessage != nullptr, TlsError::BackendSchannelDecryptSymbolMissing));
    SC_TRY(checkTls(pSchannelApplyControlToken != nullptr, TlsError::BackendSchannelControlTokenSymbolMissing));
    SC_TRY(checkTls(pSchannelFreeCertificate != nullptr, TlsError::BackendSchannelCertificateFreeSymbolMissing));
    SC_TRY(checkTls(pSchannelCloseCertificateStore != nullptr,
                    TlsError::BackendSchannelCertificateStoreCloseSymbolMissing));
    SC_TRY(checkTls(pSchannelFreeCNGObject != nullptr, TlsError::BackendSchannelCNGObjectFreeSymbolMissing));
    return Result(true);
}

void TlsConnectionPrivate::closeSchannel()
{
    static_assert(sizeof(CredHandle) <= SchannelHandleStorageSize, "Schannel credential handle storage too small");
    static_assert(sizeof(CtxtHandle) <= SchannelHandleStorageSize, "Schannel context handle storage too small");
    auto& native  = internal.get().schannel();
    auto& runtime = backend->internal.get();

#if defined(SC_TLS_SCHANNEL_MESSAGES)
    if (native.messages)
        native.clearMessages();
#endif
    if (native.contextInitialized)
        (void)tlsFunction<decltype(&::DeleteSecurityContext)>(runtime.pSchannelDeleteContext)(
            reinterpret_cast<CtxtHandle*>(native.contextStorage));
    if (native.credentialsInitialized)
        (void)tlsFunction<decltype(&::FreeCredentialsHandle)>(runtime.pSchannelFreeCredentials)(
            reinterpret_cast<CredHandle*>(native.credentialsStorage));
#if defined(SC_TLS_SCHANNEL_MESSAGES)
    if (native.alternateInitialized)
        (void)tlsFunction<decltype(&::FreeCredentialsHandle)>(runtime.pSchannelFreeCredentials)(
            &native.alternateCredentials);
#endif
    if (native.borrowedKey != 0 and native.callerFreesBorrowedKey)
        (void)tlsFunction<decltype(&::NCryptFreeObject)>(runtime.pSchannelFreeCNGObject)(native.borrowedKey);
    if (native.certificateContext != nullptr)
        (void)tlsFunction<decltype(&::CertFreeCertificateContext)>(runtime.pSchannelFreeCertificate)(
            static_cast<PCCERT_CONTEXT>(native.certificateContext));
    if (native.certificateStore != nullptr)
        (void)tlsFunction<decltype(&::CertCloseStore)>(runtime.pSchannelCloseCertificateStore)(
            static_cast<HCERTSTORE>(native.certificateStore), 0);
}

#include "TlsSchannelTrust.inl"

Result TlsConnectionPrivate::startSchannelClient(const TlsClientOptions& options)
{
    SC_TRY(checkTls(state == TlsConnectionState::Idle, TlsError::ConnectionConnectionAlreadyStarted));
    if (options.verifyMode != TlsVerifyMode::InsecureNoVerify and options.serverName.isEmpty())
    {
        state = TlsConnectionState::Error;
        return Result::Error(TlsResultCategory, TlsError::ConnectionSchannelVerifiedClientRequiresServerName);
    }
    SC_TRY(checkTls(options.serverName.isEmpty() or options.serverName.getEncoding() != StringEncoding::Utf16,
                    TlsError::ConnectionSchannelServerNameNotUTF16));
    SC_TRY(checkTls(options.serverName.isEmpty() or (options.serverName.isNullTerminated() and
                                                     memchr(options.serverName.bytesWithoutTerminator(), 0,
                                                            options.serverName.sizeInBytes()) == nullptr),
                    TlsError::ConnectionSchannelServerNameNullTerminated));
    SC_TRY(checkTls(options.caCertificatesPath.isEmpty() and
                        (options.caCertificates.empty() or options.verifyMode != TlsVerifyMode::InsecureNoVerify),
                    TlsError::ConnectionSchannelCustomCACertificatesAreNotImplementedYet));
    SC_TRY(checkTls(options.certificate.pemCertificateChain.empty() and options.certificate.pemPrivateKey.empty(),
                    TlsError::ConnectionSchannelClientCertificatesAreNotImplementedYet));
    SC_TRY(checkTls(options.alpnProtocols.empty(), TlsError::ConnectionSchannelALPNNotImplementedYet));
    SC_TRY(schannelVersionPolicy(backend->getCapabilities().supportsTLS13, options.minimumVersion,
                                 options.maximumVersion));

    DWORD credentialFlags = SCH_USE_STRONG_CRYPTO | SCH_CRED_NO_DEFAULT_CREDS;
    if (not options.caCertificates.empty())
    {
        SC_TRY(prepareSchannelRoots(options));
        credentialFlags |= SCH_CRED_MANUAL_CRED_VALIDATION;
    }
    else if (options.verifyMode == TlsVerifyMode::InsecureNoVerify)
    {
        credentialFlags |= SCH_CRED_MANUAL_CRED_VALIDATION;
    }
    else
    {
        credentialFlags |= SCH_CRED_AUTO_CRED_VALIDATION;
    }

    auto*     credentials = reinterpret_cast<CredHandle*>(internal.get().schannel().credentialsStorage);
    TimeStamp expiry      = {};
    // Schannel chooses the record mode before sending the first byte. Pin an omitted ceiling to the floor.
    const TlsVersion maximum =
        options.maximumVersion == TlsVersion::Unknown ? options.minimumVersion : options.maximumVersion;
    SECURITY_STATUS status = acquireSchannelCredentials(
        backend->internal.get().pSchannelAcquireCredentials, backend->internal.get().schannelRuntime, false,
        options.minimumVersion, maximum, credentialFlags, nullptr, *credentials, expiry);
    if (status != SEC_E_OK)
    {
        state = TlsConnectionState::Error;
        return Result::Error(TlsResultCategory, TlsError::ConnectionSchannelCredentialAcquisitionFailed);
    }
    internal.get().schannel().credentialsInitialized = true;

    internal.get().schannel().clientTarget = options.serverName;
#if defined(SC_TLS_SCHANNEL_MESSAGES)
    if (options.minimumVersion == TlsVersion::TLS13)
    {
        auto& channel    = internal.get().schannel();
        channel.messages = true;
        if (not channel.keys.open())
            return schannel13Error(TlsError::ConnectionSchannelHandshakeAlgorithmMismatch);
        state = TlsConnectionState::Handshaking;
        return schannel13Step();
    }
#endif

    SecBuffer outputBuffer  = {};
    outputBuffer.BufferType = SECBUFFER_TOKEN;
    outputBuffer.pvBuffer   = internal.get().schannel().outputStorage;
    outputBuffer.cbBuffer   = static_cast<unsigned long>(SchannelEncryptedStorageSize);
    SecBufferDesc output    = {};
    output.ulVersion        = SECBUFFER_VERSION;
    output.cBuffers         = 1;
    output.pBuffers         = &outputBuffer;

    constexpr unsigned long requestFlags = ISC_REQ_SEQUENCE_DETECT | ISC_REQ_REPLAY_DETECT | ISC_REQ_CONFIDENTIALITY |
                                           ISC_REQ_EXTENDED_ERROR | ISC_REQ_STREAM;
    unsigned long attributes = 0;
    auto*         context    = reinterpret_cast<CtxtHandle*>(internal.get().schannel().contextStorage);
    char*         targetName =
        options.serverName.isEmpty() ? nullptr : const_cast<char*>(options.serverName.bytesIncludingTerminator());
    status = tlsFunction<decltype(&::InitializeSecurityContextA)>(backend->internal.get().pSchannelInitializeContext)(
        credentials, nullptr, targetName, requestFlags, 0, SECURITY_NATIVE_DREP, nullptr, 0, context, &output,
        &attributes, &expiry);
    if (schannelStatusNeedsComplete(status))
    {
        // SSPI has already returned a context. Even if completion fails,
        // close must release that context before its credentials.
        internal.get().schannel().contextInitialized = true;
        state                                        = TlsConnectionState::Error;
        SC_TRY(checkTls(backend->internal.get().pSchannelCompleteAuthToken != nullptr,
                        TlsError::ConnectionSchannelCompleteAuthTokenSymbolMissing));
        const SECURITY_STATUS completeStatus = tlsFunction<decltype(&::CompleteAuthToken)>(
            backend->internal.get().pSchannelCompleteAuthToken)(context, &output);
        if (completeStatus != SEC_E_OK)
        {
            return Result::Error(TlsResultCategory, TlsError::ConnectionSchannelClientHandshakeCompletionFailed);
        }
    }
    if (not schannelStatusContinues(status) and status != SEC_I_COMPLETE_NEEDED and status != SEC_E_OK)
    {
        state = TlsConnectionState::Error;
        (void)tlsFunction<decltype(&::FreeCredentialsHandle)>(backend->internal.get().pSchannelFreeCredentials)(
            credentials);
        internal.get().schannel().credentialsInitialized = false;
        return Result::Error(TlsResultCategory,
                             schannelHandshakeError(status, TlsError::ConnectionSchannelClientHandshakeFailed));
    }

    internal.get().schannel().contextInitialized = true;
    if (outputBuffer.cbBuffer > SchannelEncryptedStorageSize)
    {
        state = TlsConnectionState::Error;
        return Result::Error(TlsResultCategory, TlsError::ConnectionSchannelEncryptedOutputStorageFull);
    }
    internal.get().schannel().outputOffset = 0;
    internal.get().schannel().outputSize   = outputBuffer.cbBuffer;
    if (schannelStatusContinues(status))
    {
        state = TlsConnectionState::Handshaking;
    }
    else
    {
        const Result updateInfo = updateSchannelConnectionInfo(
            info, backend->internal.get().pSchannelQueryContext, context, internal.get().schannel().headerSize,
            internal.get().schannel().trailerSize, internal.get().schannel().maximumMessageSize);
        if (not updateInfo)
        {
            state = TlsConnectionState::Error;
            return updateInfo;
        }
        SC_TRY(verifySchannelPeer());
        state = TlsConnectionState::Connected;
    }
    return Result(true);
}

Result TlsConnectionPrivate::startSchannelBorrowedServer(const TlsServerOptions& options)
{
    const auto& identity = options.schannelBorrowedIdentity;
    SC_TRY(checkTls(state == TlsConnectionState::Idle, TlsError::ConnectionConnectionAlreadyStarted));
    SC_TRY(checkTls(identity.keyScope == TlsSchannelKeyScope::CurrentUser,
                    TlsError::ConnectionSchannelBorrowedIdentityUnsupported));
    SC_TRY(checkTls(not identity.leafCertificateDer.empty() and identity.leafCertificateDer.sizeInBytes() <= 16384 and
                        identity.intermediateCertificatesDer.sizeInElements() <= 4 and
                        identity.keyName.getEncoding() == StringEncoding::Utf16 and
                        identity.keyName.isNullTerminated() and not identity.keyName.isEmpty() and
                        identity.keyName.sizeInBytes() <= 510 and
                        identity.keyName.sizeInBytes() % sizeof(wchar_t) == 0 and
                        options.pkcs12Identity.data.empty() and options.pkcs12Identity.password.isEmpty() and
                        options.certificate.pemCertificateChain.empty() and options.certificate.pemPrivateKey.empty(),
                    TlsError::ConnectionSchannelBorrowedIdentityInvalid));
    wchar_t keyName[256] = {};
    ::memcpy(keyName, identity.keyName.bytesWithoutTerminator(), identity.keyName.sizeInBytes());
    for (size_t index = 0; index < identity.keyName.sizeInBytes() / sizeof(wchar_t); ++index)
        SC_TRY(checkTls(keyName[index] != 0, TlsError::ConnectionSchannelBorrowedIdentityInvalid));
    for (const auto& intermediate : identity.intermediateCertificatesDer)
        SC_TRY(checkTls(not intermediate.empty() and intermediate.sizeInBytes() <= 16384,
                        TlsError::ConnectionSchannelBorrowedIdentityInvalid));

    auto& runtime = backend->internal.get();
#if SC_TLS_ENABLE_TEST_HOOKS
    ++runtime.schannelIdentitySetupEntriesForTest;
#endif
    const auto openStore =
        tlsFunction<decltype(&::CertOpenStore)>(loadSymbol(runtime.secondaryLibrary, "CertOpenStore"));
    const auto addCertificate = tlsFunction<decltype(&::CertAddEncodedCertificateToStore)>(
        loadSymbol(runtime.secondaryLibrary, "CertAddEncodedCertificateToStore"));
    const auto setProperty = tlsFunction<decltype(&::CertSetCertificateContextProperty)>(
        loadSymbol(runtime.secondaryLibrary, "CertSetCertificateContextProperty"));
    const auto acquire = tlsFunction<decltype(&::CryptAcquireCertificatePrivateKey)>(
        loadSymbol(runtime.secondaryLibrary, "CryptAcquireCertificatePrivateKey"));
    const auto exportPublic = tlsFunction<decltype(&::CryptExportPublicKeyInfo)>(
        loadSymbol(runtime.secondaryLibrary, "CryptExportPublicKeyInfo"));
    const auto comparePublic = tlsFunction<decltype(&::CertComparePublicKeyInfo)>(
        loadSymbol(runtime.secondaryLibrary, "CertComparePublicKeyInfo"));
    const auto getKeyProperty =
        tlsFunction<decltype(&::NCryptGetProperty)>(loadSymbol(runtime.platformLibrary2, "NCryptGetProperty"));
    SC_TRY(checkTls(openStore and addCertificate and setProperty and acquire and exportPublic and comparePublic and
                        getKeyProperty,
                    TlsError::ConnectionSchannelBorrowedIdentitySymbolsMissing));
    HCERTSTORE store = openStore(CERT_STORE_PROV_MEMORY, 0, 0, 0, nullptr);
    SC_TRY(checkTls(store != nullptr, TlsError::ConnectionSchannelBorrowedIdentityAcquisitionFailed));
    auto closeStore = MakeDeferred(
        [&] { (void)tlsFunction<decltype(&::CertCloseStore)>(runtime.pSchannelCloseCertificateStore)(store, 0); });
    PCCERT_CONTEXT certificate = nullptr;
    SC_TRY(checkTls(
        addCertificate(store, X509_ASN_ENCODING, reinterpret_cast<const BYTE*>(identity.leafCertificateDer.data()),
                       static_cast<DWORD>(identity.leafCertificateDer.sizeInBytes()), CERT_STORE_ADD_NEW, &certificate),
        TlsError::ConnectionSchannelBorrowedIdentityInvalid));
    auto freeCertificate = MakeDeferred(
        [&]
        { (void)tlsFunction<decltype(&::CertFreeCertificateContext)>(runtime.pSchannelFreeCertificate)(certificate); });
    for (const auto& intermediate : identity.intermediateCertificatesDer)
        SC_TRY(checkTls(addCertificate(store, X509_ASN_ENCODING, reinterpret_cast<const BYTE*>(intermediate.data()),
                                       static_cast<DWORD>(intermediate.sizeInBytes()), CERT_STORE_ADD_NEW, nullptr),
                        TlsError::ConnectionSchannelBorrowedIdentityInvalid));
    CRYPT_KEY_PROV_INFO reference = {};
    reference.pwszContainerName   = const_cast<wchar_t*>(keyName);
    reference.pwszProvName        = const_cast<wchar_t*>(MS_KEY_STORAGE_PROVIDER);
    reference.dwFlags             = CRYPT_SILENT;
    SC_TRY(checkTls(setProperty(certificate, CERT_KEY_PROV_INFO_PROP_ID, 0, &reference),
                    TlsError::ConnectionSchannelBorrowedIdentityAcquisitionFailed));
    HCRYPTPROV_OR_NCRYPT_KEY_HANDLE key        = 0;
    DWORD                           keySpec    = 0;
    BOOL                            callerFree = FALSE;
#if SC_TLS_ENABLE_TEST_HOOKS
    ++runtime.schannelKeyAcquisitionAttemptsForTest;
#endif
    if (not acquire(certificate,
                    CRYPT_ACQUIRE_ONLY_NCRYPT_KEY_FLAG | CRYPT_ACQUIRE_SILENT_FLAG | CRYPT_ACQUIRE_NO_HEALING |
                        CRYPT_ACQUIRE_COMPARE_KEY_FLAG,
                    nullptr, &key, &keySpec, &callerFree))
    {
        return Result::Error(TlsResultCategory, ::GetLastError() == static_cast<DWORD>(NTE_BAD_PUBLIC_KEY)
                                                    ? TlsError::ConnectionSchannelBorrowedIdentityMismatch
                                                    : TlsError::ConnectionSchannelBorrowedIdentityAcquisitionFailed);
    }
    auto freeKey = MakeDeferred(
        [&]
        {
            if (callerFree)
                (void)tlsFunction<decltype(&::NCryptFreeObject)>(runtime.pSchannelFreeCNGObject)(key);
        });
    wchar_t algorithm[16] = {};
    DWORD   propertySize  = 0;
    DWORD   usage         = 0;
    DWORD   keyBits       = 0;
    SC_TRY(checkTls(keySpec == CERT_NCRYPT_KEY_SPEC and
                        getKeyProperty(key, NCRYPT_ALGORITHM_PROPERTY, reinterpret_cast<BYTE*>(algorithm),
                                       sizeof(algorithm), &propertySize, NCRYPT_SILENT_FLAG) == ERROR_SUCCESS and
                        algorithm[0] == L'R' and algorithm[1] == L'S' and algorithm[2] == L'A' and algorithm[3] == 0 and
                        getKeyProperty(key, NCRYPT_KEY_USAGE_PROPERTY, reinterpret_cast<BYTE*>(&usage), sizeof(usage),
                                       &propertySize, NCRYPT_SILENT_FLAG) == ERROR_SUCCESS and
                        (usage & NCRYPT_ALLOW_SIGNING_FLAG) != 0 and
                        getKeyProperty(key, NCRYPT_LENGTH_PROPERTY, reinterpret_cast<BYTE*>(&keyBits), sizeof(keyBits),
                                       &propertySize, NCRYPT_SILENT_FLAG) == ERROR_SUCCESS and
                        keyBits >= 2048,
                    TlsError::ConnectionSchannelBorrowedIdentityUnsupported));
    alignas(void*) BYTE publicBytes[8192];
    DWORD               publicSize = sizeof(publicBytes);
    SC_TRY(checkTls(exportPublic(key, keySpec, X509_ASN_ENCODING, reinterpret_cast<PCERT_PUBLIC_KEY_INFO>(publicBytes),
                                 &publicSize) and
                        comparePublic(X509_ASN_ENCODING, &certificate->pCertInfo->SubjectPublicKeyInfo,
                                      reinterpret_cast<PCERT_PUBLIC_KEY_INFO>(publicBytes)),
                    TlsError::ConnectionSchannelBorrowedIdentityMismatch));
    const DWORD credentialFlags = SCH_USE_STRONG_CRYPTO | SCH_CRED_NO_DEFAULT_CREDS | SCH_CRED_MEMORY_STORE_CERT;

    auto&     native                 = internal.get().schannel();
    auto*     credentials            = reinterpret_cast<CredHandle*>(native.credentialsStorage);
    TimeStamp expiry                 = {};
    bool      forceCredentialFailure = false;
#if SC_TLS_ENABLE_TEST_HOOKS
    forceCredentialFailure = (backend->activeConnections & SchannelCredentialAcquisitionFailureTestFlag) != 0;
    backend->activeConnections &= ~SchannelCredentialAcquisitionFailureTestFlag;
#endif
    // Keep TLS 1.3 visible to Schannel on a mixed listener so SSPI generates
    // the TLS 1.2 downgrade sentinel in its authenticated ServerHello.
    const auto maximum =
        options.maximumVersion == TlsVersion::Unknown ? options.minimumVersion : options.maximumVersion;
    SC_TRY(checkTls(not forceCredentialFailure and
                        acquireSchannelCredentials(runtime.pSchannelAcquireCredentials, runtime.schannelRuntime, true,
                                                   options.minimumVersion, maximum, credentialFlags, certificate,
                                                   *credentials, expiry) == SEC_E_OK,
                    TlsError::ConnectionSchannelServerCredentialAcquisitionFailed));
    native.credentialsInitialized = true;
    native.server                 = true;
    native.certificateStore       = store;
    native.certificateContext     = const_cast<CERT_CONTEXT*>(certificate);
    native.borrowedKey            = key;
    native.callerFreesBorrowedKey = callerFree != FALSE;
    state                         = TlsConnectionState::Handshaking;
    freeKey.disarm();
    freeCertificate.disarm();
    closeStore.disarm();
#if defined(SC_TLS_SCHANNEL_MESSAGES)
    if (options.minimumVersion == TlsVersion::TLS12 and options.maximumVersion == TlsVersion::TLS13)
    {
        // Message mode accepts only TLS 1.3. Stream mode checks its result below.
        if (acquireSchannelCredentials(runtime.pSchannelAcquireCredentials, runtime.schannelRuntime, true,
                                       TlsVersion::TLS13, TlsVersion::TLS13, credentialFlags, certificate,
                                       native.alternateCredentials, expiry) != SEC_E_OK)
            return schannel13Error(TlsError::ConnectionSchannelServerCredentialAcquisitionFailed);
        native.alternateInitialized = true;
        native.selectingVersion     = true;
    }
    if (options.minimumVersion == TlsVersion::TLS13)
    {
        native.messages = true;
        if (not native.keys.open())
            return schannel13Error(TlsError::ConnectionSchannelHandshakeAlgorithmMismatch);
    }
#endif

    return Result(true);
}

Result TlsConnectionPrivate::startSchannelServer(const TlsServerOptions& options)
{
    SC_TRY(checkTls(state == TlsConnectionState::Idle, TlsError::ConnectionConnectionAlreadyStarted));
    SC_TRY((options.pkcs12Identity.data.empty() and options.pkcs12Identity.password.isEmpty())
               ? Result(true)
               : Result::Error(TlsResultCategory,
                               (not options.schannelBorrowedIdentity.leafCertificateDer.empty() or
                                not options.schannelBorrowedIdentity.keyName.isEmpty() or
                                not options.schannelBorrowedIdentity.intermediateCertificatesDer.empty())
                                   ? TlsError::ConnectionSchannelBorrowedIdentityInvalid
                                   : TlsError::ConnectionSchannelPKCS12IdentityUnsupported));
    SC_TRY(schannelVersionPolicy(backend->getCapabilities().supportsTLS13, options.minimumVersion,
                                 options.maximumVersion, true));
    SC_TRY(checkTls(options.alpnProtocols.empty(), TlsError::ConnectionSchannelServerALPNNotImplementedYet));
    SC_TRY(checkTls(options.caCertificates.empty() and options.caCertificatesPath.isEmpty(),
                    TlsError::ConnectionSchannelServerCustomCACertificatesAreNotImplementedYet));
    SC_TRY(checkTls(options.serverNameCertificates.empty(),
                    TlsError::ConnectionSchannelSNICertificateSelectionNotImplementedYet));
    SC_TRY(checkTls(options.verifyMode != TlsVerifyMode::VerifyPeer,
                    TlsError::ConnectionSchannelClientCertificateVerificationNotImplementedYet));
    return startSchannelBorrowedServer(options);
}

#if defined(SC_TLS_SCHANNEL_MESSAGES)
#include "TlsSchannelMessages.inl"
#endif

Result TlsConnectionPrivate::consumeSchannelEncrypted(Span<const char> bytes, size_t& consumed)
{
    if (state == TlsConnectionState::Error)
        return Result::Error(TlsResultCategory, TlsError::ConnectionSchannelReceivedInvalidTLSMessage);
    SC_TRY(checkTls(internal.get().schannel().contextInitialized or
                        (internal.get().schannel().server and state == TlsConnectionState::Handshaking),
                    TlsError::ConnectionMissingSchannelContext));
    const size_t available = SchannelEncryptedStorageSize - internal.get().schannel().inputSize;
    const size_t toCopy    = available < bytes.sizeInBytes() ? available : bytes.sizeInBytes();
    if (toCopy > 0)
    {
        memcpy(internal.get().schannel().inputStorage + internal.get().schannel().inputSize, bytes.data(), toCopy);
        internal.get().schannel().inputSize += toCopy;
        consumed = toCopy;
    }

#if defined(SC_TLS_SCHANNEL_MESSAGES)
    auto& native = internal.get().schannel();
    if (native.selectingVersion)
    {
        const auto offer = native.hello.feed({native.inputStorage, native.inputSize}, native.plaintextStorage);
        if (offer == TlsClientHello::Offer::Incomplete and native.inputSize < SchannelEncryptedStorageSize)
            return Result(true);
        native.selectingVersion = false;
        if (offer == TlsClientHello::Offer::TLS13)
        {
            auto&      current          = *reinterpret_cast<CredHandle*>(native.credentialsStorage);
            const auto previous         = current;
            current                     = native.alternateCredentials;
            native.alternateCredentials = previous;
            native.messages             = true;
            if (not native.keys.open())
                return schannel13Error(TlsError::ConnectionSchannelHandshakeAlgorithmMismatch);
        }
        else if (offer != TlsClientHello::Offer::TLS12)
            return schannel13Error(TlsError::ConnectionSchannelReceivedInvalidTLSMessage);
    }
    if (native.messages)
        return schannel13Read();
#endif
    if (state == TlsConnectionState::Handshaking)
    {
        bool complete = false;
        return advanceSchannelHandshake(false, complete);
    }
    SC_TRY(checkTls(toCopy > 0 or bytes.empty(), TlsError::ConnectionSchannelEncryptedInputStorageFull));
    return Result(true);
}

Result TlsConnectionPrivate::advanceSchannelHandshake(bool postHandshake, bool& complete)
{
    complete = false;
    // A post-handshake step retains authentication and public Connected state.
    SC_TRY(checkTls(not postHandshake or
                        (state == TlsConnectionState::Connected and info.negotiatedVersion == TlsVersion::TLS13),
                    TlsError::ConnectionSchannelRenegotiationNotImplementedYet));
    compactTlsQueue(internal.get().schannel().outputStorage, internal.get().schannel().outputOffset,
                    internal.get().schannel().outputSize);
    const size_t outputAvailable = SchannelEncryptedStorageSize - internal.get().schannel().outputSize;
    SC_TRY(checkTls(outputAvailable > 0, TlsError::ConnectionSchannelEncryptedOutputStorageFull));

    SecBuffer inputBuffers[2]  = {};
    inputBuffers[0].BufferType = SECBUFFER_TOKEN;
    inputBuffers[0].pvBuffer   = internal.get().schannel().inputStorage;
    inputBuffers[0].cbBuffer   = static_cast<unsigned long>(internal.get().schannel().inputSize);
    inputBuffers[1].BufferType = SECBUFFER_EMPTY;
    SecBufferDesc input        = {};
    input.ulVersion            = SECBUFFER_VERSION;
    input.cBuffers             = 2;
    input.pBuffers             = inputBuffers;

    SecBuffer outputBuffer  = {};
    outputBuffer.BufferType = SECBUFFER_TOKEN;
    outputBuffer.pvBuffer   = internal.get().schannel().outputStorage + internal.get().schannel().outputSize;
    outputBuffer.cbBuffer   = static_cast<unsigned long>(outputAvailable);
    SecBufferDesc output    = {};
    output.ulVersion        = SECBUFFER_VERSION;
    output.cBuffers         = 1;
    output.pBuffers         = &outputBuffer;

    constexpr unsigned long clientRequestFlags = ISC_REQ_SEQUENCE_DETECT | ISC_REQ_REPLAY_DETECT |
                                                 ISC_REQ_CONFIDENTIALITY | ISC_REQ_EXTENDED_ERROR | ISC_REQ_STREAM;
    constexpr unsigned long serverRequestFlags = ASC_REQ_SEQUENCE_DETECT | ASC_REQ_REPLAY_DETECT |
                                                 ASC_REQ_CONFIDENTIALITY | ASC_REQ_EXTENDED_ERROR | ASC_REQ_STREAM;
    unsigned long attributes  = 0;
    TimeStamp     expiry      = {};
    auto*         credentials = reinterpret_cast<CredHandle*>(internal.get().schannel().credentialsStorage);
    auto*         context     = reinterpret_cast<CtxtHandle*>(internal.get().schannel().contextStorage);

    char* targetName = internal.get().schannel().clientTarget.isEmpty()
                           ? nullptr
                           : const_cast<char*>(internal.get().schannel().clientTarget.bytesIncludingTerminator());

    const size_t previousInputSize = internal.get().schannel().inputSize;

    const SECURITY_STATUS status =
        internal.get().schannel().server
            ? tlsFunction<decltype(&::AcceptSecurityContext)>(backend->internal.get().pSchannelAcceptContext)(
                  credentials, internal.get().schannel().contextInitialized ? context : nullptr, &input,
                  serverRequestFlags, SECURITY_NATIVE_DREP, context, &output, &attributes, &expiry)
            : tlsFunction<decltype(&::InitializeSecurityContextA)>(backend->internal.get().pSchannelInitializeContext)(
                  credentials, context, targetName, clientRequestFlags, 0, SECURITY_NATIVE_DREP, &input, 0, context,
                  &output, &attributes, &expiry);
    if (status == SEC_E_INCOMPLETE_MESSAGE)
    {
        if (postHandshake)
        {
            internal.get().schannel().controlNeedsInput = true;
            internal.get().schannel().controlInputSize  = internal.get().schannel().inputSize;
        }
        if (internal.get().schannel().inputSize == SchannelEncryptedStorageSize)
        {
            state = TlsConnectionState::Error;
            return Result::Error(TlsResultCategory, TlsError::ConnectionSchannelEncryptedInputStorageFull);
        }
        return Result(true);
    }
    if (internal.get().schannel().server and
        (schannelStatusContinues(status) or status == SEC_E_OK or status == SEC_I_COMPLETE_NEEDED))
    {
        internal.get().schannel().contextInitialized = true;
    }
    if (schannelStatusNeedsComplete(status))
    {
        if (not backend->internal.get().pSchannelCompleteAuthToken)
        {
            state = TlsConnectionState::Error;
            return Result::Error(TlsResultCategory, TlsError::ConnectionSchannelCompleteAuthTokenSymbolMissing);
        }
        const SECURITY_STATUS completeStatus = tlsFunction<decltype(&::CompleteAuthToken)>(
            backend->internal.get().pSchannelCompleteAuthToken)(context, &output);
        if (completeStatus != SEC_E_OK)
        {
            state = TlsConnectionState::Error;
            return Result::Error(TlsResultCategory, TlsError::ConnectionSchannelHandshakeCompletionFailed);
        }
    }

    if (not(status == SEC_E_OK or schannelStatusContinues(status) or schannelStatusNeedsComplete(status)))
    {
        state = TlsConnectionState::Error;
        return Result::Error(TlsResultCategory,
                             schannelHandshakeError(status, TlsError::ConnectionSchannelHandshakeFailed));
    }
    if (outputBuffer.cbBuffer > outputAvailable)
    {
        state = TlsConnectionState::Error;
        return Result::Error(TlsResultCategory, TlsError::ConnectionSchannelEncryptedOutputStorageFull);
    }
    internal.get().schannel().outputSize += outputBuffer.cbBuffer;
    if (inputBuffers[1].BufferType == SECBUFFER_EXTRA and inputBuffers[1].cbBuffer > 0)
    {
        if (inputBuffers[1].cbBuffer > internal.get().schannel().inputSize)
        {
            state = TlsConnectionState::Error;
            return Result::Error(TlsResultCategory, TlsError::ConnectionSchannelReportedInvalidExtraHandshakeInput);
        }
        memmove(internal.get().schannel().inputStorage,
                internal.get().schannel().inputStorage + internal.get().schannel().inputSize - inputBuffers[1].cbBuffer,
                inputBuffers[1].cbBuffer);
        internal.get().schannel().inputSize = inputBuffers[1].cbBuffer;
    }
    else
    {
        internal.get().schannel().inputSize = 0;
    }

    if (status == SEC_E_OK or status == SEC_I_COMPLETE_NEEDED)
    {
        const Result updateInfo = updateSchannelConnectionInfo(
            info, backend->internal.get().pSchannelQueryContext, context, internal.get().schannel().headerSize,
            internal.get().schannel().trailerSize, internal.get().schannel().maximumMessageSize, postHandshake);
        if (not updateInfo)
        {
            state = TlsConnectionState::Error;
            return updateInfo;
        }
#if defined(SC_TLS_SCHANNEL_MESSAGES)
        auto& native = internal.get().schannel();
        if (native.alternateInitialized and info.negotiatedVersion != TlsVersion::TLS12)
        {
            native.outputSize = 0;
            state             = TlsConnectionState::Error;
            return Result::Error(TlsResultCategory, TlsError::ConnectionSchannelControlVersionChanged);
        }
#endif
        SC_TRY(verifySchannelPeer());
        if (not postHandshake)
            state = TlsConnectionState::Connected;
        complete = true;
        return Result(true);
    }
    if (schannelStatusContinues(status))
    {
        if (postHandshake)
        {
            auto& native = internal.get().schannel();
            native.controlNeedsInput =
                native.inputSize == 0 or (native.inputSize >= previousInputSize and outputBuffer.cbBuffer == 0);
            native.controlInputSize = native.inputSize;
            if (native.controlNeedsInput and native.inputSize == SchannelEncryptedStorageSize)
            {
                state = TlsConnectionState::Error;
                return Result::Error(TlsResultCategory, TlsError::ConnectionSchannelEncryptedInputStorageFull);
            }
        }
        return Result(true);
    }
    state = TlsConnectionState::Error;
    return Result::Error(TlsResultCategory,
                         schannelHandshakeError(status, TlsError::ConnectionSchannelHandshakeFailed));
}

Result TlsConnectionPrivate::progressSchannelControl()
{
    auto& native = internal.get().schannel();
    if (not native.controlPending or native.outputOffset < native.outputSize or
        (native.controlNeedsInput and native.inputSize <= native.controlInputSize))
        return Result(true);
    bool         complete = false;
    const Result step     = advanceSchannelHandshake(true, complete);
    if (not step)
    {
        state = TlsConnectionState::Error;
        return step;
    }
    if (complete)
    {
        native.controlPending    = false;
        native.controlNeedsInput = false;
    }
    return Result(true);
}

Result TlsConnectionPrivate::produceSchannelEncrypted(Span<char> output, size_t& produced)
{
    auto& native = internal.get().schannel();
    // A terminal stream error can follow SSPI output but precede validation
    // of EXTRA, stream sizes or trust. Only intentional fatal alerts may drain.
    if (state == TlsConnectionState::Error)
    {
#if defined(SC_TLS_SCHANNEL_MESSAGES)
        if (not(native.messages and native.fatalAlert))
#endif
            return Result(true);
    }
    for (size_t steps = 0; produced < output.sizeInBytes(); ++steps)
    {
        if (steps >= SchannelEncryptedStorageSize)
        {
            state = TlsConnectionState::Error;
            return Result::Error(TlsResultCategory, TlsError::ConnectionSchannelControlProgressLimit);
        }
        if (native.outputOffset >= native.outputSize)
        {
            native.outputOffset = 0;
            native.outputSize   = 0;
            bool streamControl  = native.controlPending and state == TlsConnectionState::Connected;
#if defined(SC_TLS_SCHANNEL_MESSAGES)
            if (native.messages)
            {
                // Commit this flight before processing input that could generate a fatal alert.
                if (produced or state == TlsConnectionState::Error)
                    return Result(true);
                SC_TRY(schannel13Read());
                streamControl = false;
            }
#endif
            if (streamControl)
            {
                SC_TRY(progressSchannelControl());
                if (native.outputSize == 0 and native.controlPending and not native.controlNeedsInput)
                    continue;
            }
            if (native.outputSize == 0)
                return Result(true);
        }
        const size_t available = native.outputSize - native.outputOffset;
        const size_t room      = output.sizeInBytes() - produced;
        const size_t count     = available < room ? available : room;
        memcpy(output.data() + produced, native.outputStorage + native.outputOffset, count);
        native.outputOffset += count;
        produced += count;
    }
    return Result(true);
}

Result TlsConnectionPrivate::consumeSchannelPlaintext(Span<const char> bytes, size_t& consumed)
{
    SC_TRY(checkTls(state == TlsConnectionState::Connected, TlsError::ConnectionSchannelConnectionNotEstablished));

#if defined(SC_TLS_SCHANNEL_MESSAGES)
    if (internal.get().schannel().messages)
    {
        auto& native = internal.get().schannel();
        SC_TRY(schannel13Read());
        if (bytes.empty() or native.outputSize != native.outputOffset or native.controlPending or
            state != TlsConnectionState::Connected)
            return Result(true);
        const size_t count =
            bytes.sizeInBytes() < SchannelPlaintextStorageSize ? bytes.sizeInBytes() : SchannelPlaintextStorageSize;
        SC_TRY(schannel13Emit(23, bytes.data(), count));
        consumed = count;
        return Result(true);
    }
#endif
    if (internal.get().schannel().controlPending)
    {
        SC_TRY(progressSchannelControl());
        if (internal.get().schannel().controlPending)
            return Result(true);
    }
    SC_TRY(checkTls(internal.get().schannel().contextInitialized, TlsError::ConnectionMissingSchannelContext));
    SC_TRY(checkTls(internal.get().schannel().headerSize > 0 and internal.get().schannel().trailerSize > 0 and
                        internal.get().schannel().maximumMessageSize > 0,
                    TlsError::ConnectionSchannelStreamSizesAreUnavailable));
    if (bytes.empty())
    {
        return Result(true);
    }

    compactTlsQueue(internal.get().schannel().outputStorage, internal.get().schannel().outputOffset,
                    internal.get().schannel().outputSize);

    const size_t overhead = static_cast<size_t>(internal.get().schannel().headerSize) +
                            static_cast<size_t>(internal.get().schannel().trailerSize);
    SC_TRY(checkTls(overhead < SchannelEncryptedStorageSize, TlsError::ConnectionSchannelStreamSizesAreTooLarge));
    const size_t available = SchannelEncryptedStorageSize - internal.get().schannel().outputSize;
    SC_TRY(checkTls(available > overhead, TlsError::ConnectionSchannelEncryptedOutputStorageFull));

    size_t toCopy = available - overhead;
    if (toCopy > bytes.sizeInBytes())
    {
        toCopy = bytes.sizeInBytes();
    }
    if (toCopy > internal.get().schannel().maximumMessageSize)
    {
        toCopy = internal.get().schannel().maximumMessageSize;
    }
    SC_TRY(checkTls(toCopy > 0, TlsError::ConnectionSchannelPlaintextInputTooLarge));

    char* record = internal.get().schannel().outputStorage + internal.get().schannel().outputSize;
    memcpy(record + internal.get().schannel().headerSize, bytes.data(), toCopy);

    SecBuffer buffers[4]  = {};
    buffers[0].BufferType = SECBUFFER_STREAM_HEADER;
    buffers[0].pvBuffer   = record;
    buffers[0].cbBuffer   = internal.get().schannel().headerSize;
    buffers[1].BufferType = SECBUFFER_DATA;
    buffers[1].pvBuffer   = record + internal.get().schannel().headerSize;
    buffers[1].cbBuffer   = static_cast<unsigned long>(toCopy);
    buffers[2].BufferType = SECBUFFER_STREAM_TRAILER;
    buffers[2].pvBuffer   = record + internal.get().schannel().headerSize + toCopy;
    buffers[2].cbBuffer   = internal.get().schannel().trailerSize;
    buffers[3].BufferType = SECBUFFER_EMPTY;

    SecBufferDesc message = {};
    message.ulVersion     = SECBUFFER_VERSION;
    message.cBuffers      = 4;
    message.pBuffers      = buffers;

    auto*                 context = reinterpret_cast<CtxtHandle*>(internal.get().schannel().contextStorage);
    const SECURITY_STATUS status  = tlsFunction<decltype(&::EncryptMessage)>(
        backend->internal.get().pSchannelEncryptMessage)(context, 0, &message, 0);
    if (status != SEC_E_OK)
    {
        state = TlsConnectionState::Error;
        return Result::Error(TlsResultCategory, TlsError::ConnectionSchannelPlaintextInputFailed);
    }

    internal.get().schannel().outputSize += static_cast<size_t>(buffers[0].cbBuffer) +
                                            static_cast<size_t>(buffers[1].cbBuffer) +
                                            static_cast<size_t>(buffers[2].cbBuffer);
    consumed = toCopy;
    return Result(true);
}

Result TlsConnectionPrivate::produceSchannelPlaintext(Span<char> output, size_t& produced)
{
    SC_TRY(checkTls(state == TlsConnectionState::Connected or state == TlsConnectionState::Closing,
                    TlsError::ConnectionSchannelConnectionNotEstablished));
    SC_TRY(checkTls(internal.get().schannel().contextInitialized, TlsError::ConnectionMissingSchannelContext));

    if (output.empty())
        return Result(true);
    auto& native = internal.get().schannel();

#if defined(SC_TLS_SCHANNEL_MESSAGES)
    if (native.messages)
    {
        SC_TRY(schannel13Read());
        if (native.plaintextSize == 0)
            return Result(true);
    }
#endif
    // A control transition may retain records without requiring another transport read.
    for (size_t steps = 0; steps < SchannelEncryptedStorageSize; ++steps)
    {
        if (internal.get().schannel().plaintextOffset < internal.get().schannel().plaintextSize)
        {
            const size_t available =
                internal.get().schannel().plaintextSize - internal.get().schannel().plaintextOffset;
            produced = available < output.sizeInBytes() ? available : output.sizeInBytes();
            if (produced > 0)
            {
                memcpy(output.data(),
                       internal.get().schannel().plaintextStorage + internal.get().schannel().plaintextOffset,
                       produced);
                internal.get().schannel().plaintextOffset += produced;
            }
            if (internal.get().schannel().plaintextOffset >= internal.get().schannel().plaintextSize)
            {
                internal.get().schannel().plaintextOffset = 0;
                internal.get().schannel().plaintextSize   = 0;
            }
            return Result(true);
        }
        if (native.controlPending)
        {
            SC_TRY(progressSchannelControl());
            if (native.controlPending and (native.controlNeedsInput or native.outputOffset < native.outputSize))
                return Result(true);
            if (native.controlPending)
                continue;
        }
        if (output.empty() or internal.get().schannel().inputSize == 0)
        {
            return Result(true);
        }

        SecBuffer buffers[4]  = {};
        buffers[0].BufferType = SECBUFFER_DATA;
        buffers[0].pvBuffer   = internal.get().schannel().inputStorage;
        buffers[0].cbBuffer   = static_cast<unsigned long>(internal.get().schannel().inputSize);
        buffers[1].BufferType = SECBUFFER_EMPTY;
        buffers[2].BufferType = SECBUFFER_EMPTY;
        buffers[3].BufferType = SECBUFFER_EMPTY;

        SecBufferDesc message = {};
        message.ulVersion     = SECBUFFER_VERSION;
        message.cBuffers      = 4;
        message.pBuffers      = buffers;

        auto*                 context = reinterpret_cast<CtxtHandle*>(internal.get().schannel().contextStorage);
        const SECURITY_STATUS status  = tlsFunction<decltype(&::DecryptMessage)>(
            backend->internal.get().pSchannelDecryptMessage)(context, &message, 0, nullptr);
        if (status == SEC_E_INCOMPLETE_MESSAGE)
        {
            if (native.inputSize == SchannelEncryptedStorageSize)
            {
                state = TlsConnectionState::Error;
                return Result::Error(TlsResultCategory, TlsError::ConnectionSchannelEncryptedInputStorageFull);
            }
            return Result(true);
        }
        if (status == SEC_I_CONTEXT_EXPIRED)
        {
            internal.get().schannel().inputSize = 0;
            receivedCloseNotify                 = true;
            state = sentCloseNotify ? TlsConnectionState::Closed : TlsConnectionState::Closing;
            return Result(true);
        }
        if (status != SEC_E_OK and status != SEC_I_RENEGOTIATE)
        {
            state = TlsConnectionState::Error;
            return Result::Error(TlsResultCategory, TlsError::ConnectionSchannelPlaintextOutputFailed);
        }

        SecBuffer* dataBuffer  = nullptr;
        SecBuffer* extraBuffer = nullptr;
        for (size_t idx = 0; idx < 4; ++idx)
        {
            const unsigned long type = buffers[idx].BufferType & ~SECBUFFER_ATTRMASK;
            if (type == SECBUFFER_DATA and buffers[idx].cbBuffer > 0)
            {
                if (dataBuffer != nullptr or
                    not schannelRecordRange(native.inputStorage, native.inputSize, buffers[idx]))
                {
                    state = TlsConnectionState::Error;
                    return Result::Error(TlsResultCategory, TlsError::ConnectionSchannelReportedInvalidRecordBuffer);
                }
                dataBuffer = &buffers[idx];
            }
            else if (type == SECBUFFER_EXTRA and buffers[idx].cbBuffer > 0)
            {
                if (extraBuffer != nullptr or
                    not schannelRecordRange(native.inputStorage, native.inputSize, buffers[idx]))
                {
                    state = TlsConnectionState::Error;
                    return Result::Error(TlsResultCategory, TlsError::ConnectionSchannelReportedInvalidRecordBuffer);
                }
                extraBuffer = &buffers[idx];
            }
        }

        if (status == SEC_I_RENEGOTIATE)
        {
            if (info.negotiatedVersion != TlsVersion::TLS13)
            {
                state = TlsConnectionState::Error;
                return Result::Error(TlsResultCategory, TlsError::ConnectionSchannelRenegotiationNotImplementedYet);
            }
            if (extraBuffer == nullptr)
            {
                state = TlsConnectionState::Error;
                return Result::Error(TlsResultCategory, TlsError::ConnectionSchannelPostHandshakeLayoutUnsupported);
            }
        }

        if (dataBuffer != nullptr and dataBuffer->cbBuffer > 0)
        {
            if (dataBuffer->cbBuffer > SchannelPlaintextStorageSize)
            {
                state = TlsConnectionState::Error;
                return Result::Error(TlsResultCategory, TlsError::ConnectionSchannelPlaintextStorageTooSmall);
            }
            memcpy(internal.get().schannel().plaintextStorage, dataBuffer->pvBuffer, dataBuffer->cbBuffer);
            internal.get().schannel().plaintextOffset = 0;
            internal.get().schannel().plaintextSize   = dataBuffer->cbBuffer;
        }

        if (extraBuffer != nullptr and extraBuffer->cbBuffer > 0)
        {
            memmove(internal.get().schannel().inputStorage, extraBuffer->pvBuffer, extraBuffer->cbBuffer);
            internal.get().schannel().inputSize = extraBuffer->cbBuffer;
        }
        else
        {
            internal.get().schannel().inputSize = 0;
        }

        if (status == SEC_I_RENEGOTIATE)
        {
            native.controlPending    = true;
            native.controlNeedsInput = false;
        }
    }
    state = TlsConnectionState::Error;
    return Result::Error(TlsResultCategory, TlsError::ConnectionSchannelControlProgressLimit);
}

Result TlsConnectionPrivate::closeSchannelNotify(bool& complete)
{
    (void)complete;

#if defined(SC_TLS_SCHANNEL_MESSAGES)
    if (internal.get().schannel().messages)
    {
        auto& native = internal.get().schannel();
        SC_TRY(schannel13Read());
        if (native.controlPending)
            return Result::Error(TlsResultCategory, TlsError::ConnectionSchannelControlPending);
        if (native.outputSize != native.outputOffset)
            return Result(true);
        const char alert[] = {1, 0};
        SC_TRY(schannel13Emit(21, alert, sizeof(alert)));
        complete = true;
        return Result(true);
    }
#endif
    SC_TRY(checkTls(not internal.get().schannel().controlPending, TlsError::ConnectionSchannelControlPending));
    if (not internal.get().schannel().contextInitialized)
    {
        complete = true;
        state    = TlsConnectionState::Closing;
        return Result(true);
    }

    compactTlsQueue(internal.get().schannel().outputStorage, internal.get().schannel().outputOffset,
                    internal.get().schannel().outputSize);
    const size_t outputAvailable = SchannelEncryptedStorageSize - internal.get().schannel().outputSize;
    if (outputAvailable == 0)
    {
        complete = false;
        return Result(true);
    }

    unsigned long shutdownToken  = SCHANNEL_SHUTDOWN;
    SecBuffer     shutdownBuffer = {};
    shutdownBuffer.BufferType    = SECBUFFER_TOKEN;
    shutdownBuffer.pvBuffer      = &shutdownToken;
    shutdownBuffer.cbBuffer      = sizeof(shutdownToken);
    SecBufferDesc shutdownDesc   = {};
    shutdownDesc.ulVersion       = SECBUFFER_VERSION;
    shutdownDesc.cBuffers        = 1;
    shutdownDesc.pBuffers        = &shutdownBuffer;

    auto*           context = reinterpret_cast<CtxtHandle*>(internal.get().schannel().contextStorage);
    SECURITY_STATUS status  = SEC_E_OK;
    if (not internal.get().schannel().shutdownStarted)
    {
        status = tlsFunction<decltype(&::ApplyControlToken)>(backend->internal.get().pSchannelApplyControlToken)(
            context, &shutdownDesc);
        if (status != SEC_E_OK)
        {
            state = TlsConnectionState::Error;
            return Result::Error(TlsResultCategory, TlsError::ConnectionSchannelCloseNotifySetupFailed);
        }
        internal.get().schannel().shutdownStarted = true;
    }

    SecBuffer outputBuffer  = {};
    outputBuffer.BufferType = SECBUFFER_TOKEN;
    outputBuffer.pvBuffer   = internal.get().schannel().outputStorage + internal.get().schannel().outputSize;
    outputBuffer.cbBuffer   = static_cast<unsigned long>(outputAvailable);
    SecBufferDesc output    = {};
    output.ulVersion        = SECBUFFER_VERSION;
    output.cBuffers         = 1;
    output.pBuffers         = &outputBuffer;

    constexpr unsigned long clientRequestFlags = ISC_REQ_SEQUENCE_DETECT | ISC_REQ_REPLAY_DETECT |
                                                 ISC_REQ_CONFIDENTIALITY | ISC_REQ_EXTENDED_ERROR | ISC_REQ_STREAM;
    constexpr unsigned long serverRequestFlags = ASC_REQ_SEQUENCE_DETECT | ASC_REQ_REPLAY_DETECT |
                                                 ASC_REQ_CONFIDENTIALITY | ASC_REQ_EXTENDED_ERROR | ASC_REQ_STREAM;
    unsigned long attributes  = 0;
    TimeStamp     expiry      = {};
    auto*         credentials = reinterpret_cast<CredHandle*>(internal.get().schannel().credentialsStorage);
    status =
        internal.get().schannel().server
            ? tlsFunction<decltype(&::AcceptSecurityContext)>(backend->internal.get().pSchannelAcceptContext)(
                  credentials, context, nullptr, serverRequestFlags, SECURITY_NATIVE_DREP, context, &output,
                  &attributes, &expiry)
            : tlsFunction<decltype(&::InitializeSecurityContextA)>(backend->internal.get().pSchannelInitializeContext)(
                  credentials, context, nullptr, clientRequestFlags, 0, SECURITY_NATIVE_DREP, nullptr, 0, context,
                  &output, &attributes, &expiry);
    if (schannelStatusNeedsComplete(status))
    {
        SC_TRY(checkTls(backend->internal.get().pSchannelCompleteAuthToken != nullptr,
                        TlsError::ConnectionSchannelCompleteAuthTokenSymbolMissing));
        const SECURITY_STATUS completeStatus = tlsFunction<decltype(&::CompleteAuthToken)>(
            backend->internal.get().pSchannelCompleteAuthToken)(context, &output);
        if (completeStatus != SEC_E_OK)
        {
            state = TlsConnectionState::Error;
            return Result::Error(TlsResultCategory, TlsError::ConnectionSchannelCloseNotifyCompletionFailed);
        }
    }
    if (status != SEC_E_OK and status != SEC_I_CONTEXT_EXPIRED and not schannelStatusContinues(status) and
        status != SEC_I_COMPLETE_NEEDED)
    {
        state = TlsConnectionState::Error;
        return Result::Error(TlsResultCategory, TlsError::ConnectionSchannelCloseNotifyFailed);
    }

    SC_TRY(checkTls(outputBuffer.cbBuffer <= outputAvailable, TlsError::ConnectionSchannelEncryptedOutputStorageFull));
    internal.get().schannel().outputSize += outputBuffer.cbBuffer;
    complete = status == SEC_E_OK or status == SEC_I_CONTEXT_EXPIRED or status == SEC_I_COMPLETE_NEEDED;
    state    = TlsConnectionState::Closing;
    return Result(true);
}
