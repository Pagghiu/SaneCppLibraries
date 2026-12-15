// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT

bool TlsTestHooks::requestKeyUpdate(TlsConnection& connection, bool requestPeer)
{
#if SC_PLATFORM_LINUX
    if (connection.backend == nullptr or connection.getState() != TlsConnectionState::Connected or
        connection.getInfo().negotiatedVersion != TlsVersion::TLS13)
        return false;
    const auto& backend = connection.backend->internal.get();
    void*       session = connection.internal.get().backendSession;
    if (connection.backend->getKind() == TlsBackendKind::GnuTLS)
    {
        const auto update =
            tlsFunction<int (*)(void*, unsigned)>(loadSymbol(backend.primaryLibrary, "gnutls_session_key_update"));
        return update != nullptr and update(session, requestPeer ? 1u : 0u) == 0;
    }
    if (connection.backend->getKind() == TlsBackendKind::OpenSSL3)
    {
        const auto update = tlsFunction<int (*)(void*, int)>(backend.findOpenSSLProviderSymbol("SSL_key_update"));
        return update != nullptr and update(session, requestPeer ? 1 : 0) == 1 and
               tlsFunction<OpenSSLDoHandshakeFunction>(backend.pSSLDoHandshake)(session) == 1;
    }
#else
    (void)connection;
    (void)requestPeer;
#endif
    return false;
}

size_t TlsTestHooks::pendingEncrypted(const TlsConnection& connection)
{
#if SC_PLATFORM_LINUX
    if (connection.backend != nullptr)
    {
        const auto& data = connection.internal.get();
        if (connection.backend->getKind() == TlsBackendKind::GnuTLS)
            return data.buffered().outputSize - data.buffered().outputOffset;
        if (connection.backend->getKind() == TlsBackendKind::OpenSSL3 and data.backendWriteBIO != nullptr)
        {
            const long pending = tlsFunction<OpenSSLBIOCtrlFunction>(connection.backend->internal.get().pBIOCtrl)(
                data.backendWriteBIO, OpenSSLBioCtrlPending, 0, nullptr);
            return pending > 0 ? static_cast<size_t>(pending) : 0;
        }
    }
#else
    (void)connection;
#endif
    return 0;
}

bool TlsTestHooks::schannelIdentityNativeCalls(const TlsBackend& backend, size_t& setups, size_t& acquisitions)
{
    setups       = 0;
    acquisitions = 0;
#if SC_PLATFORM_WINDOWS
    if (backend.getKind() != TlsBackendKind::Schannel)
        return false;
    const auto& data = backend.internal.get();
    setups           = data.schannelIdentitySetupEntriesForTest;
    acquisitions     = data.schannelKeyAcquisitionAttemptsForTest;
    return true;
#else
    (void)backend;
    return false;
#endif
}

void TlsTestHooks::observeWrites(TlsConnection& connection, bool enabled)
{
    auto& data              = connection.internal.get();
    data.observedWriteCalls = 0;
    data.observedWriteBytes = 0;
    data.observeWrites      = enabled ? 1 : 0;
}

void TlsTestHooks::readWrites(const TlsConnection& connection, size_t& calls, size_t& bytes)
{
    const auto& data = connection.internal.get();
    calls            = data.observedWriteCalls;
    bytes            = data.observedWriteBytes;
}

bool TlsTestHooks::injectSecureTransportTrustFailure(TlsBackend& backend, unsigned failure)
{
#if SC_PLATFORM_APPLE
    if (failure > 15 or (backend.getKind() != TlsBackendKind::SecureTransport and failure != 0))
        return false;
    auto& data                         = backend.internal.get();
    data.secureTransportFailureForTest = failure;
    data.importedRootsForTest          = 0;
    data.releasedRootsForTest          = 0;
    return true;
#else
    (void)backend;
    return failure == 0;
#endif
}

bool TlsTestHooks::importedRootsWereReleased(const TlsBackend& backend)
{
#if SC_PLATFORM_APPLE
    const auto& data = backend.internal.get();
    return data.importedRootsForTest == 1 and data.releasedRootsForTest == 1;
#else
    (void)backend;
    return false;
#endif
}

unsigned TlsTestHooks::secureTransportFault(const TlsBackend& backend)
{
    return backend.internal.get().secureTransportFailureForTest;
}

