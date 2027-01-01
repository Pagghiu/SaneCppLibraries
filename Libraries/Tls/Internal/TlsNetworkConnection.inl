// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT

namespace SC
{
namespace
{
using TlsNetworkObject = void*;

#if SC_PLATFORM_APPLE && defined(__BLOCKS__)
using TlsNetworkConfigureBlock       = void (^)(TlsNetworkObject);
using TlsNetworkConnectionStateBlock = void (^)(int32_t, TlsNetworkObject);
using TlsNetworkReceiveBlock         = void (^)(TlsNetworkObject, TlsNetworkObject, bool, TlsNetworkObject);
using TlsNetworkSendBlock            = void (^)(TlsNetworkObject);
using TlsNetworkDispatchBlock        = void (^)();
using TlsNetworkDispatchDataBlock    = bool (^)(TlsNetworkObject, size_t, const void*, size_t);
using TlsNetworkVerifyCompleteBlock  = void (^)(bool);
using TlsNetworkVerifyBlock          = void (^)(TlsNetworkObject, TlsNetworkObject, TlsNetworkVerifyCompleteBlock);
#endif

template <typename FunctionType>
static FunctionType tlsNetworkConnectionFunction(void* symbol)
{
    FunctionType function = nullptr;
    static_assert(sizeof(function) == sizeof(symbol), "Network.framework function pointer size");
    memcpy(&function, &symbol, sizeof(function));
    return function;
}

#if SC_PLATFORM_APPLE && defined(__BLOCKS__)
template <typename BlockType>
static BlockType tlsNetworkConnectionBlock(const void* symbol)
{
    BlockType block = nullptr;
    static_assert(sizeof(block) == sizeof(symbol), "Network.framework block pointer size");
    memcpy(&block, &symbol, sizeof(block));
    return block;
}
#endif

#if SC_PLATFORM_APPLE && defined(__BLOCKS__)
static Result tlsNetworkCopyCString(StringSpan source, Span<char> destination, TlsNetworkError error)
{
    if (source.getEncoding() == StringEncoding::Utf16 or source.isEmpty() or
        source.sizeInBytes() >= destination.sizeInBytes() or
        ::memchr(source.bytesWithoutTerminator(), 0, source.sizeInBytes()) != nullptr)
    {
        return Result::Error(TlsResultCategory, error);
    }
    memcpy(destination.data(), source.bytesWithoutTerminator(), source.sizeInBytes());
    destination[source.sizeInBytes()] = '\0';
    return Result(true);
}

static uint16_t tlsNetworkVersion(TlsVersion version) { return version == TlsVersion::TLS12 ? 0x0303 : 0x0304; }

static int tlsNetworkBase64Value(char character)
{
    if (character >= 'A' and character <= 'Z')
    {
        return character - 'A';
    }
    if (character >= 'a' and character <= 'z')
    {
        return character - 'a' + 26;
    }
    if (character >= '0' and character <= '9')
    {
        return character - '0' + 52;
    }
    if (character == '+')
    {
        return 62;
    }
    return character == '/' ? 63 : -1;
}
#endif
} // namespace

TlsNetworkConnection::TlsNetworkConnection() {}

TlsNetworkConnection::~TlsNetworkConnection()
{
    if (runtime != nullptr and state == State::Idle)
    {
        (void)shutdown();
    }
}

Result TlsNetworkConnection::init(TlsNetworkRuntime& networkRuntime, AsyncEventLoop& eventLoop,
                                  AsyncBuffersPool& buffersPool, Span<TlsNetworkEvent> eventStorage,
                                  Span<AsyncReadableStream::Request> readableRequests,
                                  Span<AsyncWritableStream::Request> writableRequests)
{
    SC_TRY((runtime == nullptr)
               ? Result(true)
               : Result::Error(TlsResultCategory, TlsNetworkError::NetworkConnectionAlreadyInitialized));
    SC_TRY((networkRuntime.isInitialized())
               ? Result(true)
               : Result::Error(TlsResultCategory, TlsNetworkError::NetworkConnectionRuntimeNotInitialized));
    if (eventStorage.sizeInElements() < 8 or readableRequests.sizeInElements() < 2 or
        writableRequests.sizeInElements() < 2)
        return Result::Error(TlsResultCategory, TlsError::NetworkInvalidStorage);
    SC_TRY(ring.init(eventStorage));

    readableStream.connection = this;
    readableStream.setReadQueue(readableRequests);
    SC_TRY(readableStream.init(buffersPool));

    writableStream.connection = this;
    writableStream.setWriteQueue(writableRequests);
    SC_TRY(writableStream.init(buffersPool));
    writableStream.setAutoDestroy(false);

    runtime          = &networkRuntime;
    loop             = &eventLoop;
    buffers          = &buffersPool;
    info.backend     = TlsBackendKind::NetworkFramework;
    info.backendName = "Network.framework";
    runtime->activeConnections += 1;
    return Result(true);
}

Result TlsNetworkConnection::createCustomAnchors(Span<const char> pemCertificate)
{
#if SC_PLATFORM_APPLE && defined(__BLOCKS__)
    static constexpr char BeginMarker[] = "-----BEGIN CERTIFICATE-----";
    static constexpr char EndMarker[]   = "-----END CERTIFICATE-----";

    size_t begin = 0;
    while (begin + sizeof(BeginMarker) - 1 <= pemCertificate.sizeInBytes() and
           memcmp(pemCertificate.data() + begin, BeginMarker, sizeof(BeginMarker) - 1) != 0)
    {
        begin += 1;
    }
    SC_TRY((begin + sizeof(BeginMarker) - 1 <= pemCertificate.sizeInBytes())
               ? Result(true)
               : Result::Error(TlsResultCategory, TlsNetworkError::NetworkConnectionCustomCANotPEMCertificate));
    begin += sizeof(BeginMarker) - 1;

    size_t end = begin;
    while (end + sizeof(EndMarker) - 1 <= pemCertificate.sizeInBytes() and
           memcmp(pemCertificate.data() + end, EndMarker, sizeof(EndMarker) - 1) != 0)
    {
        end += 1;
    }
    SC_TRY((end + sizeof(EndMarker) - 1 <= pemCertificate.sizeInBytes())
               ? Result(true)
               : Result::Error(TlsResultCategory, TlsNetworkError::NetworkConnectionCustomCAPEMEndMarkerMissing));

    unsigned char certificateBytes[4096];
    size_t        certificateSize = 0;
    uint32_t      accumulator     = 0;
    int           bits            = -8;
    for (size_t idx = begin; idx < end; ++idx)
    {
        const char character = pemCertificate[idx];
        if (character == '=')
        {
            break;
        }
        const int value = tlsNetworkBase64Value(character);
        if (value < 0)
        {
            SC_TRY((character == ' ' or character == '\n' or character == '\r' or character == '\t')
                       ? Result(true)
                       : Result::Error(TlsResultCategory,
                                       TlsNetworkError::NetworkConnectionCustomCAPEMContainsInvalidBase64));
            continue;
        }
        accumulator = (accumulator << 6u) | static_cast<uint32_t>(value);
        bits += 6;
        if (bits >= 0)
        {
            SC_TRY(
                (certificateSize < sizeof(certificateBytes))
                    ? Result(true)
                    : Result::Error(TlsResultCategory, TlsNetworkError::NetworkConnectionCustomCACertificateTooLarge));
            certificateBytes[certificateSize++] = static_cast<unsigned char>((accumulator >> bits) & 0xffu);
            bits -= 8;
        }
    }
    SC_TRY((certificateSize > 0)
               ? Result(true)
               : Result::Error(TlsResultCategory, TlsNetworkError::NetworkConnectionCustomCACertificateEmpty));

    using DataCreateFunction        = TlsNetworkObject (*)(TlsNetworkObject, const unsigned char*, long);
    using CertificateCreateFunction = TlsNetworkObject (*)(TlsNetworkObject, TlsNetworkObject);
    using ArrayCreateFunction       = TlsNetworkObject (*)(TlsNetworkObject, const void**, long, const void*);
    using ReleaseFunction           = void (*)(TlsNetworkObject);

    const auto dataCreate        = tlsNetworkConnectionFunction<DataCreateFunction>(runtime->cfDataCreate);
    const auto certificateCreate = tlsNetworkConnectionFunction<CertificateCreateFunction>(runtime->certificateCreate);
    const auto arrayCreate       = tlsNetworkConnectionFunction<ArrayCreateFunction>(runtime->cfArrayCreate);
    const auto release           = tlsNetworkConnectionFunction<ReleaseFunction>(runtime->cfRelease);

    TlsNetworkObject data = dataCreate(nullptr, certificateBytes, static_cast<long>(certificateSize));
    SC_TRY((data != nullptr)
               ? Result(true)
               : Result::Error(TlsResultCategory, TlsNetworkError::NetworkConnectionCustomCADataCreationFailed));
    TlsNetworkObject certificate = certificateCreate(nullptr, data);
    release(data);
    SC_TRY((certificate != nullptr)
               ? Result(true)
               : Result::Error(TlsResultCategory, TlsNetworkError::NetworkConnectionCustomCACertificateCreationFailed));
    const void* values[] = {certificate};
    customAnchors        = arrayCreate(nullptr, values, 1, runtime->cfArrayCallbacks);
    release(certificate);
    SC_TRY((customAnchors != nullptr)
               ? Result(true)
               : Result::Error(TlsResultCategory, TlsNetworkError::NetworkConnectionCustomCAArrayCreationFailed));
    return Result(true);
#else
    (void)pemCertificate;
    return Result::Error(TlsResultCategory, TlsNetworkError::NetworkConnectionNetworkFrameworkRequiresAppleClangBlocks);
#endif
}

Result TlsNetworkConnection::claimTransport(const void* owner)
{
    if (not owner or transportOwner or not runtime or state != State::Idle)
        return Result::Error(TlsResultCategory, TlsError::NetworkStorageInUse);
    transportOwner = owner;
    return Result(true);
}

Result TlsNetworkConnection::releaseTransport(const void* owner)
{
    if (not owner or transportOwner != owner or state != State::Idle)
        return Result::Error(TlsResultCategory, TlsError::NetworkStorageInUse);
    transportOwner = nullptr;
    return Result(true);
}

Result TlsNetworkConnection::startClient(StringSpan endpointHost, uint16_t port, const TlsClientOptions& options,
                                         const void* owner)
{
    if (owner != transportOwner)
        return Result::Error(TlsResultCategory, TlsError::NetworkStorageInUse);
    SC_TRY((runtime != nullptr and runtime->isInitialized())
               ? Result(true)
               : Result::Error(TlsResultCategory, TlsNetworkError::NetworkConnectionNotInitialized));
    SC_TRY((state == State::Idle)
               ? Result(true)
               : Result::Error(TlsResultCategory, TlsNetworkError::NetworkConnectionConnectionAlreadyStarted));
    SC_TRY((options.minimumVersion == TlsVersion::TLS12 or options.minimumVersion == TlsVersion::TLS13)
               ? Result(true)
               : Result::Error(TlsResultCategory,
                               TlsNetworkError::NetworkConnectionNetworkFrameworkSupportsTLS12OrTLS13Minimum));
    SC_TRY((options.maximumVersion == TlsVersion::Unknown or options.maximumVersion == TlsVersion::TLS12 or
            options.maximumVersion == TlsVersion::TLS13)
               ? Result(true)
               : Result::Error(TlsResultCategory,
                               TlsNetworkError::NetworkConnectionNetworkFrameworkSupportsTLS12OrTLS13Maximum));
    SC_TRY((options.maximumVersion == TlsVersion::Unknown or
            static_cast<uint8_t>(options.minimumVersion) <= static_cast<uint8_t>(options.maximumVersion))
               ? Result(true)
               : Result::Error(TlsResultCategory, TlsNetworkError::NetworkConnectionInvalidTLSVersionRange));
    SC_TRY(
        (options.verifyMode != TlsVerifyMode::InsecureNoVerify)
            ? Result(true)
            : Result::Error(TlsResultCategory, TlsNetworkError::NetworkConnectionInsecureVerificationNotImplemented));
    SC_TRY((options.caCertificatesPath.isEmpty())
               ? Result(true)
               : Result::Error(TlsResultCategory, TlsNetworkError::NetworkConnectionCustomCAPathsAreNotImplemented));
    SC_TRY((options.certificate.pemCertificateChain.empty() and options.certificate.pemPrivateKey.empty())
               ? Result(true)
               : Result::Error(TlsResultCategory, TlsNetworkError::NetworkConnectionClientIdentitiesAreNotImplemented));
    for (const StringSpan protocol : options.alpnProtocols)
    {
        SC_TRY((protocol.getEncoding() != StringEncoding::Utf16 and not protocol.isEmpty() and
                protocol.sizeInBytes() < 256 and
                not ::memchr(protocol.bytesWithoutTerminator(), 0, protocol.sizeInBytes()))
                   ? Result(true)
                   : Result::Error(TlsResultCategory, TlsNetworkError::NetworkConnectionInvalidALPNProtocol));
    }

#if SC_PLATFORM_APPLE && defined(__BLOCKS__)
    char endpoint[256]   = {};
    char serverName[256] = {};
    char service[6]      = {};
    SC_TRY(tlsNetworkCopyCString(endpointHost, endpoint, TlsNetworkError::NetworkConnectionInvalidEndpointHost));
    SC_TRY(
        tlsNetworkCopyCString(options.serverName, serverName, TlsNetworkError::NetworkConnectionInvalidTLSServerName));

    uint16_t remaining = port;
    int      digits    = 0;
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

    using ParametersCreateFunction   = TlsNetworkObject (*)(TlsNetworkConfigureBlock, TlsNetworkConfigureBlock);
    using TlsCopyOptionsFunction     = TlsNetworkObject (*)(TlsNetworkObject);
    using OptionsSetVersionFunction  = void (*)(TlsNetworkObject, uint16_t);
    using OptionsSetNameFunction     = void (*)(TlsNetworkObject, const char*);
    using OptionsAddProtocolFunction = void (*)(TlsNetworkObject, const char*);
    using OptionsSetVerifyFunction   = void (*)(TlsNetworkObject, TlsNetworkVerifyBlock, TlsNetworkObject);
    using ObjectReleaseFunction      = void (*)(TlsNetworkObject);
    using QueueCreateFunction        = TlsNetworkObject (*)(const char*, TlsNetworkObject);
    using EndpointCreateFunction     = TlsNetworkObject (*)(const char*, const char*);
    using ConnectionCreateFunction   = TlsNetworkObject (*)(TlsNetworkObject, TlsNetworkObject);

    const auto parametersCreate  = tlsNetworkConnectionFunction<ParametersCreateFunction>(runtime->parametersCreate);
    const auto tlsCopyOptions    = tlsNetworkConnectionFunction<TlsCopyOptionsFunction>(runtime->tlsCopyOptions);
    const auto optionsSetMinimum = tlsNetworkConnectionFunction<OptionsSetVersionFunction>(runtime->optionsSetMinimum);
    const auto optionsSetMaximum = tlsNetworkConnectionFunction<OptionsSetVersionFunction>(runtime->optionsSetMaximum);
    const auto optionsSetName    = tlsNetworkConnectionFunction<OptionsSetNameFunction>(runtime->optionsSetName);
    const auto optionsAddProtocol =
        tlsNetworkConnectionFunction<OptionsAddProtocolFunction>(runtime->optionsAddProtocol);
    const auto optionsSetVerify = tlsNetworkConnectionFunction<OptionsSetVerifyFunction>(runtime->optionsSetVerify);
    const auto securityRelease  = tlsNetworkConnectionFunction<ObjectReleaseFunction>(runtime->securityRelease);
    const auto networkRelease   = tlsNetworkConnectionFunction<ObjectReleaseFunction>(runtime->networkRelease);

    dispatchQueue = tlsNetworkConnectionFunction<QueueCreateFunction>(runtime->dispatchQueueCreate)(
        "sc.tls.network-connection", nullptr);
    SC_TRY((dispatchQueue != nullptr)
               ? Result(true)
               : Result::Error(TlsResultCategory, TlsNetworkError::NetworkConnectionDispatchQueueCreationFailed));
    if (not options.caCertificates.empty())
    {
        const Result anchorsResult = createCustomAnchors(options.caCertificates);
        if (not anchorsResult)
        {
            tlsNetworkConnectionFunction<ObjectReleaseFunction>(runtime->dispatchRelease)(dispatchQueue);
            dispatchQueue = nullptr;
            return anchorsResult;
        }
    }

    const char*      serverNamePointer = serverName;
    TlsNetworkObject verificationQueue = dispatchQueue;
    TlsNetworkObject anchors           = customAnchors;
    const TlsVersion maximumVersion =
        options.maximumVersion == TlsVersion::Unknown ? TlsVersion::TLS13 : options.maximumVersion;
    TlsNetworkObject parameters = parametersCreate(
        ^(TlsNetworkObject tlsOptions) {
          TlsNetworkObject securityOptions = tlsCopyOptions(tlsOptions);
          optionsSetMinimum(securityOptions, tlsNetworkVersion(options.minimumVersion));
          optionsSetMaximum(securityOptions, tlsNetworkVersion(maximumVersion));
          optionsSetName(securityOptions, serverNamePointer);
          if (anchors != nullptr)
          {
              optionsSetVerify(
                  securityOptions,
                  ^(TlsNetworkObject, TlsNetworkObject trust, TlsNetworkVerifyCompleteBlock complete) {
                    using TrustCopyFunction           = TlsNetworkObject (*)(TlsNetworkObject);
                    using TrustSetAnchorsFunction     = int32_t (*)(TlsNetworkObject, TlsNetworkObject);
                    using TrustSetAnchorsOnlyFunction = int32_t (*)(TlsNetworkObject, uint8_t);
                    using TrustEvaluateFunction       = bool (*)(TlsNetworkObject, TlsNetworkObject*);

                    TlsNetworkObject trustReference =
                        tlsNetworkConnectionFunction<TrustCopyFunction>(runtime->trustCopy)(trust);
                    TlsNetworkObject trustError = nullptr;
                    const bool       trusted    = trustReference != nullptr and
                                         tlsNetworkConnectionFunction<TrustSetAnchorsFunction>(
                                             runtime->trustSetAnchors)(trustReference, anchors) == 0 and
                                         tlsNetworkConnectionFunction<TrustSetAnchorsOnlyFunction>(
                                             runtime->trustSetAnchorsOnly)(trustReference, true) == 0 and
                                         tlsNetworkConnectionFunction<TrustEvaluateFunction>(runtime->trustEvaluate)(
                                             trustReference, &trustError);
                    if (trustError != nullptr)
                    {
                        tlsNetworkConnectionFunction<ObjectReleaseFunction>(runtime->cfRelease)(trustError);
                    }
                    if (trustReference != nullptr)
                    {
                        tlsNetworkConnectionFunction<ObjectReleaseFunction>(runtime->cfRelease)(trustReference);
                    }
                    complete(trusted);
                  },
                  verificationQueue);
          }
          for (const StringSpan protocol : options.alpnProtocols)
          {
              char protocolName[256] = {};
              if (protocol.getEncoding() != StringEncoding::Utf16 and protocol.sizeInBytes() > 0 and
                  protocol.sizeInBytes() < sizeof(protocolName))
              {
                  memcpy(protocolName, protocol.bytesWithoutTerminator(), protocol.sizeInBytes());
                  optionsAddProtocol(securityOptions, protocolName);
              }
          }
          securityRelease(securityOptions);
        },
        tlsNetworkConnectionBlock<TlsNetworkConfigureBlock>(runtime->defaultConfiguration));
    if (parameters == nullptr)
    {
        if (customAnchors != nullptr)
        {
            tlsNetworkConnectionFunction<ObjectReleaseFunction>(runtime->cfRelease)(customAnchors);
            customAnchors = nullptr;
        }
        tlsNetworkConnectionFunction<ObjectReleaseFunction>(runtime->dispatchRelease)(dispatchQueue);
        dispatchQueue = nullptr;
        return Result::Error(TlsResultCategory, TlsNetworkError::NetworkConnectionParameterCreationFailed);
    }

    TlsNetworkObject nativeEndpoint =
        tlsNetworkConnectionFunction<EndpointCreateFunction>(runtime->endpointCreate)(endpoint, service);
    if (nativeEndpoint != nullptr)
    {
        nativeConnection = tlsNetworkConnectionFunction<ConnectionCreateFunction>(runtime->connectionCreate)(
            nativeEndpoint, parameters);
        networkRelease(nativeEndpoint);
    }
    networkRelease(parameters);
    if (nativeConnection == nullptr)
    {
        if (customAnchors != nullptr)
        {
            tlsNetworkConnectionFunction<ObjectReleaseFunction>(runtime->cfRelease)(customAnchors);
            customAnchors = nullptr;
        }
        tlsNetworkConnectionFunction<ObjectReleaseFunction>(runtime->dispatchRelease)(dispatchQueue);
        dispatchQueue = nullptr;
        return Result::Error(TlsResultCategory, TlsNetworkError::NetworkConnectionNativeConnectionCreationFailed);
    }

    const Result startResult = startNativeConnection();
    if (not startResult)
    {
        networkRelease(nativeConnection);
        if (customAnchors != nullptr)
        {
            tlsNetworkConnectionFunction<ObjectReleaseFunction>(runtime->cfRelease)(customAnchors);
            customAnchors = nullptr;
        }
        tlsNetworkConnectionFunction<ObjectReleaseFunction>(runtime->dispatchRelease)(dispatchQueue);
        nativeConnection = nullptr;
        dispatchQueue    = nullptr;
    }
    return startResult;
#else
    (void)endpointHost;
    (void)port;
    (void)options;
    return Result::Error(TlsResultCategory, TlsNetworkError::NetworkConnectionNetworkFrameworkRequiresAppleClangBlocks);
#endif
}

Result TlsNetworkConnection::startAccepted(void* retainedNativeConnection)
{
    SC_TRY((runtime != nullptr and runtime->isInitialized())
               ? Result(true)
               : Result::Error(TlsResultCategory, TlsNetworkError::NetworkConnectionNotInitialized));
    SC_TRY((state == State::Idle)
               ? Result(true)
               : Result::Error(TlsResultCategory, TlsNetworkError::NetworkConnectionConnectionSlotNotIdle));
    SC_TRY((retainedNativeConnection != nullptr)
               ? Result(true)
               : Result::Error(TlsResultCategory, TlsNetworkError::NetworkConnectionAcceptedConnectionNull));
#if SC_PLATFORM_APPLE && defined(__BLOCKS__)
    using QueueCreateFunction = TlsNetworkObject (*)(const char*, TlsNetworkObject);
    dispatchQueue             = tlsNetworkConnectionFunction<QueueCreateFunction>(runtime->dispatchQueueCreate)(
        "sc.tls.network-connection", nullptr);
    SC_TRY((dispatchQueue != nullptr)
               ? Result(true)
               : Result::Error(TlsResultCategory, TlsNetworkError::NetworkConnectionDispatchQueueCreationFailed));
    nativeConnection         = retainedNativeConnection;
    const Result startResult = startNativeConnection();
    if (not startResult)
    {
        nativeConnection = nullptr;
        tlsNetworkConnectionFunction<void (*)(TlsNetworkObject)>(runtime->dispatchRelease)(dispatchQueue);
        dispatchQueue = nullptr;
    }
    return startResult;
#else
    (void)retainedNativeConnection;
    return Result::Error(TlsResultCategory, TlsNetworkError::NetworkConnectionNetworkFrameworkRequiresAppleClangBlocks);
#endif
}

Result TlsNetworkConnection::startNativeConnection()
{
#if SC_PLATFORM_APPLE && defined(__BLOCKS__)
    using ConnectionSetQueueFunction = void (*)(TlsNetworkObject, TlsNetworkObject);
    using ConnectionSetStateFunction = void (*)(TlsNetworkObject, TlsNetworkConnectionStateBlock);
    using ConnectionStartFunction    = void (*)(TlsNetworkObject);

    wakeUp.callback         = [this](AsyncLoopWakeUp::Result& result) { onWakeUp(result); };
    const Result wakeResult = wakeUp.start(*loop);
    if (not wakeResult)
    {
        return wakeResult;
    }

    TlsNetworkConnection* self = this;
    tlsNetworkConnectionFunction<ConnectionSetQueueFunction>(runtime->connectionSetQueue)(nativeConnection,
                                                                                          dispatchQueue);
    tlsNetworkConnectionFunction<ConnectionSetStateFunction>(runtime->connectionSetState)(
        nativeConnection, ^(int32_t nativeState, TlsNetworkObject error) {
          if (nativeState == 1 or nativeState == 3 or nativeState == 4 or nativeState == 5)
          {
              TlsNetworkEvent event;
              event.type   = TlsNetworkEventType::ConnectionState;
              event.object = self->nativeConnection;
              event.state  = nativeState;
              // Network.framework can report rejected trust as waiting, not failed.
              // Only TLS-domain errors are terminal here; connectivity can recover.
              constexpr int32_t tlsDomain = 3; // nw_error_domain_tls
              if (nativeState == 1 and error != nullptr and
                  tlsNetworkConnectionFunction<int32_t (*)(TlsNetworkObject)>(self->runtime->errorDomain)(error) ==
                      tlsDomain)
              {
                  event.state = 4;
              }
              if (nativeState == 3)
              {
                  self->copyMetadata(event);
              }
              event.errorCode =
                  error == nullptr
                      ? 0
                      : tlsNetworkConnectionFunction<int32_t (*)(TlsNetworkObject)>(self->runtime->errorCode)(error);
              self->enqueue(event);
          }
        });
    state = State::Starting;
    tlsNetworkConnectionFunction<ConnectionStartFunction>(runtime->connectionStart)(nativeConnection);
    return Result(true);
#else
    return Result::Error(TlsResultCategory, TlsNetworkError::NetworkConnectionNetworkFrameworkRequiresAppleClangBlocks);
#endif
}

void TlsNetworkConnection::copyMetadata(TlsNetworkEvent& event) const
{
#if SC_PLATFORM_APPLE && defined(__BLOCKS__)
    using ObjectFunction       = TlsNetworkObject (*)();
    using CopyMetadataFunction = TlsNetworkObject (*)(TlsNetworkObject, TlsNetworkObject);
    using VersionFunction      = uint16_t (*)(TlsNetworkObject);
    using ProtocolFunction     = const char* (*)(TlsNetworkObject);
    using ReleaseFunction      = void (*)(TlsNetworkObject);

    TlsNetworkObject definition = tlsNetworkConnectionFunction<ObjectFunction>(runtime->protocolDefinition)();
    TlsNetworkObject metadata =
        tlsNetworkConnectionFunction<CopyMetadataFunction>(runtime->copyMetadata)(nativeConnection, definition);
    if (metadata != nullptr)
    {
        TlsNetworkObject securityMetadata = tlsNetworkConnectionFunction<TlsNetworkObject (*)(TlsNetworkObject)>(
            runtime->copySecurityMetadata)(metadata);
        if (securityMetadata != nullptr)
        {
            event.tlsVersion =
                tlsNetworkConnectionFunction<VersionFunction>(runtime->metadataVersion)(securityMetadata);
            // Snapshot ALPN while security metadata is live. Only the event's bytes
            // cross the queue; Security requires free() for the copied string.
            const char* protocol =
                tlsNetworkConnectionFunction<ProtocolFunction>(runtime->copyMetadataProtocol)(securityMetadata);
            size_t length = 0;
            while (protocol != nullptr and length < sizeof(event.applicationProtocol) - 1 and protocol[length] != '\0')
            {
                event.applicationProtocol[length] = protocol[length];
                length += 1;
            }
            event.applicationProtocol[length] = '\0';
            ::free(const_cast<char*>(protocol));
            tlsNetworkConnectionFunction<ReleaseFunction>(runtime->securityRelease)(securityMetadata);
        }
        tlsNetworkConnectionFunction<ReleaseFunction>(runtime->networkRelease)(metadata);
    }
    if (definition != nullptr)
    {
        tlsNetworkConnectionFunction<ReleaseFunction>(runtime->networkRelease)(definition);
    }
#else
    (void)event;
#endif
}

Result TlsNetworkConnection::cancel()
{
    SC_TRY((runtime != nullptr) ? Result(true)
                                : Result::Error(TlsResultCategory, TlsNetworkError::NetworkConnectionNotInitialized));
    if (state == State::Idle or state == State::Terminal or state == State::Cancelling)
    {
        return Result(true);
    }
    state           = State::Cancelling;
    readableDestroy = true;
    writableDestroy = true;
    readableStream.destroy();
    if (not writeInFlight)
    {
        writableStream.destroy();
    }
#if SC_PLATFORM_APPLE && defined(__BLOCKS__)
    tlsNetworkConnectionFunction<void (*)(TlsNetworkObject)>(runtime->connectionCancel)(nativeConnection);
#endif
    return Result(true);
}

bool TlsNetworkConnection::canClose() const
{
    return runtime != nullptr and (state == State::Idle or barrierComplete) and not readInFlight and
           not writeInFlight and not finalInFlight and ring.isEmpty() and wakeUp.isFree();
}

Result TlsNetworkConnection::close()
{
    SC_TRY((runtime != nullptr) ? Result(true)
                                : Result::Error(TlsResultCategory, TlsNetworkError::NetworkConnectionNotInitialized));
    SC_TRY((canClose())
               ? Result(true)
               : Result::Error(TlsResultCategory, TlsNetworkError::NetworkConnectionCancellationBarrierIncomplete));
#if SC_PLATFORM_APPLE && defined(__BLOCKS__)
    using ReleaseFunction = void (*)(TlsNetworkObject);
    if (nativeConnection != nullptr)
    {
        tlsNetworkConnectionFunction<ReleaseFunction>(runtime->networkRelease)(nativeConnection);
    }
    if (dispatchQueue != nullptr)
    {
        tlsNetworkConnectionFunction<ReleaseFunction>(runtime->dispatchRelease)(dispatchQueue);
    }
    if (customAnchors != nullptr)
    {
        tlsNetworkConnectionFunction<ReleaseFunction>(runtime->cfRelease)(customAnchors);
    }
#endif
    nativeConnection = nullptr;
    dispatchQueue    = nullptr;
    customAnchors    = nullptr;
    return resetAfterClose();
}

Result TlsNetworkConnection::shutdown()
{
    if (transportOwner)
        return Result::Error(TlsResultCategory, TlsError::NetworkStorageInUse);
    SC_TRY((runtime != nullptr) ? Result(true)
                                : Result::Error(TlsResultCategory, TlsNetworkError::NetworkConnectionNotInitialized));
    SC_TRY(
        (state == State::Idle and nativeConnection == nullptr and wakeUp.isFree())
            ? Result(true)
            : Result::Error(TlsResultCategory, TlsNetworkError::NetworkConnectionCloseActiveConnectionBeforeShutdown));
    runtime->activeConnections -= 1;
    ring    = {};
    runtime = nullptr;
    loop    = nullptr;
    buffers = nullptr;
    return Result(true);
}

Result TlsNetworkConnection::resetAfterClose()
{
    SC_TRY(ring.reset());
    SC_TRY(readableStream.init(*buffers));
    SC_TRY(writableStream.init(*buffers));

    readBufferID  = {};
    readBuffer    = {};
    writeBufferID = {};
    finalBufferID = {};
    writeCallback = {};

    info                   = {};
    info.backend           = TlsBackendKind::NetworkFramework;
    info.backendName       = "Network.framework";
    applicationProtocol[0] = '\0';

    state = State::Idle;

    readInFlight    = false;
    writeInFlight   = false;
    finalInFlight   = false;
    finalRequested  = false;
    finalComplete   = false;
    nativeTerminal  = false;
    readableDestroy = false;
    writableDestroy = false;
    errorReported   = false;
    barrierComplete = false;

    onReady  = {};
    onError  = {};
    onClosed = {};
    return Result(true);
}

Result TlsNetworkConnection::startRead()
{
    SC_TRY((state == State::Ready)
               ? Result(true)
               : Result::Error(TlsResultCategory, TlsNetworkError::NetworkConnectionCannotReadBeforeConnectionReady));
    SC_TRY((not readInFlight)
               ? Result(true)
               : Result::Error(TlsResultCategory, TlsNetworkError::NetworkConnectionReadAlreadyInFlight));
    if (not readableStream.getBufferOrPause(1, readBufferID, readBuffer))
    {
        return Result(true);
    }
    SC_TRY((readBuffer.sizeInBytes() <= 0xffffffffu)
               ? Result(true)
               : Result::Error(TlsResultCategory, TlsNetworkError::NetworkConnectionReadBufferTooLarge));
    readInFlight = true;
#if SC_PLATFORM_APPLE && defined(__BLOCKS__)
    TlsNetworkConnection* self = this;
    tlsNetworkConnectionFunction<void (*)(TlsNetworkObject, uint32_t, uint32_t, TlsNetworkReceiveBlock)>(
        runtime->connectionReceive)(
        nativeConnection, 1, static_cast<uint32_t>(readBuffer.sizeInBytes()),
        ^(TlsNetworkObject content, TlsNetworkObject context, bool complete, TlsNetworkObject error) {
          TlsNetworkEvent event;
          event.type     = TlsNetworkEventType::ReceivedData;
          event.payload  = content;
          event.complete = complete;
          event.final    = context != nullptr and tlsNetworkConnectionFunction<bool (*)(TlsNetworkObject)>(
                                                   self->runtime->contentContextIsFinal)(context);
          event.errorCode =
              error == nullptr
                  ? 0
                  : tlsNetworkConnectionFunction<int32_t (*)(TlsNetworkObject)>(self->runtime->errorCode)(error);
          if (content != nullptr)
          {
              tlsNetworkConnectionFunction<void (*)(TlsNetworkObject)>(self->runtime->dispatchRetain)(content);
          }
          self->enqueue(event);
        });
#endif
    return Result(true);
}

Result TlsNetworkConnection::startWrite(AsyncBufferView::ID bufferID, Function<void(AsyncBufferView::ID)>&& callback)
{
    if (state == State::Cancelling or state == State::Terminal)
    {
        writableStream.finishedWriting(
            bufferID, move(callback),
            Result::Error(TlsResultCategory, TlsNetworkError::NetworkConnectionConnectionClosing));
        return Result(true);
    }
    SC_TRY((state == State::Ready)
               ? Result(true)
               : Result::Error(TlsResultCategory, TlsNetworkError::NetworkConnectionCannotWriteBeforeConnectionReady));
    SC_TRY((not writeInFlight)
               ? Result(true)
               : Result::Error(TlsResultCategory, TlsNetworkError::NetworkConnectionWriteAlreadyInFlight));
    Span<const char> data;
    SC_TRY(buffers->getReadableData(bufferID, data));
#if SC_PLATFORM_APPLE && defined(__BLOCKS__)
    using DataCreateFunction = TlsNetworkObject (*)(const void*, size_t, TlsNetworkObject, TlsNetworkDispatchBlock);
    TlsNetworkObject dispatchData = tlsNetworkConnectionFunction<DataCreateFunction>(runtime->dispatchDataCreate)(
        data.data(), data.sizeInBytes(), dispatchQueue, ^{});
    SC_TRY((dispatchData != nullptr)
               ? Result(true)
               : Result::Error(TlsResultCategory, TlsNetworkError::NetworkConnectionDispatchDataCreationFailed));
    buffers->refBuffer(bufferID);
    writeBufferID              = bufferID;
    writeCallback              = move(callback);
    writeInFlight              = true;
    const bool final           = finalRequested and bufferID == finalBufferID;
    finalInFlight              = final;
    TlsNetworkConnection* self = this;
    tlsNetworkConnectionFunction<void (*)(TlsNetworkObject, TlsNetworkObject, TlsNetworkObject, bool,
                                          TlsNetworkSendBlock)>(runtime->connectionSend)(
        nativeConnection, dispatchData, const_cast<void*>(runtime->defaultStreamContext), final,
        ^(TlsNetworkObject error) {
          TlsNetworkEvent event;
          event.type  = TlsNetworkEventType::SendComplete;
          event.final = final;
          event.errorCode =
              error == nullptr
                  ? 0
                  : tlsNetworkConnectionFunction<int32_t (*)(TlsNetworkObject)>(self->runtime->errorCode)(error);
          self->enqueue(event);
        });
    tlsNetworkConnectionFunction<void (*)(TlsNetworkObject)>(runtime->dispatchRelease)(dispatchData);
#else
    (void)bufferID;
    (void)callback;
#endif
    return Result(true);
}

Result TlsNetworkConnection::finishWritesAndClose(AsyncBufferView::ID                 bufferID,
                                                  Function<void(AsyncBufferView::ID)> callback)
{
    SC_TRY((state == State::Ready)
               ? Result(true)
               : Result::Error(TlsResultCategory, TlsNetworkError::NetworkConnectionConnectionNotWritable));
    SC_TRY((not finalRequested)
               ? Result(true)
               : Result::Error(TlsResultCategory, TlsNetworkError::NetworkConnectionWritesAlreadyFinished));
    finalRequested      = true;
    finalBufferID       = bufferID;
    const Result queued = writableStream.write(bufferID, move(callback));
    if (not queued)
    {
        finalRequested = false;
        finalBufferID  = {};
        return queued;
    }
    writableStream.end();
    return Result(true);
}

bool TlsNetworkConnection::endWritable() { return not finalRequested or finalComplete; }

Result TlsNetworkConnection::beginStreamDestroy(bool readable)
{
    if (readable)
    {
        readableDestroy = true;
    }
    else
    {
        writableDestroy = true;
    }
    if (state != State::Idle and state != State::Terminal and state != State::Cancelling)
    {
        return cancel();
    }
    maybeFinishBarrier();
    return Result(true);
}

Result TlsNetworkConnection::restartWritable()
{
    SC_TRY((state == State::Ready)
               ? Result(true)
               : Result::Error(TlsResultCategory, TlsNetworkError::NetworkConnectionConnectionNotWritable));
    SC_TRY((not finalRequested)
               ? Result(true)
               : Result::Error(TlsResultCategory, TlsNetworkError::NetworkConnectionWritesHaveBeenFinalized));
    return writableStream.init(*buffers);
}

void TlsNetworkConnection::enqueue(const TlsNetworkEvent& event)
{
#if SC_PLATFORM_APPLE && defined(__BLOCKS__)
    if (not ring.push(event))
    {
        releaseEventPayload(event);
    }
    if (wakeUp.wakeUp(*loop) == false)
    {
        tlsNetworkConnectionFunction<void (*)(TlsNetworkObject)>(runtime->connectionForceCancel)(nativeConnection);
    }
#else
    (void)event;
#endif
}

void TlsNetworkConnection::onWakeUp(AsyncLoopWakeUp::Result& result)
{
    const bool      overflowed = ring.hasOverflowed();
    TlsNetworkEvent event;
    while (ring.pop(event))
    {
        processEvent(event);
    }
    if (overflowed)
    {
        reportError(TlsNetworkError::NetworkConnectionCallbackEventRingOverflowed);
        (void)cancel();
    }
    maybeFinishBarrier();
    result.reactivateRequest(not barrierComplete);
}

void TlsNetworkConnection::processEvent(const TlsNetworkEvent& event)
{
    if (event.type == TlsNetworkEventType::ConnectionState)
    {
        if (event.state == 3)
        {
            if (state == State::Cancelling or state == State::Terminal)
                return;
            info.negotiatedVersion  = event.tlsVersion == 0x0303   ? TlsVersion::TLS12
                                      : event.tlsVersion == 0x0304 ? TlsVersion::TLS13
                                                                   : TlsVersion::Unknown;
            info.negotiatedProtocol = info.negotiatedVersion == TlsVersion::TLS12   ? StringSpan("TLSv1.2")
                                      : info.negotiatedVersion == TlsVersion::TLS13 ? StringSpan("TLSv1.3")
                                                                                    : StringSpan();
            size_t protocolLength   = 0;
            while (event.applicationProtocol[protocolLength] != '\0' and
                   protocolLength < sizeof(applicationProtocol) - 1)
            {
                applicationProtocol[protocolLength] = event.applicationProtocol[protocolLength];
                protocolLength += 1;
            }
            applicationProtocol[protocolLength] = '\0';
            info.applicationProtocol = StringSpan({applicationProtocol, protocolLength}, true, StringEncoding::Ascii);
            state                    = State::Ready;
            if (onReady.isValid())
            {
                onReady();
            }
        }
        else if (event.state == 4)
        {
            if (state != State::Cancelling and state != State::Terminal and not errorReported)
            {
                reportError(TlsNetworkError::NetworkConnectionNativeConnectionFailed);
            }
            // Failure does not satisfy Network.framework's cancellation cleanup barrier.
            (void)cancel();
        }
        else if (event.state == 5)
        {
            state           = State::Terminal;
            readableDestroy = true;
            writableDestroy = true;
            readableStream.destroy();
            if (not writeInFlight)
            {
                writableStream.destroy();
            }
            nativeTerminal = true;
        }
    }
    else if (event.type == TlsNetworkEventType::ReceivedData)
    {
        processReceived(event);
    }
    else if (event.type == TlsNetworkEventType::SendComplete)
    {
        const AsyncBufferView::ID completedBufferID = writeBufferID;
        writeInFlight                               = false;
        if (event.final)
        {
            finalInFlight = false;
            finalComplete = event.errorCode == 0;
        }
        // finishedWriting can start the next send before calling this completion.
        Function<void(AsyncBufferView::ID)> callback = move(writeCallback);
        if (writableDestroy)
        {
            if (callback.isValid())
            {
                callback(completedBufferID);
            }
        }
        else
        {
            writableStream.finishedWriting(
                completedBufferID, move(callback),
                event.errorCode == 0 ? Result(true)
                                     : Result::Error(TlsResultCategory, TlsNetworkError::NetworkConnectionSendFailed));
        }
        buffers->unrefBuffer(completedBufferID);
        if (state == State::Cancelling or state == State::Terminal)
        {
            writableStream.destroy();
        }
        if (event.final and event.errorCode != 0)
        {
            reportError(TlsNetworkError::NetworkConnectionFinalSendFailed);
            (void)cancel();
        }
        else if (event.final)
        {
            (void)cancel();
        }
    }
}

void TlsNetworkConnection::processReceived(const TlsNetworkEvent& event)
{
    readInFlight       = false;
    const bool peerEOF = event.complete and event.final;
    if (readableDestroy or event.errorCode != 0)
    {
        buffers->unrefBuffer(readBufferID);
        if (event.errorCode != 0 and not readableDestroy)
        {
            reportError(TlsNetworkError::NetworkConnectionReceiveFailed);
            (void)cancel();
        }
    }
    else if (event.payload != nullptr)
    {
#if SC_PLATFORM_APPLE && defined(__BLOCKS__)
        struct CopyState
        {
            Span<char> destination;
            size_t     size     = 0;
            bool       overflow = false;
        } copyState{readBuffer};
        CopyState* statePointer = &copyState;
        const bool applied      = tlsNetworkConnectionFunction<bool (*)(TlsNetworkObject, TlsNetworkDispatchDataBlock)>(
            runtime->dispatchDataApply)(event.payload, ^bool(TlsNetworkObject, size_t, const void* bytes, size_t size) {
          if (statePointer->size + size > statePointer->destination.sizeInBytes())
          {
              statePointer->overflow = true;
              return false;
          }
          memcpy(statePointer->destination.data() + statePointer->size, bytes, size);
          statePointer->size += size;
          return true;
        });
        if (not applied or copyState.overflow)
        {
            buffers->unrefBuffer(readBufferID);
            reportError(TlsNetworkError::NetworkConnectionReceivedDataExceedsCallerBuffer);
            (void)cancel();
        }
        else
        {
            const bool readMore = readableStream.push(readBufferID, copyState.size);
            buffers->unrefBuffer(readBufferID);
            readBufferID = {};
            readBuffer   = {};
            if (readMore and not peerEOF and not readableDestroy and state == State::Ready)
            {
                readableStream.reactivate(true);
            }
            if (peerEOF)
            {
                readableStream.pushEnd();
            }
        }
#endif
    }
    else
    {
        buffers->unrefBuffer(readBufferID);
        if (peerEOF)
        {
            readableStream.pushEnd();
        }
        else
        {
            reportError(TlsNetworkError::NetworkConnectionEmptyReceiveCompletion);
            (void)cancel();
        }
    }
    releaseEventPayload(event);
}

void TlsNetworkConnection::maybeFinishBarrier()
{
    if (state == State::Idle)
    {
        if (readableDestroy and not readableStream.hasBeenDestroyed())
        {
            (void)readableStream.finishedDestroyingReadable();
        }
        if (writableDestroy and not writableStream.hasBeenDestroyed())
        {
            writableStream.finishedDestroyingWritable();
        }
        return;
    }
    if (barrierComplete or not nativeTerminal or readInFlight or writeInFlight or finalInFlight or not ring.isEmpty())
    {
        return;
    }
    if (readableDestroy and not readableStream.hasBeenDestroyed())
    {
        (void)readableStream.finishedDestroyingReadable();
    }
    if (writableDestroy and not writableStream.hasBeenDestroyed())
    {
        writableStream.finishedDestroyingWritable();
    }
    if (not readableStream.hasBeenDestroyed() or not writableStream.hasBeenDestroyed())
    {
        return;
    }
    // The consumer may have seen the final event before its producer returned from wakeUp.
    if (dispatchQueue)
        tlsNetworkConnectionFunction<void (*)(TlsNetworkObject, TlsNetworkDispatchBlock)>(runtime->dispatchSync)(
            dispatchQueue, ^{});
    barrierComplete = true;
    if (onClosed.isValid())
    {
        onClosed();
    }
}

void TlsNetworkConnection::reportError(TlsNetworkError error)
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

void TlsNetworkConnection::releaseEventPayload(const TlsNetworkEvent& event)
{
#if SC_PLATFORM_APPLE && defined(__BLOCKS__)
    if (event.type == TlsNetworkEventType::ReceivedData and event.payload != nullptr)
    {
        tlsNetworkConnectionFunction<void (*)(TlsNetworkObject)>(runtime->dispatchRelease)(event.payload);
    }
#else
    (void)event;
#endif
}

Result TlsNetworkReadableStream::asyncRead() { return connection->startRead(); }

Result TlsNetworkReadableStream::asyncDestroyReadable() { return connection->beginStreamDestroy(true); }

Result TlsNetworkWritableStream::asyncWrite(AsyncBufferView::ID bufferID, Function<void(AsyncBufferView::ID)> callback)
{
    return connection->startWrite(bufferID, move(callback));
}

bool TlsNetworkWritableStream::canEndWritable() { return connection->endWritable(); }

Result TlsNetworkWritableStream::asyncDestroyWritable() { return connection->beginStreamDestroy(false); }
} // namespace SC
