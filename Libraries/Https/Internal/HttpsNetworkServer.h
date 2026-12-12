// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#pragma once
#include "HttpsNetworkError.h"

#include "../../Http/HttpAsyncServer.h"
#include "../../Https/HttpsExport.h"
#include "../../Tls/Internal/TlsNetworkListener.h"

namespace SC
{
struct HttpsNetworkServerOptions
{
    StringSpan       address = "127.0.0.1";
    TlsServerOptions tls;
    TimeMs           handshakeTimeout = {30000};
};

struct HttpsNetworkServerTransport;

/// Caller-owned state pairing one HTTP connection slot with one Network.framework TLS connection slot.
struct HttpsNetworkServerConnection
{
    void setStorage(HttpConnection& httpConnection, TlsNetworkConnection& tlsConnection)
    {
        if (transport != nullptr)
            return;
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

/// Https adapter for caller-owned Network.framework listener and connection storage.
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
    /// Borrowed for the current request only. Never retain across slot reuse.
    [[nodiscard]] const TlsBackendInfo* getTlsInfo(const HttpConnection& connection) const;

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