bool TlsTestHooks::hideSecureTransportMemoryOnlyImport(TlsBackend& backend, bool hide)
{
    if (backend.isInitialized())
        return false;
    backend.internal.get().hideMemoryOnlyImportForTest = hide;
    return true;
}

bool TlsTestHooks::hideSymbol(TlsBackend& backend, TlsBackendKind kind, const char* symbol)
{
    if (backend.isInitialized())
        return false;
    auto& data = backend.internal.get();
    if (symbol == nullptr)
    {
        data.hiddenSymbolForTest        = 0;
        data.hiddenSymbolBackendForTest = TlsBackendKind::None;
        return true;
    }
    for (unsigned index = 1; index <= 8; ++index)
    {
        if ((index <= 3) != (kind == TlsBackendKind::OpenSSL3))
            continue;
        if (strcmp(symbol, TlsBackend::Internal::hiddenSymbolNameForTest(index)) == 0)
        {
            data.hiddenSymbolForTest        = index;
            data.hiddenSymbolBackendForTest = kind;
            return true;
        }
    }
    return false;
}

Result TlsTestHooks::failNextSchannelServerCredentialAcquisition(TlsBackend& backend)
{
#if SC_PLATFORM_WINDOWS
    SC_TRY(checkTls(backend.getKind() == TlsBackendKind::Schannel, TlsError::TestHooksSchannelBackendNotInitialized));
    backend.activeConnections |= SchannelCredentialAcquisitionFailureTestFlag;
    return Result(true);
#else
    (void)backend;
    return Result::Error(TlsResultCategory, TlsError::TestHooksSchannelAvailableWindows);
#endif
}

#if SC_PLATFORM_WINDOWS
unsigned TlsTestHooks::schannelRuntimeForVersion(uint32_t major, uint32_t build, bool serverOS)
{
    return static_cast<unsigned>(schannelCredentialRuntime(major, build, serverOS));
}

unsigned TlsTestHooks::schannelRuntime(const TlsBackend& backend)
{
    return static_cast<unsigned>(backend.internal.get().schannelRuntime);
}

bool TlsTestHooks::setSchannelRuntime(TlsBackend& backend, unsigned runtime)
{
    if (runtime > 2 or backend.getKind() != TlsBackendKind::Schannel or not backend.isInitialized() or
        backend.activeConnections != 0)
        return false;
    backend.internal.get().schannelRuntime = static_cast<TlsSchannelCredentialRuntime>(runtime);
    backend.capabilities.supportsTLS13     = false;
    return true;
}

bool TlsTestHooks::configureSchannelStep(TlsConnection& connection, bool server, TlsVersion version, void* script,
                                         void* initialize, void* accept, void* query, Span<const char> queuedOutput)
{
    if (connection.backend == nullptr or connection.backend->getKind() != TlsBackendKind::Schannel or
        connection.state != TlsConnectionState::Idle or queuedOutput.sizeInBytes() > 32 * 1024)
        return false;
    auto& native = connection.internal.get().schannel();

    native.server             = server;
    native.contextInitialized = true;

    auto* context    = reinterpret_cast<CtxtHandle*>(native.contextStorage);
    context->dwLower = reinterpret_cast<ULONG_PTR>(script);

    auto& runtime = connection.backend->internal.get();

    runtime.pSchannelInitializeContext = initialize;
    runtime.pSchannelAcceptContext     = accept;
    runtime.pSchannelQueryContext      = query;

    if (not queuedOutput.empty())
        memcpy(native.outputStorage, queuedOutput.data(), queuedOutput.sizeInBytes());
    native.outputSize = queuedOutput.sizeInBytes();

    connection.state                  = TlsConnectionState::Connected;
    connection.info.negotiatedVersion = version;
    return true;
}

void TlsTestHooks::clearSchannelStep(TlsConnection& connection)
{
    if (connection.backend != nullptr)
        connection.internal.get().schannel().contextInitialized = false;
}

bool TlsTestHooks::configureSchannelRecords(TlsConnection& connection, void* decrypt, void* encrypt, void* apply,
                                            void* deleteContext)
{
    if (connection.backend == nullptr or connection.backend->getKind() != TlsBackendKind::Schannel)
        return false;
    auto& runtime = connection.backend->internal.get();

    runtime.pSchannelDecryptMessage    = decrypt;
    runtime.pSchannelEncryptMessage    = encrypt;
    runtime.pSchannelApplyControlToken = apply;
    runtime.pSchannelDeleteContext     = deleteContext;

    auto& native = connection.internal.get().schannel();

    native.clientTarget       = "localhost";
    native.headerSize         = 5;
    native.trailerSize        = 16;
    native.maximumMessageSize = 16384;
    return true;
}

