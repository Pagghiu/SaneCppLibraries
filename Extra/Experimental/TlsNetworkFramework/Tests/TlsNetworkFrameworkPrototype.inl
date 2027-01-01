// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT

#if SC_PLATFORM_APPLE && defined(__BLOCKS__)

#include <dlfcn.h>
#include <unistd.h>

namespace
{
using namespace SC;

using NetworkObject = void*;

using NetworkConfigureBlock       = void (^)(NetworkObject);
using NetworkListenerStateBlock   = void (^)(int32_t, NetworkObject);
using NetworkNewConnectionBlock   = void (^)(NetworkObject);
using NetworkConnectionStateBlock = void (^)(int32_t, NetworkObject);
using NetworkReceiveBlock         = void (^)(NetworkObject, NetworkObject, bool, NetworkObject);
using NetworkSendBlock            = void (^)(NetworkObject);
using NetworkVerifyCompleteBlock  = void (^)(bool);
using NetworkVerifyBlock          = void (^)(NetworkObject, NetworkObject, NetworkVerifyCompleteBlock);
using NetworkDispatchBlock        = void (^)();
using NetworkDispatchDataBlock    = bool (^)(NetworkObject, size_t, const void*, size_t);

template <typename FunctionType>
static FunctionType networkPrototypeFunction(void* library, const char* name)
{
    void*        symbol   = library == nullptr ? nullptr : ::dlsym(library, name);
    FunctionType function = nullptr;
    static_assert(sizeof(function) == sizeof(symbol), "Network.framework function pointer size");
    memcpy(&function, &symbol, sizeof(function));
    return function;
}

struct NetworkPrototypeSymbols
{
    using ParametersCreateFunction   = NetworkObject (*)(NetworkConfigureBlock, NetworkConfigureBlock);
    using TlsCopyOptionsFunction     = NetworkObject (*)(NetworkObject);
    using OptionsSetVersionFunction  = void (*)(NetworkObject, uint16_t);
    using OptionsSetNameFunction     = void (*)(NetworkObject, const char*);
    using OptionsAddProtocolFunction = void (*)(NetworkObject, const char*);
    using OptionsSetIdentityFunction = void (*)(NetworkObject, NetworkObject);
    using OptionsSetVerifyFunction   = void (*)(NetworkObject, NetworkVerifyBlock, NetworkObject);

    using EndpointCreateFunction        = NetworkObject (*)(const char*, const char*);
    using ConnectionCreateFunction      = NetworkObject (*)(NetworkObject, NetworkObject);
    using ConnectionSetQueueFunction    = void (*)(NetworkObject, NetworkObject);
    using ConnectionSetStateFunction    = void (*)(NetworkObject, NetworkConnectionStateBlock);
    using ConnectionStartFunction       = void (*)(NetworkObject);
    using ConnectionCancelFunction      = void (*)(NetworkObject);
    using ConnectionReceiveFunction     = void (*)(NetworkObject, uint32_t, uint32_t, NetworkReceiveBlock);
    using ConnectionSendFunction        = void (*)(NetworkObject, NetworkObject, NetworkObject, bool, NetworkSendBlock);
    using ContentContextIsFinalFunction = bool (*)(NetworkObject);

    using ListenerCreateFunction    = NetworkObject (*)(const char*, NetworkObject);
    using ListenerSetQueueFunction  = void (*)(NetworkObject, NetworkObject);
    using ListenerSetStateFunction  = void (*)(NetworkObject, NetworkListenerStateBlock);
    using ListenerSetAcceptFunction = void (*)(NetworkObject, NetworkNewConnectionBlock);
    using ListenerGetPortFunction   = uint16_t (*)(NetworkObject);
    using ListenerStartFunction     = void (*)(NetworkObject);
    using ListenerCancelFunction    = void (*)(NetworkObject);

    using ProtocolDefinitionFunction   = NetworkObject (*)();
    using CopyMetadataFunction         = NetworkObject (*)(NetworkObject, NetworkObject);
    using CopySecurityMetadataFunction = NetworkObject (*)(NetworkObject);
    using MetadataVersionFunction      = uint16_t (*)(NetworkObject);
    using MetadataProtocolFunction     = const char* (*)(NetworkObject);
    using ErrorCodeFunction            = int32_t (*)(NetworkObject);
    using ObjectRetainFunction         = NetworkObject (*)(NetworkObject);
    using ObjectReleaseFunction        = void (*)(NetworkObject);

    using DispatchQueueCreateFunction = NetworkObject (*)(const char*, NetworkObject);
    using DispatchDataCreateFunction  = NetworkObject (*)(const void*, size_t, NetworkObject, NetworkDispatchBlock);
    using DispatchDataApplyFunction   = bool (*)(NetworkObject, NetworkDispatchDataBlock);
    using DispatchReleaseFunction     = void (*)(NetworkObject);

    using CFDataCreateFunction         = NetworkObject (*)(NetworkObject, const uint8_t*, long);
    using CFDateCreateFunction         = NetworkObject (*)(NetworkObject, double);
    using CFStringCreateFunction       = NetworkObject (*)(NetworkObject, const uint8_t*, long, uint32_t, uint8_t);
    using CFDictionaryCreateFunction   = NetworkObject (*)(NetworkObject, const void**, const void**, long, const void*,
                                                         const void*);
    using CFArrayGetCountFunction      = long (*)(NetworkObject);
    using CFArrayGetValueFunction      = const void* (*)(NetworkObject, long);
    using CFDictionaryGetValueFunction = const void* (*)(NetworkObject, const void*);
    using CFRetainFunction             = NetworkObject (*)(NetworkObject);
    using CFReleaseFunction            = void (*)(NetworkObject);
    using CFErrorGetCodeFunction       = long (*)(NetworkObject);
    using PKCS12ImportFunction         = int32_t (*)(NetworkObject, NetworkObject, NetworkObject*);
    using SecurityAccessCreateFunction = int32_t (*)(NetworkObject, NetworkObject, NetworkObject*);
    using SecurityKeychainCreateFunction      = int32_t (*)(const char*, uint32_t, const void*, uint8_t, NetworkObject,
                                                       NetworkObject*);
    using SecurityKeychainDeleteFunction      = int32_t (*)(NetworkObject);
    using SecurityIdentityCreateFunction      = NetworkObject (*)(NetworkObject, NetworkObject);
    using SecurityTrustCopyFunction           = NetworkObject (*)(NetworkObject);
    using SecurityTrustSetAnchorsFunction     = int32_t (*)(NetworkObject, NetworkObject);
    using SecurityTrustSetAnchorsOnlyFunction = int32_t (*)(NetworkObject, uint8_t);
    using SecurityTrustSetVerifyDateFunction  = int32_t (*)(NetworkObject, NetworkObject);
    using SecurityTrustEvaluateFunction       = bool (*)(NetworkObject, NetworkObject*);

    void* networkLibrary        = nullptr;
    void* securityLibrary       = nullptr;
    void* coreFoundationLibrary = nullptr;
    void* systemLibrary         = nullptr;

    ParametersCreateFunction parametersCreate = nullptr;
    TlsCopyOptionsFunction   tlsCopyOptions   = nullptr;

    OptionsSetVersionFunction  optionsSetMinimum  = nullptr;
    OptionsSetVersionFunction  optionsSetMaximum  = nullptr;
    OptionsSetNameFunction     optionsSetName     = nullptr;
    OptionsAddProtocolFunction optionsAddProtocol = nullptr;
    OptionsSetIdentityFunction optionsSetIdentity = nullptr;
    OptionsSetVerifyFunction   optionsSetVerify   = nullptr;

