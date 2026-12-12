// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT

namespace SC
{
namespace
{
#if SC_PLATFORM_APPLE && defined(__BLOCKS__)
using TlsNetworkListenerObject = void*;

using TlsNetworkListenerConfigureBlock = void (^)(TlsNetworkListenerObject);
using TlsNetworkListenerStateBlock     = void (^)(int32_t, TlsNetworkListenerObject);
using TlsNetworkListenerAcceptBlock    = void (^)(TlsNetworkListenerObject);

template <typename FunctionType>
static FunctionType tlsNetworkListenerFunction(void* symbol)
{
    FunctionType function = nullptr;
    static_assert(sizeof(function) == sizeof(symbol), "Network.framework function pointer size");
    memcpy(&function, &symbol, sizeof(function));
    return function;
}

template <typename BlockType>
static BlockType tlsNetworkListenerBlock(const void* symbol)
{
    BlockType block = nullptr;
    static_assert(sizeof(block) == sizeof(symbol), "Network.framework block pointer size");
    memcpy(&block, &symbol, sizeof(block));
    return block;
}
#endif
} // namespace

TlsNetworkListener::TlsNetworkListener() {}

TlsNetworkListener::~TlsNetworkListener()
{
    if (runtime != nullptr and state == State::Idle)
    {
        (void)shutdown();
    }
}

Result TlsNetworkListener::init(TlsNetworkRuntime& networkRuntime, AsyncEventLoop& eventLoop,
                                Span<TlsNetworkConnection*> connectionSlots, Span<TlsNetworkEvent> eventStorage)
{
    SC_TRY((runtime == nullptr) ? Result(true)
                                : Result::Error(TlsResultCategory, TlsNetworkError::NetworkListenerAlreadyInitialized));
    SC_TRY((networkRuntime.isInitialized())
               ? Result(true)
               : Result::Error(TlsResultCategory, TlsNetworkError::NetworkListenerRuntimeNotInitialized));
    SC_TRY((not connectionSlots.empty())
               ? Result(true)
               : Result::Error(TlsResultCategory, TlsNetworkError::NetworkListenerConnectionSlotsAreEmpty));
    if (eventStorage.sizeInElements() < 8)
        return Result::Error(TlsResultCategory, TlsError::NetworkInvalidStorage);
    for (size_t idx = 0; idx < connectionSlots.sizeInElements(); ++idx)
    {
        TlsNetworkConnection* connection = connectionSlots[idx];
        SC_TRY((connection != nullptr and connection->runtime == &networkRuntime and connection->loop == &eventLoop)
                   ? Result(true)
                   : Result::Error(TlsResultCategory,
                                   TlsNetworkError::NetworkListenerConnectionSlotNotInitializedForThisRuntimeAndLoop));
        if (connection->transportOwner != nullptr)
            return Result::Error(TlsResultCategory, TlsError::NetworkStorageInUse);
        for (size_t previous = 0; previous < idx; ++previous)
            if (connectionSlots[previous]->buffers == connection->buffers)
                return Result::Error(TlsResultCategory, TlsError::NetworkInvalidStorage);
        SC_TRY((connection->state == TlsNetworkConnection::State::Idle)
                   ? Result(true)
                   : Result::Error(TlsResultCategory, TlsNetworkError::NetworkListenerConnectionSlotNotIdle));
    }
    SC_TRY(ring.init(eventStorage));
    runtime = &networkRuntime;
    loop    = &eventLoop;
    slots   = connectionSlots;
    for (auto* connection : slots)
        connection->transportOwner = this;
    runtime->activeListeners += 1;
    return Result(true);
}

bool TlsNetworkListener::matchesSlot(size_t idx, const TlsNetworkConnection& connection,
                                     const AsyncBuffersPool& pool) const
{
    return idx < capacity() and slots[idx] == &connection and connection.buffers == &pool and
           connection.transportOwner == this;
}

Result TlsNetworkListener::claimTransport(const void* owner)
{
    if (not owner or transportOwner or not runtime or state != State::Idle)
        return Result::Error(TlsResultCategory, TlsError::NetworkStorageInUse);
    transportOwner = owner;
    return Result(true);
}

Result TlsNetworkListener::releaseTransport(const void* owner)
{
    if (not owner or transportOwner != owner or state != State::Idle)
        return Result::Error(TlsResultCategory, TlsError::NetworkStorageInUse);
    transportOwner = nullptr;
    return Result(true);
}

Result TlsNetworkListener::start(uint16_t port, TlsNetworkIdentity& identity, const TlsServerOptions& options,
                                 StringSpan address, const void* owner)
{
    if (owner != transportOwner)
        return Result::Error(TlsResultCategory, TlsError::NetworkStorageInUse);
    SC_TRY((runtime != nullptr and runtime->isInitialized())
               ? Result(true)
               : Result::Error(TlsResultCategory, TlsNetworkError::NetworkListenerNotInitialized));
    SC_TRY((state == State::Idle)
               ? Result(true)
               : Result::Error(TlsResultCategory, TlsNetworkError::NetworkListenerListenerAlreadyStarted));
    SC_TRY(
        (identity.ownerRuntime == runtime and identity.isInitialized())
            ? Result(true)
            : Result::Error(TlsResultCategory, TlsNetworkError::NetworkListenerIdentityNotInitializedForThisRuntime));
    SC_TRY((options.minimumVersion == TlsVersion::TLS12 or options.minimumVersion == TlsVersion::TLS13)
               ? Result(true)
               : Result::Error(TlsResultCategory,
                               TlsNetworkError::NetworkListenerNetworkFrameworkSupportsTLS12OrTLS13Minimum));
    SC_TRY((options.maximumVersion == TlsVersion::Unknown or options.maximumVersion == TlsVersion::TLS12 or
            options.maximumVersion == TlsVersion::TLS13)
               ? Result(true)
               : Result::Error(TlsResultCategory,
                               TlsNetworkError::NetworkListenerNetworkFrameworkSupportsTLS12OrTLS13Maximum));
    SC_TRY((options.maximumVersion == TlsVersion::Unknown or
            static_cast<uint8_t>(options.minimumVersion) <= static_cast<uint8_t>(options.maximumVersion))
               ? Result(true)
               : Result::Error(TlsResultCategory, TlsNetworkError::NetworkListenerInvalidTLSVersionRange));
    SC_TRY((options.verifyMode == TlsVerifyMode::Default)
               ? Result(true)
               : Result::Error(TlsResultCategory,
                               TlsNetworkError::NetworkListenerClientCertificateVerificationNotImplemented));
    SC_TRY((options.caCertificates.empty() and options.caCertificatesPath.isEmpty())
               ? Result(true)
               : Result::Error(TlsResultCategory, TlsNetworkError::NetworkListenerCustomClientTrustNotImplemented));
    SC_TRY((options.certificate.pemCertificateChain.empty() and options.certificate.pemPrivateKey.empty() and
            options.pkcs12Identity.data.empty())
               ? Result(true)
               : Result::Error(TlsResultCategory,
                               TlsNetworkError::NetworkListenerIdentitySuppliedThroughTlsNetworkIdentity));
    SC_TRY((options.serverNameCertificates.empty())
               ? Result(true)
               : Result::Error(TlsResultCategory, TlsNetworkError::NetworkListenerSNIIdentitySelectionNotImplemented));
    for (const StringSpan protocol : options.alpnProtocols)
    {
        SC_TRY((protocol.getEncoding() != StringEncoding::Utf16 and not protocol.isEmpty() and
                protocol.sizeInBytes() < 256 and
                not ::memchr(protocol.bytesWithoutTerminator(), 0, protocol.sizeInBytes()))
                   ? Result(true)
                   : Result::Error(TlsResultCategory, TlsNetworkError::NetworkListenerInvalidALPNProtocol));
    }

#if SC_PLATFORM_APPLE && defined(__BLOCKS__)
    char          host[INET6_ADDRSTRLEN] = {};
    unsigned char numeric[16];
    if (not tlsNetworkCopyCString(address, host, TlsNetworkError::NetworkConnectionInvalidEndpointHost) or
        (::inet_pton(AF_INET, host, numeric) != 1 and ::inet_pton(AF_INET6, host, numeric) != 1))
        return Result::Error(TlsResultCategory, TlsError::NetworkInvalidBindAddress);
    char     service[6] = {};
    uint16_t remaining  = port;
    int      digits     = 0;
    do
    {
        service[digits++] = static_cast<char>('0' + remaining % 10);
        remaining         = static_cast<uint16_t>(remaining / 10);
    } while (remaining != 0);
    for (int idx = 0; idx < digits / 2; ++idx)
    {
        const char temporary      = service[idx];
        service[idx]              = service[digits - idx - 1];
        service[digits - idx - 1] = temporary;
    }

    using ParametersCreateFunction =
        TlsNetworkListenerObject (*)(TlsNetworkListenerConfigureBlock, TlsNetworkListenerConfigureBlock);
    using TlsCopyOptionsFunction     = TlsNetworkListenerObject (*)(TlsNetworkListenerObject);
    using OptionsSetVersionFunction  = void (*)(TlsNetworkListenerObject, uint16_t);
    using OptionsAddProtocolFunction = void (*)(TlsNetworkListenerObject, const char*);
    using OptionsSetIdentityFunction = void (*)(TlsNetworkListenerObject, TlsNetworkListenerObject);
    using ReleaseFunction            = void (*)(TlsNetworkListenerObject);
    using QueueCreateFunction        = TlsNetworkListenerObject (*)(const char*, TlsNetworkListenerObject);
    using EndpointCreateFunction     = TlsNetworkListenerObject (*)(const char*, const char*);
    using SetEndpointFunction        = void (*)(TlsNetworkListenerObject, TlsNetworkListenerObject);
    using ListenerCreateFunction     = TlsNetworkListenerObject (*)(TlsNetworkListenerObject);
    using ListenerSetQueueFunction   = void (*)(TlsNetworkListenerObject, TlsNetworkListenerObject);
    using ListenerSetStateFunction   = void (*)(TlsNetworkListenerObject, TlsNetworkListenerStateBlock);
    using ListenerSetAcceptFunction  = void (*)(TlsNetworkListenerObject, TlsNetworkListenerAcceptBlock);
    using ListenerStartFunction      = void (*)(TlsNetworkListenerObject);

    const auto parametersCreate   = tlsNetworkListenerFunction<ParametersCreateFunction>(runtime->parametersCreate);
    const auto tlsCopyOptions     = tlsNetworkListenerFunction<TlsCopyOptionsFunction>(runtime->tlsCopyOptions);
    const auto optionsSetMinimum  = tlsNetworkListenerFunction<OptionsSetVersionFunction>(runtime->optionsSetMinimum);
    const auto optionsSetMaximum  = tlsNetworkListenerFunction<OptionsSetVersionFunction>(runtime->optionsSetMaximum);
    const auto optionsAddProtocol = tlsNetworkListenerFunction<OptionsAddProtocolFunction>(runtime->optionsAddProtocol);
    const auto optionsSetIdentity = tlsNetworkListenerFunction<OptionsSetIdentityFunction>(runtime->optionsSetIdentity);
    const auto securityRelease    = tlsNetworkListenerFunction<ReleaseFunction>(runtime->securityRelease);
    const auto networkRelease     = tlsNetworkListenerFunction<ReleaseFunction>(runtime->networkRelease);

    const TlsVersion maximumVersion =
        options.maximumVersion == TlsVersion::Unknown ? TlsVersion::TLS13 : options.maximumVersion;
    TlsNetworkListenerObject parameters = parametersCreate(
        ^(TlsNetworkListenerObject tlsOptions) {
          TlsNetworkListenerObject securityOptions = tlsCopyOptions(tlsOptions);
          optionsSetMinimum(securityOptions, tlsNetworkVersion(options.minimumVersion));
          optionsSetMaximum(securityOptions, tlsNetworkVersion(maximumVersion));
          optionsSetIdentity(securityOptions, identity.networkIdentity);
          for (const StringSpan protocol : options.alpnProtocols)
          {
              char protocolName[256] = {};
              memcpy(protocolName, protocol.bytesWithoutTerminator(), protocol.sizeInBytes());
              optionsAddProtocol(securityOptions, protocolName);
          }
          securityRelease(securityOptions);
        },
        tlsNetworkListenerBlock<TlsNetworkListenerConfigureBlock>(runtime->defaultConfiguration));
    SC_TRY((parameters != nullptr)
               ? Result(true)
               : Result::Error(TlsResultCategory, TlsNetworkError::NetworkListenerParameterCreationFailed));

    auto endpoint = tlsNetworkListenerFunction<EndpointCreateFunction>(runtime->endpointCreate)(host, service);
    if (endpoint == nullptr)
    {
        networkRelease(parameters);
        return Result::Error(TlsResultCategory, TlsNetworkError::NetworkListenerParameterCreationFailed);
    }
    tlsNetworkListenerFunction<SetEndpointFunction>(runtime->parametersSetLocalEndpoint)(parameters, endpoint);
    networkRelease(endpoint);

    dispatchQueue = tlsNetworkListenerFunction<QueueCreateFunction>(runtime->dispatchQueueCreate)(
        "sc.tls.network-listener", nullptr);
    if (dispatchQueue == nullptr)
    {
        networkRelease(parameters);
        return Result::Error(TlsResultCategory, TlsNetworkError::NetworkListenerDispatchQueueCreationFailed);
    }
    nativeListener = tlsNetworkListenerFunction<ListenerCreateFunction>(runtime->listenerCreate)(parameters);
    networkRelease(parameters);
    if (nativeListener == nullptr)
    {
        tlsNetworkListenerFunction<ReleaseFunction>(runtime->dispatchRelease)(dispatchQueue);
        dispatchQueue = nullptr;
        return Result::Error(TlsResultCategory, TlsNetworkError::NetworkListenerNativeListenerCreationFailed);
    }

    wakeUp.callback         = [this](AsyncLoopWakeUp::Result& result) { onWakeUp(result); };
    const Result wakeResult = wakeUp.start(*loop);
    if (not wakeResult)
    {
        networkRelease(nativeListener);
        tlsNetworkListenerFunction<ReleaseFunction>(runtime->dispatchRelease)(dispatchQueue);
        nativeListener = nullptr;
        dispatchQueue  = nullptr;
        return wakeResult;
    }

    TlsNetworkListener* self = this;
    tlsNetworkListenerFunction<ListenerSetQueueFunction>(runtime->listenerSetQueue)(nativeListener, dispatchQueue);
    tlsNetworkListenerFunction<ListenerSetStateFunction>(
        runtime->listenerSetState)(nativeListener, ^(int32_t nativeState, TlsNetworkListenerObject error) {
      if (nativeState == 2 or nativeState == 3 or nativeState == 4)
      {
          TlsNetworkEvent event;
          event.type  = TlsNetworkEventType::ListenerState;
          event.state = nativeState;
          event.errorCode =
              error == nullptr
                  ? 0
                  : tlsNetworkListenerFunction<int32_t (*)(TlsNetworkListenerObject)>(self->runtime->errorCode)(error);
          if (nativeState == 2)
          {
              event.port = tlsNetworkListenerFunction<uint16_t (*)(TlsNetworkListenerObject)>(
                  self->runtime->listenerGetPort)(self->nativeListener);
          }
          self->enqueue(event);
      }
    });
    tlsNetworkListenerFunction<ListenerSetAcceptFunction>(runtime->listenerSetAccept)(
        nativeListener, ^(TlsNetworkListenerObject connection) {
          TlsNetworkEvent event;
          event.type    = TlsNetworkEventType::AcceptedConnection;
          event.payload = tlsNetworkListenerFunction<TlsNetworkListenerObject (*)(TlsNetworkListenerObject)>(
              self->runtime->networkRetain)(connection);
          self->enqueue(event);
        });
    state = State::Starting;
    tlsNetworkListenerFunction<ListenerStartFunction>(runtime->listenerStart)(nativeListener);
    return Result(true);
#else
    (void)port;
    (void)identity;
    (void)options;
    return Result::Error(TlsResultCategory, TlsNetworkError::NetworkListenerNetworkFrameworkRequiresAppleClangBlocks);
#endif
}

Result TlsNetworkListener::cancel()
{
    SC_TRY((runtime != nullptr) ? Result(true)
                                : Result::Error(TlsResultCategory, TlsNetworkError::NetworkListenerNotInitialized));
    if (state == State::Idle or state == State::Cancelling or state == State::Terminal)
    {
        return Result(true);
    }
    state = State::Cancelling;
#if SC_PLATFORM_APPLE && defined(__BLOCKS__)
    tlsNetworkListenerFunction<void (*)(TlsNetworkListenerObject)>(runtime->listenerCancel)(nativeListener);
#endif
    return Result(true);
}

bool TlsNetworkListener::canClose() const
{
    return runtime != nullptr and (state == State::Idle or barrierComplete) and ring.isEmpty() and wakeUp.isFree();
}

Result TlsNetworkListener::close()
{
    SC_TRY((runtime != nullptr) ? Result(true)
                                : Result::Error(TlsResultCategory, TlsNetworkError::NetworkListenerNotInitialized));
    SC_TRY((canClose())
               ? Result(true)
               : Result::Error(TlsResultCategory, TlsNetworkError::NetworkListenerCancellationBarrierIncomplete));
#if SC_PLATFORM_APPLE && defined(__BLOCKS__)
    if (nativeListener != nullptr)
    {
        tlsNetworkListenerFunction<void (*)(TlsNetworkListenerObject)>(runtime->networkRelease)(nativeListener);
    }
    if (dispatchQueue != nullptr)
    {
        tlsNetworkListenerFunction<void (*)(TlsNetworkListenerObject)>(runtime->dispatchRelease)(dispatchQueue);
    }
#endif
    nativeListener = nullptr;
    dispatchQueue  = nullptr;
    return resetAfterClose();
}

Result TlsNetworkListener::shutdown()
{
    if (transportOwner)
        return Result::Error(TlsResultCategory, TlsError::NetworkStorageInUse);
    SC_TRY((runtime != nullptr) ? Result(true)
                                : Result::Error(TlsResultCategory, TlsNetworkError::NetworkListenerNotInitialized));
    SC_TRY((state == State::Idle and nativeListener == nullptr and wakeUp.isFree())
               ? Result(true)
               : Result::Error(TlsResultCategory, TlsNetworkError::NetworkListenerCloseActiveListenerBeforeShutdown));
    for (auto* connection : slots)
        if (connection->state != TlsNetworkConnection::State::Idle)
            return Result::Error(TlsResultCategory, TlsError::NetworkStorageInUse);
    for (auto* connection : slots)
        connection->transportOwner = nullptr;
    ring = {};
    runtime->activeListeners -= 1;
    runtime = nullptr;
    loop    = nullptr;
    slots   = {};
    return Result(true);
}

void TlsNetworkListener::enqueue(const TlsNetworkEvent& event)
{
#if SC_PLATFORM_APPLE && defined(__BLOCKS__)
    if (not ring.push(event))
    {
        if (event.type == TlsNetworkEventType::AcceptedConnection and event.payload != nullptr)
        {
            tlsNetworkListenerFunction<void (*)(TlsNetworkListenerObject)>(runtime->connectionCancel)(event.payload);
            tlsNetworkListenerFunction<void (*)(TlsNetworkListenerObject)>(runtime->networkRelease)(event.payload);
        }
    }
    if (wakeUp.wakeUp(*loop) == false)
    {
        tlsNetworkListenerFunction<void (*)(TlsNetworkListenerObject)>(runtime->listenerCancel)(nativeListener);
    }
#else
    (void)event;
#endif
}

void TlsNetworkListener::onWakeUp(AsyncLoopWakeUp::Result& result)
{
    const bool      overflowed = ring.hasOverflowed();
    TlsNetworkEvent event;
    while (ring.pop(event))
    {
        processEvent(event);
    }
    if (overflowed)
    {
        reportError(TlsNetworkError::NetworkListenerCallbackEventRingOverflowed);
        (void)cancel();
    }
    if (nativeTerminal and ring.isEmpty())
    {
        tlsNetworkListenerFunction<void (*)(TlsNetworkListenerObject, TlsNetworkDispatchBlock)>(runtime->dispatchSync)(
            dispatchQueue, ^{});
        barrierComplete = true;
        if (onClosed.isValid())
        {
            onClosed();
        }
    }
    result.reactivateRequest(not barrierComplete);
}

void TlsNetworkListener::processEvent(const TlsNetworkEvent& event)
{
    if (event.type == TlsNetworkEventType::AcceptedConnection)
    {
        processAccepted(event.payload);
    }
    else if (event.type == TlsNetworkEventType::ListenerState)
    {
        if (event.state == 2 and state == State::Starting)
        {
            state     = State::Ready;
            boundPort = event.port;
            if (onReady.isValid())
            {
                onReady(boundPort);
            }
        }
        else if (event.state == 3)
        {
            reportError(TlsNetworkError::NetworkListenerNativeListenerFailed);
            (void)cancel();
        }
        else if (event.state == 4)
        {
            state          = State::Terminal;
            nativeTerminal = true;
        }
    }
}

void TlsNetworkListener::processAccepted(void* retainedNativeConnection)
{
#if SC_PLATFORM_APPLE && defined(__BLOCKS__)
    if (state == State::Ready)
    {
        for (TlsNetworkConnection* connection : slots)
        {
            if (connection->state == TlsNetworkConnection::State::Idle)
            {
                const Result result = connection->startAccepted(retainedNativeConnection);
                if (result)
                {
                    if (onAccepted.isValid())
                    {
                        onAccepted(*connection);
                    }
                    return;
                }
                reportError(TlsNetworkError::NetworkListenerAcceptedConnectionStartupFailed);
                (void)cancel();
                break;
            }
        }
    }
    tlsNetworkListenerFunction<void (*)(TlsNetworkListenerObject)>(runtime->connectionCancel)(retainedNativeConnection);
    tlsNetworkListenerFunction<void (*)(TlsNetworkListenerObject)>(runtime->networkRelease)(retainedNativeConnection);
#else
    (void)retainedNativeConnection;
#endif
}

void TlsNetworkListener::reportError(TlsNetworkError error)
{
    if (errorReported)
    {
        return;
    }
    errorReported = true;
    if (onError.isValid())
    {
        onError(Result::Error(TlsResultCategory, error));
    }
}

Result TlsNetworkListener::resetAfterClose()
{
    SC_TRY(ring.reset());
    state           = State::Idle;
    boundPort       = 0;
    nativeTerminal  = false;
    errorReported   = false;
    barrierComplete = false;
    onReady         = {};
    onAccepted      = {};
    onError         = {};
    onClosed        = {};
    return Result(true);
}
} // namespace SC