bool TlsTestHooks::schannelControlPending(const TlsConnection& connection)
{
    return connection.backend != nullptr and connection.internal.get().schannel().controlPending;
}

bool TlsTestHooks::queueSchannelOutput(TlsConnection& connection, Span<const char> data)
{
    if (connection.backend == nullptr or connection.backend->getKind() != TlsBackendKind::Schannel)
        return false;
    auto& native = connection.internal.get().schannel();
    if (native.outputOffset != native.outputSize or data.sizeInBytes() > sizeof(native.outputStorage))
        return false;
    memcpy(native.outputStorage, data.data(), data.sizeInBytes());
    native.outputOffset = 0;
    native.outputSize   = data.sizeInBytes();
    return true;
}

void TlsTestHooks::startSchannelInitialStep(TlsConnection& connection)
{
    connection.state = TlsConnectionState::Handshaking;

    auto& native              = connection.internal.get().schannel();
    native.contextInitialized = not native.server;
}

Span<const char> TlsTestHooks::schannelInput(const TlsConnection& connection)
{
    const auto& native = connection.internal.get().schannel();
    return {native.inputStorage, native.inputSize};
}

Result TlsTestHooks::checkSchannelVersionPolicy(bool enableTLS13, TlsVersion minimum, TlsVersion maximum)
{
    return schannelVersionPolicy(enableTLS13, minimum, maximum);
}

bool TlsTestHooks::schannelProtocols(bool server, TlsVersion minimum, TlsVersion maximum, uint32_t& disabled)
{
    DWORD      mask   = 0;
    const bool result = schannelDisabledProtocols(server, minimum, maximum, mask);
    disabled          = mask;
    return result;
}

bool TlsTestHooks::schannelFatalAlert(TlsConnection& connection, Span<char> record, char description)
{
#if defined(SC_TLS_SCHANNEL_MESSAGES)
    TlsConnectionPrivate peer(connection);
    if (peer.state != TlsConnectionState::Connected or peer.info.backend != TlsBackendKind::Schannel or
        record.sizeInBytes() != 24)
        return false;
    auto& native = peer.internal.get().schannel();
    return native.messages and native.keys.crypt(false, record.data(), record.data() + 5, 3) and record[5] == 2 and
           record[6] == description and record[7] == 21;
#else
    (void)connection;
    (void)record;
    (void)description;
    return false;
#endif
}

bool TlsTestHooks::schannelInvalidControl(TlsConnection& connection, bool invalidUpdate)
{
#if defined(SC_TLS_SCHANNEL_MESSAGES)
    TlsConnectionPrivate peer(connection);
    if (peer.state != TlsConnectionState::Connected or peer.info.backend != TlsBackendKind::Schannel or
        not peer.internal.get().schannel().messages)
        return false;
    const char update[]       = {24, 0, 0, 1, 2};
    const char helloRequest[] = {0, 0, 0, 0};
    return invalidUpdate ? bool(peer.schannel13Emit(22, update, sizeof(update)))
                         : bool(peer.schannel13Emit(22, helloRequest, sizeof(helloRequest)));
#else
    (void)connection;
    (void)invalidUpdate;
    return false;
#endif
}

bool TlsTestHooks::schannelRequestUpdate(TlsConnection& connection)
{
#if defined(SC_TLS_SCHANNEL_MESSAGES)
    TlsConnectionPrivate peer(connection);
    if (peer.state != TlsConnectionState::Connected or peer.info.backend != TlsBackendKind::Schannel)
        return false;
    auto&      native    = peer.internal.get().schannel();
    const char request[] = {24, 0, 0, 1, 1};
    return native.messages and native.outputOffset == native.outputSize and peer.schannel13Emit(22, request, 4) and
           peer.schannel13Emit(22, request + 4, 1) and native.keys.advance(true);
#else
    (void)connection;
    return false;
#endif
}

Result TlsTestHooks::advanceSchannelHandshake(TlsConnection& connection, bool postHandshake, bool& complete)
{
    return TlsConnectionPrivate(connection).advanceSchannelHandshake(postHandshake, complete);
}
#endif