    EndpointCreateFunction        endpointCreate        = nullptr;
    ConnectionCreateFunction      connectionCreate      = nullptr;
    ConnectionSetQueueFunction    connectionSetQueue    = nullptr;
    ConnectionSetStateFunction    connectionSetState    = nullptr;
    ConnectionStartFunction       connectionStart       = nullptr;
    ConnectionCancelFunction      connectionCancel      = nullptr;
    ConnectionCancelFunction      connectionForceCancel = nullptr;
    ConnectionReceiveFunction     connectionReceive     = nullptr;
    ConnectionSendFunction        connectionSend        = nullptr;
    ContentContextIsFinalFunction contentContextIsFinal = nullptr;

    ListenerCreateFunction    listenerCreate    = nullptr;
    ListenerSetQueueFunction  listenerSetQueue  = nullptr;
    ListenerSetStateFunction  listenerSetState  = nullptr;
    ListenerSetAcceptFunction listenerSetAccept = nullptr;
    ListenerGetPortFunction   listenerGetPort   = nullptr;
    ListenerStartFunction     listenerStart     = nullptr;
    ListenerCancelFunction    listenerCancel    = nullptr;

    ProtocolDefinitionFunction   protocolDefinition   = nullptr;
    CopyMetadataFunction         copyMetadata         = nullptr;
    CopySecurityMetadataFunction copySecurityMetadata = nullptr;
    MetadataVersionFunction      metadataVersion      = nullptr;
    MetadataProtocolFunction     metadataProtocol     = nullptr;
    ErrorCodeFunction            errorCode            = nullptr;
    ObjectRetainFunction         networkRetain        = nullptr;
    ObjectReleaseFunction        networkRelease       = nullptr;
    ObjectReleaseFunction        securityRelease      = nullptr;

    DispatchQueueCreateFunction dispatchQueueCreate = nullptr;
    DispatchDataCreateFunction  dispatchDataCreate  = nullptr;
    DispatchDataApplyFunction   dispatchDataApply   = nullptr;
    DispatchReleaseFunction     dispatchRelease     = nullptr;

    CFDataCreateFunction                cfDataCreate         = nullptr;
    CFDateCreateFunction                cfDateCreate         = nullptr;
    CFStringCreateFunction              cfStringCreate       = nullptr;
    CFDictionaryCreateFunction          cfDictionaryCreate   = nullptr;
    CFArrayGetCountFunction             cfArrayGetCount      = nullptr;
    CFArrayGetValueFunction             cfArrayGetValue      = nullptr;
    CFDictionaryGetValueFunction        cfDictionaryGetValue = nullptr;
    CFRetainFunction                    cfRetain             = nullptr;
    CFReleaseFunction                   cfRelease            = nullptr;
    CFErrorGetCodeFunction              cfErrorGetCode       = nullptr;
    PKCS12ImportFunction                pkcs12Import         = nullptr;
    SecurityAccessCreateFunction        accessCreate         = nullptr;
    SecurityKeychainCreateFunction      keychainCreate       = nullptr;
    SecurityKeychainDeleteFunction      keychainDelete       = nullptr;
    SecurityIdentityCreateFunction      identityCreate       = nullptr;
    SecurityTrustCopyFunction           trustCopy            = nullptr;
    SecurityTrustSetAnchorsFunction     trustSetAnchors      = nullptr;
    SecurityTrustSetAnchorsOnlyFunction trustSetAnchorsOnly  = nullptr;
    SecurityTrustSetVerifyDateFunction  trustSetVerifyDate   = nullptr;
    SecurityTrustEvaluateFunction       trustEvaluate        = nullptr;

    NetworkConfigureBlock defaultConfiguration = nullptr;
    NetworkObject         defaultStreamContext = nullptr;

    const void* cfDictionaryKeyCallbacks   = nullptr;
    const void* cfDictionaryValueCallbacks = nullptr;
    const void* cfBooleanTrue              = nullptr;

    const void* importPassphraseKey       = nullptr;
    const void* importToMemoryOnlyKey     = nullptr;
    const void* importKeychainKey         = nullptr;
    const void* importAccessKey           = nullptr;
    const void* importIdentityKey         = nullptr;
    const void* importCertificateChainKey = nullptr;

