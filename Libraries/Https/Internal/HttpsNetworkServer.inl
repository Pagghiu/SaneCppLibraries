// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT

namespace SC
{
void HttpsNetworkServerConnection::onReady() { transport->onTlsReady(*this); }

void HttpsNetworkServerConnection::onError(Result result) { transport->onTlsError(*this, result); }

void HttpsNetworkServerConnection::onClosed() { transport->onTlsClosed(*this); }

void HttpsNetworkServerConnection::onHandshakeTimeout(AsyncLoopTimeout::Result& result)
{
    transport->onHandshakeTimeout(*this, result);
}

void HttpsNetworkServerConnection::onDeferredClose(AsyncLoopTimeout::Result& result)
{
    transport->onDeferredClose(*this, result);
}

HttpsNetworkServerTransport::HttpsNetworkServerTransport() {}

HttpsNetworkServerTransport::~HttpsNetworkServerTransport() { (void)close(); }

Result HttpsNetworkServerTransport::init(HttpAsyncServer& newServer, TlsNetworkListener& newListener,
                                         Span<HttpsNetworkServerConnection> newConnections)
{
    SC_TRY((server == nullptr)
               ? Result(true)
               : Result::Error(HttpsResultCategory, HttpsNetworkError::NetworkServerTransportAlreadyInitialized));
    SC_TRY((newConnections.sizeInElements() == newServer.getConnections().getNumTotalConnections() and
            newConnections.sizeInElements() == newListener.capacity())
               ? Result(true)
               : Result::Error(HttpsResultCategory,
                               HttpsNetworkError::NetworkServerTransportHTTPConnectionStorageMismatch));
    SC_TRY((not newConnections.empty())
               ? Result(true)
               : Result::Error(HttpsResultCategory, HttpsNetworkError::NetworkServerTransportConnectionStorageEmpty));
    SC_TRY((newListener.getState() == TlsNetworkListener::State::Idle)
               ? Result(true)
               : Result::Error(HttpsResultCategory, HttpsNetworkError::NetworkServerTransportListenerNotIdle));

    for (size_t idx = 0; idx < newConnections.sizeInElements(); ++idx)
    {
        SC_TRY((newConnections[idx].http != nullptr and newConnections[idx].tls != nullptr)
                   ? Result(true)
                   : Result::Error(HttpsResultCategory,
                                   HttpsNetworkError::NetworkServerTransportConnectionStorageMissing));
        // The pool exposes a non-const accessor even for identity checks.
        auto& pool = const_cast<HttpConnectionsPool&>(newServer.getConnections());
        if (newConnections[idx].transport or newConnections[idx].http != &pool.getConnectionAt(idx) or
            not newListener.matchesSlot(idx, *newConnections[idx].tls, newConnections[idx].http->buffersPool))
            return Result::Error(HttpsResultCategory,
                                 HttpsNetworkError::NetworkServerTransportHTTPConnectionStorageMismatch);
        SC_TRY((newConnections[idx].tls->getState() == TlsNetworkConnection::State::Idle)
                   ? Result(true)
                   : Result::Error(HttpsResultCategory, HttpsNetworkError::NetworkServerTransportTLSConnectionNotIdle));
        for (size_t previous = 0; previous < idx; ++previous)
        {
            SC_TRY((newConnections[previous].http != newConnections[idx].http and
                    newConnections[previous].tls != newConnections[idx].tls)
                       ? Result(true)
                       : Result::Error(HttpsResultCategory,
                                       HttpsNetworkError::NetworkServerTransportDuplicateConnectionStorage));
        }
    }
    SC_TRY(newListener.claimTransport(this));
    auto rollbackListener = MakeDeferred([&] { (void)newListener.releaseTransport(this); });
    SC_TRY(newServer.claimTransport(this));
    auto rollback = MakeDeferred(
        [this, &newServer, newConnections]() mutable
        {
            Result released = newServer.releaseTransport(this);
            httpsPreserveFirstError(pendingCloseResult, released);
            if (released)
            {
                for (HttpsNetworkServerConnection& connection : newConnections)
                    connection.transport = nullptr;
                server      = nullptr;
                listener    = nullptr;
                connections = {};
            }
        });
    for (HttpsNetworkServerConnection& connection : newConnections)
    {
        connection.transport = this;
    }

    server      = &newServer;
    listener    = &newListener;
    connections = newConnections;
    SC_TRY(server->setTransportReuse(
        {[this](HttpConnection& connection) -> Result { return onTransportReuse(connection); }}, this));
    SC_TRY(server->setTransportClose({[this](HttpConnection& connection) { onTransportClose(connection); }}, this));
    rollback.disarm();
    rollbackListener.disarm();
    return Result(true);
}

Result HttpsNetworkServerTransport::start(AsyncEventLoop& eventLoop, uint16_t port, TlsNetworkIdentity& identity)
{
    SC_TRY((server != nullptr and listener != nullptr)
               ? Result(true)
               : Result::Error(HttpsResultCategory, HttpsNetworkError::NetworkServerTransportNotInitialized));
    SC_TRY((not active) ? Result(true)
                        : Result::Error(HttpsResultCategory, HttpsNetworkError::NetworkServerTransportAlreadyStarted));
    SC_TRY((isHttp11ALPNPolicy(options.tls.alpnProtocols))
               ? Result(true)
               : Result::Error(HttpsResultCategory, HttpsNetworkError::NetworkServerTransportHttp11ALPNSupported));

    if (not listener->matches(eventLoop) or listener->getState() != TlsNetworkListener::State::Idle)
        return Result::Error(HttpsResultCategory, HttpsNetworkError::NetworkServerTransportListenerNotIdle);
    for (auto& connection : connections)
        if (connection.tls->getState() != TlsNetworkConnection::State::Idle or not connection.deferredClose.isFree() or
            not connection.handshakeTimeout.isFree())
            return Result::Error(HttpsResultCategory, HttpsNetworkError::NetworkServerTransportTLSConnectionNotIdle);
    if (server->isStarted() or server->getConnections().getNumTotalConnections() != connections.sizeInElements())
        return Result::Error(HttpsResultCategory,
                             HttpsNetworkError::NetworkServerTransportHTTPConnectionStorageMismatch);
    loop                 = &eventLoop;
    listener->onReady    = {[this](uint16_t boundPort) { onListenerReady(boundPort); }};
    listener->onAccepted = {[this](TlsNetworkConnection& connection) { onAccepted(connection); }};
    listener->onError    = {[this](Result result) { onListenerError(result); }};

    TlsServerOptions tlsOptions = options.tls;
    tlsOptions.alpnProtocols    = {SC_HTTPS_HTTP11_PROTOCOLS, 1};
    Result started              = listener->start(port, identity, tlsOptions, options.address, this);
    if (not started)
    {
        listener->onReady    = {};
        listener->onAccepted = {};
        listener->onError    = {};
        loop                 = nullptr;
        return started;
    }
    // Native notifications are delivered only when the caller drives the loop.
    // Leave HTTP stopped on synchronous identity, policy or bind failures.
    const Result attached = server->startExternal(eventLoop);
    if (not attached)
    {
        rememberCloseFailure(listener->cancel());
        return attached;
    }
    active = true;
    return Result(true);
}

Result HttpsNetworkServerTransport::stop()
{
    SC_TRY((active and server != nullptr and listener != nullptr)
               ? Result(true)
               : Result::Error(HttpsResultCategory, HttpsNetworkError::NetworkServerTransportServerNotStarted));
    SC_TRY(listener->cancel());
    SC_TRY(server->stop());
    active         = false;
    Result stopped = Result(true);
    for (HttpsNetworkServerConnection& connection : connections)
    {
        if (connection.tls->getState() != TlsNetworkConnection::State::Idle)
        {
            httpsPreserveFirstError(stopped, connection.tls->cancel());
        }
    }
    return stopped;
}

Result HttpsNetworkServerTransport::close()
{
    Result firstError  = pendingCloseResult;
    pendingCloseResult = Result(true);

    if (active)
    {
        httpsPreserveFirstError(
            firstError, Result::Error(HttpsResultCategory, HttpsNetworkError::NetworkServerTransportStopBeforeClose));
        return firstError;
    }
    if (listener != nullptr)
    {
        if (listener->getState() != TlsNetworkListener::State::Idle)
        {
            httpsPreserveFirstError(
                firstError,
                Result::Error(HttpsResultCategory, HttpsNetworkError::NetworkServerTransportCloseTLSListenerFirst));
            return firstError;
        }
    }
    for (HttpsNetworkServerConnection& connection : connections)
    {
        if (connection.tls != nullptr and connection.tls->getState() != TlsNetworkConnection::State::Idle and
            connection.tls->canClose())
        {
            httpsPreserveFirstError(firstError, connection.tls->close());
        }
        if (connection.tls != nullptr and connection.tls->getState() != TlsNetworkConnection::State::Idle)
        {
            httpsPreserveFirstError(
                firstError, Result::Error(HttpsResultCategory,
                                          HttpsNetworkError::NetworkServerTransportTLSCancellationBarrierIncomplete));
            return firstError;
        }
    }
    for (HttpsNetworkServerConnection& connection : connections)
    {
        httpsPreserveFirstError(firstError, unscheduleHandshakeTimeout(connection));
        if (connection.deferredClose.isActive())
        {
            httpsPreserveFirstError(firstError, connection.deferredClose.unschedule(*connection.loop));
        }
        if (connection.handshakeTimeout.isActive() or connection.deferredClose.isActive())
        {
            return firstError;
        }
    }
    if (server != nullptr)
    {
        SC_TRY(server->releaseTransport(this));
        SC_TRY(listener->releaseTransport(this));
    }
    for (HttpsNetworkServerConnection& connection : connections)
    {
        connection.transport = nullptr;
        connection.loop      = nullptr;
    }
    server      = nullptr;
    listener    = nullptr;
    connections = {};
    loop        = nullptr;
    onReady     = {};
    onError     = {};
    return firstError;
}

uint16_t HttpsNetworkServerTransport::getPort() const { return listener == nullptr ? 0 : listener->getPort(); }

const TlsBackendInfo* HttpsNetworkServerTransport::getTlsInfo(const HttpConnection& connection) const
{
    for (const auto& slot : connections)
        if (active and slot.http == &connection and slot.tls->getState() == TlsNetworkConnection::State::Ready)
            return &slot.tls->getInfo();
    return nullptr;
}

void HttpsNetworkServerTransport::onListenerReady(uint16_t port)
{
    if (onReady.isValid())
    {
        onReady(port);
    }
}

void HttpsNetworkServerTransport::onAccepted(TlsNetworkConnection& tlsConnection)
{
    HttpsNetworkServerConnection* connection = find(tlsConnection);
    if (connection == nullptr)
    {
        reportError(Result::Error(HttpsResultCategory,
                                  HttpsNetworkError::NetworkServerTransportAcceptedTLSConnectionStorageMissing));
        cancelConnection(tlsConnection);
        return;
    }
    connection->loop = loop;
    tlsConnection.onReady.bind<HttpsNetworkServerConnection, &HttpsNetworkServerConnection::onReady>(*connection);
    tlsConnection.onError.bind<HttpsNetworkServerConnection, &HttpsNetworkServerConnection::onError>(*connection);
    tlsConnection.onClosed.bind<HttpsNetworkServerConnection, &HttpsNetworkServerConnection::onClosed>(*connection);
    connection->handshakeTimeout.callback
        .bind<HttpsNetworkServerConnection, &HttpsNetworkServerConnection::onHandshakeTimeout>(*connection);
    Result timeout = connection->handshakeTimeout.start(*loop, options.handshakeTimeout);
    if (not timeout)
    {
        reportError(timeout);
        cancelConnection(tlsConnection);
    }
}

void HttpsNetworkServerTransport::onTlsReady(HttpsNetworkServerConnection& connection)
{
    Result timeout = unscheduleHandshakeTimeout(connection);
    if (not timeout)
    {
        rememberCloseFailure(timeout);
        reportError(timeout);
        cancelConnection(*connection.tls);
        return;
    }
    Result protocol = validateNegotiatedHttp11(connection.tls->getInfo());
    if (not protocol)
    {
        reportError(protocol);
        cancelConnection(*connection.tls);
        return;
    }
    Result accepted =
        server->acceptExternalConnection(*connection.http, connection.tls->readable(), connection.tls->writable());
    if (not accepted)
    {
        reportError(accepted);
        cancelConnection(*connection.tls);
    }
}

void HttpsNetworkServerTransport::onTlsError(HttpsNetworkServerConnection& connection, Result result)
{
    rememberCloseFailure(unscheduleHandshakeTimeout(connection));
    reportError(result);
}

void HttpsNetworkServerTransport::onTlsClosed(HttpsNetworkServerConnection& connection)
{
    Result timeout = unscheduleHandshakeTimeout(connection);
    rememberCloseFailure(timeout);
    if (not timeout)
    {
        reportError(timeout);
    }
    connection.deferredClose.callback
        .bind<HttpsNetworkServerConnection, &HttpsNetworkServerConnection::onDeferredClose>(connection);
    Result deferred = connection.deferredClose.start(*connection.loop, TimeMs{0});
    if (not deferred)
    {
        rememberCloseFailure(deferred);
        reportError(deferred);
    }
}

void HttpsNetworkServerTransport::onHandshakeTimeout(HttpsNetworkServerConnection& connection,
                                                     AsyncLoopTimeout::Result&     result)
{
    if (result.isValid())
    {
        reportError(Result::Error(HttpsResultCategory, HttpsNetworkError::NetworkServerTransportTLSHandshakeTimedOut));
        cancelConnection(*connection.tls);
    }
}

void HttpsNetworkServerTransport::onDeferredClose(HttpsNetworkServerConnection& connection, AsyncLoopTimeout::Result&)
{
    Result closed = connection.tls->close();
    if (not closed)
    {
        rememberCloseFailure(closed);
        reportError(closed);
    }
}

void HttpsNetworkServerTransport::onListenerError(Result result) { reportError(result); }

void HttpsNetworkServerTransport::onTransportClose(HttpConnection& httpConnection)
{
    HttpsNetworkServerConnection* connection = find(httpConnection);
    if (connection != nullptr and connection->tls->getState() != TlsNetworkConnection::State::Idle)
    {
        cancelConnection(*connection->tls);
    }
}

Result HttpsNetworkServerTransport::onTransportReuse(HttpConnection& httpConnection)
{
    HttpsNetworkServerConnection* connection = find(httpConnection);
    SC_TRY((connection != nullptr)
               ? Result(true)
               : Result::Error(HttpsResultCategory,
                               HttpsNetworkError::NetworkServerTransportHTTPConnectionStorageMissing));
    return connection->tls->restartWritable();
}

Result HttpsNetworkServerTransport::unscheduleHandshakeTimeout(HttpsNetworkServerConnection& connection)
{
    if (connection.handshakeTimeout.isActive())
    {
        SC_TRY(connection.handshakeTimeout.unschedule(*connection.loop));
    }
    return Result(true);
}

void HttpsNetworkServerTransport::rememberCloseFailure(Result result)
{
    httpsPreserveFirstError(pendingCloseResult, result);
}

void HttpsNetworkServerTransport::cancelConnection(TlsNetworkConnection& connection)
{
    Result cancelled = connection.cancel();
    rememberCloseFailure(cancelled);
    if (not cancelled)
    {
        reportError(cancelled);
    }
}

HttpsNetworkServerConnection* HttpsNetworkServerTransport::find(TlsNetworkConnection& tlsConnection)
{
    for (HttpsNetworkServerConnection& connection : connections)
    {
        if (connection.tls == &tlsConnection)
        {
            return &connection;
        }
    }
    return nullptr;
}

HttpsNetworkServerConnection* HttpsNetworkServerTransport::find(HttpConnection& httpConnection)
{
    for (HttpsNetworkServerConnection& connection : connections)
    {
        if (connection.http == &httpConnection)
        {
            return &connection;
        }
    }
    return nullptr;
}

void HttpsNetworkServerTransport::reportError(Result result)
{
    if (onError.isValid())
    {
        onError(result);
    }
}
} // namespace SC
