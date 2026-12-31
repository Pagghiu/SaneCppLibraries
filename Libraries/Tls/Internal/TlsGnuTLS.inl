// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT

namespace
{
static Result loadGnuTLS(void*& primary)
{
#if SC_PLATFORM_LINUX
    primary = loadLibrary("libgnutls.so.30");
    SC_TRY(checkTls(primary != nullptr, TlsError::BackendGnuTLSLibraryUnavailable));
    SC_TRY(checkTls(hasSymbol(primary, "gnutls_init"), TlsError::BackendGnuTLSInitSymbolMissing));
    SC_TRY(checkTls(hasSymbol(primary, "gnutls_handshake"), TlsError::BackendGnuTLSHandshakeSymbolMissing));
    SC_TRY(checkTls(hasSymbol(primary, "gnutls_record_recv"), TlsError::BackendGnuTLSRecvSymbolMissing));
    SC_TRY(checkTls(hasSymbol(primary, "gnutls_record_send"), TlsError::BackendGnuTLSSendSymbolMissing));
    return Result(true);
#else
    (void)primary;
    return Result::Error(TlsResultCategory, TlsError::BackendGnuTLSProbingEnabledLinux);
#endif
}

enum : int
{
    GnuTLSServer           = 1,
    GnuTLSClient           = 1 << 1,
    GnuTLSNonBlock         = 1 << 3,
    GnuTLSNoSignal         = 1 << 6,
    GnuTLSNameDNS          = 1,
    GnuTLSCRDCert          = 1,
    GnuTLSX509FormatPEM    = 1,
    GnuTLSCertRequire      = 2,
    GnuTLSALPNMandatory    = 1,
    GnuTLSALPNServerFirst  = 1 << 1,
    GnuTLSShutdownWrite    = 1,
    GnuTLSErrorAgain       = -28,
    GnuTLSErrorInterrupted = -52,
    GnuTLSProtocolTLS12    = 4,
    GnuTLSProtocolTLS13    = 5,
};

struct GnuTLSDatum
{
    unsigned char* data;
    unsigned int   size;
};

using GnuTLSSession                = void*;
using GnuTLSCertificateCredentials = void*;
using GnuTLSTransportPtr           = void*;

using GnuTLSPullFunction = ssize_t (*)(GnuTLSTransportPtr, void*, size_t);
using GnuTLSPushFunction = ssize_t (*)(GnuTLSTransportPtr, const void*, size_t);

using GnuTLSInitFunction               = int (*)(GnuTLSSession*, unsigned int);
using GnuTLSDeinitFunction             = void (*)(GnuTLSSession);
using GnuTLSHandshakeFunction          = int (*)(GnuTLSSession);
using GnuTLSRecordRecvFunction         = ssize_t (*)(GnuTLSSession, void*, size_t);
using GnuTLSRecordSendFunction         = ssize_t (*)(GnuTLSSession, const void*, size_t);
using GnuTLSByeFunction                = int (*)(GnuTLSSession, int);
using GnuTLSSetDefaultPriorityFunction = int (*)(GnuTLSSession);
using GnuTLSPrioritySetDirectFunction  = int (*)(GnuTLSSession, const char*, const char**);
using GnuTLSCredentialsSetFunction     = int (*)(GnuTLSSession, int, void*);
using GnuTLSServerNameSetFunction      = int (*)(GnuTLSSession, int, const void*, size_t);

using GnuTLSCertificateAllocateFunction       = int (*)(GnuTLSCertificateCredentials*);
using GnuTLSCertificateFreeFunction           = void (*)(GnuTLSCertificateCredentials);
using GnuTLSCertificateSetMemoryFunction      = int (*)(GnuTLSCertificateCredentials, const GnuTLSDatum*, int);
using GnuTLSCertificateSetTrustFileFunction   = int (*)(GnuTLSCertificateCredentials, const char*, int);
using GnuTLSCertificateSetKeyMemoryFunction   = int (*)(GnuTLSCertificateCredentials, const GnuTLSDatum*,
                                                      const GnuTLSDatum*, int);
using GnuTLSCertificateSetSystemTrustFunction = int (*)(GnuTLSCertificateCredentials);
using GnuTLSSessionSetVerifyCertFunction      = void (*)(GnuTLSSession, const char*, unsigned int);

using GnuTLSTransportSetPtrFunction  = void (*)(GnuTLSSession, GnuTLSTransportPtr);
using GnuTLSTransportSetPullFunction = void (*)(GnuTLSSession, GnuTLSPullFunction);
using GnuTLSTransportSetPushFunction = void (*)(GnuTLSSession, GnuTLSPushFunction);

using GnuTLSStrErrorFunction                = const char* (*)(int);
using GnuTLSProtocolGetVersionFunction      = int (*)(GnuTLSSession);
using GnuTLSProtocolGetNameFunction         = const char* (*)(int);
using GnuTLSCipherSuiteGetFunction          = const char* (*)(GnuTLSSession);
using GnuTLSALPNSetProtocolsFunction        = int (*)(GnuTLSSession, const GnuTLSDatum*, unsigned int, unsigned int);
using GnuTLSALPNGetSelectedProtocolFunction = int (*)(GnuTLSSession, GnuTLSDatum*);

using GnuTLSCertificateServerSetRequestFunction = void (*)(GnuTLSSession, int);

static TlsVersion gnuTLSVersionFromProtocol(int version)
{
    switch (version)
    {
    case GnuTLSProtocolTLS12: return TlsVersion::TLS12;
    case GnuTLSProtocolTLS13: return TlsVersion::TLS13;
    default: break;
    }
    return TlsVersion::Unknown;
}

static const char* gnuTLSPriorityString(TlsVersion minimumVersion, TlsVersion maximumVersion)
{
    if (minimumVersion == TlsVersion::TLS13)
    {
        return "NORMAL:-VERS-ALL:+VERS-TLS1.3";
    }
    if (maximumVersion == TlsVersion::TLS12)
    {
        return "NORMAL:-VERS-ALL:+VERS-TLS1.2";
    }
    return "NORMAL:-VERS-ALL:+VERS-TLS1.3:+VERS-TLS1.2";
}

static bool isGnuTLSRetry(int result) { return result == GnuTLSErrorAgain or result == GnuTLSErrorInterrupted; }

static void updateGnuTLSConnectionInfo(TlsBackendInfo& info, GnuTLSSession session, void* getVersionSymbol,
                                       void* getProtocolNameSymbol, void* getCipherSuiteSymbol, void* getALPNSymbol)
{
    const int protocol     = tlsFunction<GnuTLSProtocolGetVersionFunction>(getVersionSymbol)(session);
    info.negotiatedVersion = gnuTLSVersionFromProtocol(protocol);

    const char* protocolName = tlsFunction<GnuTLSProtocolGetNameFunction>(getProtocolNameSymbol)(protocol);
    info.negotiatedProtocol =
        protocolName == nullptr ? StringSpan() : StringSpan::fromNullTerminated(protocolName, StringEncoding::Ascii);

    const char* cipherSuite = tlsFunction<GnuTLSCipherSuiteGetFunction>(getCipherSuiteSymbol)(session);
    info.cipherName =
        cipherSuite == nullptr ? StringSpan() : StringSpan::fromNullTerminated(cipherSuite, StringEncoding::Ascii);

    GnuTLSDatum applicationProtocol = {};
    const int   alpnResult =
        tlsFunction<GnuTLSALPNGetSelectedProtocolFunction>(getALPNSymbol)(session, &applicationProtocol);
    info.applicationProtocol =
        alpnResult < 0 or applicationProtocol.data == nullptr or applicationProtocol.size == 0
            ? StringSpan()
            : StringSpan({reinterpret_cast<const char*>(applicationProtocol.data), applicationProtocol.size}, false,
                         StringEncoding::Ascii);
}

static const TlsConnectionVTable GnuTLSConnectionVTable = {
    &TlsConnectionPrivate::closeGnuTLS,
    &TlsConnectionPrivate::startGnuTLSClient,
    &TlsConnectionPrivate::startGnuTLSServer,
    &TlsConnectionPrivate::consumeGnuTLSEncrypted,
    &TlsConnectionPrivate::produceGnuTLSEncrypted,
    &TlsConnectionPrivate::consumeGnuTLSPlaintext,
    &TlsConnectionPrivate::produceGnuTLSPlaintext,
    &TlsConnectionPrivate::closeGnuTLSNotify,
};
} // namespace