    Result load()
    {
        networkLibrary  = ::dlopen("/System/Library/Frameworks/Network.framework/Network", RTLD_NOW | RTLD_LOCAL);
        securityLibrary = ::dlopen("/System/Library/Frameworks/Security.framework/Security", RTLD_NOW | RTLD_LOCAL);
        coreFoundationLibrary =
            ::dlopen("/System/Library/Frameworks/CoreFoundation.framework/CoreFoundation", RTLD_NOW | RTLD_LOCAL);
        systemLibrary = ::dlopen("/usr/lib/libSystem.B.dylib", RTLD_NOW | RTLD_LOCAL);
        SC_TRY(SC::Result::Explicit(networkLibrary != nullptr and securityLibrary != nullptr and
                                    coreFoundationLibrary != nullptr and systemLibrary != nullptr));

#define SC_NETWORK_LOAD(Member, Library, Symbol)                                                                       \
    Member = networkPrototypeFunction<decltype(Member)>(Library, Symbol);                                              \
    SC_TRY(SC::Result::Explicit(Member != nullptr))

        SC_NETWORK_LOAD(parametersCreate, networkLibrary, "nw_parameters_create_secure_tcp");
        SC_NETWORK_LOAD(tlsCopyOptions, networkLibrary, "nw_tls_copy_sec_protocol_options");
        SC_NETWORK_LOAD(optionsSetMinimum, securityLibrary, "sec_protocol_options_set_min_tls_protocol_version");
        SC_NETWORK_LOAD(optionsSetMaximum, securityLibrary, "sec_protocol_options_set_max_tls_protocol_version");
        SC_NETWORK_LOAD(optionsSetName, securityLibrary, "sec_protocol_options_set_tls_server_name");
        SC_NETWORK_LOAD(optionsAddProtocol, securityLibrary, "sec_protocol_options_add_tls_application_protocol");
        SC_NETWORK_LOAD(optionsSetIdentity, securityLibrary, "sec_protocol_options_set_local_identity");
        SC_NETWORK_LOAD(optionsSetVerify, securityLibrary, "sec_protocol_options_set_verify_block");

        SC_NETWORK_LOAD(endpointCreate, networkLibrary, "nw_endpoint_create_host");
        SC_NETWORK_LOAD(connectionCreate, networkLibrary, "nw_connection_create");
        SC_NETWORK_LOAD(connectionSetQueue, networkLibrary, "nw_connection_set_queue");
        SC_NETWORK_LOAD(connectionSetState, networkLibrary, "nw_connection_set_state_changed_handler");
        SC_NETWORK_LOAD(connectionStart, networkLibrary, "nw_connection_start");
        SC_NETWORK_LOAD(connectionCancel, networkLibrary, "nw_connection_cancel");
        SC_NETWORK_LOAD(connectionForceCancel, networkLibrary, "nw_connection_force_cancel");
        SC_NETWORK_LOAD(connectionReceive, networkLibrary, "nw_connection_receive");
        SC_NETWORK_LOAD(connectionSend, networkLibrary, "nw_connection_send");
        SC_NETWORK_LOAD(contentContextIsFinal, networkLibrary, "nw_content_context_get_is_final");

        SC_NETWORK_LOAD(listenerCreate, networkLibrary, "nw_listener_create_with_port");
        SC_NETWORK_LOAD(listenerSetQueue, networkLibrary, "nw_listener_set_queue");
        SC_NETWORK_LOAD(listenerSetState, networkLibrary, "nw_listener_set_state_changed_handler");
        SC_NETWORK_LOAD(listenerSetAccept, networkLibrary, "nw_listener_set_new_connection_handler");
        SC_NETWORK_LOAD(listenerGetPort, networkLibrary, "nw_listener_get_port");
        SC_NETWORK_LOAD(listenerStart, networkLibrary, "nw_listener_start");
        SC_NETWORK_LOAD(listenerCancel, networkLibrary, "nw_listener_cancel");

        SC_NETWORK_LOAD(protocolDefinition, networkLibrary, "nw_protocol_copy_tls_definition");
        SC_NETWORK_LOAD(copyMetadata, networkLibrary, "nw_connection_copy_protocol_metadata");
        SC_NETWORK_LOAD(copySecurityMetadata, networkLibrary, "nw_tls_copy_sec_protocol_metadata");
        SC_NETWORK_LOAD(metadataVersion, securityLibrary, "sec_protocol_metadata_get_negotiated_tls_protocol_version");
        SC_NETWORK_LOAD(metadataProtocol, securityLibrary, "sec_protocol_metadata_copy_negotiated_protocol");
        SC_NETWORK_LOAD(errorCode, networkLibrary, "nw_error_get_error_code");
        SC_NETWORK_LOAD(networkRetain, networkLibrary, "nw_retain");
        SC_NETWORK_LOAD(networkRelease, networkLibrary, "nw_release");
        SC_NETWORK_LOAD(securityRelease, securityLibrary, "sec_release");

        SC_NETWORK_LOAD(dispatchQueueCreate, systemLibrary, "dispatch_queue_create");
        SC_NETWORK_LOAD(dispatchDataCreate, systemLibrary, "dispatch_data_create");
        SC_NETWORK_LOAD(dispatchDataApply, systemLibrary, "dispatch_data_apply");
        SC_NETWORK_LOAD(dispatchRelease, systemLibrary, "dispatch_release");

        SC_NETWORK_LOAD(cfDataCreate, coreFoundationLibrary, "CFDataCreate");
        SC_NETWORK_LOAD(cfDateCreate, coreFoundationLibrary, "CFDateCreate");
        SC_NETWORK_LOAD(cfStringCreate, coreFoundationLibrary, "CFStringCreateWithBytes");
        SC_NETWORK_LOAD(cfDictionaryCreate, coreFoundationLibrary, "CFDictionaryCreate");
        SC_NETWORK_LOAD(cfArrayGetCount, coreFoundationLibrary, "CFArrayGetCount");
        SC_NETWORK_LOAD(cfArrayGetValue, coreFoundationLibrary, "CFArrayGetValueAtIndex");
        SC_NETWORK_LOAD(cfDictionaryGetValue, coreFoundationLibrary, "CFDictionaryGetValue");
        SC_NETWORK_LOAD(cfRetain, coreFoundationLibrary, "CFRetain");
        SC_NETWORK_LOAD(cfRelease, coreFoundationLibrary, "CFRelease");
        SC_NETWORK_LOAD(cfErrorGetCode, coreFoundationLibrary, "CFErrorGetCode");
        SC_NETWORK_LOAD(pkcs12Import, securityLibrary, "SecPKCS12Import");
        SC_NETWORK_LOAD(accessCreate, securityLibrary, "SecAccessCreate");
        SC_NETWORK_LOAD(keychainCreate, securityLibrary, "SecKeychainCreate");
        SC_NETWORK_LOAD(keychainDelete, securityLibrary, "SecKeychainDelete");
        SC_NETWORK_LOAD(identityCreate, securityLibrary, "sec_identity_create_with_certificates");
        SC_NETWORK_LOAD(trustCopy, securityLibrary, "sec_trust_copy_ref");
        SC_NETWORK_LOAD(trustSetAnchors, securityLibrary, "SecTrustSetAnchorCertificates");
        SC_NETWORK_LOAD(trustSetAnchorsOnly, securityLibrary, "SecTrustSetAnchorCertificatesOnly");
        SC_NETWORK_LOAD(trustSetVerifyDate, securityLibrary, "SecTrustSetVerifyDate");
        SC_NETWORK_LOAD(trustEvaluate, securityLibrary, "SecTrustEvaluateWithError");

#undef SC_NETWORK_LOAD

        auto defaultConfigurationSymbol = static_cast<NetworkConfigureBlock*>(
            ::dlsym(networkLibrary, "_nw_parameters_configure_protocol_default_configuration"));
        auto defaultStreamSymbol =
            static_cast<NetworkObject*>(::dlsym(networkLibrary, "_nw_content_context_default_stream"));
        SC_TRY(SC::Result::Explicit(defaultConfigurationSymbol != nullptr and defaultStreamSymbol != nullptr));
        defaultConfiguration = *defaultConfigurationSymbol;
        defaultStreamContext = *defaultStreamSymbol;

        cfDictionaryKeyCallbacks   = ::dlsym(coreFoundationLibrary, "kCFTypeDictionaryKeyCallBacks");
        cfDictionaryValueCallbacks = ::dlsym(coreFoundationLibrary, "kCFTypeDictionaryValueCallBacks");
        auto cfBooleanTrueSymbol   = static_cast<const void**>(::dlsym(coreFoundationLibrary, "kCFBooleanTrue"));

        auto importPassphraseSymbol = static_cast<const void**>(::dlsym(securityLibrary, "kSecImportExportPassphrase"));
        auto importToMemoryOnlySymbol = static_cast<const void**>(::dlsym(securityLibrary, "kSecImportToMemoryOnly"));
        auto importKeychainSymbol     = static_cast<const void**>(::dlsym(securityLibrary, "kSecImportExportKeychain"));
        auto importAccessSymbol       = static_cast<const void**>(::dlsym(securityLibrary, "kSecImportExportAccess"));
        auto importIdentitySymbol     = static_cast<const void**>(::dlsym(securityLibrary, "kSecImportItemIdentity"));
        auto importCertificateChainSymbol =
            static_cast<const void**>(::dlsym(securityLibrary, "kSecImportItemCertChain"));
        SC_TRY(SC::Result::Explicit(cfDictionaryKeyCallbacks != nullptr and cfDictionaryValueCallbacks != nullptr and
                                    cfBooleanTrueSymbol != nullptr and importPassphraseSymbol != nullptr and
                                    importKeychainSymbol != nullptr and importAccessSymbol != nullptr and
                                    importIdentitySymbol != nullptr and importCertificateChainSymbol != nullptr));
        cfBooleanTrue             = *cfBooleanTrueSymbol;
        importPassphraseKey       = *importPassphraseSymbol;
        importToMemoryOnlyKey     = importToMemoryOnlySymbol == nullptr ? nullptr : *importToMemoryOnlySymbol;
        importKeychainKey         = *importKeychainSymbol;
        importAccessKey           = *importAccessSymbol;
        importIdentityKey         = *importIdentitySymbol;
        importCertificateChainKey = *importCertificateChainSymbol;
        return Result(true);
    }

