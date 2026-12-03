// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#pragma once
#include "HttpsNetworkError.h"

#include "../../Tls/Internal/TlsNetworkListener.h"
#include "Libraries/Http/HttpAsyncServer.h"
#include "Libraries/Https/HttpsExport.h"

namespace SC
{
struct HttpsNetworkServerOptions
{
    TlsServerOptions tls;
    TimeMs           handshakeTimeout = {30000};
};

struct HttpsNetworkServerTransport;

/// Caller-owned state pairing one HTTP connection slot with one Network.framework TLS connection slot.
struct HttpsNetworkServerConnection
{
    void setStorage(HttpConnection& httpConnection, TlsNetworkConnection& tlsConnection)
    {
        http = &httpConnection;
        tls  = &tlsConnection;
    }

  private:
    friend struct HttpsNetworkServerTransport;

    void onReady();
    void onError(Result result);
    void onClosed();
    void onHandshakeTimeout(AsyncLoopTimeout::Result& result);
    void onDeferredClose(AsyncLoopTimeout::Result& result);

    HttpConnection*              http      = nullptr;
    TlsNetworkConnection*        tls       = nullptr;
    HttpsNetworkServerTransport* transport = nullptr;
    AsyncLoopTimeout             handshakeTimeout;
    AsyncLoopTimeout             deferredClose;
    AsyncEventLoop*              loop = nullptr;
};

/// Internal Https adapter for caller-owned Network.framework listener and connection storage.
struct SC_HTTPS_EXPORT HttpsNetworkServerTransport
{
    HttpsNetworkServerTransport();
    ~HttpsNetworkServerTransport();

    HttpsNetworkServerTransport(const HttpsNetworkServerTransport&)            = delete;
    HttpsNetworkServerTransport(HttpsNetworkServerTransport&&)                 = delete;
    HttpsNetworkServerTransport& operator=(const HttpsNetworkServerTransport&) = delete;
    HttpsNetworkServerTransport& operator=(HttpsNetworkServerTransport&&)      = delete;

    [[nodiscard]] Result init(HttpAsyncServer& server, TlsNetworkListener& listener,
                              Span<HttpsNetworkServerConnection> connections);
    [[nodiscard]] Result start(AsyncEventLoop& loop, uint16_t port, TlsNetworkIdentity& identity);
    [[nodiscard]] Result stop();
    [[nodiscard]] Result close();

    void setOptions(const HttpsNetworkServerOptions& newOptions) { options = newOptions; }

    [[nodiscard]] const HttpsNetworkServerOptions& getOptions() const { return options; }
    [[nodiscard]] uint16_t                         getPort() const;
    [[nodiscard]] bool                             isActive() const { return active; }

    Function<void(uint16_t)> onReady;
    Function<void(Result)>   onError;

  private:
    friend struct HttpsNetworkServerConnection;

    void onListenerReady(uint16_t port);
    void onAccepted(TlsNetworkConnection& connection);
    void onTlsReady(HttpsNetworkServerConnection& connection);
    void onTlsError(HttpsNetworkServerConnection& connection, Result result);
    void onTlsClosed(HttpsNetworkServerConnection& connection);
    void onHandshakeTimeout(HttpsNetworkServerConnection& connection, AsyncLoopTimeout::Result& result);
    void onDeferredClose(HttpsNetworkServerConnection& connection, AsyncLoopTimeout::Result& result);
    void onListenerError(Result result);
    void onTransportClose(HttpConnection& connection);

    [[nodiscard]] Result                        onTransportReuse(HttpConnection& connection);
    [[nodiscard]] Result                        unscheduleHandshakeTimeout(HttpsNetworkServerConnection& connection);
    void                                        rememberCloseFailure(Result result);
    void                                        cancelConnection(TlsNetworkConnection& connection);
    [[nodiscard]] HttpsNetworkServerConnection* find(TlsNetworkConnection& connection);
    [[nodiscard]] HttpsNetworkServerConnection* find(HttpConnection& connection);

    void reportError(Result result);

    HttpAsyncServer*    server   = nullptr;
    TlsNetworkListener* listener = nullptr;

    Span<HttpsNetworkServerConnection> connections;
    HttpsNetworkServerOptions          options;
    AsyncEventLoop*                    loop = nullptr;

    Result pendingCloseResult = Result(true);

    bool active = false;
};
} // namespace SC