Result TlsBackend::Internal::loadGnuTLSRuntime()
{
    SC_TRY(loadGnuTLS(primaryLibrary));
    const auto require = [this](void*& symbol, const char* name, TlsError failure)
    {
        symbol = findProviderSymbol(TlsBackendKind::GnuTLS, primaryLibrary, name);
        return checkTls(symbol != nullptr, failure);
    };
    SC_TRY(require(pGnuTLSInit, "gnutls_init", TlsError::BackendGnuTLSInitSymbolMissing));
    SC_TRY(require(pGnuTLSDeinit, "gnutls_deinit", TlsError::BackendGnuTLSDeinitSymbolMissing));
    SC_TRY(require(pGnuTLSHandshake, "gnutls_handshake", TlsError::BackendGnuTLSHandshakeSymbolMissing));
    SC_TRY(require(pGnuTLSRecordRecv, "gnutls_record_recv", TlsError::BackendGnuTLSRecvSymbolMissing));
    SC_TRY(require(pGnuTLSRecordSend, "gnutls_record_send", TlsError::BackendGnuTLSSendSymbolMissing));
    SC_TRY(require(pGnuTLSBye, "gnutls_bye", TlsError::BackendGnuTLSByeSymbolMissing));
    SC_TRY(require(pGnuTLSSetDefaultPriority, "gnutls_set_default_priority",
                   TlsError::BackendGnuTLSPrioritySymbolMissing));
    SC_TRY(require(pGnuTLSPrioritySetDirect, "gnutls_priority_set_direct",
                   TlsError::BackendGnuTLSDirectPrioritySymbolMissing));
    SC_TRY(require(pGnuTLSCredentialsSet, "gnutls_credentials_set", TlsError::BackendGnuTLSCredentialsSymbolMissing));
    SC_TRY(require(pGnuTLSServerNameSet, "gnutls_server_name_set", TlsError::BackendGnuTLSServerNameSymbolMissing));
    SC_TRY(require(pGnuTLSCertificateAllocate, "gnutls_certificate_allocate_credentials",
                   TlsError::BackendGnuTLSCertificateAllocateSymbolMissing));
    SC_TRY(require(pGnuTLSCertificateFree, "gnutls_certificate_free_credentials",
                   TlsError::BackendGnuTLSCertificateFreeSymbolMissing));
    SC_TRY(require(pGnuTLSCertificateSetTrustMem, "gnutls_certificate_set_x509_trust_mem",
                   TlsError::BackendGnuTLSCAMemorySymbolMissing));
    SC_TRY(require(pGnuTLSCertificateSetTrustFile, "gnutls_certificate_set_x509_trust_file",
                   TlsError::BackendGnuTLSCAFileSymbolMissing));
    SC_TRY(require(pGnuTLSCertificateSetKeyMem, "gnutls_certificate_set_x509_key_mem",
                   TlsError::BackendGnuTLSKeyMemorySymbolMissing));
    SC_TRY(require(pGnuTLSCertificateSetSystemTrust, "gnutls_certificate_set_x509_system_trust",
                   TlsError::BackendGnuTLSSystemTrustSymbolMissing));
    SC_TRY(require(pGnuTLSSessionSetVerifyCert, "gnutls_session_set_verify_cert",
                   TlsError::BackendGnuTLSVerifySymbolMissing));
    SC_TRY(
        require(pGnuTLSTransportSetPtr, "gnutls_transport_set_ptr", TlsError::BackendGnuTLSTransportPtrSymbolMissing));
    pGnuTLSTransportSetErrnoFunction =
        findProviderSymbol(TlsBackendKind::GnuTLS, primaryLibrary, "gnutls_transport_set_errno_function");
    SC_TRY(require(pGnuTLSTransportSetPullFunction, "gnutls_transport_set_pull_function",
                   TlsError::BackendGnuTLSTransportPullSymbolMissing));
    SC_TRY(require(pGnuTLSTransportSetPushFunction, "gnutls_transport_set_push_function",
                   TlsError::BackendGnuTLSTransportPushSymbolMissing));
    SC_TRY(require(pGnuTLSStrError, "gnutls_strerror", TlsError::BackendGnuTLSStrerrorSymbolMissing));
    SC_TRY(require(pGnuTLSProtocolGetVersion, "gnutls_protocol_get_version",
                   TlsError::BackendGnuTLSProtocolSymbolMissing));
    SC_TRY(
        require(pGnuTLSProtocolGetName, "gnutls_protocol_get_name", TlsError::BackendGnuTLSProtocolNameSymbolMissing));
    SC_TRY(require(pGnuTLSCipherSuiteGet, "gnutls_ciphersuite_get", TlsError::BackendGnuTLSCipherSuiteSymbolMissing));
    SC_TRY(require(pGnuTLSALPNSetProtocols, "gnutls_alpn_set_protocols", TlsError::BackendGnuTLSALPNSetSymbolMissing));
    SC_TRY(require(pGnuTLSALPNGetSelectedProtocol, "gnutls_alpn_get_selected_protocol",
                   TlsError::BackendGnuTLSALPNSelectedSymbolMissing));
    SC_TRY(require(pGnuTLSCertificateServerSetRequest, "gnutls_certificate_server_set_request",
                   TlsError::BackendGnuTLSClientCertificateRequestSymbolMissing));
    return Result(true);
}