    void close()
    {
        if (systemLibrary != nullptr)
        {
            (void)::dlclose(systemLibrary);
            systemLibrary = nullptr;
        }
        if (coreFoundationLibrary != nullptr)
        {
            (void)::dlclose(coreFoundationLibrary);
            coreFoundationLibrary = nullptr;
        }
        if (securityLibrary != nullptr)
        {
            (void)::dlclose(securityLibrary);
            securityLibrary = nullptr;
        }
        if (networkLibrary != nullptr)
        {
            (void)::dlclose(networkLibrary);
            networkLibrary = nullptr;
        }
    }
};

enum class NetworkPrototypeEventType : uint8_t
{
    ListenerReady,
    ListenerFailed,
    ListenerCancelled,
    TrustRejected,
    TrustEvaluationFailed,
    ConnectionWaiting,
    ConnectionReady,
    ConnectionFailed,
    ConnectionCancelled,
    Data,
    SendComplete,
};

struct NetworkPrototypeEvent
{
    NetworkPrototypeEventType type         = NetworkPrototypeEventType::ListenerFailed;
    int32_t                   connectionID = 0;
    int32_t                   errorCode    = 0;
    uint16_t                  tlsVersion   = 0;
    uint16_t                  port         = 0;

    size_t dataSize     = 0;
    char   data[512]    = {};
    char   protocol[32] = {};

    bool complete = false;
    bool final    = false;
};

enum class NetworkPrototypeScenario : uint8_t
{
    FullExchange,
    ForcedTimeout,
    ImmediateClose,
    OversizedPayload,
    PeerEOF,
};

struct NetworkPrototypeEventRing
{
    static constexpr int32_t Capacity = 32;

    NetworkPrototypeEvent events[Capacity];
    Atomic<int32_t>       producer = 0;
    Atomic<int32_t>       consumer = 0;
    Atomic<bool>          overflow = false;

    bool push(const NetworkPrototypeEvent& event)
    {
        const int32_t write = producer.load();
        const int32_t next  = (write + 1) % Capacity;
        if (next == consumer.load())
        {
            overflow.store(true);
            return false;
        }
        events[write] = event;
        producer.store(next);
        return true;
    }

    bool pop(NetworkPrototypeEvent& event)
    {
        const int32_t read = consumer.load();
        if (read == producer.load())
        {
            return false;
        }
        event = events[read];
        consumer.store((read + 1) % Capacity);
        return true;
    }
};

struct NetworkFrameworkLifecyclePrototype
{
    static constexpr int32_t FailedClientID    = -1;
    static constexpr int32_t GoodClientID      = -2;
    static constexpr int32_t WrongHostClientID = -3;
    static constexpr int32_t MaxServers        = 3;

    static constexpr uint16_t TLS12 = 0x0303;
    static constexpr uint16_t TLS13 = 0x0304;

    static constexpr const char* ApplicationProtocol = "sc-tls-prototype";
    static constexpr const char* Payload             = "Network.framework TLS 1.3 prototype";
    static constexpr const char* OversizedPayload =
        "Network.framework TLS 1.3 prototype payload exceeds the bounded destination";

    NetworkPrototypeSymbols   symbols;
    NetworkPrototypeEventRing ring;

    AsyncEventLoop   loop;
    AsyncLoopWakeUp  wakeUp;
    AsyncLoopTimeout timeout;

    NetworkObject dispatchQueue          = nullptr;
    NetworkObject serverIdentity         = nullptr;
    NetworkObject serverCertificateChain = nullptr;
    NetworkObject temporaryKeychain      = nullptr;
    NetworkObject listener               = nullptr;
    NetworkObject failedClient           = nullptr;
    NetworkObject goodClient             = nullptr;
    NetworkObject wrongHostClient        = nullptr;
    NetworkObject servers[MaxServers]    = {};

    bool failedClientTerminal       = false;
    bool goodClientTerminal         = false;
    bool wrongHostClientTerminal    = false;
    bool serverTerminal[MaxServers] = {};

    int32_t  serverCount  = 0;
    uint16_t listenerPort = 0;

    bool listenerTerminal      = false;
    bool cancelStarted         = false;
    bool trustWasRejected      = false;
    bool wrongHostWasRejected  = false;
    bool exchangeCompleted     = false;
    bool peerEOFObserved       = false;
    bool forcedTimeoutObserved = false;
    bool oversizedObserved     = false;
    bool finished              = false;

    NetworkPrototypeScenario scenario = NetworkPrototypeScenario::FullExchange;

    Result failure{true};

    char serverReceived[sizeof("Network.framework TLS 1.3 prototype")] = {};
    char clientReceived[sizeof("Network.framework TLS 1.3 prototype")] = {};

    size_t serverReceivedSize = 0;
    size_t clientReceivedSize = 0;

    Result init(NetworkPrototypeScenario selectedScenario = NetworkPrototypeScenario::FullExchange)
    {
        scenario = selectedScenario;
        SC_TRY(symbols.load());
        SC_TRY(loop.create());

        dispatchQueue = symbols.dispatchQueueCreate("sc.tls.network-framework.prototype", nullptr);
        SC_TRY(SC::Result::Explicit(dispatchQueue != nullptr));
        SC_TRY(importIdentity());

        wakeUp.callback = [this](AsyncLoopWakeUp::Result& result) { onWakeUp(result); };
        SC_TRY(wakeUp.start(loop));

        timeout.callback = [this](AsyncLoopTimeout::Result& result)
        {
            if (scenario == NetworkPrototypeScenario::ForcedTimeout)
            {
                forcedTimeoutObserved = true;
            }
            else
            {
                setFailure("TlsTest: Network.framework prototype timed out");
            }
            cancelAll();
            result.getAsync().relativeTimeout = TimeMs{5000};
            result.reactivateRequest(not finished);
        };
        const TimeMs watchdog = scenario == NetworkPrototypeScenario::ForcedTimeout ? TimeMs{1} : TimeMs{30000};
        SC_TRY(timeout.start(loop, watchdog));
        SC_TRY(loop.runNoWait());
        return createListener();
    }

    Result run()
    {
        SC_TRY(loop.run());
        SC_TRY(SC::Result::Explicit(not ring.overflow.load()));
        if (not failure)
        {
            return failure;
        }
        if (scenario == NetworkPrototypeScenario::FullExchange)
        {
            SC_TRY(SC::Result::Explicit(trustWasRejected));
            SC_TRY(SC::Result::Explicit(wrongHostWasRejected));
            SC_TRY(SC::Result::Explicit(exchangeCompleted));
        }
        else if (scenario == NetworkPrototypeScenario::ForcedTimeout)
        {
            SC_TRY(SC::Result::Explicit(forcedTimeoutObserved));
        }
        else if (scenario == NetworkPrototypeScenario::OversizedPayload)
        {
            SC_TRY(SC::Result::Explicit(oversizedObserved));
        }
        else if (scenario == NetworkPrototypeScenario::PeerEOF)
        {
            SC_TRY(SC::Result::Explicit(exchangeCompleted));
            SC_TRY(SC::Result::Explicit(peerEOFObserved));
        }
        SC_TRY(SC::Result::Explicit(finished));
        return Result(true);
    }

    void cancelImmediately() { cancelAll(); }

