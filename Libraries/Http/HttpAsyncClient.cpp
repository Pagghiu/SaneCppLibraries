// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#include "HttpAsyncClient.h"
#include "HttpURLParser.h"
#include "HttpWebSocket.h"
#include "Internal/HttpStringIterator.h"

#include "../AsyncStreams/ZLibTransformStreams.h"

#include <string.h>

namespace SC
{
Result HttpAsyncClient::checkTransportQuiescence() const
{
    return (state == State::Idle and currentRequest == nullptr and not hasOpenConnection and not webSocketUpgraded and
            not reconnectCloseInProgress and not reconnectPending and reconnectClosuresPending == 0 and
            transportCallbackDepth == 0 and connectAsync.isFree() and
            (connection == nullptr or
             (not connection->socket.isValid() and connection->readableSocketStream.request.isFree() and
              connection->writableSocketStream.request.isFree())))
               ? Result(true)
               : Result::Error(HttpResultCategory, HttpError::TransportMutationRequiresQuiescence);
}

Result HttpAsyncClient::checkTransportMutation(const void* owner) const
{
    SC_TRY((owner == transportOwner) ? Result(true)
                                     : Result::Error(HttpResultCategory, HttpError::TransportOwnerMismatch));
    return checkTransportQuiescence();
}

Result HttpAsyncClient::claimTransport(const void* owner)
{
    SC_TRY(owner != nullptr ? Result(true) : Result::Error(HttpResultCategory, HttpError::TransportOwnerRequired));
    SC_TRY(transportOwner == nullptr ? Result(true)
                                     : Result::Error(HttpResultCategory, HttpError::TransportAlreadyClaimed));
    SC_TRY(checkTransportQuiescence());
    SC_TRY((not transportPreflight.isValid() and not externalConnector.isValid() and not transportSetup.isValid() and
            not transportShutdown.isValid() and not transportClose.isValid())
               ? Result(true)
               : Result::Error(HttpResultCategory, HttpError::TransportHooksAlreadyConfigured));
    transportOwner = owner;
    return Result(true);
}

Result HttpAsyncClient::clearTransportSetup(const void* owner)
{
    SC_TRY(checkTransportMutation(owner));
    transportPreflight = {};
    externalConnector  = {};
    transportSetup     = {};
    transportShutdown  = {};
    transportClose     = {};
    return Result(true);
}

Result HttpAsyncClient::releaseTransport(const void* owner)
{
    SC_TRY(owner != nullptr ? Result(true) : Result::Error(HttpResultCategory, HttpError::TransportOwnerRequired));
    SC_TRY(clearTransportSetup(owner));
    transportOwner = nullptr;
    return Result(true);
}

Result HttpAsyncClient::init(HttpConnectionBase& storage)
{
    connection = &storage;
    connection->readableSocketStream.setAutoDestroy(false);
    connection->writableSocketStream.setAutoDestroy(false);
    connectAsync.callback.bind<HttpAsyncClient, &HttpAsyncClient::onConnected>(*this);
    return Result(true);
}

Result HttpAsyncClient::close()
{
    if (state == State::Closing)
        return Result(true);
    if (not connectAsync.isFree() and not connectAsync.isCancelling())
        SC_TRY(connectAsync.stop(*eventLoop));
    state = State::Closing;
    detachResponseDecompression();
    if (currentRequest != nullptr and responseDelivered)
        response.failBodyStream(Result::Error(HttpResultCategory, HttpError::ClientClosed));
    response.abortBodyStream();
    closeConnection();
    state             = State::Idle;
    currentRequest    = nullptr;
    webSocketUpgraded = false;
    request.reset();
    return Result(true);
}

Result HttpAsyncClient::start(AsyncEventLoop& loop, HttpParser::Method method, StringSpan url, bool keepAlive)
{
    RequestPreset preset;
    preset.method    = method;
    preset.url       = url;
    preset.keepAlive = keepAlive;
    preset.autoSend  = false;
    return startRequest(loop, preset);
}

Result HttpAsyncClient::sendRequest(AsyncEventLoop& loop, const RequestOptions& options)
{
    RequestPreset preset;
    preset.method    = options.method;
    preset.url       = options.url;
    preset.keepAlive = options.keepAlive;
    preset.autoSend  = true;
    preset.headers   = options.headers;

    switch (options.bodyMode)
    {
    case RequestOptions::BodyMode::None: break;
    case RequestOptions::BodyMode::Span:
        preset.bodyMode = RequestPreset::BodyMode::Span;
        preset.bodySpan = options.body;
        break;
    case RequestOptions::BodyMode::Stream:
        if (options.bodyStream == nullptr)
            return Result::Error(HttpResultCategory, HttpError::ClientBodyStreamMissing);
        preset.bodyMode      = RequestPreset::BodyMode::Stream;
        preset.bodyStream    = options.bodyStream;
        preset.contentLength = options.bodyLength;
        break;
    case RequestOptions::BodyMode::Multipart:
        if (options.multipartWriter == nullptr)
            return Result::Error(HttpResultCategory, HttpError::MultipartWriterMissing);
        preset.bodyMode        = RequestPreset::BodyMode::Multipart;
        preset.multipartWriter = options.multipartWriter;
        break;
    }

    return startRequest(loop, preset);
}

Result HttpAsyncClient::get(AsyncEventLoop& loop, StringSpan url, bool keepAlive)
{
    RequestOptions options;
    options.setRequest(HttpParser::Method::HttpGET, url, keepAlive);
    return sendRequest(loop, options);
}

Result HttpAsyncClient::head(AsyncEventLoop& loop, StringSpan url, bool keepAlive)
{
    RequestOptions options;
    options.setRequest(HttpParser::Method::HttpHEAD, url, keepAlive);
    return sendRequest(loop, options);
}

Result HttpAsyncClient::options(AsyncEventLoop& loop, StringSpan url, bool keepAlive)
{
    RequestOptions options;
    options.setRequest(HttpParser::Method::HttpOPTIONS, url, keepAlive);
    return sendRequest(loop, options);
}

Result HttpAsyncClient::deleteRequest(AsyncEventLoop& loop, StringSpan url, bool keepAlive)
{
    RequestOptions options;
    options.setRequest(HttpParser::Method::HttpDELETE, url, keepAlive);
    return sendRequest(loop, options);
}

Result HttpAsyncClient::put(AsyncEventLoop& loop, StringSpan url, Span<const char> body, bool keepAlive)
{
    RequestOptions options;
    options.setRequest(HttpParser::Method::HttpPUT, url, keepAlive).setBody(body);
    return sendRequest(loop, options);
}

Result HttpAsyncClient::post(AsyncEventLoop& loop, StringSpan url, Span<const char> body, bool keepAlive)
{
    RequestOptions options;
    options.setRequest(HttpParser::Method::HttpPOST, url, keepAlive).setBody(body);
    return sendRequest(loop, options);
}

Result HttpAsyncClient::patch(AsyncEventLoop& loop, StringSpan url, Span<const char> body, bool keepAlive)
{
    RequestOptions options;
    options.setRequest(HttpParser::Method::HttpPATCH, url, keepAlive).setBody(body);
    return sendRequest(loop, options);
}

Result HttpAsyncClient::postMultipart(AsyncEventLoop& loop, StringSpan url, HttpMultipartWriter& writer, bool keepAlive)
{
    RequestOptions options;
    options.setRequest(HttpParser::Method::HttpPOST, url, keepAlive).setMultipart(writer);
    return sendRequest(loop, options);
}

Result HttpAsyncClient::startRequest(AsyncEventLoop& loop, const RequestPreset& preset)
{
    if (connection == nullptr)
        return Result::Error(HttpResultCategory, HttpError::ClientNotInitialized);
    if (webSocketUpgraded)
        return Result::Error(HttpResultCategory, HttpError::ClientConnectionUpgraded);

    if (state != State::Idle or currentRequest != nullptr or not connectAsync.isFree() or
        (not hasOpenConnection and (not connection->readableSocketStream.request.isFree() or
                                    not connection->writableSocketStream.request.isFree())))
        return Result::Error(HttpResultCategory, HttpError::ClientRequestInProgress);
    eventLoop = &loop;
    return startPreparedRequest(preset);
}

Result HttpAsyncClient::startPreparedRequest(const RequestPreset& preset)
{
    currentPreset     = preset;
    currentRequest    = &request;
    responseDelivered = false;

    Result prepared = prepareRequest(currentPreset);
    if (not prepared)
    {
        response.abortBodyStream();
        currentRequest = nullptr;
        return prepared;
    }
    Result connected = ensureConnected();
    if (not connected and currentRequest != nullptr)
    {
        (void)close();
    }
    return connected;
}

Result HttpAsyncClient::detachWebSocketTransport(HttpWebSocketTransportView& transport)
{
    if (connection == nullptr)
        return Result::Error(HttpResultCategory, HttpError::ClientNotInitialized);
    if (not response.hasReceivedHeaders())
        return Result::Error(HttpResultCategory, HttpError::ClientUpgradeHeadersMissing);
    if (response.getParser().statusCode != 101)
        return Result::Error(HttpResultCategory, HttpError::ClientUpgradeStatusInvalid);

    transport.readableStream = &connection->getReadableTransportStream();
    transport.writableStream = &connection->getWritableTransportStream();
    transport.buffersPool    = &connection->buffersPool;

    (void)connection->getReadableTransportStream()
        .eventData.removeListener<HttpAsyncClient, &HttpAsyncClient::onResponseData>(*this);
    (void)connection->getReadableTransportStream()
        .eventData.removeListener<HttpAsyncClient, &HttpAsyncClient::onResponseBodyData>(*this);
    (void)connection->getReadableTransportStream()
        .eventError.removeListener<HttpAsyncClient, &HttpAsyncClient::onReadableError>(*this);
    (void)connection->getWritableTransportStream()
        .eventError.removeListener<HttpAsyncClient, &HttpAsyncClient::onWritableError>(*this);
    (void)connection->getReadableTransportStream()
        .eventEnd.removeListener<HttpAsyncClient, &HttpAsyncClient::onReadableEnd>(*this);
    (void)connection->pipeline.eventError.removeListener<HttpAsyncClient, &HttpAsyncClient::onPipelineError>(*this);
    (void)connection->pipeline.unpipe();

    hasOpenConnection = false;
    currentProtocol   = {};
    currentHost       = {};
    currentPort       = 0;
    webSocketUpgraded = true;
    return Result(true);
}

Result HttpAsyncClient::prepareRequest(const RequestPreset& preset)
{
    response.reset(connection->getHeaderMemory());
    SC_TRY(
        response.initBodyStream(connection->buffersPool, {[this]() -> Result { return onResponseBodyStreamRead(); }}));

    SC_TRY(currentURL.parse(preset.url));
    const bool isHttp  = HttpStringIterator::equalsIgnoreCase(currentURL.protocol, "http");
    const bool isHttps = HttpStringIterator::equalsIgnoreCase(currentURL.protocol, "https");
    if (not isHttp and not isHttps)
        return Result::Error(HttpResultCategory, HttpError::UnsupportedProtocol);
    if (not currentURL.username.isEmpty() or not currentURL.password.isEmpty())
        return Result::Error(HttpResultCategory, HttpError::ClientUserInfoUnsupported);
    if (transportPreflight.isValid())
    {
        transportCallbackDepth++;
        Result preflight = transportPreflight(currentURL);
        transportCallbackDepth--;
        SC_TRY(preflight);
    }
    return Result(true);
}

bool HttpAsyncClient::canReuseConnectionFor(StringSpan protocol, StringSpan host, uint16_t port) const
{
    return hasOpenConnection and currentPort == port and currentProtocol == protocol and currentHost == host;
}

Result HttpAsyncClient::ensureConnected()
{
    if (not hasOpenConnection)
    {
        return externalConnector.isValid() ? beginExternalConnection() : beginSocketConnection();
    }
    if (canReuseConnectionFor(currentURL.protocol, currentURL.host, currentURL.port))
    {
        if (&connection->getWritableTransportStream() == &connection->writableSocketStream)
        {
            SC_TRY(connection->writableSocketStream.init(connection->buffersPool, *eventLoop, connection->socket));
        }
        SC_TRY(beginResponseRead());
        return beginRequestSend();
    }

    return closeConnectionForReconnect();
}

Result HttpAsyncClient::closeConnectionForReconnect()
{
    reconnectPending = true;
    state            = State::Connecting;

    if (transportShutdown.isValid())
    {
        Function<void(Result)> complete = {[this, generation = transportGeneration](Result result)
                                           {
                                               if (generation == transportGeneration)
                                                   onReconnectTransportShutdown(result);
                                           }};
        transportCallbackDepth++;
        Result shutdown = transportShutdown(move(complete));
        transportCallbackDepth--;
        if (not shutdown)
        {
            reconnectPending = false;
            state            = State::Idle;
        }
        return shutdown;
    }
    return beginReconnectClose();
}

Result HttpAsyncClient::beginReconnectClose()
{
    if (not reconnectPending)
        return Result::Error(HttpResultCategory, HttpError::ClientReconnectNotPending);
    reconnectCloseInProgress = true;
    reconnectClosuresPending = 0;

    reconnectReadableStream = &connection->getReadableTransportStream();
    reconnectWritableStream = &connection->getWritableTransportStream();
    reconnectSocketReadableStream =
        reconnectReadableStream != &connection->readableSocketStream ? &connection->readableSocketStream : nullptr;
    reconnectSocketWritableStream =
        reconnectWritableStream != &connection->writableSocketStream ? &connection->writableSocketStream : nullptr;

    if (not reconnectReadableStream->hasBeenDestroyed())
    {
        const bool added = reconnectReadableStream->eventClose
                               .addListener<HttpAsyncClient, &HttpAsyncClient::onReconnectReadableClosed>(*this);
        if (not added)
        {
            clearReconnectCloseListeners();
            return Result::Error(HttpResultCategory, HttpError::ClientReconnectListenerUnavailable);
        }
        reconnectClosuresPending++;
    }
    if (not reconnectWritableStream->hasBeenDestroyed())
    {
        const bool added = reconnectWritableStream->eventClose
                               .addListener<HttpAsyncClient, &HttpAsyncClient::onReconnectWritableClosed>(*this);
        if (not added)
        {
            clearReconnectCloseListeners();
            return Result::Error(HttpResultCategory, HttpError::ClientReconnectListenerUnavailable);
        }
        reconnectClosuresPending++;
    }
    if (reconnectSocketReadableStream != nullptr and not reconnectSocketReadableStream->hasBeenDestroyed())
    {
        const bool added = reconnectSocketReadableStream->eventClose
                               .addListener<HttpAsyncClient, &HttpAsyncClient::onReconnectSocketReadableClosed>(*this);
        if (not added)
        {
            clearReconnectCloseListeners();
            return Result::Error(HttpResultCategory, HttpError::ClientReconnectListenerUnavailable);
        }
        reconnectClosuresPending++;
    }
    if (reconnectSocketWritableStream != nullptr and not reconnectSocketWritableStream->hasBeenDestroyed())
    {
        const bool added = reconnectSocketWritableStream->eventClose
                               .addListener<HttpAsyncClient, &HttpAsyncClient::onReconnectSocketWritableClosed>(*this);
        if (not added)
        {
            clearReconnectCloseListeners();
            return Result::Error(HttpResultCategory, HttpError::ClientReconnectListenerUnavailable);
        }
        reconnectClosuresPending++;
    }

    closeConnection(true);
    reconnectCloseInProgress = false;
    return continueReconnectAfterClose();
}

void HttpAsyncClient::onReconnectTransportShutdown(Result result)
{
    if (not reconnectPending)
    {
        return;
    }
    if (not result)
    {
        fail(result);
        return;
    }

    Result closeResult = beginReconnectClose();
    if (not closeResult)
    {
        fail(closeResult);
    }
}

Result HttpAsyncClient::continueReconnectAfterClose()
{
    if (not reconnectPending or reconnectClosuresPending != 0)
    {
        return Result(true);
    }
    reconnectPending              = false;
    reconnectReadableStream       = nullptr;
    reconnectWritableStream       = nullptr;
    reconnectSocketReadableStream = nullptr;
    reconnectSocketWritableStream = nullptr;
    return externalConnector.isValid() ? beginExternalConnection() : beginSocketConnection();
}

void HttpAsyncClient::clearReconnectCloseListeners()
{
    if (reconnectReadableStream != nullptr)
    {
        (void)reconnectReadableStream->eventClose
            .removeListener<HttpAsyncClient, &HttpAsyncClient::onReconnectReadableClosed>(*this);
    }
    if (reconnectWritableStream != nullptr)
    {
        (void)reconnectWritableStream->eventClose
            .removeListener<HttpAsyncClient, &HttpAsyncClient::onReconnectWritableClosed>(*this);
    }
    if (reconnectSocketReadableStream != nullptr)
    {
        (void)reconnectSocketReadableStream->eventClose
            .removeListener<HttpAsyncClient, &HttpAsyncClient::onReconnectSocketReadableClosed>(*this);
    }
    if (reconnectSocketWritableStream != nullptr)
    {
        (void)reconnectSocketWritableStream->eventClose
            .removeListener<HttpAsyncClient, &HttpAsyncClient::onReconnectSocketWritableClosed>(*this);
    }
    reconnectClosuresPending      = 0;
    reconnectCloseInProgress      = false;
    reconnectPending              = false;
    reconnectReadableStream       = nullptr;
    reconnectWritableStream       = nullptr;
    reconnectSocketReadableStream = nullptr;
    reconnectSocketWritableStream = nullptr;
}

void HttpAsyncClient::onReconnectReadableClosed()
{
    if (reconnectReadableStream != nullptr)
    {
        (void)reconnectReadableStream->eventClose
            .removeListener<HttpAsyncClient, &HttpAsyncClient::onReconnectReadableClosed>(*this);
    }
    if (reconnectClosuresPending > 0)
    {
        reconnectClosuresPending--;
    }
    if (not reconnectCloseInProgress)
    {
        Result result = continueReconnectAfterClose();
        if (not result)
        {
            fail(result);
        }
    }
}

void HttpAsyncClient::onReconnectWritableClosed()
{
    if (reconnectWritableStream != nullptr)
    {
        (void)reconnectWritableStream->eventClose
            .removeListener<HttpAsyncClient, &HttpAsyncClient::onReconnectWritableClosed>(*this);
    }
    if (reconnectClosuresPending > 0)
    {
        reconnectClosuresPending--;
    }
    if (not reconnectCloseInProgress)
    {
        Result result = continueReconnectAfterClose();
        if (not result)
        {
            fail(result);
        }
    }
}

void HttpAsyncClient::onReconnectSocketReadableClosed()
{
    if (reconnectSocketReadableStream != nullptr)
    {
        (void)reconnectSocketReadableStream->eventClose
            .removeListener<HttpAsyncClient, &HttpAsyncClient::onReconnectSocketReadableClosed>(*this);
        reconnectSocketReadableStream = nullptr;
    }
    if (reconnectClosuresPending > 0)
    {
        reconnectClosuresPending--;
    }
    if (not reconnectCloseInProgress)
    {
        Result result = continueReconnectAfterClose();
        if (not result)
        {
            fail(result);
        }
    }
}

void HttpAsyncClient::onReconnectSocketWritableClosed()
{
    if (reconnectSocketWritableStream != nullptr)
    {
        (void)reconnectSocketWritableStream->eventClose
            .removeListener<HttpAsyncClient, &HttpAsyncClient::onReconnectSocketWritableClosed>(*this);
        reconnectSocketWritableStream = nullptr;
    }
    if (reconnectClosuresPending > 0)
    {
        reconnectClosuresPending--;
    }
    if (not reconnectCloseInProgress)
    {
        Result result = continueReconnectAfterClose();
        if (not result)
        {
            fail(result);
        }
    }
}

Result HttpAsyncClient::beginExternalConnection()
{
    state           = State::Connecting;
    transportActive = true;

    HttpAsyncClientExternalConnection externalConnection;
    externalConnection.connection = connection;
    externalConnection.eventLoop  = eventLoop;
    externalConnection.url        = &currentURL;
    externalConnection.complete   = {[this, generation = transportGeneration](Result result)
                                     {
                                       if (generation == transportGeneration)
                                           completeTransportSetup(result);
                                   }};
    externalConnection.fail       = {[this, generation = transportGeneration](Result result)
                                     {
                                   if (generation == transportGeneration)
                                       fail(result);
                               }};

    transportCallbackDepth++;
    Result result = externalConnector(externalConnection);
    transportCallbackDepth--;
    if (not result)
    {
        response.abortBodyStream();
        closeConnection();
        state          = State::Idle;
        currentRequest = nullptr;
        request.reset();
    }
    return result;
}

Result HttpAsyncClient::beginSocketConnection()
{
    char       addressBuffer[256];
    Span<char> ipAddress = {addressBuffer};
    SC_TRY(SocketDNS::resolveDNS(currentURL.hostname, ipAddress));

    SocketIPAddress remoteAddress;
    SC_TRY(remoteAddress.fromAddressPort({ipAddress, true, StringEncoding::Ascii}, currentURL.port));
    SC_TRY(eventLoop->createAsyncTCPSocket(remoteAddress.getAddressFamily(), connection->socket));

    state           = State::Connecting;
    transportActive = true;
    return connectAsync.start(*eventLoop, connection->socket, remoteAddress);
}

void HttpAsyncClient::onConnected(AsyncSocketConnect::Result& result)
{
    if (state != State::Connecting)
        return;
    if (not result.isValid())
    {
        fail(result.isValid());
        return;
    }

    Result readInit = connection->readableSocketStream.init(connection->buffersPool, *eventLoop, connection->socket);
    if (not readInit)
    {
        fail(readInit);
        return;
    }
    Result writeInit = connection->writableSocketStream.init(connection->buffersPool, *eventLoop, connection->socket);
    if (not writeInit)
    {
        fail(writeInit);
        return;
    }
    connection->resetTransportStreams();

    if (transportSetup.isValid())
    {
        HttpAsyncClientTransportSetup setup;
        setup.connection = connection;
        setup.eventLoop  = eventLoop;
        setup.url        = &currentURL;
        setup.complete   = {[this, generation = transportGeneration](Result setupResult)
                            {
                              if (generation == transportGeneration)
                                  completeTransportSetup(setupResult);
                          }};
        setup.fail       = {[this, generation = transportGeneration](Result transportError)
                            {
                          if (generation == transportGeneration)
                              fail(transportError);
                      }};

        Result nativeSocket = connection->socket.get(setup.nativeSocket,
                                                     Result::Error(HttpResultCategory, HttpError::ClientSocketInvalid));
        if (not nativeSocket)
        {
            fail(nativeSocket);
            return;
        }

        transportCallbackDepth++;
        Result setupResult = transportSetup(setup);
        transportCallbackDepth--;
        if (not setupResult)
        {
            fail(setupResult);
        }
        return;
    }

    if (HttpStringIterator::equalsIgnoreCase(currentURL.protocol, "https"))
    {
        fail(Result::Error(HttpResultCategory, HttpError::ClientHttpsTransportMissing));
        return;
    }

    completeTransportSetup(Result(true));
}

Result HttpAsyncClient::rememberConnectedOrigin()
{
    const size_t protocolLen = currentURL.protocol.sizeInBytes();
    if (protocolLen >= sizeof(currentProtocolStorage))
        return Result::Error(HttpResultCategory, HttpError::ClientProtocolStorageTooSmall);

    const size_t hostLen = currentURL.host.sizeInBytes();
    if (hostLen >= sizeof(currentHostStorage))
        return Result::Error(HttpResultCategory, HttpError::ClientHostStorageTooSmall);

    ::memset(currentProtocolStorage, 0, sizeof(currentProtocolStorage));
    ::memcpy(currentProtocolStorage, currentURL.protocol.bytesWithoutTerminator(), protocolLen);
    currentProtocol = StringSpan::fromNullTerminated(currentProtocolStorage, StringEncoding::Ascii);

    ::memset(currentHostStorage, 0, sizeof(currentHostStorage));
    ::memcpy(currentHostStorage, currentURL.host.bytesWithoutTerminator(), hostLen);
    currentHost = StringSpan::fromNullTerminated(currentHostStorage, StringEncoding::Ascii);
    currentPort = currentURL.port;
    return Result(true);
}

void HttpAsyncClient::completeTransportSetup(Result result)
{
    if (state != State::Connecting or connection == nullptr or reconnectPending)
    {
        return;
    }
    if (not result)
    {
        fail(result);
        return;
    }

    const bool addedReadableError =
        connection->getReadableTransportStream()
            .eventError.addListener<HttpAsyncClient, &HttpAsyncClient::onReadableError>(*this);
    const bool addedWritableError =
        connection->getWritableTransportStream()
            .eventError.addListener<HttpAsyncClient, &HttpAsyncClient::onWritableError>(*this);
    const bool addedReadableEnd =
        connection->getReadableTransportStream().eventEnd.addListener<HttpAsyncClient, &HttpAsyncClient::onReadableEnd>(
            *this);
    const bool addedPipelineError =
        connection->pipeline.eventError.addListener<HttpAsyncClient, &HttpAsyncClient::onPipelineError>(*this);
    if (not addedReadableError or not addedWritableError or not addedReadableEnd or not addedPipelineError)
    {
        fail(Result::Error(HttpResultCategory, HttpError::ClientResponseListenerUnavailable));
        return;
    }

    Result origin = rememberConnectedOrigin();
    if (not origin)
    {
        fail(origin);
        return;
    }

    hasOpenConnection = true;

    Result responseStart = beginResponseRead();
    if (not responseStart)
    {
        fail(responseStart);
        return;
    }
    Result sendResult = beginRequestSend();
    if (not sendResult)
    {
        fail(sendResult);
    }
}

Result HttpAsyncClient::beginResponseRead()
{
    const bool addedResponseData = connection->getReadableTransportStream()
                                       .eventData.addListener<HttpAsyncClient, &HttpAsyncClient::onResponseData>(*this);
    if (not addedResponseData)
        return Result::Error(HttpResultCategory, HttpError::ClientResponseListenerUnavailable);
    if (connection->getReadableTransportStream().canStart())
    {
        SC_TRY(connection->getReadableTransportStream().start());
    }
    else
    {
        connection->getReadableTransportStream().resumeReading();
    }
    state = State::Sending;
    return Result(true);
}

Result HttpAsyncClient::beginRequestSend()
{
    request.setWritableStream(connection->getWritableTransportStream());
    request.setHeaderMemory(connection->getHeaderMemory());
    request.reset();
    request.setKeepAlive(currentPreset.keepAlive);
    request.setDefaultHost(currentURL.host);
    request.internalHeadersSentCallback = {[this](AsyncBufferView::ID bufferID) { onHeadersBufferWritten(bufferID); }};

    SC_TRY(request.startRequest(currentPreset.method, currentURL.path));

    switch (currentPreset.bodyMode)
    {
    case RequestPreset::BodyMode::None: break;
    case RequestPreset::BodyMode::Span: SC_TRY(request.setBody(currentPreset.bodySpan)); break;
    case RequestPreset::BodyMode::Stream:
        if (currentPreset.bodyStream == nullptr)
            return Result::Error(HttpResultCategory, HttpError::ClientBodyStreamMissing);
        request.setBody(*currentPreset.bodyStream, currentPreset.contentLength);
        break;
    case RequestPreset::BodyMode::Multipart:
        if (currentPreset.multipartWriter == nullptr)
            return Result::Error(HttpResultCategory, HttpError::MultipartWriterMissing);
        request.setMultipart(*currentPreset.multipartWriter);
        break;
    }

    for (const Header& header : currentPreset.headers)
    {
        SC_TRY(request.addHeader(header.name, header.value));
    }

    if (responseDecoder != nullptr and not request.hasAcceptEncodingHeader())
    {
        SC_TRY(request.addHeader("Accept-Encoding", "gzip, deflate"));
    }

    if (onPrepareRequest.isValid())
    {
        onPrepareRequest(request);
        if (currentRequest == nullptr)
            return Result(true);
    }

    SC_TRY(validateActiveRequest());

    if (currentPreset.autoSend)
    {
        if (not request.hasSentHeaders())
        {
            SC_TRY(request.sendHeaders());
        }
        if (request.getBodyType() == HttpAsyncClientRequest::BodyType::None and not request.hasEnded())
        {
            SC_TRY(request.end());
        }
    }
    else
    {
        if (not request.hasSentHeaders())
            return Result::Error(HttpResultCategory, HttpError::HeadersNotSent);
    }

    state = State::WaitingResponse;
    return Result(true);
}

Result HttpAsyncClient::validateActiveRequest() const
{
    if (request.hasTransferEncodingHeader() and not request.usesChunkedTransferEncoding())
    {
        return Result::Error(HttpResultCategory, HttpError::TransferEncodingUnsupported);
    }

    if (request.getBodyType() == HttpAsyncClientRequest::BodyType::Stream)
    {
        if (request.getBodyStream() == nullptr)
            return Result::Error(HttpResultCategory, HttpError::ClientBodyStreamMissing);
        if (&request.getBodyStream()->getBuffersPool() != &connection->buffersPool)
            return Result::Error(HttpResultCategory, HttpError::ClientBodyStreamPoolMismatch);
        if (request.getBodyTransform() != nullptr)
        {
            if (&request.getBodyTransform()->AsyncReadableStream::getBuffersPool() != &connection->buffersPool)
                return Result::Error(HttpResultCategory, HttpError::ClientTransformReadablePoolMismatch);
            if (&request.getBodyTransform()->AsyncWritableStream::getBuffersPool() != &connection->buffersPool)
                return Result::Error(HttpResultCategory, HttpError::ClientTransformWritablePoolMismatch);
        }
    }
    if (request.getBodyType() == HttpAsyncClientRequest::BodyType::Multipart)
    {
        if (request.getMultipartWriter() == nullptr)
            return Result::Error(HttpResultCategory, HttpError::MultipartWriterMissing);
        if (request.getMultipartWriter()->getBoundary().isEmpty())
            return Result::Error(HttpResultCategory, HttpError::MultipartWriterBoundaryMissing);
    }
    return Result(true);
}

Result HttpAsyncClient::onResponseBodyStreamRead()
{
    if (state == State::StreamingResponse and not response.isBodyComplete())
    {
        connection->getReadableTransportStream().resumeReading();
    }
    return Result(true);
}

Result HttpAsyncClient::prepareResponseDecompression()
{
    responseDecoderActive = false;
    if (responseDecoder == nullptr or response.getBodyFramingKind() == HttpBodyFramingKind::None)
    {
        return Result(true);
    }

    StringSpan contentEncodingHeader;
    if (not response.getHeader("Content-Encoding", contentEncodingHeader))
    {
        return Result(true);
    }

    HttpContentEncoding encoding = HttpContentEncoding::Identity;
    SC_TRY(httpContentEncodingFromHeader(contentEncodingHeader, encoding));
    if (encoding == HttpContentEncoding::Identity)
    {
        return Result(true);
    }

    const ZLibStream::Algorithm algorithm =
        encoding == HttpContentEncoding::GZip ? ZLibStream::DecompressGZip : ZLibStream::DecompressDeflate;
    SC_TRY(responseDecoder->stream.init(algorithm));

    HttpIncomingMessage::BodyStream& rawBody = response.rawBodyStream();
    if (not rawBody.eventData.addListener<HttpAsyncClient, &HttpAsyncClient::onCompressedResponseBodyData>(*this))
        return Result::Error(HttpResultCategory, HttpError::ClientDecoderListenerUnavailable);
    if (not rawBody.eventEnd.addListener<HttpAsyncClient, &HttpAsyncClient::onCompressedResponseBodyEnd>(*this))
        return Result::Error(HttpResultCategory, HttpError::ClientDecoderListenerUnavailable);
    if (not rawBody.eventError.addListener<HttpAsyncClient, &HttpAsyncClient::onCompressedResponseError>(*this))
        return Result::Error(HttpResultCategory, HttpError::ClientDecoderListenerUnavailable);
    if (not responseDecoder->AsyncReadableStream::eventError
                .addListener<HttpAsyncClient, &HttpAsyncClient::onCompressedResponseError>(*this))
        return Result::Error(HttpResultCategory, HttpError::ClientDecoderListenerUnavailable);
    if (not responseDecoder->AsyncWritableStream::eventError
                .addListener<HttpAsyncClient, &HttpAsyncClient::onCompressedResponseError>(*this))
        return Result::Error(HttpResultCategory, HttpError::ClientDecoderListenerUnavailable);

    response.attachReadableStream(*responseDecoder);
    responseDecoderActive = true;
    return Result(true);
}

Result HttpAsyncClient::startResponseStreams()
{
    if (responseDecoderActive)
    {
        if (responseDecoder->AsyncReadableStream::canStart())
        {
            SC_TRY(responseDecoder->AsyncReadableStream::start());
        }
        else
        {
            responseDecoder->AsyncReadableStream::resumeReading();
        }
    }
    return response.startBodyStream();
}

void HttpAsyncClient::detachResponseDecompression()
{
    if (not responseDecoderActive)
    {
        return;
    }
    HttpIncomingMessage::BodyStream& rawBody = response.rawBodyStream();
    (void)rawBody.eventData.removeListener<HttpAsyncClient, &HttpAsyncClient::onCompressedResponseBodyData>(*this);
    (void)rawBody.eventEnd.removeListener<HttpAsyncClient, &HttpAsyncClient::onCompressedResponseBodyEnd>(*this);
    (void)rawBody.eventError.removeListener<HttpAsyncClient, &HttpAsyncClient::onCompressedResponseError>(*this);
    if (responseDecoder != nullptr)
    {
        (void)responseDecoder->AsyncReadableStream::eventError
            .removeListener<HttpAsyncClient, &HttpAsyncClient::onCompressedResponseError>(*this);
        (void)responseDecoder->AsyncWritableStream::eventError
            .removeListener<HttpAsyncClient, &HttpAsyncClient::onCompressedResponseError>(*this);
    }
    responseDecoderActive = false;
}

void HttpAsyncClient::onCompressedResponseBodyData(AsyncBufferView::ID bufferID)
{
    SC_HTTP_ASSERT_RELEASE(responseDecoder != nullptr);
    Result writeResult = responseDecoder->AsyncWritableStream::write(
        bufferID, {[this](AsyncBufferView::ID writtenBufferID) { onCompressedResponseBodyWritten(writtenBufferID); }});
    if (not writeResult)
    {
        fail(writeResult);
    }
}

void HttpAsyncClient::onCompressedResponseBodyWritten(AsyncBufferView::ID) {}

void HttpAsyncClient::onCompressedResponseBodyEnd()
{
    SC_HTTP_ASSERT_RELEASE(responseDecoder != nullptr);
    detachResponseDecompression();
    responseDecoder->AsyncWritableStream::end();
}

void HttpAsyncClient::onCompressedResponseError(Result result) { fail(result); }

void HttpAsyncClient::onHeadersBufferWritten(AsyncBufferView::ID)
{
    if (currentRequest == nullptr)
    {
        return;
    }
    if (currentRequest->getBodyType() == HttpAsyncClientRequest::BodyType::Stream)
    {
        connection->pipeline.source        = currentRequest->getBodyStream();
        connection->pipeline.transforms[0] = currentRequest->getBodyTransform();
        connection->pipeline.transforms[1] = nullptr;
        connection->pipeline.sinks[0]      = &currentRequest->getWritableStream();
        connection->pipeline.sinks[1]      = nullptr;

        Result res = connection->pipeline.pipe();
        if (res)
        {
            res = connection->pipeline.start();
        }
        if (not res)
        {
            fail(res);
        }
    }
    else if (currentRequest->getBodyType() == HttpAsyncClientRequest::BodyType::Span)
    {
        Result writeResult = connection->getWritableTransportStream().write(
            AsyncBufferView(currentRequest->getBodySpan()),
            {[this](AsyncBufferView::ID) { connection->getWritableTransportStream().end(); }});
        if (not writeResult)
        {
            fail(writeResult);
        }
    }
    else if (currentRequest->getBodyType() == HttpAsyncClientRequest::BodyType::Multipart)
    {
        static constexpr HttpError BodySpaceFinished = HttpError::MultipartBodyOutputTooSmall;

        const HttpMultipartWriter& writer = *currentRequest->getMultipartWriter();
        HttpFixedBufferWriter      bodyWriter;
        bodyWriter.reset(connection->getHeaderMemory());
        const auto appendMultipartBody = [&]() -> Result
        {
            for (size_t idx = 0; idx < writer.getNumParts(); ++idx)
            {
                const HttpMultipartWriter::Part& part = writer.getPart(idx);
                SC_TRY(bodyWriter.appendLiteral("--", BodySpaceFinished));
                SC_TRY(bodyWriter.append(writer.getBoundary(), BodySpaceFinished));
                SC_TRY(bodyWriter.appendLiteral("\r\nContent-Disposition: form-data; name=\"", BodySpaceFinished));
                SC_TRY(bodyWriter.append(part.partName, BodySpaceFinished));
                SC_TRY(bodyWriter.appendLiteral("\"", BodySpaceFinished));
                if (part.fileName.sizeInBytes() > 0)
                {
                    SC_TRY(bodyWriter.appendLiteral("; filename=\"", BodySpaceFinished));
                    SC_TRY(bodyWriter.append(part.fileName, BodySpaceFinished));
                    SC_TRY(bodyWriter.appendLiteral("\"", BodySpaceFinished));
                }
                SC_TRY(bodyWriter.appendLiteral("\r\n", BodySpaceFinished));
                if (part.contentType.sizeInBytes() > 0)
                {
                    SC_TRY(bodyWriter.appendLiteral("Content-Type: ", BodySpaceFinished));
                    SC_TRY(bodyWriter.append(part.contentType, BodySpaceFinished));
                    SC_TRY(bodyWriter.appendLiteral("\r\n", BodySpaceFinished));
                }
                SC_TRY(bodyWriter.appendLiteral("\r\n", BodySpaceFinished));
                SC_TRY(bodyWriter.append(part.body, BodySpaceFinished));
                SC_TRY(bodyWriter.appendLiteral("\r\n", BodySpaceFinished));
            }
            SC_TRY(bodyWriter.appendLiteral("--", BodySpaceFinished));
            SC_TRY(bodyWriter.append(writer.getBoundary(), BodySpaceFinished));
            SC_TRY(bodyWriter.appendLiteral("--\r\n", BodySpaceFinished));
            return Result(true);
        };

        const Result res = appendMultipartBody();
        if (not res)
        {
            fail(res);
            return;
        }

        Result writeResult = connection->getWritableTransportStream().write(
            AsyncBufferView(bodyWriter.written()),
            {[this](AsyncBufferView::ID) { connection->getWritableTransportStream().end(); }});
        if (not writeResult)
        {
            fail(writeResult);
        }
    }
}

bool HttpAsyncClient::responseMustNotHaveBody() const
{
    if (currentRequest != nullptr and currentRequest->getMethod() == HttpParser::Method::HttpHEAD)
    {
        return true;
    }
    if (response.getParser().statusCode == 204 or response.getParser().statusCode == 304)
    {
        return true;
    }
    return response.getParser().statusCode >= 100 and response.getParser().statusCode < 200;
}

bool HttpAsyncClient::responseHasKnownLength() const
{
    StringSpan contentLength;
    return response.getHeader("Content-Length", contentLength);
}

void HttpAsyncClient::onResponseData(AsyncBufferView::ID bufferID)
{
    Span<const char> readData;
    Result           readable = connection->buffersPool.getReadableData(bufferID, readData);
    if (not readable)
    {
        fail(readable);
        return;
    }

    const size_t previousHeaderBytes = response.getHeadersLength();
    Result       parseRes = response.writeHeaders(static_cast<uint32_t>(connection->getHeaderMemory().sizeInBytes()),
                                                  readData, connection->getReadableTransportStream(), bufferID);
    if (not parseRes)
    {
        fail(parseRes);
        return;
    }
    if (not response.hasReceivedHeaders())
    {
        return;
    }

    const bool removed = connection->getReadableTransportStream()
                             .eventData.removeListener<HttpAsyncClient, &HttpAsyncClient::onResponseData>(*this);
    (void)(removed);

    if (response.getParser().statusCode < 200 and response.getParser().statusCode != 101)
    {
        fail(Result::Error(HttpResultCategory, HttpError::ClientInformationalResponseUnsupported));
        return;
    }

    Result prepareBody(true);
    if (responseMustNotHaveBody())
    {
        response.setBodyBytesRemaining(0);
        response.setBodyFramingKind(HttpBodyFramingKind::None);
        response.setBodyComplete(true);
        prepareBody = response.initBodyStream(connection->buffersPool,
                                              {[this]() -> Result { return onResponseBodyStreamRead(); }});
    }
    else
    {
        prepareBody = response.prepareBodyStream(connection->buffersPool,
                                                 {[this]() -> Result { return onResponseBodyStreamRead(); }}, true);
    }
    if (not prepareBody)
    {
        fail(prepareBody);
        return;
    }

    Result prepareDecompression = prepareResponseDecompression();
    if (not prepareDecompression)
    {
        fail(prepareDecompression);
        return;
    }

    // Child views are relative to the current read, even when headers span multiple reads.
    const size_t bodyOffset        = response.getHeadersLength() - previousHeaderBytes;
    const size_t bufferedBodyBytes = readData.sizeInBytes() - bodyOffset;

    if (not responseDelivered and onResponse.isValid())
    {
        responseDelivered = true;
        onResponse(response);
        if (currentRequest == nullptr)
            return;
    }

    Result startBodyStream = startResponseStreams();
    if (not startBodyStream)
    {
        fail(startBodyStream);
        return;
    }

    if (responseMustNotHaveBody() and bufferedBodyBytes > 0)
    {
        fail(Result::Error(HttpResultCategory, HttpError::UnexpectedBodyData));
        return;
    }

    if (bufferedBodyBytes > 0 and not responseMustNotHaveBody())
    {
        AsyncBufferView::ID bufferedBodyID;
        Result              childView =
            connection->buffersPool.createChildView(bufferID, bodyOffset, bufferedBodyBytes, bufferedBodyID);
        if (not childView)
        {
            fail(childView);
            return;
        }
        Result processBuffered = response.processBodyData(connection->getReadableTransportStream(), bufferedBodyID,
                                                          {readData.data() + bodyOffset, bufferedBodyBytes}, false);
        connection->buffersPool.unrefBuffer(bufferedBodyID);
        if (currentRequest == nullptr)
            return;
        if (not processBuffered)
        {
            fail(processBuffered);
            return;
        }
    }

    if (response.isBodyComplete())
    {
        finishResponse();
        return;
    }

    const bool addedBodyData = connection->getReadableTransportStream()
                                   .eventData.addListener<HttpAsyncClient, &HttpAsyncClient::onResponseBodyData>(*this);
    if (not addedBodyData)
    {
        fail(Result::Error(HttpResultCategory, HttpError::ClientResponseListenerUnavailable));
        return;
    }
    state = State::StreamingResponse;
}

void HttpAsyncClient::onResponseBodyData(AsyncBufferView::ID bufferID)
{
    Span<const char> readData;
    Result           readable = connection->buffersPool.getReadableData(bufferID, readData);
    if (not readable)
    {
        fail(readable);
        return;
    }

    Result process = response.processBodyData(connection->getReadableTransportStream(), bufferID, readData, false);
    if (currentRequest == nullptr)
        return;
    if (not process)
    {
        fail(process);
        return;
    }
    if (response.isBodyComplete())
    {
        const bool removed =
            connection->getReadableTransportStream()
                .eventData.removeListener<HttpAsyncClient, &HttpAsyncClient::onResponseBodyData>(*this);
        (void)(removed);
        finishResponse();
    }
}

void HttpAsyncClient::finishResponse()
{
    if (currentRequest == nullptr)
        return;

    requestCount++;

    if (webSocketUpgraded)
    {
        state          = State::Idle;
        currentRequest = nullptr;
        response.finishBodyStream();
        return;
    }

    const bool keepAlive = currentRequest->getKeepAlive() and response.getKeepAlive() and
                           not connection->getWritableTransportStream().isStillWriting() and
                           response.getParser().statusCode != 101 and
                           response.getBodyFramingKind() != HttpBodyFramingKind::CloseDelimited;

    if (keepAlive)
    {
        connection->getReadableTransportStream().pause();
    }
    else
    {
        hasOpenConnection = false;
        currentProtocol   = {};
        currentHost       = {};
        currentPort       = 0;
    }

    // Keep adapter metadata available through end dispatch. A listener may close the
    // client itself, in which case this frame no longer owns the transport.
    const uint64_t generation = transportGeneration;
    currentRequest            = nullptr;
    if (keepAlive)
        state = State::Idle;
    response.finishBodyStream();
    if (not keepAlive and generation == transportGeneration)
    {
        state = State::Closing;
        closeConnection();
        state = State::Idle;
    }
}

void HttpAsyncClient::closeConnection(bool preserveReconnectListeners)
{
    if (connection == nullptr)
    {
        return;
    }
    if (not preserveReconnectListeners)
    {
        clearReconnectCloseListeners();
    }
    (void)connection->getReadableTransportStream()
        .eventData.removeListener<HttpAsyncClient, &HttpAsyncClient::onResponseData>(*this);
    (void)connection->getReadableTransportStream()
        .eventData.removeListener<HttpAsyncClient, &HttpAsyncClient::onResponseBodyData>(*this);
    (void)connection->getReadableTransportStream()
        .eventError.removeListener<HttpAsyncClient, &HttpAsyncClient::onReadableError>(*this);
    (void)connection->getWritableTransportStream()
        .eventError.removeListener<HttpAsyncClient, &HttpAsyncClient::onWritableError>(*this);
    (void)connection->getReadableTransportStream()
        .eventEnd.removeListener<HttpAsyncClient, &HttpAsyncClient::onReadableEnd>(*this);
    (void)connection->pipeline.eventError.removeListener<HttpAsyncClient, &HttpAsyncClient::onPipelineError>(*this);
    (void)connection->pipeline.unpipe();
    const bool notifyClose = transportActive;
    transportActive        = false;
    transportGeneration++;
    if (notifyClose and transportClose.isValid())
    {
        transportCallbackDepth++;
        transportClose();
        transportCallbackDepth--;
    }
    connection->readableSocketStream.destroy();
    connection->writableSocketStream.destroy();
    connection->resetTransportStreams();
    if (connection->socket.isValid())
    {
        (void)connection->socket.close();
    }
    hasOpenConnection = false;
    currentProtocol   = {};
    currentHost       = {};
    currentPort       = 0;
    webSocketUpgraded = false;
}

void HttpAsyncClient::fail(Result error)
{
    if (state == State::Closing)
        return;
    state = State::Closing;
    detachResponseDecompression();
    if (currentRequest != nullptr and responseDelivered)
        response.failBodyStream(error);
    response.abortBodyStream();
    closeConnection();
    state          = State::Idle;
    currentRequest = nullptr;
    if (onError.isValid())
    {
        onError(error);
    }
}

void HttpAsyncClient::onReadableError(Result result) { fail(result); }
void HttpAsyncClient::onWritableError(Result result) { fail(result); }
void HttpAsyncClient::onPipelineError(Result result) { fail(result); }

void HttpAsyncClient::onReadableEnd()
{
    if (state == State::Idle)
    {
        closeConnection();
        return;
    }
    if (state == State::StreamingResponse and response.getBodyFramingKind() == HttpBodyFramingKind::CloseDelimited and
        response.hasReceivedHeaders())
    {
        finishResponse();
    }
    else if (response.isBodyComplete() and response.hasReceivedHeaders())
    {
        finishResponse();
    }
    else
    {
        fail(Result::Error(HttpResultCategory, HttpError::ClientResponseIncomplete));
    }
}

} // namespace SC