ssize_t TlsConnectionPrivate::gnuTLSPullCallback(void* transport, void* data, size_t size)
{
    TlsConnection* connection = static_cast<TlsConnection*>(transport);
    if (connection == nullptr or data == nullptr)
    {
        errno = EINVAL;
        return -1;
    }
    const size_t available =
        connection->internal.get().buffered().inputSize - connection->internal.get().buffered().inputOffset;
    if (available == 0)
    {
        errno = EAGAIN;
        return -1;
    }
    const size_t toCopy = available < size ? available : size;
    memcpy(data, connection->internal.get().buffered().inputStorage + connection->internal.get().buffered().inputOffset,
           toCopy);
    connection->internal.get().buffered().inputOffset += toCopy;
    if (connection->internal.get().buffered().inputOffset >= connection->internal.get().buffered().inputSize)
    {
        connection->internal.get().buffered().inputOffset = 0;
        connection->internal.get().buffered().inputSize   = 0;
    }
    return static_cast<ssize_t>(toCopy);
}

ssize_t TlsConnectionPrivate::gnuTLSPushCallback(void* transport, const void* data, size_t size)
{
    TlsConnection* connection = static_cast<TlsConnection*>(transport);
    if (connection == nullptr or data == nullptr)
    {
        errno = EINVAL;
        return -1;
    }
    compactTlsQueue(connection->internal.get().buffered().outputStorage,
                    connection->internal.get().buffered().outputOffset,
                    connection->internal.get().buffered().outputSize);
    const size_t available = GnuTLSOutputStorageSize - connection->internal.get().buffered().outputSize;
    if (available == 0)
    {
        errno = EAGAIN;
        return -1;
    }
    const size_t toCopy = available < size ? available : size;
    memcpy(connection->internal.get().buffered().outputStorage + connection->internal.get().buffered().outputSize, data,
           toCopy);
    connection->internal.get().buffered().outputSize += toCopy;
    return static_cast<ssize_t>(toCopy);
}