    Result close()
    {
        SC_TRY(SC::Result::Explicit(listener == nullptr or listenerTerminal));
        SC_TRY(SC::Result::Explicit(failedClient == nullptr or failedClientTerminal));
        SC_TRY(SC::Result::Explicit(goodClient == nullptr or goodClientTerminal));
        SC_TRY(SC::Result::Explicit(wrongHostClient == nullptr or wrongHostClientTerminal));
        for (int32_t idx = 0; idx < serverCount; ++idx)
        {
            SC_TRY(SC::Result::Explicit(servers[idx] == nullptr or serverTerminal[idx]));
        }

        if (listener != nullptr)
        {
            symbols.networkRelease(listener);
            listener = nullptr;
        }
        if (failedClient != nullptr)
        {
            symbols.networkRelease(failedClient);
            failedClient = nullptr;
        }
        if (goodClient != nullptr)
        {
            symbols.networkRelease(goodClient);
            goodClient = nullptr;
        }
        if (wrongHostClient != nullptr)
        {
            symbols.networkRelease(wrongHostClient);
            wrongHostClient = nullptr;
        }
        for (int32_t idx = 0; idx < serverCount; ++idx)
        {
            if (servers[idx] != nullptr)
            {
                symbols.networkRelease(servers[idx]);
                servers[idx] = nullptr;
            }
        }
        if (serverIdentity != nullptr)
        {
            symbols.securityRelease(serverIdentity);
            serverIdentity = nullptr;
        }
        if (serverCertificateChain != nullptr)
        {
            symbols.cfRelease(serverCertificateChain);
            serverCertificateChain = nullptr;
        }
        const Result keychainResult = cleanupTemporaryKeychain();
        if (dispatchQueue != nullptr)
        {
            symbols.dispatchRelease(dispatchQueue);
            dispatchQueue = nullptr;
        }
        SC_TRY(loop.close());
        symbols.close();
        return keychainResult;
    }

  private:
    Result cleanupTemporaryKeychain()
    {
        if (temporaryKeychain == nullptr)
        {
            return Result(true);
        }
        const int32_t deleteStatus = symbols.keychainDelete(temporaryKeychain);
        symbols.cfRelease(temporaryKeychain);
        temporaryKeychain = nullptr;
        SC_TRY(SC::Result::Explicit(deleteStatus == 0));
        return Result(true);
    }

    Result importIdentity()
    {
        char   identityBytes[4096];
        size_t identitySize = 0;
        SC_TRY(decodeBase64({ApiLocalhostPkcs12Base64, sizeof(ApiLocalhostPkcs12Base64) - 1}, identityBytes,
                            identitySize));

        NetworkObject data = symbols.cfDataCreate(nullptr, reinterpret_cast<const uint8_t*>(identityBytes),
                                                  static_cast<long>(identitySize));
        SC_TRY(SC::Result::Explicit(data != nullptr));
        NetworkObject password =
            symbols.cfStringCreate(nullptr, reinterpret_cast<const uint8_t*>("test"), 4, 0x08000100, 0);
        if (password == nullptr)
        {
            symbols.cfRelease(data);
            return SC::Result(false);
        }

        const bool useLegacyKeychain = []
        {
            const char* enabled = ::getenv("SC_TLS_RUN_LEGACY_KEYCHAIN_PROTOTYPE");
            return enabled != nullptr and strcmp(enabled, "1") == 0;
        }();

        NetworkObject access = nullptr;
        if (useLegacyKeychain)
        {
            NetworkObject descriptor = symbols.cfStringCreate(
                nullptr, reinterpret_cast<const uint8_t*>("Sane C++ TLS prototype"), 22, 0x08000100, 0);
            if (descriptor == nullptr or symbols.accessCreate(descriptor, nullptr, &access) != 0 or access == nullptr)
            {
                if (descriptor != nullptr)
                {
                    symbols.cfRelease(descriptor);
                }
                symbols.cfRelease(password);
                symbols.cfRelease(data);
                return SC::Result(false);
            }
            symbols.cfRelease(descriptor);

            char      keychainPath[] = "/tmp/sc-tls-network-keychain-XXXXXX";
            const int temporaryFile  = ::mkstemp(keychainPath);
            if (temporaryFile >= 0)
            {
                (void)::close(temporaryFile);
                (void)::unlink(keychainPath);
            }
            static constexpr char KeychainPassword[] = "sc-tls-prototype-keychain";
            if (temporaryFile < 0 or
                symbols.keychainCreate(keychainPath, sizeof(KeychainPassword) - 1, KeychainPassword, 0, access,
                                       &temporaryKeychain) != 0 or
                temporaryKeychain == nullptr)
            {
                symbols.cfRelease(access);
                symbols.cfRelease(password);
                symbols.cfRelease(data);
                return SC::Result(false);
            }
        }
        else if (symbols.importToMemoryOnlyKey == nullptr)
        {
            symbols.cfRelease(password);
            symbols.cfRelease(data);
            return SC::Result(false);
        }

        const void*   memoryKeys[]   = {symbols.importPassphraseKey, symbols.importToMemoryOnlyKey};
        const void*   memoryValues[] = {password, symbols.cfBooleanTrue};
        const void*   legacyKeys[] = {symbols.importPassphraseKey, symbols.importKeychainKey, symbols.importAccessKey};
        const void*   legacyValues[] = {password, temporaryKeychain, access};
        NetworkObject options        = symbols.cfDictionaryCreate(
            nullptr, useLegacyKeychain ? legacyKeys : memoryKeys, useLegacyKeychain ? legacyValues : memoryValues,
            useLegacyKeychain ? 3 : 2, symbols.cfDictionaryKeyCallbacks, symbols.cfDictionaryValueCallbacks);
        if (options == nullptr)
        {
            if (access != nullptr)
            {
                symbols.cfRelease(access);
            }
            (void)cleanupTemporaryKeychain();
            symbols.cfRelease(password);
            symbols.cfRelease(data);
            return SC::Result(false);
        }

        NetworkObject importedItems = nullptr;
        const int32_t importStatus  = symbols.pkcs12Import(data, options, &importedItems);
        symbols.cfRelease(options);
        if (access != nullptr)
        {
            symbols.cfRelease(access);
        }
        symbols.cfRelease(password);
        symbols.cfRelease(data);
        if (importStatus != 0 or importedItems == nullptr or symbols.cfArrayGetCount(importedItems) != 1)
        {
            if (importedItems != nullptr)
            {
                symbols.cfRelease(importedItems);
            }
            return SC::Result(false);
        }

        NetworkObject importedItem = const_cast<void*>(symbols.cfArrayGetValue(importedItems, 0));
        NetworkObject identity =
            const_cast<void*>(symbols.cfDictionaryGetValue(importedItem, symbols.importIdentityKey));
        NetworkObject certificateChain =
            const_cast<void*>(symbols.cfDictionaryGetValue(importedItem, symbols.importCertificateChainKey));
        serverIdentity         = symbols.identityCreate(identity, certificateChain);
        serverCertificateChain = symbols.cfRetain(certificateChain);
        symbols.cfRelease(importedItems);
        SC_TRY(SC::Result::Explicit(serverIdentity != nullptr and serverCertificateChain != nullptr));
        return Result(true);
    }

