// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#include "Https.h"
#include "../Common/Deferred.h"

#include <string.h>

namespace SC
{
static constexpr Result checkHttps(bool condition, HttpsError failure)
{
    return condition ? Result(true) : Result::Error(HttpsResultCategory, failure);
}

static StringSpan SC_HTTPS_HTTP11_PROTOCOLS[] = {"http/1.1"};

Result HttpsServerOptions::setPemIdentity(TlsServerCredentials& owner, Span<const char> chain, Span<const char> key,
                                          TlsProvisionOptions provision)
{
    if (provision.backend != TlsBackendKind::Auto and provision.backend != backend.backend)
    {
        const Result error = Result::Error(TlsResultCategory, TlsError::ServerProvisionOptionsInvalid);
        if (provision.report)
        {
            *provision.report         = {};
            provision.report->primary = error;
        }
        return error;
    }
    provision.backend = backend.backend;
    SC_TRY(owner.provision(chain, key, provision));
    return tls.setIdentity(owner);
}

static bool equalsIgnoreCaseASCII(StringSpan first, StringSpan second)
{
    if (first.sizeInBytes() != second.sizeInBytes())
    {
        return false;
    }

    const char* firstData  = first.bytesWithoutTerminator();
    const char* secondData = second.bytesWithoutTerminator();
    for (size_t idx = 0; idx < first.sizeInBytes(); ++idx)
    {
        char firstCharacter  = firstData[idx];
        char secondCharacter = secondData[idx];
        if (firstCharacter >= 'A' and firstCharacter <= 'Z')
        {
            firstCharacter = static_cast<char>(firstCharacter - 'A' + 'a');
        }
        if (secondCharacter >= 'A' and secondCharacter <= 'Z')
        {
            secondCharacter = static_cast<char>(secondCharacter - 'A' + 'a');
        }
        if (firstCharacter != secondCharacter)
        {
            return false;
        }
    }
    return true;
}

static bool isASCIIAlphaNumeric(char character)
{
    return (character >= 'a' and character <= 'z') or (character >= 'A' and character <= 'Z') or
           (character >= '0' and character <= '9');
}

static bool isIPv4Literal(StringSpan hostname)
{
    const char* data       = hostname.bytesWithoutTerminator();
    size_t      numOctets  = 0;
    size_t      numDigits  = 0;
    uint16_t    octetValue = 0;
    for (size_t idx = 0; idx <= hostname.sizeInBytes(); ++idx)
    {
        if (idx < hostname.sizeInBytes() and data[idx] >= '0' and data[idx] <= '9')
        {
            octetValue = static_cast<uint16_t>(octetValue * 10 + static_cast<uint16_t>(data[idx] - '0'));
            numDigits++;
            if (numDigits > 3 or octetValue > 255)
            {
                return false;
            }
            continue;
        }
        if (numDigits == 0 or (idx < hostname.sizeInBytes() and data[idx] != '.'))
        {
            return false;
        }
        numOctets++;
        numDigits  = 0;
        octetValue = 0;
    }
    return numOctets == 4;
}

static Result validateHttpsHostname(StringSpan hostname, TlsVerifyMode verifyMode)
{
    SC_TRY(checkHttps(hostname.getEncoding() != StringEncoding::Utf16, HttpsError::ClientTransportURLHostnameNotUTF16));
    SC_TRY(checkHttps(not hostname.isEmpty(), HttpsError::ClientTransportURLHostnameMissing));
    SC_TRY(checkHttps(hostname.sizeInBytes() <= 253, HttpsError::ClientTransportURLHostnameTooLong));

    const char* data = hostname.bytesWithoutTerminator();
    SC_TRY(checkHttps(data[0] != '[' and data[hostname.sizeInBytes() - 1] != ']',
                      HttpsError::ClientTransportIPv6LiteralsAreNotSupported));
    if (isIPv4Literal(hostname))
    {
        SC_TRY(
            (verifyMode == TlsVerifyMode::InsecureNoVerify)
                ? Result(true)
                : Result::Error(HttpsResultCategory, HttpsError::ClientTransportVerifiedIPv4LiteralsAreNotSupported));
        return Result(true);
    }
    SC_TRY(checkHttps(data[hostname.sizeInBytes() - 1] != '.',
                      HttpsError::ClientTransportTrailingDotHostnamesAreNotSupported));

    size_t labelLength = 0;
    for (size_t idx = 0; idx < hostname.sizeInBytes(); ++idx)
    {
        const char character = data[idx];
        SC_TRY(
            (static_cast<unsigned char>(character) < 128)
                ? Result(true)
                : Result::Error(HttpsResultCategory, HttpsError::ClientTransportUnicodeIDNAHostnamesAreNotSupported));
        SC_TRY(checkHttps(character != '*', HttpsError::ClientTransportWildcardHostnamesAreNotSupported));
        if (character == '.')
        {
            SC_TRY(checkHttps(labelLength > 0 and labelLength <= 63 and data[idx - 1] != '-',
                              HttpsError::ClientTransportInvalidDNSHostname));
            labelLength = 0;
            continue;
        }
        SC_TRY(checkHttps(isASCIIAlphaNumeric(character) or (character == '-' and labelLength > 0),
                          HttpsError::ClientTransportInvalidDNSHostname));
        labelLength++;
    }
    SC_TRY(checkHttps(labelLength > 0 and labelLength <= 63 and data[hostname.sizeInBytes() - 1] != '-',
                      HttpsError::ClientTransportInvalidDNSHostname));
    return Result(true);
}

static bool isHttp11ALPNPolicy(Span<StringSpan> protocols)
{
    return protocols.empty() or (protocols.sizeInElements() == 1 and protocols[0] == SC_HTTPS_HTTP11_PROTOCOLS[0]);
}

static Result validateNegotiatedHttp11(const TlsBackendInfo& info)
{
    SC_TRY(checkHttps(info.applicationProtocol.isEmpty() or info.applicationProtocol == SC_HTTPS_HTTP11_PROTOCOLS[0],
                      HttpsError::TransportNegotiatedUnsupportedApplicationProtocol));
    return Result(true);
}

enum class HttpsRole : uint8_t
{
    Client,
    Server,
};

static TlsBackendOptions httpsBackendOptions(TlsBackendOptions options, TlsVersion minimumVersion, HttpsRole role)
{
    if (minimumVersion == TlsVersion::TLS13)
        options.minimumVersion = TlsVersion::TLS13;
    options.requireClient = role == HttpsRole::Client;
    options.requireServer = role == HttpsRole::Server;
    return options;
}

static Span<StringSpan> httpsALPNProtocols(const TlsBackend& backend)
{
    return backend.getCapabilities().supportsALPN ? Span<StringSpan>(SC_HTTPS_HTTP11_PROTOCOLS) : Span<StringSpan>();
}

static void httpsPreserveFirstError(Result& firstError, Result result)
{
    if (firstError and not result)
    {
        firstError = result;
    }
}

static Result preflightHttpsServerOptions(const HttpsServerOptions& options, TlsBackend& backend,
                                          TlsConnection& connection)
{
    SC_TRY(checkHttps(not backend.isInitialized(), HttpsError::ServerTransportTLSConnectionStorageAlreadyActive));

    Result firstError =
        backend.init(httpsBackendOptions(options.backend, options.tls.minimumVersion, HttpsRole::Server));
    if (firstError)
    {
        Result connectionResult = connection.init(backend);
        httpsPreserveFirstError(firstError, connectionResult);
        if (connectionResult)
        {
            TlsServerOptions tlsOptions = options.tls;
            tlsOptions.alpnProtocols    = httpsALPNProtocols(backend);
            httpsPreserveFirstError(firstError, connection.startServer(tlsOptions));
            httpsPreserveFirstError(firstError, connection.close());
        }
    }
    httpsPreserveFirstError(firstError, backend.close());
    return firstError;
}

HttpsClientTransport::HttpsClientTransport() {}

HttpsClientTransport::~HttpsClientTransport() { (void)close(); }

Result HttpsClientTransport::init(HttpAsyncClient& newClient)
{
    SC_TRY(checkHttps(client == nullptr or client == &newClient,
                      HttpsError::ClientTransportAlreadyAttachedToAnotherClient));
    SC_TRY(newClient.claimTransport(this));
    auto rollback = MakeDeferred(
        [this, &newClient]
        {
            Result released = newClient.releaseTransport(this);
            rememberCloseFailure(released);
            if (released)
                client = nullptr;
        });
    client = &newClient;
    SC_TRY(
        client->setTransportPreflight({[this](const HttpURLParser& url) -> Result { return onPreflight(url); }}, this));
    SC_TRY(client->setTransportSetup(
        {[this](HttpAsyncClientTransportSetup& setup) -> Result { return onSetup(setup); }}, this));
    Function<Result(Function<void(Result)>)> shutdown = {[this](Function<void(Result)> callback) -> Result
                                                         { return onShutdown(move(callback)); }};
    SC_TRY(client->setTransportShutdown(move(shutdown), this));
    SC_TRY(client->setTransportClose({[this]() { rememberCloseFailure(closeTransport()); }}, this));
    rollback.disarm();
    return Result(true);
}

Result HttpsClientTransport::close()
{
    SC_TRY(checkHttps(not active, HttpsError::ClientTransportCloseRequiresHttpAsyncClientClose));

    Result firstError        = pendingCloseResult;
    pendingCloseResult       = Result(true);
    const Result closeResult = closeTransport();
    httpsPreserveFirstError(firstError, closeResult);
    if (not closeResult)
        return firstError;
    if (client != nullptr)
    {
        SC_TRY(client->releaseTransport(this));
        client = nullptr;
    }
    return firstError;
}

Result HttpsClientTransport::closeTransport()
{
    Result firstError = Result(true);

    complete = {};
    fail     = {};
    httpsPreserveFirstError(firstError, unscheduleHandshakeTimeout());
    httpsPreserveFirstError(firstError, tlsTransport.close());
    active                  = false;
    activePort              = 0;
    activeOptionsGeneration = 0;
    httpsPreserveFirstError(firstError, tlsBackend.close());
    return firstError;
}

void HttpsClientTransport::rememberCloseFailure(Result result) { httpsPreserveFirstError(pendingCloseResult, result); }

Result HttpsClientTransport::unscheduleHandshakeTimeout()
{
    if (handshakeLoop != nullptr)
    {
        SC_TRY(handshakeTimeout.unschedule(*handshakeLoop));
    }
    handshakeLoop = nullptr;
    return Result(true);
}

const TlsBackendInfo& HttpsClientTransport::getTlsInfo() const
{
    if (active)
    {
        return tlsTransport.getConnection().getInfo();
    }
    static const TlsBackendInfo empty;
    return empty;
}

Result HttpsClientTransport::onPreflight(const HttpURLParser& url)
{
    if (equalsIgnoreCaseASCII(url.protocol, "http"))
    {
        return checkHttps(not httpsOnly, HttpsError::ClientTransportUnsupportedURLScheme);
    }

    SC_TRY(checkHttps(equalsIgnoreCaseASCII(url.protocol, "https"), HttpsError::ClientTransportUnsupportedURLScheme));
    SC_TRY(validateHttpsHostname(url.hostname, options.tls.verifyMode));
    SC_TRY(checkHttps(options.tls.serverName.isEmpty() or equalsIgnoreCaseASCII(options.tls.serverName, url.hostname),
                      HttpsError::ClientTransportTLSServerNameConflictsWithURLAuthority));
    SC_TRY(checkHttps(isHttp11ALPNPolicy(options.tls.alpnProtocols), HttpsError::ClientTransportSupportsHttp11ALPN));
    SC_TRY(checkHttps(not active or activeOptionsGeneration == optionsGeneration,
                      HttpsError::ClientTransportOptionsChangedWhileTLSConnectionActive));
    if (active and activePort == url.port and
        equalsIgnoreCaseASCII(StringSpan::fromNullTerminated(serverNameStorage, StringEncoding::Ascii), url.hostname))
    {
        SC_TRY(tlsTransport.restartWritable());
    }
    return Result(true);
}

Result HttpsClientTransport::onSetup(HttpAsyncClientTransportSetup& setup)
{
    SC_TRY(checkHttps(setup.connection != nullptr, HttpsError::ClientTransportHTTPConnectionMissing));
    SC_TRY(checkHttps(setup.eventLoop != nullptr, HttpsError::ClientTransportEventLoopMissing));
    SC_TRY(checkHttps(setup.url != nullptr, HttpsError::ClientTransportURLMissing));
    SC_TRY(checkHttps(setup.complete.isValid(), HttpsError::ClientTransportCompletionMissing));
    SC_TRY(checkHttps(setup.fail.isValid(), HttpsError::ClientTransportFailureCallbackMissing));
    SC_TRY(onPreflight(*setup.url));

    if (equalsIgnoreCaseASCII(setup.url->protocol, "http"))
    {
        setup.complete(Result(true));
        return Result(true);
    }

    SC_TRY(checkHttps(equalsIgnoreCaseASCII(setup.url->protocol, "https"),
                      HttpsError::ClientTransportUnsupportedURLScheme));
    SC_TRY(checkHttps(setup.url->hostname.getEncoding() != StringEncoding::Utf16,
                      HttpsError::ClientTransportServerNameNotUTF16));
    const size_t serverNameLength = setup.url->hostname.sizeInBytes();
    SC_TRY(checkHttps(serverNameLength > 0, HttpsError::ClientTransportServerNameMissing));
    SC_TRY(checkHttps(serverNameLength < sizeof(serverNameStorage), HttpsError::ClientTransportServerNameTooLong));

    SC_TRY(closeTransport());
    ::memset(serverNameStorage, 0, sizeof(serverNameStorage));
    ::memcpy(serverNameStorage, setup.url->hostname.bytesWithoutTerminator(), serverNameLength);

    SC_TRY(tlsBackend.init(httpsBackendOptions(options.backend, options.tls.minimumVersion, HttpsRole::Client)));

    TlsAsyncTransportOptions transportOptions = options.transport;
    // Finishing an HTTP request body is a write-side half-close, not the end of the TLS response epoch.
    transportOptions.sendCloseNotifyOnWritableEnd = false;
    Result transportResult =
        tlsTransport.init(tlsBackend, setup.connection->readableSocketStream, setup.connection->writableSocketStream,
                          setup.connection->buffersPool, tlsTransportStorage.queues(), transportOptions);
    if (not transportResult)
    {
        rememberCloseFailure(closeTransport());
        return transportResult;
    }

    setup.connection->setTransportStreams(tlsTransport.readable(), tlsTransport.writable());
    complete                = move(setup.complete);
    fail                    = move(setup.fail);
    activePort              = setup.url->port;
    activeOptionsGeneration = optionsGeneration;
    active                  = true;

    tlsTransport.onConnected.bind<HttpsClientTransport, &HttpsClientTransport::onConnected>(*this);
    tlsTransport.onError.bind<HttpsClientTransport, &HttpsClientTransport::onError>(*this);

    TlsClientOptions tlsOptions = options.tls;
    tlsOptions.serverName       = StringSpan::fromNullTerminated(serverNameStorage, StringEncoding::Ascii);
    tlsOptions.alpnProtocols    = httpsALPNProtocols(tlsBackend);
    handshakeTimeout.callback.bind<HttpsClientTransport, &HttpsClientTransport::onHandshakeTimeout>(*this);
    Result timeoutResult = handshakeTimeout.start(*setup.eventLoop, options.handshakeTimeout);
    if (not timeoutResult)
    {
        rememberCloseFailure(closeTransport());
        setup.connection->resetTransportStreams();
        return timeoutResult;
    }
    handshakeLoop      = setup.eventLoop;
    Result startResult = tlsTransport.startClient(tlsOptions);
    if (not startResult)
    {
        rememberCloseFailure(closeTransport());
        setup.connection->resetTransportStreams();
        return startResult;
    }
    return Result(true);
}

Result HttpsClientTransport::onShutdown(Function<void(Result)> completeCallback)
{
    SC_TRY(checkHttps(completeCallback.isValid(), HttpsError::ClientTransportShutdownCompletionMissing));
    if (not active)
    {
        completeCallback(Result(true));
        return Result(true);
    }
    return tlsTransport.shutdownSession(move(completeCallback));
}

void HttpsClientTransport::onConnected()
{
    Result result = unscheduleHandshakeTimeout();
    if (result)
    {
        result = validateNegotiatedHttp11(tlsTransport.getConnection().getInfo());
    }
    if (complete.isValid())
    {
        Function<void(Result)> callback = move(complete);
        callback(result);
    }
}

void HttpsClientTransport::onError(Result result)
{
    rememberCloseFailure(unscheduleHandshakeTimeout());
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

void HttpsClientTransport::onHandshakeTimeout(AsyncLoopTimeout::Result& result)
{
    handshakeLoop = nullptr;
    if (result.isValid() and complete.isValid())
    {
        Function<void(Result)> callback = move(complete);
        callback(Result::Error(HttpsResultCategory, HttpsError::ClientTransportTLSHandshakeTimedOut));
    }
}

HttpsServerTransport::HttpsServerTransport() {}

HttpsServerTransport::~HttpsServerTransport() { (void)close(); }

Result HttpsServerTransport::init(HttpAsyncServer& newServer, Span<HttpsServerConnection> newConnections)
{
    SC_TRY(checkHttps(server == nullptr, HttpsError::ServerTransportAlreadyAttached));
    SC_TRY(checkHttps(not newServer.isStarted(), HttpsError::ServerTransportInitRequiresStoppedHTTPServer));
    SC_TRY(checkHttps(newConnections.sizeInElements() == newServer.getConnections().getNumTotalConnections(),
                      HttpsError::ServerTransportConnectionStorageDoesNotMatchHTTPServerStorage));
    SC_TRY(checkHttps(not newConnections.empty(), HttpsError::ServerTransportRequiresConnectionStorage));
    SC_TRY(checkHttps(isHttp11ALPNPolicy(options.tls.alpnProtocols), HttpsError::ServerTransportSupportsHttp11ALPN));
    SC_TRY(newServer.claimTransport(this));
    auto rollback = MakeDeferred(
        [this, &newServer]
        {
            Result released = newServer.releaseTransport(this);
            httpsPreserveFirstError(pendingCloseResult, released);
            if (released)
            {
                server        = nullptr;
                connections   = {};
                activeOptions = {};
            }
        });
    auto&  first     = newConnections[0];
    Result preflight = preflightHttpsServerOptions(options, first.tlsBackend, first.tlsTransport.getConnection());
    if (not preflight)
    {
        return preflight;
    }

    activeOptions = options;
    server        = &newServer;
    connections   = newConnections;
    SC_TRY(server->setTransportSetup(
        {[this](HttpAsyncServerTransportSetup& setup) -> Result { return onSetup(setup); }}, this));
    SC_TRY(server->setTransportReuse({[this](HttpConnection& connection) -> Result { return onReuse(connection); }},
                                     this));
    Function<Result(HttpConnection&, Function<void(Result)>)> shutdown = {
        [this](HttpConnection& connection, Function<void(Result)> complete) -> Result
        { return onShutdown(connection, move(complete)); }};
    SC_TRY(server->setTransportShutdown(move(shutdown), this));
    SC_TRY(server->setTransportClose({[this](HttpConnection& connection) { onClose(connection); }}, this));
    rollback.disarm();
    return Result(true);
}

bool HttpsServerTransport::hasPreviousIdentityPeers() const
{
    for (const auto& peer : connections)
        if (peer.previousIdentity)
            return true;
    return false;
}

Result HttpsServerTransport::replaceIdentity(TlsServerCredentials& credentials)
{
    auto candidate = activeOptions;
    SC_TRY(candidate.tls.setIdentity(credentials));
    return commitIdentity(candidate);
}

Result HttpsServerTransport::replaceIdentity(const TlsServerIdentity& identity)
{
    auto candidate = activeOptions;
    SC_TRY(candidate.tls.setIdentity(identity));
    return commitIdentity(candidate);
}

Result HttpsServerTransport::commitIdentity(const HttpsServerOptions& candidate)
{
    SC_TRY(checkHttps(server and server->isStarted(), HttpsError::ServerInvalidConfiguration));
    SC_TRY(checkHttps(activeOptions.tls.serverNameCertificates.empty(), HttpsError::ServerRotationUnsupported));
    SC_TRY(checkHttps(not hasPreviousIdentityPeers(), HttpsError::ServerPreviousIdentityBusy));
    SC_TRY(pendingCloseResult);

    // Preflight must not borrow a slot: every peer may still be in use.
    TlsBackend    backend;
    TlsConnection probe;
    SC_TRY(preflightHttpsServerOptions(candidate, backend, probe));
    for (auto& peer : connections)
        peer.previousIdentity = peer.active;
    activeOptions = candidate;
    return Result(true);
}

Result HttpsServerTransport::close()
{
    SC_TRY(checkHttps(server == nullptr or not server->isStarted(),
                      HttpsError::ServerTransportCloseRequiresStoppedHTTPServer));

    Result firstError  = pendingCloseResult;
    pendingCloseResult = Result(true);
    for (size_t idx = 0; idx < connections.sizeInElements(); ++idx)
    {
        httpsPreserveFirstError(firstError, closeConnection(connections[idx]));
    }
    if (not firstError)
        return firstError;
    if (server != nullptr)
    {
        SC_TRY(server->releaseTransport(this));
        server = nullptr;
    }
    connections   = {};
    activeOptions = {};
    return firstError;
}

const TlsBackendInfo* HttpsServerTransport::getTlsInfo(const HttpConnection& httpConnection) const
{
    const size_t index = httpConnection.getConnectionID().getIndex();
    if (server == nullptr or index >= connections.sizeInElements())
        return nullptr;
    const auto& connection = connections[index];
    if (connection.httpConnection != &httpConnection or not connection.active or not connection.established or
        not connection.tlsTransport.isConnected())
        return nullptr;
    return &connection.tlsTransport.getConnection().getInfo();
}

HttpsServerConnection* HttpsServerTransport::findConnection(HttpConnection& connection)
{
    const size_t index = connection.getConnectionID().getIndex();
    if (index >= connections.sizeInElements())
    {
        return nullptr;
    }
    return &connections[index];
}

Result HttpsServerTransport::onSetup(HttpAsyncServerTransportSetup& setup)
{
    SC_TRY(checkHttps(setup.connection != nullptr, HttpsError::ServerTransportHTTPConnectionMissing));
    SC_TRY(checkHttps(setup.eventLoop != nullptr, HttpsError::ServerTransportEventLoopMissing));
    SC_TRY(checkHttps(setup.complete.isValid(), HttpsError::ServerTransportCompletionMissing));
    SC_TRY(
        checkHttps(isHttp11ALPNPolicy(activeOptions.tls.alpnProtocols), HttpsError::ServerTransportSupportsHttp11ALPN));

    HttpsServerConnection* connection = findConnection(*setup.connection);
    SC_TRY(checkHttps(connection != nullptr, HttpsError::ServerTransportConnectionStorageMissing));
    SC_TRY(closeConnection(*connection));

    connection->httpConnection = setup.connection;
    connection->complete       = move(setup.complete);
    connection->fail           = move(setup.fail);

    const Result backendResult = connection->tlsBackend.init(
        httpsBackendOptions(activeOptions.backend, activeOptions.tls.minimumVersion, HttpsRole::Server));
    if (not backendResult)
    {
        rememberCloseFailure(closeConnection(*connection));
        return backendResult;
    }

    TlsAsyncTransportOptions transportOptions = activeOptions.transport;
    // Completing one HTTP response ends its plaintext writable epoch, while TLS remains open for keep-alive.
    transportOptions.sendCloseNotifyOnWritableEnd = false;

    Result transportResult = connection->tlsTransport.init(
        connection->tlsBackend, setup.connection->readableSocketStream, setup.connection->writableSocketStream,
        setup.connection->buffersPool, connection->tlsTransportStorage.queues(), transportOptions);
    if (not transportResult)
    {
        rememberCloseFailure(closeConnection(*connection));
        return transportResult;
    }

    setup.connection->setTransportStreams(connection->tlsTransport.readable(), connection->tlsTransport.writable());
    connection->active                   = true;
    connection->tlsTransport.onConnected = {[this, connection]() { onConnected(*connection); }};
    connection->tlsTransport.onError     = {[this, connection](Result result) { onError(*connection, result); }};

    TlsServerOptions tlsOptions           = activeOptions.tls;
    tlsOptions.alpnProtocols              = httpsALPNProtocols(connection->tlsBackend);
    connection->handshakeTimeout.callback = [this, connection](AsyncLoopTimeout::Result& result)
    { onHandshakeTimeout(*connection, result); };
    Result timeoutResult = connection->handshakeTimeout.start(*setup.eventLoop, activeOptions.handshakeTimeout);
    if (not timeoutResult)
    {
        rememberCloseFailure(closeConnection(*connection));
        return timeoutResult;
    }
    connection->handshakeLoop = setup.eventLoop;
    Result startResult        = connection->tlsTransport.startServer(tlsOptions);
    if (not startResult)
    {
        rememberCloseFailure(closeConnection(*connection));
        return startResult;
    }
    if (setup.connection->readableSocketStream.canStart())
    {
        SC_TRY(setup.connection->readableSocketStream.start());
    }
    return Result(true);
}

Result HttpsServerTransport::onReuse(HttpConnection& httpConnection)
{
    HttpsServerConnection* connection = findConnection(httpConnection);
    SC_TRY(checkHttps(connection != nullptr and connection->active, HttpsError::ServerTransportConnectionNotActive));
    return connection->tlsTransport.restartWritable();
}

Result HttpsServerTransport::onShutdown(HttpConnection& httpConnection, Function<void(Result)> complete)
{
    HttpsServerConnection* connection = findConnection(httpConnection);
    SC_TRY(checkHttps(connection != nullptr and connection->active, HttpsError::ServerTransportConnectionNotActive));
    return connection->tlsTransport.shutdownSession(move(complete));
}

Result HttpsServerTransport::closeConnection(HttpsServerConnection& connection)
{
    Result firstError = Result(true);

    connection.established = false;
    connection.complete    = {};
    connection.fail        = {};
    httpsPreserveFirstError(firstError, unscheduleHandshakeTimeout(connection));
    httpsPreserveFirstError(firstError, connection.tlsTransport.close());
    connection.active = false;
    httpsPreserveFirstError(firstError, connection.tlsBackend.close());
    if (firstError)
        connection.previousIdentity = false;
    connection.httpConnection = nullptr;
    return firstError;
}

void HttpsServerTransport::rememberCloseFailure(Result result) { httpsPreserveFirstError(pendingCloseResult, result); }

void HttpsServerTransport::onConnected(HttpsServerConnection& connection)
{
    Result result = unscheduleHandshakeTimeout(connection);
    if (result)
    {
        result = validateNegotiatedHttp11(connection.tlsTransport.getConnection().getInfo());
    }
    connection.established = result;
    if (connection.complete.isValid())
    {
        Function<void(Result)> callback = move(connection.complete);
        callback(result);
    }
}

void HttpsServerTransport::onError(HttpsServerConnection& connection, Result result)
{
    connection.established = false;
    rememberCloseFailure(unscheduleHandshakeTimeout(connection));
    if (connection.complete.isValid())
    {
        Function<void(Result)> callback = move(connection.complete);
        callback(result);
    }
    else if (connection.fail.isValid())
    {
        Function<void(Result)> callback = move(connection.fail);
        callback(result);
    }
}

void HttpsServerTransport::onHandshakeTimeout(HttpsServerConnection& connection, AsyncLoopTimeout::Result& result)
{
    connection.handshakeLoop = nullptr;
    if (result.isValid() and connection.complete.isValid())
    {
        connection.established          = false;
        Function<void(Result)> callback = move(connection.complete);
        callback(Result::Error(HttpsResultCategory, HttpsError::ServerTransportTLSHandshakeTimedOut));
    }
}

Result HttpsServerTransport::unscheduleHandshakeTimeout(HttpsServerConnection& connection)
{
    if (connection.handshakeLoop != nullptr)
    {
        SC_TRY(connection.handshakeTimeout.unschedule(*connection.handshakeLoop));
    }
    connection.handshakeLoop = nullptr;
    return Result(true);
}

void HttpsServerTransport::onClose(HttpConnection& httpConnection)
{
    HttpsServerConnection* connection = findConnection(httpConnection);
    if (connection == nullptr)
    {
        return;
    }

    rememberCloseFailure(closeConnection(*connection));
}
} // namespace SC

#if SC_PLATFORM_APPLE && defined(__BLOCKS__)
#include "HttpsNetwork.h"
#include "Internal/HttpsNetworkClient.inl"
#include "Internal/HttpsNetworkServer.inl"
#endif