void TlsConnectionPrivate::closeGnuTLS()
{
    if (backendSession != nullptr and backend->internal.get().pGnuTLSDeinit != nullptr)
    {
        tlsFunction<GnuTLSDeinitFunction>(backend->internal.get().pGnuTLSDeinit)(backendSession);
    }
    if (backendContext != nullptr and backend->internal.get().pGnuTLSCertificateFree != nullptr)
    {
        tlsFunction<GnuTLSCertificateFreeFunction>(backend->internal.get().pGnuTLSCertificateFree)(backendContext);
    }
}

static Result checkGnuTLSCertificate(const TlsCertificateChain& certificate)
{
    SC_TRY(checkTls(not certificate.pemCertificateChain.empty(), TlsError::ConnectionGnuTLSCertificateChainEmpty));
    SC_TRY(checkTls(not certificate.pemPrivateKey.empty(), TlsError::ConnectionGnuTLSPrivateKeyEmpty));
    SC_TRY(checkTls(certificate.pemCertificateChain.sizeInBytes() <= 0xffffffffu,
                    TlsError::ConnectionGnuTLSCertificateChainTooLarge));
    return checkTls(certificate.pemPrivateKey.sizeInBytes() <= 0xffffffffu,
                    TlsError::ConnectionGnuTLSPrivateKeyTooLarge);
}

static Result checkGnuTLSCAPath(StringSpan path)
{
    SC_TRY(checkTls(path.isEmpty() or path.getEncoding() != StringEncoding::Utf16,
                    TlsError::ConnectionGnuTLSCAPathNotUTF16));
    return checkTls(path.isEmpty() or path.isNullTerminated(), TlsError::ConnectionGnuTLSCAPathNullTerminated);
}

