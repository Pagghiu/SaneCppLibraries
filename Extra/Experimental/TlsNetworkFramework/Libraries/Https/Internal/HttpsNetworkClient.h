// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#pragma once
#include "HttpsNetworkError.h"

#include "../../Tls/Internal/TlsNetworkConnection.h"
#include "Libraries/Http/HttpAsyncClient.h"
#include "Libraries/Https/HttpsExport.h"

namespace SC
{
struct HttpsNetworkClientOptions
{
    HttpsNetworkClientOptions() { tls.verifyMode = TlsVerifyMode::VerifyPeer; }

    TlsClientOptions tls;

    /// Optional connection endpoint. TLS verification and the HTTP Host header still use the URL authority.
    StringSpan endpointHost;
    TimeMs     handshakeTimeout = {30000};
};

/// Internal Https adapter for a caller-owned Network.framework connection.
struct SC_HTTPS_EXPORT HttpsNetworkClientTransport
{
    HttpsNetworkClientTransport();
    ~HttpsNetworkClientTransport();

    HttpsNetworkClientTransport(const HttpsNetworkClientTransport&)            = delete;
    HttpsNetworkClientTransport(HttpsNetworkClientTransport&&)                 = delete;
    HttpsNetworkClientTransport& operator=(const HttpsNetworkClientTransport&) = delete;
    HttpsNetworkClientTransport& operator=(HttpsNetworkClientTransport&&)      = delete;

    [[nodiscard]] Result init(HttpAsyncClient& client, TlsNetworkConnection& connection);
    [[nodiscard]] Result close();

    void setOptions(const HttpsNetworkClientOptions& newOptions)
    {
        options = newOptions;
        optionsGeneration++;
    }

    [[nodiscard]] const HttpsNetworkClientOptions& getOptions() const { return options; }
    [[nodiscard]] const TlsBackendInfo&            getTlsInfo() const;
    [[nodiscard]] bool                             isActive() const { return active; }

  private:
    [[nodiscard]] Result onPreflight(const HttpURLParser& url);
    [[nodiscard]] Result onConnect(HttpAsyncClientExternalConnection& request);
    [[nodiscard]] Result startPendingConnection();
    [[nodiscard]] Result unscheduleHandshakeTimeout();
    [[nodiscard]] Result finalizeConnectionClose();
    void                 rememberCloseFailure(Result result);
    void                 reportFailure(Result result);
    void                 closeTransport();
    void                 onReady();
    void                 onError(Result result);
    void                 onClosed();
    void                 onDeferredClose(AsyncLoopTimeout::Result& result);
    void                 onHandshakeTimeout(AsyncLoopTimeout::Result& result);

    HttpAsyncClient*      client      = nullptr;
    TlsNetworkConnection* connection  = nullptr;
    HttpConnectionBase*   httpStorage = nullptr;
    AsyncEventLoop*       eventLoop   = nullptr;

    HttpsNetworkClientOptions options;
    Function<void(Result)>    complete;
    Function<void(Result)>    fail;

    AsyncLoopTimeout handshakeTimeout;
    AsyncLoopTimeout deferredClose;
    AsyncEventLoop*  handshakeLoop = nullptr;

    Result pendingCloseResult = Result(true);

    char     serverNameStorage[256] = {};
    uint16_t port                   = 0;

    bool active       = false;
    bool pendingStart = false;

    uint32_t optionsGeneration       = 1;
    uint32_t activeOptionsGeneration = 0;
};
} // namespace SC