    NetworkObject createParameters(bool server, int32_t connectionID, const char* serverName)
    {
        NetworkFrameworkLifecyclePrototype* self = this;
        return symbols.parametersCreate(
            ^(NetworkObject tlsOptions) {
              NetworkObject securityOptions = self->symbols.tlsCopyOptions(tlsOptions);
              self->symbols.optionsSetMinimum(securityOptions, TLS12);
              self->symbols.optionsSetMaximum(securityOptions, TLS13);
              self->symbols.optionsAddProtocol(securityOptions, ApplicationProtocol);
              if (server)
              {
                  self->symbols.optionsSetIdentity(securityOptions, self->serverIdentity);
              }
              else
              {
                  self->symbols.optionsSetName(securityOptions, serverName);
                  self->symbols.optionsSetVerify(
                      securityOptions,
                      ^(NetworkObject, NetworkObject trust, NetworkVerifyCompleteBlock complete) {
                        if (connectionID != FailedClientID)
                        {
                            NetworkObject trustReference = self->symbols.trustCopy(trust);
                            NetworkObject trustError     = nullptr;
                            // Pin evaluation inside the short-lived fixture's validity window.
                            NetworkObject verifyDate = self->symbols.cfDateCreate(nullptr, 809023973.0);
                            bool          trusted =
                                trustReference != nullptr and verifyDate != nullptr and
                                self->symbols.trustSetAnchors(trustReference, self->serverCertificateChain) == 0 and
                                self->symbols.trustSetAnchorsOnly(trustReference, true) == 0 and
                                self->symbols.trustSetVerifyDate(trustReference, verifyDate) == 0 and
                                self->symbols.trustEvaluate(trustReference, &trustError);
                            const int32_t trustErrorCode =
                                trustError == nullptr ? 0
                                                      : static_cast<int32_t>(self->symbols.cfErrorGetCode(trustError));
                            if (trustError != nullptr)
                            {
                                self->symbols.cfRelease(trustError);
                            }
                            if (trustReference != nullptr)
                            {
                                self->symbols.cfRelease(trustReference);
                            }
                            if (verifyDate != nullptr)
                            {
                                self->symbols.cfRelease(verifyDate);
                            }
                            if (not trusted)
                            {
                                NetworkPrototypeEvent event;
                                event.type         = NetworkPrototypeEventType::TrustEvaluationFailed;
                                event.connectionID = connectionID;
                                event.errorCode    = trustErrorCode;
                                self->enqueue(event);
                            }
                            complete(trusted);
                        }
                        else
                        {
                            NetworkPrototypeEvent event;
                            event.type         = NetworkPrototypeEventType::TrustRejected;
                            event.connectionID = connectionID;
                            self->enqueue(event);
                            complete(false);
                            if (self->failedClient != nullptr)
                            {
                                self->symbols.connectionForceCancel(self->failedClient);
                            }
                        }
                      },
                      self->dispatchQueue);
              }
              self->symbols.securityRelease(securityOptions);
            },
            symbols.defaultConfiguration);
    }

    Result createListener()
    {
        NetworkObject parameters = createParameters(true, 0, nullptr);
        SC_TRY(SC::Result::Explicit(parameters != nullptr));
        listener = symbols.listenerCreate("0", parameters);
        symbols.networkRelease(parameters);
        SC_TRY(SC::Result::Explicit(listener != nullptr));

        NetworkFrameworkLifecyclePrototype* self = this;
        symbols.listenerSetQueue(listener, dispatchQueue);
        symbols.listenerSetState(listener, ^(int32_t state, NetworkObject error) {
          if (state == 2)
          {
              NetworkPrototypeEvent event;
              event.type = NetworkPrototypeEventType::ListenerReady;
              event.port = self->symbols.listenerGetPort(self->listener);
              self->enqueue(event);
          }
          else if (state == 3 or state == 4)
          {
              NetworkPrototypeEvent event;
              event.type =
                  state == 3 ? NetworkPrototypeEventType::ListenerFailed : NetworkPrototypeEventType::ListenerCancelled;
              event.errorCode = self->networkError(error);
              self->enqueue(event);
          }
        });
        symbols.listenerSetAccept(listener, ^(NetworkObject connection) { self->acceptConnection(connection); });
        symbols.listenerStart(listener);
        return Result(true);
    }

    void acceptConnection(NetworkObject connection)
    {
        if (serverCount >= MaxServers)
        {
            symbols.connectionCancel(connection);
            ring.overflow.store(true);
            (void)wakeUp.wakeUp(loop);
            return;
        }
        const int32_t connectionID = serverCount++;
        servers[connectionID]      = connection;
        (void)symbols.networkRetain(connection);

        NetworkFrameworkLifecyclePrototype* self = this;
        symbols.connectionSetQueue(connection, dispatchQueue);
        symbols.connectionSetState(connection, ^(int32_t state, NetworkObject error) {
          self->enqueueConnectionState(connectionID, connection, state, error);
        });
        symbols.connectionStart(connection);
        if (cancelStarted)
        {
            symbols.connectionCancel(connection);
        }
    }

    Result createClient(uint16_t port, int32_t connectionID, const char* serverName)
    {
        char service[6] = {};
        writePort(port, service);
        NetworkObject parameters = createParameters(false, connectionID, serverName);
        SC_TRY(SC::Result::Explicit(parameters != nullptr));
        NetworkObject endpoint = symbols.endpointCreate("127.0.0.1", service);
        if (endpoint == nullptr)
        {
            symbols.networkRelease(parameters);
            return SC::Result(false);
        }
        NetworkObject connection = symbols.connectionCreate(endpoint, parameters);
        symbols.networkRelease(endpoint);
        symbols.networkRelease(parameters);
        SC_TRY(SC::Result::Explicit(connection != nullptr));

        if (connectionID == FailedClientID)
        {
            failedClient = connection;
        }
        else
        {
            if (connectionID == GoodClientID)
            {
                goodClient = connection;
            }
            else
            {
                wrongHostClient = connection;
            }
        }

        NetworkFrameworkLifecyclePrototype* self = this;
        symbols.connectionSetQueue(connection, dispatchQueue);
        symbols.connectionSetState(connection, ^(int32_t state, NetworkObject error) {
          self->enqueueConnectionState(connectionID, connection, state, error);
        });
        symbols.connectionStart(connection);
        return Result(true);
    }

    void enqueueConnectionState(int32_t connectionID, NetworkObject connection, int32_t state, NetworkObject error)
    {
        if (state != 1 and state != 3 and state != 4 and state != 5)
        {
            return;
        }
        NetworkPrototypeEvent event;
        event.connectionID = connectionID;
        event.errorCode    = networkError(error);
        if (state == 1)
        {
            event.type = NetworkPrototypeEventType::ConnectionWaiting;
        }
        else if (state == 3)
        {
            event.type = NetworkPrototypeEventType::ConnectionReady;
            copyMetadata(connection, event);
        }
        else
        {
            event.type = state == 4 ? NetworkPrototypeEventType::ConnectionFailed
                                    : NetworkPrototypeEventType::ConnectionCancelled;
        }
        enqueue(event);
    }

    void enqueue(NetworkPrototypeEvent& event)
    {
        (void)ring.push(event);
        if (wakeUp.wakeUp(loop) == false)
        {
            ring.overflow.store(true);
        }
    }

    int32_t networkError(NetworkObject error) const { return error == nullptr ? 0 : symbols.errorCode(error); }

    void copyMetadata(NetworkObject connection, NetworkPrototypeEvent& event)
    {
        NetworkObject definition = symbols.protocolDefinition();
        NetworkObject metadata   = symbols.copyMetadata(connection, definition);
        if (metadata != nullptr)
        {
            NetworkObject securityMetadata = symbols.copySecurityMetadata(metadata);
            if (securityMetadata != nullptr)
            {
                event.tlsVersion       = symbols.metadataVersion(securityMetadata);
                const char*  protocol  = symbols.metadataProtocol(securityMetadata);
                const size_t maxLength = sizeof(event.protocol) - 1;
                size_t       length    = 0;
                while (protocol != nullptr and protocol[length] != '\0' and length < maxLength)
                {
                    event.protocol[length] = protocol[length];
                    length += 1;
                }
                event.protocol[length] = '\0';
                ::free(const_cast<char*>(protocol));
                symbols.securityRelease(securityMetadata);
            }
            symbols.networkRelease(metadata);
        }
        symbols.networkRelease(definition);
    }