Result TlsConnectionPrivate::startGnuTLSClient(const TlsClientOptions& options)
{
    SC_TRY(checkTls(state == TlsConnectionState::Idle, TlsError::ConnectionConnectionAlreadyStarted));
    if (options.verifyMode != TlsVerifyMode::InsecureNoVerify and options.serverName.isEmpty())
    {
        state = TlsConnectionState::Error;
        return Result::Error(TlsResultCategory, TlsError::ConnectionGnuTLSVerifiedClientRequiresServerName);
    }
    SC_TRY(checkTls(options.serverName.isEmpty() or options.serverName.getEncoding() != StringEncoding::Utf16,
                    TlsError::ConnectionGnuTLSServerNameNotUTF16));
    SC_TRY(checkTls(options.serverName.isEmpty() or options.serverName.isNullTerminated(),
                    TlsError::ConnectionGnuTLSServerNameNullTerminated));
    SC_TRY(checkGnuTLSCAPath(options.caCertificatesPath));

    const bool hasClientCertificate =
        not options.certificate.pemCertificateChain.empty() or not options.certificate.pemPrivateKey.empty();
    if (hasClientCertificate)
    {
        SC_TRY(checkGnuTLSCertificate(options.certificate));
    }
    SC_TRY(checkTls(options.caCertificates.sizeInBytes() <= 0xffffffffu, TlsError::ConnectionGnuTLSCABufferTooLarge));
    return startGnuTLS(&options, nullptr);
}

Result TlsConnectionPrivate::startGnuTLSServer(const TlsServerOptions& options)
{
    SC_TRY(checkTls(state == TlsConnectionState::Idle, TlsError::ConnectionConnectionAlreadyStarted));
    SC_TRY(checkGnuTLSCertificate(options.certificate));
    SC_TRY(checkTls(options.caCertificates.sizeInBytes() <= 0xffffffffu, TlsError::ConnectionGnuTLSCABufferTooLarge));
    SC_TRY(checkGnuTLSCAPath(options.caCertificatesPath));
    for (const TlsServerNameCertificate& namedCertificate : options.serverNameCertificates)
    {
        SC_TRY(checkTls(not namedCertificate.serverName.isEmpty(), TlsError::ConnectionGnuTLSSNIServerNameEmpty));
        SC_TRY(checkTls(namedCertificate.serverName.getEncoding() != StringEncoding::Utf16,
                        TlsError::ConnectionGnuTLSSNIServerNameNotUTF16));
        SC_TRY(checkTls(not namedCertificate.certificate.pemCertificateChain.empty(),
                        TlsError::ConnectionGnuTLSSNICertificateChainEmpty));
        SC_TRY(checkTls(not namedCertificate.certificate.pemPrivateKey.empty(),
                        TlsError::ConnectionGnuTLSSNIPrivateKeyEmpty));
        SC_TRY(checkTls(namedCertificate.certificate.pemCertificateChain.sizeInBytes() <= 0xffffffffu,
                        TlsError::ConnectionGnuTLSSNICertificateChainTooLarge));
        SC_TRY(checkTls(namedCertificate.certificate.pemPrivateKey.sizeInBytes() <= 0xffffffffu,
                        TlsError::ConnectionGnuTLSSNIPrivateKeyTooLarge));
    }
    SC_TRY(checkTls(options.serverNameCertificates.empty(),
                    TlsError::ConnectionGnuTLSExplicitSNICertificateMappingNotImplemented));
    return startGnuTLS(nullptr, &options);
}

static GnuTLSDatum gnuTLSDatum(Span<const char> bytes)
{
    return {reinterpret_cast<unsigned char*>(const_cast<char*>(bytes.data())),
            static_cast<unsigned int>(bytes.sizeInBytes())};
}

