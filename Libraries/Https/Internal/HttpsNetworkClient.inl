// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT

namespace SC
{
HttpsNetworkClientTransport::HttpsNetworkClientTransport() {}

HttpsNetworkClientTransport::~HttpsNetworkClientTransport() { (void)close(); }

Result HttpsNetworkClientTransport::init(HttpAsyncClient& newClient, TlsNetworkConnection& newConnection)
{
    SC_TRY((client == nullptr)
               ? Result(true)
               : Result::Error(HttpsResultCategory, HttpsNetworkError::NetworkClientTransportAlreadyInitialized));
    SC_TRY((newConnection.getState() == TlsNetworkConnection::State::Idle)
               ? Result(true)
               : Result::Error(HttpsResultCategory, HttpsNetworkError::NetworkClientTransportConnectionNotIdle));
    SC_TRY(newConnection.claimTransport(this));
    auto rollbackConnection = MakeDeferred([&] { (void)newConnection.releaseTransport(this); });
    SC_TRY(newClient.claimTransport(this));
    auto rollback = MakeDeferred(
        [this, &newClient]
        {
            Result released = newClient.releaseTransport(this);
            httpsPreserveFirstError(pendingCloseResult, released);
            if (released)
            {
                client     = nullptr;
                connection = nullptr;
            }
        });
    client     = &newClient;
    connection = &newConnection;
    SC_TRY(
        client->setTransportPreflight({[this](const HttpURLParser& url) -> Result { return onPreflight(url); }}, this));
    SC_TRY(client->setExternalConnector(
        {[this](HttpAsyncClientExternalConnection& request) -> Result { return onConnect(request); }}, this));
    SC_TRY(client->setTransportClose({[this]() { closeTransport(); }}, this));
    rollback.disarm();
    rollbackConnection.disarm();
    return Result(true);
}

Result HttpsNetworkClientTransport::close()
{
    Result firstError  = pendingCloseResult;
    pendingCloseResult = Result(true);

    if (connection != nullptr and connection->getState() != TlsNetworkConnection::State::Idle and
        connection->canClose())
    {
        httpsPreserveFirstError(firstError, finalizeConnectionClose());
    }
    if (active or pendingStart)
    {
        httpsPreserveFirstError(
            firstError,
            Result::Error(HttpsResultCategory, HttpsNetworkError::NetworkClientTransportHTTPClientStillActive));
        return firstError;
    }
    if (connection != nullptr and connection->getState() != TlsNetworkConnection::State::Idle)
    {
        httpsPreserveFirstError(
            firstError,
            Result::Error(HttpsResultCategory, HttpsNetworkError::NetworkClientTransportNetworkConnectionHasNotClosed));
        return firstError;
    }

    httpsPreserveFirstError(firstError, unscheduleHandshakeTimeout());
    if (deferredClose.isActive())
    {
        httpsPreserveFirstError(firstError, deferredClose.unschedule(*eventLoop));
    }
    if (handshakeLoop != nullptr or deferredClose.isActive())
    {
        return firstError;
    }
    if (client != nullptr)
    {
        SC_TRY(client->releaseTransport(this));
        SC_TRY(connection->releaseTransport(this));
    }
    client      = nullptr;
    connection  = nullptr;
    httpStorage = nullptr;
    eventLoop   = nullptr;
    complete    = {};
    fail        = {};
    return firstError;
}

const TlsBackendInfo& HttpsNetworkClientTransport::getTlsInfo() const
{
    if (connection != nullptr and active)
    {
        return connection->getInfo();
    }
    static const TlsBackendInfo empty;
    return empty;
}

Result HttpsNetworkClientTransport::onPreflight(const HttpURLParser& url)
{
    SC_TRY((equalsIgnoreCaseASCII(url.protocol, "https"))
               ? Result(true)
               : Result::Error(HttpsResultCategory, HttpsNetworkError::NetworkClientTransportHttpsURLsAreSupported));
    SC_TRY(validateHttpsHostname(url.hostname, options.tls.verifyMode));
    SC_TRY((url.hostname.sizeInBytes() < sizeof(serverNameStorage))
               ? Result(true)
               : Result::Error(HttpsResultCategory, HttpsNetworkError::NetworkClientTransportServerNameTooLong));
    SC_TRY((options.tls.serverName.isEmpty() or equalsIgnoreCaseASCII(options.tls.serverName, url.hostname))
               ? Result(true)
               : Result::Error(HttpsResultCategory,
                               HttpsNetworkError::NetworkClientTransportTLSServerNameConflictsWithURLAuthority));
    SC_TRY((isHttp11ALPNPolicy(options.tls.alpnProtocols))
               ? Result(true)
               : Result::Error(HttpsResultCategory, HttpsNetworkError::NetworkClientTransportHttp11ALPNSupported));
    SC_TRY((not active or activeOptionsGeneration == optionsGeneration)
               ? Result(true)
               : Result::Error(HttpsResultCategory,
                               HttpsNetworkError::NetworkClientTransportOptionsChangedWhileTLSConnectionActive));
    if (active and port == url.port and
        equalsIgnoreCaseASCII(StringSpan::fromNullTerminated(serverNameStorage, StringEncoding::Ascii), url.hostname))
    {
        SC_TRY(connection->restartWritable());
    }
    return Result(true);
}

Result HttpsNetworkClientTransport::onConnect(HttpAsyncClientExternalConnection& request)
{
    SC_TRY((request.connection != nullptr and request.eventLoop != nullptr and request.url != nullptr)
               ? Result(true)
               : Result::Error(HttpsResultCategory,
                               HttpsNetworkError::NetworkClientTransportInvalidHTTPConnectionRequest));
    if (not connection->matches(*request.eventLoop, request.connection->buffersPool))
        return Result::Error(HttpsResultCategory,
                             HttpsNetworkError::NetworkClientTransportInvalidHTTPConnectionRequest);
    SC_TRY(onPreflight(*request.url));

    ::memset(serverNameStorage, 0, sizeof(serverNameStorage));
    ::memcpy(serverNameStorage, request.url->hostname.bytesWithoutTerminator(), request.url->hostname.sizeInBytes());
    port         = request.url->port;
    httpStorage  = request.connection;
    eventLoop    = request.eventLoop;
    complete     = move(request.complete);
    fail         = move(request.fail);
    pendingStart = true;

    if (connection->getState() != TlsNetworkConnection::State::Idle)
    {
        return Result(true);
    }
    return startPendingConnection();
}

Result HttpsNetworkClientTransport::startPendingConnection()
{
    SC_TRY((pendingStart and httpStorage != nullptr and eventLoop != nullptr)
               ? Result(true)
               : Result::Error(HttpsResultCategory, HttpsNetworkError::NetworkClientTransportNoPendingConnection));
    pendingStart = false;
    httpStorage->setTransportStreams(connection->readable(), connection->writable());

    connection->onReady.bind<HttpsNetworkClientTransport, &HttpsNetworkClientTransport::onReady>(*this);
    connection->onError.bind<HttpsNetworkClientTransport, &HttpsNetworkClientTransport::onError>(*this);
    connection->onClosed.bind<HttpsNetworkClientTransport, &HttpsNetworkClientTransport::onClosed>(*this);

    TlsClientOptions tlsOptions = options.tls;
    tlsOptions.serverName       = StringSpan::fromNullTerminated(serverNameStorage, StringEncoding::Ascii);
    tlsOptions.alpnProtocols    = {SC_HTTPS_HTTP11_PROTOCOLS, 1};
    const StringSpan endpoint   = options.endpointHost.isEmpty() ? tlsOptions.serverName : options.endpointHost;

    handshakeTimeout.callback.bind<HttpsNetworkClientTransport, &HttpsNetworkClientTransport::onHandshakeTimeout>(
        *this);
    const Result timer = handshakeTimeout.start(*eventLoop, options.handshakeTimeout);
    if (not timer)
    {
        httpStorage->resetTransportStreams();
        return timer;
    }
    handshakeLoop = eventLoop;

    Result started = connection->startClient(endpoint, port, tlsOptions, this);
    if (not started)
    {
        rememberCloseFailure(unscheduleHandshakeTimeout());
        httpStorage->resetTransportStreams();
        return started;
    }
    active                  = true;
    activeOptionsGeneration = optionsGeneration;
    return Result(true);
}

Result HttpsNetworkClientTransport::finalizeConnectionClose()
{
    SC_TRY((connection != nullptr)
               ? Result(true)
               : Result::Error(HttpsResultCategory, HttpsNetworkError::NetworkClientTransportNetworkConnectionMissing));
    SC_TRY(connection->close());
    active                  = false;
    activeOptionsGeneration = 0;
    return Result(true);
}

void HttpsNetworkClientTransport::rememberCloseFailure(Result result)
{
    httpsPreserveFirstError(pendingCloseResult, result);
}

void HttpsNetworkClientTransport::reportFailure(Result result)
{
    if (complete.isValid())
    {
        Function<void(Result)> callback = move(complete);
        callback(result);
    }
    else if (fail.isValid())
    {
        Function<void(Result)> callback = move(fail);
        callback(result);
    }
}

Result HttpsNetworkClientTransport::unscheduleHandshakeTimeout()
{
    if (handshakeLoop != nullptr)
    {
        SC_TRY(handshakeTimeout.unschedule(*handshakeLoop));
        handshakeLoop = nullptr;
    }
    return Result(true);
}

void HttpsNetworkClientTransport::closeTransport()
{
    complete     = {};
    fail         = {};
    pendingStart = false;
    rememberCloseFailure(unscheduleHandshakeTimeout());
    if (connection != nullptr and connection->getState() != TlsNetworkConnection::State::Idle)
    {
        rememberCloseFailure(connection->cancel());
    }
}

void HttpsNetworkClientTransport::onReady()
{
    Result result = unscheduleHandshakeTimeout();
    if (result)
    {
        result = validateNegotiatedHttp11(connection->getInfo());
    }
    if (complete.isValid())
    {
        Function<void(Result)> callback = move(complete);
        callback(result);
    }
}

void HttpsNetworkClientTransport::onError(Result result)
{
    rememberCloseFailure(unscheduleHandshakeTimeout());
    reportFailure(result);
}

void HttpsNetworkClientTransport::onClosed()
{
    deferredClose.callback.bind<HttpsNetworkClientTransport, &HttpsNetworkClientTransport::onDeferredClose>(*this);
    Result deferred = deferredClose.start(*eventLoop, TimeMs{0});
    if (not deferred)
    {
        pendingStart = false;
        rememberCloseFailure(deferred);
        reportFailure(deferred);
    }
}

void HttpsNetworkClientTransport::onDeferredClose(AsyncLoopTimeout::Result&)
{
    Result closed = finalizeConnectionClose();
    if (not closed)
    {
        pendingStart = false;
        rememberCloseFailure(closed);
        reportFailure(closed);
        return;
    }
    if (pendingStart)
    {
        Result started = startPendingConnection();
        if (not started and complete.isValid())
        {
            Function<void(Result)> callback = move(complete);
            callback(started);
        }
    }
}

void HttpsNetworkClientTransport::onHandshakeTimeout(AsyncLoopTimeout::Result& result)
{
    handshakeLoop = nullptr;
    if (result.isValid() and complete.isValid())
    {
        Function<void(Result)> callback = move(complete);
        callback(Result::Error(HttpsResultCategory, HttpsNetworkError::NetworkClientTransportTLSHandshakeTimedOut));
    }
}
} // namespace SC