    void receive(int32_t connectionID, NetworkObject connection)
    {
        NetworkFrameworkLifecyclePrototype* self = this;
        symbols.connectionReceive(connection, 1, 512,
                                  ^(NetworkObject content, NetworkObject context, bool complete, NetworkObject error) {
                                    NetworkPrototypeEvent event;
                                    event.type         = NetworkPrototypeEventType::Data;
                                    event.connectionID = connectionID;
                                    event.errorCode    = self->networkError(error);
                                    event.complete     = complete;
                                    event.final = context != nullptr and self->symbols.contentContextIsFinal(context);
                                    if (content != nullptr)
                                    {
                                        NetworkPrototypeEvent* mutableEvent = &event;
                                        self->symbols.dispatchDataApply(
                                            content, ^bool(NetworkObject, size_t, const void* bytes, size_t size) {
                                              if (mutableEvent->dataSize + size > sizeof(mutableEvent->data))
                                              {
                                                  return false;
                                              }
                                              memcpy(mutableEvent->data + mutableEvent->dataSize, bytes, size);
                                              mutableEvent->dataSize += size;
                                              return true;
                                            });
                                    }
                                    self->enqueue(event);
                                  });
    }

    void send(int32_t connectionID, NetworkObject connection, const char* data, size_t size, bool final = false)
    {
        NetworkObject dispatchData = symbols.dispatchDataCreate(data, size, dispatchQueue, ^{});
        if (dispatchData == nullptr)
        {
            setFailure("TlsTest: Network.framework dispatch data creation failed");
            cancelAll();
            return;
        }
        NetworkFrameworkLifecyclePrototype* self = this;
        symbols.connectionSend(connection, dispatchData, symbols.defaultStreamContext, final, ^(NetworkObject error) {
          NetworkPrototypeEvent event;
          event.type         = NetworkPrototypeEventType::SendComplete;
          event.connectionID = connectionID;
          event.errorCode    = self->networkError(error);
          self->enqueue(event);
        });
        symbols.dispatchRelease(dispatchData);
    }

    void onWakeUp(AsyncLoopWakeUp::Result& result)
    {
        if (ring.overflow.load())
        {
            setFailure("TlsTest: Network.framework prototype event ring overflowed");
            cancelAll();
        }

        NetworkPrototypeEvent event;
        while (ring.pop(event))
        {
            process(event);
        }
        maybeFinish();
        result.reactivateRequest(not finished);
    }

    void process(const NetworkPrototypeEvent& event)
    {
        switch (event.type)
        {
        case NetworkPrototypeEventType::ListenerReady:
            listenerPort = event.port;
            if (createClient(event.port, FailedClientID, "api.localhost") == false)
            {
                setFailure("TlsTest: Network.framework trust-rejection client creation failed");
                cancelAll();
            }
            break;
        case NetworkPrototypeEventType::ListenerFailed:
            listenerTerminal = true;
            setFailure("TlsTest: Network.framework listener failed");
            cancelAll();
            break;
        case NetworkPrototypeEventType::ListenerCancelled: listenerTerminal = true; break;
        case NetworkPrototypeEventType::TrustRejected: trustWasRejected = true; break;
        case NetworkPrototypeEventType::TrustEvaluationFailed:
            if (event.connectionID == WrongHostClientID and event.errorCode == -67602)
            {
                wrongHostWasRejected = true;
            }
            else
            {
                setFailure(event.errorCode == -67602
                               ? "TlsTest: Network.framework custom anchor failed SSL hostname policy"
                               : "TlsTest: Network.framework custom anchor failed SSL trust evaluation");
            }
            cancelAll();
            break;
        case NetworkPrototypeEventType::ConnectionWaiting: processWaiting(event); break;
        case NetworkPrototypeEventType::ConnectionReady: processReady(event); break;
        case NetworkPrototypeEventType::ConnectionFailed: processFailed(event); break;
        case NetworkPrototypeEventType::ConnectionCancelled: processCancelled(event); break;
        case NetworkPrototypeEventType::Data: processData(event); break;
        case NetworkPrototypeEventType::SendComplete:
            if (event.errorCode != 0)
            {
                setFailure("TlsTest: Network.framework send failed");
                cancelAll();
            }
            break;
        }
    }

    void processReady(const NetworkPrototypeEvent& event)
    {
        if (event.connectionID == FailedClientID or event.connectionID == WrongHostClientID)
        {
            setFailure("TlsTest: Network.framework accepted an untrusted server identity");
            symbols.connectionCancel(event.connectionID == FailedClientID ? failedClient : wrongHostClient);
            return;
        }
        if (event.tlsVersion != TLS13 or strcmp(event.protocol, ApplicationProtocol) != 0)
        {
            setFailure("TlsTest: Network.framework did not negotiate TLS 1.3 and expected ALPN");
            cancelAll();
            return;
        }
        if (event.connectionID == GoodClientID)
        {
            const char* payload = scenario == NetworkPrototypeScenario::OversizedPayload ? OversizedPayload : Payload;
            send(GoodClientID, goodClient, payload, strlen(payload));
            receive(GoodClientID, goodClient);
        }
        else
        {
            receive(event.connectionID, servers[event.connectionID]);
        }
    }

    void processWaiting(const NetworkPrototypeEvent& event)
    {
        if (event.connectionID == FailedClientID and event.errorCode != 0)
        {
            trustWasRejected = true;
            symbols.connectionForceCancel(failedClient);
            return;
        }
        if (event.connectionID == WrongHostClientID and wrongHostWasRejected)
        {
            symbols.connectionForceCancel(wrongHostClient);
            return;
        }
        setFailure("TlsTest: Network.framework connection entered waiting state");
        cancelAll();
    }

    void processCancelled(const NetworkPrototypeEvent& event)
    {
        markTerminal(event.connectionID);
        if (event.connectionID == FailedClientID and trustWasRejected and goodClient == nullptr and not cancelStarted)
        {
            if (createClient(listenerPort, GoodClientID, "api.localhost") == false)
            {
                setFailure("TlsTest: Network.framework verified prototype client creation failed");
                cancelAll();
            }
        }
    }

    void processFailed(const NetworkPrototypeEvent& event)
    {
        if (event.connectionID == FailedClientID)
        {
            trustWasRejected     = true;
            failedClientTerminal = true;
            if (createClient(listenerPort, GoodClientID, "api.localhost") == false)
            {
                setFailure("TlsTest: Network.framework verified prototype client creation failed");
                cancelAll();
            }
            return;
        }
        if (event.connectionID == WrongHostClientID)
        {
            markTerminal(event.connectionID);
            if (not wrongHostWasRejected)
            {
                setFailure("TlsTest: Network.framework wrong hostname failed without hostname mismatch");
                cancelAll();
            }
            return;
        }
        markTerminal(event.connectionID);
        if (event.connectionID == GoodClientID)
        {
            setFailure("TlsTest: Network.framework prototype client failed");
            cancelAll();
        }
    }