Result TlsConnectionPrivate::startGnuTLS(const TlsClientOptions* client, const TlsServerOptions* server)
{
    const auto& symbols        = backend->internal.get();
    const bool  isServer       = server != nullptr;
    const auto& certificate    = isServer ? server->certificate : client->certificate;
    const auto  caCertificates = isServer ? server->caCertificates : client->caCertificates;
    const auto  caPath         = isServer ? server->caCertificatesPath : client->caCertificatesPath;
    const auto  minimumVersion = isServer ? server->minimumVersion : client->minimumVersion;
    const auto  maximumVersion = isServer ? server->maximumVersion : client->maximumVersion;
    const auto  verifyMode     = isServer ? server->verifyMode : client->verifyMode;

    auto&      buffered      = internal.get().buffered();
    const auto alpnProtocols = isServer ? server->alpnProtocols : client->alpnProtocols;
    SC_TRY(encodeALPNProtocols(alpnProtocols, {buffered.alpnStorage, ALPNStorageSize}, buffered.alpnStorageSize));
    SC_TRY(checkTls(alpnProtocols.sizeInElements() <= 64, TlsError::ConnectionGnuTLSALPNProtocolCountExceeds64));

    const auto allocateCredentials = tlsFunction<GnuTLSCertificateAllocateFunction>(symbols.pGnuTLSCertificateAllocate);
    const auto freeCredentials     = tlsFunction<GnuTLSCertificateFreeFunction>(symbols.pGnuTLSCertificateFree);
    const auto initSession         = tlsFunction<GnuTLSInitFunction>(symbols.pGnuTLSInit);
    const auto deinitSession       = tlsFunction<GnuTLSDeinitFunction>(symbols.pGnuTLSDeinit);
    const auto prioritySet         = tlsFunction<GnuTLSPrioritySetDirectFunction>(symbols.pGnuTLSPrioritySetDirect);
    const auto credentialsSet      = tlsFunction<GnuTLSCredentialsSetFunction>(symbols.pGnuTLSCredentialsSet);
    const auto setServerName       = tlsFunction<GnuTLSServerNameSetFunction>(symbols.pGnuTLSServerNameSet);
    const auto setTrustMemory = tlsFunction<GnuTLSCertificateSetMemoryFunction>(symbols.pGnuTLSCertificateSetTrustMem);
    const auto setTrustFile =
        tlsFunction<GnuTLSCertificateSetTrustFileFunction>(symbols.pGnuTLSCertificateSetTrustFile);
    const auto setKeyMemory = tlsFunction<GnuTLSCertificateSetKeyMemoryFunction>(symbols.pGnuTLSCertificateSetKeyMem);
    const auto setSystemTrust =
        tlsFunction<GnuTLSCertificateSetSystemTrustFunction>(symbols.pGnuTLSCertificateSetSystemTrust);
    const auto setVerifyCert = tlsFunction<GnuTLSSessionSetVerifyCertFunction>(symbols.pGnuTLSSessionSetVerifyCert);
    const auto setTransport  = tlsFunction<GnuTLSTransportSetPtrFunction>(symbols.pGnuTLSTransportSetPtr);
    const auto setPull       = tlsFunction<GnuTLSTransportSetPullFunction>(symbols.pGnuTLSTransportSetPullFunction);
    const auto setPush       = tlsFunction<GnuTLSTransportSetPushFunction>(symbols.pGnuTLSTransportSetPushFunction);
    const auto setALPN       = tlsFunction<GnuTLSALPNSetProtocolsFunction>(symbols.pGnuTLSALPNSetProtocols);
    const auto handshake     = tlsFunction<GnuTLSHandshakeFunction>(symbols.pGnuTLSHandshake);

    GnuTLSCertificateCredentials credentials = nullptr;
    if (allocateCredentials(&credentials) < 0)
    {
        state = TlsConnectionState::Error;
        return Result::Error(TlsResultCategory, TlsError::ConnectionGnuTLSCertificateCredentialsAllocationFailed);
    }
    backendContext = credentials;

    const auto failSetup = [&](TlsError error)
    {
        state = TlsConnectionState::Error;
        if (backendSession != nullptr)
            deinitSession(backendSession);
        freeCredentials(credentials);
        backendSession = nullptr;
        backendContext = nullptr;
        return Result::Error(TlsResultCategory, error);
    };

    const auto loadCertificate = [&]()
    {
        GnuTLSDatum chain = gnuTLSDatum(certificate.pemCertificateChain);
        GnuTLSDatum key   = gnuTLSDatum(certificate.pemPrivateKey);
        return setKeyMemory(credentials, &chain, &key, GnuTLSX509FormatPEM);
    };

    // Explicit SNI certificate mappings are rejected before reaching setup.
    if (isServer and loadCertificate() < 0)
        return failSetup(TlsError::ConnectionGnuTLSServerCertificateSetupFailed);

    if (not isServer or verifyMode == TlsVerifyMode::VerifyPeer)
    {
        if (not caCertificates.empty())
        {
            GnuTLSDatum  ca = gnuTLSDatum(caCertificates);
            const size_t expected =
                countTlsPemItems(caCertificates, "-----BEGIN CERTIFICATE-----", "-----END CERTIFICATE-----");
            const int loaded = expected ? setTrustMemory(credentials, &ca, GnuTLSX509FormatPEM) : 0;
            if (loaded <= 0 or static_cast<size_t>(loaded) != expected)
                return failSetup(isServer ? TlsError::ConnectionGnuTLSClientTrustSetupFailed
                                          : TlsError::ConnectionGnuTLSCACertificateSetupFailed);
        }
        else if (not caPath.isEmpty())
        {
            if (setTrustFile(credentials, caPath.bytesIncludingTerminator(), GnuTLSX509FormatPEM) < 0)
                return failSetup(isServer ? TlsError::ConnectionGnuTLSClientTrustSetupFailed
                                          : TlsError::ConnectionGnuTLSCAFileSetupFailed);
        }
        else if (verifyMode != TlsVerifyMode::InsecureNoVerify and setSystemTrust(credentials) < 0)
        {
            return failSetup(isServer ? TlsError::ConnectionGnuTLSClientTrustSetupFailed
                                      : TlsError::ConnectionGnuTLSDefaultTrustSetupFailed);
        }
    }

    if (not isServer and not certificate.pemCertificateChain.empty() and loadCertificate() < 0)
        return failSetup(TlsError::ConnectionGnuTLSClientCertificateSetupFailed);

    GnuTLSSession      session = nullptr;
    const unsigned int flags   = (isServer ? GnuTLSServer : GnuTLSClient) | GnuTLSNonBlock | GnuTLSNoSignal;
    if (initSession(&session, flags) < 0)
        return failSetup(isServer ? TlsError::ConnectionGnuTLSServerSessionInitializationFailed
                                  : TlsError::ConnectionGnuTLSSessionInitializationFailed);
    backendSession = session;

    const char* priorityError = nullptr;
    if (prioritySet(session, gnuTLSPriorityString(minimumVersion, maximumVersion), &priorityError) < 0)
        return failSetup(TlsError::ConnectionGnuTLSPrioritySetupFailed);
    if (credentialsSet(session, GnuTLSCRDCert, credentials) < 0)
        return failSetup(TlsError::ConnectionGnuTLSCredentialsSetupFailed);

    if (isServer and verifyMode == TlsVerifyMode::VerifyPeer)
    {
        const auto requireCertificate =
            tlsFunction<GnuTLSCertificateServerSetRequestFunction>(symbols.pGnuTLSCertificateServerSetRequest);
        requireCertificate(session, GnuTLSCertRequire);
        setVerifyCert(session, nullptr, 0);
    }
    if (client != nullptr and not client->serverName.isEmpty())
    {
        if (setServerName(session, GnuTLSNameDNS, client->serverName.bytesWithoutTerminator(),
                          client->serverName.sizeInBytes()) < 0)
            return failSetup(TlsError::ConnectionGnuTLSServerNameSetupFailed);
        if (verifyMode != TlsVerifyMode::InsecureNoVerify)
            setVerifyCert(session, client->serverName.bytesIncludingTerminator(), 0);
    }

    if (buffered.alpnStorageSize > 0)
    {
        GnuTLSDatum protocols[64];
        size_t      protocolCount = 0;
        size_t      offset        = 0;
        while (offset < buffered.alpnStorageSize)
        {
            SC_TRY(checkTls(protocolCount < sizeof(protocols) / sizeof(protocols[0]),
                            TlsError::ConnectionGnuTLSALPNStorageFull));
            const unsigned char length = buffered.alpnStorage[offset];
            protocols[protocolCount++] = {buffered.alpnStorage + offset + 1, length};
            offset += static_cast<size_t>(length) + 1;
        }
        const unsigned int alpnFlags = isServer ? GnuTLSALPNMandatory | GnuTLSALPNServerFirst : 0;
        if (setALPN(session, protocols, static_cast<unsigned int>(protocolCount), alpnFlags) < 0)
            return failSetup(TlsError::ConnectionGnuTLSALPNSetupFailed);
    }

    setTransport(session, connection);
    // Transport callbacks and the loaded provider can have separate C runtimes and errno storage.
    if (symbols.pGnuTLSTransportSetErrnoFunction != nullptr)
    {
        using SetErrnoFunction = void (*)(GnuTLSSession, int (*)(GnuTLSTransportPtr));
        tlsFunction<SetErrnoFunction>(symbols.pGnuTLSTransportSetErrnoFunction)(
            session, +[](void*) -> int { return errno; });
    }
    setPull(session, TlsConnectionPrivate::gnuTLSPullCallback);
    setPush(session, TlsConnectionPrivate::gnuTLSPushCallback);

    buffered.outputOffset = 0;
    buffered.outputSize   = 0;
    buffered.inputOffset  = 0;
    buffered.inputSize    = 0;
    state                 = TlsConnectionState::Handshaking;

    const int result = handshake(session);
    if (result == 0)
    {
        state = TlsConnectionState::Connected;
        updateGnuTLSConnectionInfo(info, session, symbols.pGnuTLSProtocolGetVersion, symbols.pGnuTLSProtocolGetName,
                                   symbols.pGnuTLSCipherSuiteGet, symbols.pGnuTLSALPNGetSelectedProtocol);
    }
    else if (not isGnuTLSRetry(result))
    {
        state = TlsConnectionState::Error;
        return Result::Error(TlsResultCategory, isServer ? TlsError::ConnectionGnuTLSServerHandshakeFailed
                                                         : TlsError::ConnectionGnuTLSClientHandshakeFailed);
    }
    return Result(true);
}

