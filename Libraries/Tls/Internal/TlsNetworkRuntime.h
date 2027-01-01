// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#pragma once
#include "TlsNetworkError.h"

#include "../../Tls/TlsExport.h"

#include "../../Common/Result.h"

namespace SC
{
struct TlsNetworkConnection;
struct TlsNetworkIdentity;
struct TlsNetworkListener;

/// runtime-loaded entry points for the transport-owned Apple TLS provider.
struct SC_TLS_EXPORT TlsNetworkRuntime
{
    TlsNetworkRuntime();
    ~TlsNetworkRuntime();

    TlsNetworkRuntime(const TlsNetworkRuntime&)            = delete;
    TlsNetworkRuntime(TlsNetworkRuntime&&)                 = delete;
    TlsNetworkRuntime& operator=(const TlsNetworkRuntime&) = delete;
    TlsNetworkRuntime& operator=(TlsNetworkRuntime&&)      = delete;

    [[nodiscard]] Result init();
    [[nodiscard]] Result close();

    [[nodiscard]] bool isInitialized() const { return initialized; }
    [[nodiscard]] bool supportsClient() const { return initialized; }
    [[nodiscard]] bool supportsServerIdentity() const
    {
        return initialized and importToMemoryOnlyKey != nullptr and cfBooleanTrue != nullptr;
    }

  private:
    friend struct TlsNetworkConnection;
    friend struct TlsNetworkIdentity;
    friend struct TlsNetworkListener;

    void* networkLibrary        = nullptr;
    void* securityLibrary       = nullptr;
    void* coreFoundationLibrary = nullptr;
    void* systemLibrary         = nullptr;

    void* parametersCreate           = nullptr;
    void* parametersSetLocalEndpoint = nullptr;
    void* tlsCopyOptions             = nullptr;

    void* optionsSetMinimum  = nullptr;
    void* optionsSetMaximum  = nullptr;
    void* optionsSetName     = nullptr;
    void* optionsAddProtocol = nullptr;
    void* optionsSetIdentity = nullptr;
    void* optionsSetVerify   = nullptr;

    void* endpointCreate        = nullptr;
    void* connectionCreate      = nullptr;
    void* connectionSetQueue    = nullptr;
    void* connectionSetState    = nullptr;
    void* connectionStart       = nullptr;
    void* connectionCancel      = nullptr;
    void* connectionForceCancel = nullptr;
    void* connectionReceive     = nullptr;
    void* connectionSend        = nullptr;
    void* contentContextIsFinal = nullptr;

    void* listenerCreate    = nullptr;
    void* listenerSetQueue  = nullptr;
    void* listenerSetState  = nullptr;
    void* listenerSetAccept = nullptr;
    void* listenerGetPort   = nullptr;
    void* listenerStart     = nullptr;
    void* listenerCancel    = nullptr;

    void* protocolDefinition   = nullptr;
    void* copyMetadata         = nullptr;
    void* copySecurityMetadata = nullptr;
    void* metadataVersion      = nullptr;
    void* copyMetadataProtocol = nullptr;
    void* errorCode            = nullptr;
    void* errorDomain          = nullptr;
    void* networkRetain        = nullptr;
    void* networkRelease       = nullptr;
    void* securityRelease      = nullptr;

    void* dispatchQueueCreate = nullptr;
    void* dispatchSync        = nullptr;
    void* dispatchDataCreate  = nullptr;
    void* dispatchDataApply   = nullptr;
    void* dispatchRetain      = nullptr;
    void* dispatchRelease     = nullptr;

    void* cfDataCreate         = nullptr;
    void* cfDateCreate         = nullptr;
    void* cfStringCreate       = nullptr;
    void* cfDictionaryCreate   = nullptr;
    void* cfArrayCreate        = nullptr;
    void* cfArrayGetCount      = nullptr;
    void* cfArrayGetValue      = nullptr;
    void* cfDictionaryGetValue = nullptr;
    void* cfRetain             = nullptr;
    void* cfRelease            = nullptr;
    void* cfErrorGetCode       = nullptr;

    void* pkcs12Import        = nullptr;
    void* identityCreate      = nullptr;
    void* certificateCreate   = nullptr;
    void* trustCopy           = nullptr;
    void* trustSetAnchors     = nullptr;
    void* trustSetAnchorsOnly = nullptr;
    void* trustSetVerifyDate  = nullptr;
    void* trustEvaluate       = nullptr;

    const void* defaultConfiguration = nullptr;
    const void* defaultStreamContext = nullptr;

    const void* cfDictionaryKeyCallbacks   = nullptr;
    const void* cfDictionaryValueCallbacks = nullptr;
    const void* cfArrayCallbacks           = nullptr;
    const void* cfBooleanTrue              = nullptr;

    const void* importPassphraseKey       = nullptr;
    const void* importToMemoryOnlyKey     = nullptr;
    const void* importIdentityKey         = nullptr;
    const void* importCertificateChainKey = nullptr;

    uint32_t activeIdentities  = 0;
    uint32_t activeConnections = 0;
    uint32_t activeListeners   = 0;
    bool     initialized       = false;
};
} // namespace SC