    void processData(const NetworkPrototypeEvent& event)
    {
        if (event.errorCode != 0)
        {
            if (not cancelStarted)
            {
                setFailure("TlsTest: Network.framework receive failed");
                cancelAll();
            }
            return;
        }
        if (event.connectionID == GoodClientID)
        {
            if (not append(event, clientReceived, clientReceivedSize))
            {
                return;
            }
            if (clientReceivedSize == strlen(Payload))
            {
                if (memcmp(clientReceived, Payload, clientReceivedSize) != 0)
                {
                    setFailure("TlsTest: Network.framework client received unexpected data");
                    cancelAll();
                }
                else
                {
                    exchangeCompleted = true;
                    if (scenario == NetworkPrototypeScenario::PeerEOF and not(event.complete and event.final))
                    {
                        receive(GoodClientID, goodClient);
                    }
                    else if (createClient(listenerPort, WrongHostClientID, "wrong.localhost") == false)
                    {
                        setFailure("TlsTest: Network.framework wrong-host client creation failed");
                        cancelAll();
                    }
                    else if (scenario == NetworkPrototypeScenario::PeerEOF)
                    {
                        peerEOFObserved = true;
                    }
                }
            }
            else
            {
                if (event.complete and event.final)
                {
                    setFailure("TlsTest: Network.framework peer EOF truncated the payload");
                    cancelAll();
                }
                else
                {
                    receive(GoodClientID, goodClient);
                }
            }
        }
        else if (event.connectionID >= 0)
        {
            if (not append(event, serverReceived, serverReceivedSize))
            {
                return;
            }
            if (serverReceivedSize == strlen(Payload))
            {
                if (memcmp(serverReceived, Payload, serverReceivedSize) != 0)
                {
                    setFailure("TlsTest: Network.framework server received unexpected data");
                    cancelAll();
                }
                else
                {
                    send(event.connectionID, servers[event.connectionID], serverReceived, serverReceivedSize,
                         scenario == NetworkPrototypeScenario::PeerEOF);
                }
            }
            else
            {
                receive(event.connectionID, servers[event.connectionID]);
            }
        }
    }

    bool append(const NetworkPrototypeEvent& event, char* destination, size_t& destinationSize)
    {
        const size_t payloadSize = strlen(Payload);
        if (destinationSize + event.dataSize > payloadSize)
        {
            if (scenario == NetworkPrototypeScenario::OversizedPayload)
            {
                oversizedObserved = true;
            }
            else
            {
                setFailure("TlsTest: Network.framework prototype received oversized data");
            }
            cancelAll();
            return false;
        }
        memcpy(destination + destinationSize, event.data, event.dataSize);
        destinationSize += event.dataSize;
        return true;
    }

    void markTerminal(int32_t connectionID)
    {
        if (connectionID == FailedClientID)
        {
            failedClientTerminal = true;
        }
        else if (connectionID == GoodClientID)
        {
            goodClientTerminal = true;
        }
        else if (connectionID == WrongHostClientID)
        {
            wrongHostClientTerminal = true;
        }
        else if (connectionID >= 0 and connectionID < MaxServers)
        {
            serverTerminal[connectionID] = true;
        }
    }

    void cancelAll()
    {
        if (cancelStarted)
        {
            return;
        }
        cancelStarted = true;
        if (listener != nullptr and not listenerTerminal)
        {
            symbols.listenerCancel(listener);
        }
        if (failedClient != nullptr and not failedClientTerminal)
        {
            symbols.connectionCancel(failedClient);
        }
        if (goodClient != nullptr and not goodClientTerminal)
        {
            symbols.connectionCancel(goodClient);
        }
        if (wrongHostClient != nullptr and not wrongHostClientTerminal)
        {
            symbols.connectionCancel(wrongHostClient);
        }
        for (int32_t idx = 0; idx < serverCount; ++idx)
        {
            if (servers[idx] != nullptr and not serverTerminal[idx])
            {
                symbols.connectionCancel(servers[idx]);
            }
        }
    }

    void maybeFinish()
    {
        if (not cancelStarted or not listenerTerminal or (failedClient != nullptr and not failedClientTerminal) or
            (goodClient != nullptr and not goodClientTerminal))
        {
            return;
        }
        if (wrongHostClient != nullptr and not wrongHostClientTerminal)
        {
            return;
        }
        for (int32_t idx = 0; idx < serverCount; ++idx)
        {
            if (servers[idx] != nullptr and not serverTerminal[idx])
            {
                return;
            }
        }
        finished = true;
        if (timeout.isActive())
        {
            const Result timeoutResult = timeout.unschedule(loop);
            if (not timeoutResult)
            {
                setFailure("TlsTest: Network.framework timeout unschedule failed");
            }
        }
    }

    void setFailure(const char*)
    {
        if (failure)
        {
            failure = Result(false);
        }
    }

    static void writePort(uint16_t port, char (&output)[6])
    {
        char temporary[5];
        int  length = 0;
        do
        {
            temporary[length++] = static_cast<char>('0' + port % 10);
            port                = static_cast<uint16_t>(port / 10);
        } while (port != 0);
        for (int idx = 0; idx < length; ++idx)
        {
            output[idx] = temporary[length - idx - 1];
        }
        output[length] = '\0';
    }
};

constexpr const char* NetworkFrameworkLifecyclePrototype::ApplicationProtocol;
constexpr const char* NetworkFrameworkLifecyclePrototype::Payload;
constexpr const char* NetworkFrameworkLifecyclePrototype::OversizedPayload;

static Result testNetworkFrameworkPrototypeEventRing()
{
    NetworkPrototypeEventRing ring;
    NetworkPrototypeEvent     event;
    for (int32_t idx = 0; idx < NetworkPrototypeEventRing::Capacity - 1; ++idx)
    {
        SC_TRY(SC::Result::Explicit(ring.push(event)));
    }
    SC_TRY(SC::Result::Explicit(not ring.push(event)));

    int32_t popped = 0;
    while (ring.pop(event))
    {
        popped += 1;
    }
    SC_TRY(SC::Result::Explicit(popped == NetworkPrototypeEventRing::Capacity - 1));
    return Result(true);
}

static Result runNetworkFrameworkLifecyclePrototypeOnce()
{
    NetworkFrameworkLifecyclePrototype prototype;
    Result                             result = prototype.init();
    if (result)
    {
        result = prototype.run();
    }
    const Result closeResult = prototype.close();
    return result ? closeResult : result;
}

static Result runNetworkFrameworkForcedTimeoutPrototype()
{
    NetworkFrameworkLifecyclePrototype prototype;
    Result                             result = prototype.init(NetworkPrototypeScenario::ForcedTimeout);
    if (result)
    {
        result = prototype.run();
    }
    const Result closeResult = prototype.close();
    return result ? closeResult : result;
}

static Result runNetworkFrameworkImmediateClosePrototype()
{
    NetworkFrameworkLifecyclePrototype prototype;
    SC_TRY(prototype.init(NetworkPrototypeScenario::ImmediateClose));
    SC_TRY(SC::Result::Explicit(not prototype.close()));
    prototype.cancelImmediately();
    Result result = prototype.run();
    if (result)
    {
        result = prototype.close();
    }
    return result;
}

static Result runNetworkFrameworkOversizedPayloadPrototype()
{
    NetworkFrameworkLifecyclePrototype prototype;
    Result                             result = prototype.init(NetworkPrototypeScenario::OversizedPayload);
    if (result)
    {
        result = prototype.run();
    }
    const Result closeResult = prototype.close();
    return result ? closeResult : result;
}

static Result runNetworkFrameworkPeerEOFPrototype()
{
    NetworkFrameworkLifecyclePrototype prototype;
    Result                             result = prototype.init(NetworkPrototypeScenario::PeerEOF);
    if (result)
    {
        result = prototype.run();
    }
    const Result closeResult = prototype.close();
    return result ? closeResult : result;
}

static Result runNetworkFrameworkLifecyclePrototype()
{
    SC_TRY(testNetworkFrameworkPrototypeEventRing());
    for (int32_t iteration = 0; iteration < 3; ++iteration)
    {
        SC_TRY(runNetworkFrameworkLifecyclePrototypeOnce());
    }
    SC_TRY(runNetworkFrameworkForcedTimeoutPrototype());
    SC_TRY(runNetworkFrameworkImmediateClosePrototype());
    SC_TRY(runNetworkFrameworkOversizedPayloadPrototype());
    SC_TRY(runNetworkFrameworkPeerEOFPrototype());
    return Result(true);
}
} // namespace

#endif