Result TlsConnectionPrivate::consumeGnuTLSEncrypted(Span<const char> bytes, size_t& consumed)
{
    SC_TRY(checkTls(backendSession != nullptr, TlsError::ConnectionMissingGnuTLSSession));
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
        const int result =
            tlsFunction<GnuTLSHandshakeFunction>(backend->internal.get().pGnuTLSHandshake)(backendSession);
        if (result == 0)
        {
            state = TlsConnectionState::Connected;
            updateGnuTLSConnectionInfo(info, backendSession, backend->internal.get().pGnuTLSProtocolGetVersion,
                                       backend->internal.get().pGnuTLSProtocolGetName,
                                       backend->internal.get().pGnuTLSCipherSuiteGet,
                                       backend->internal.get().pGnuTLSALPNGetSelectedProtocol);
            return Result(true);
        }
        if (isGnuTLSRetry(result))
        {
            return Result(true);
        }
        state = TlsConnectionState::Error;
        return Result::Error(TlsResultCategory, TlsError::ConnectionGnuTLSHandshakeFailed);
    }
    SC_TRY(checkTls(toCopy > 0 or bytes.empty(), TlsError::ConnectionGnuTLSEncryptedInputStorageFull));
    return Result(true);
}

Result TlsConnectionPrivate::produceGnuTLSEncrypted(Span<char> output, size_t& produced)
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

Result TlsConnectionPrivate::consumeGnuTLSPlaintext(Span<const char> bytes, size_t& consumed)
{
    SC_TRY(checkTls(state == TlsConnectionState::Connected, TlsError::ConnectionGnuTLSConnectionNotEstablished));
    const ssize_t written = tlsFunction<GnuTLSRecordSendFunction>(backend->internal.get().pGnuTLSRecordSend)(
        backendSession, bytes.data(), bytes.sizeInBytes());
    if (written > 0)
    {
        consumed = static_cast<size_t>(written);
        return Result(true);
    }
    if (isGnuTLSRetry(static_cast<int>(written)))
    {
        return Result(true);
    }
    state = TlsConnectionState::Error;
    return Result::Error(TlsResultCategory, TlsError::ConnectionGnuTLSPlaintextInputFailed);
}

Result TlsConnectionPrivate::produceGnuTLSPlaintext(Span<char> output, size_t& produced)
{
    SC_TRY(checkTls(state == TlsConnectionState::Connected or state == TlsConnectionState::Closing,
                    TlsError::ConnectionGnuTLSConnectionNotEstablished));
    if (output.empty())
    {
        return Result(true);
    }
    auto&   buffered = internal.get().buffered();
    ssize_t read;
    for (;;)
    {
        const size_t available = buffered.inputSize - buffered.inputOffset;

        read = tlsFunction<GnuTLSRecordRecvFunction>(backend->internal.get().pGnuTLSRecordRecv)(
            backendSession, output.data(), output.sizeInBytes());

        // TLS 1.3 control records can report E_AGAIN with application records still queued.
        const size_t remaining = buffered.inputSize - buffered.inputOffset;
        if (not isGnuTLSRetry(static_cast<int>(read)) or remaining >= available)
            break;
    }
    if (read > 0)
    {
        produced = static_cast<size_t>(read);
        return Result(true);
    }
    if (read == 0)
    {
        receivedCloseNotify = true;
        state               = sentCloseNotify ? TlsConnectionState::Closed : TlsConnectionState::Closing;
        return Result(true);
    }
    if (isGnuTLSRetry(static_cast<int>(read)))
    {
        return Result(true);
    }
    state = TlsConnectionState::Error;
    return Result::Error(TlsResultCategory, TlsError::ConnectionGnuTLSPlaintextOutputFailed);
}

Result TlsConnectionPrivate::closeGnuTLSNotify(bool& complete)
{
    if (backendSession != nullptr and backend->internal.get().pGnuTLSBye != nullptr)
    {
        const int result =
            tlsFunction<GnuTLSByeFunction>(backend->internal.get().pGnuTLSBye)(backendSession, GnuTLSShutdownWrite);
        if (result < 0 and not isGnuTLSRetry(result))
        {
            state = TlsConnectionState::Error;
            return Result::Error(TlsResultCategory, TlsError::ConnectionGnuTLSCloseNotifyFailed);
        }
        complete = result >= 0;
    }
    else
    {
        complete = true;
    }
    state = TlsConnectionState::Closing;
    return Result(true);
}
