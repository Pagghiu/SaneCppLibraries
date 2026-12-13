// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT

// Include before the HttpsTest declaration in Tests/Libraries/Https/HttpsTest.cpp.
#if SC_PLATFORM_APPLE
#include "Libraries/Https/HttpsNetwork.h"

static SC::Result runNetworkHttpsSystemTrustInterop(SC::StringSpan url)
{
    SC::TlsNetworkRuntime runtime;
    SC_TRY(runtime.init());

    SC::AsyncEventLoop loop;
    SC_TRY(createHttpsTestEventLoop(loop));

    SC::HttpAsyncClientConnection<4, 6, 8 * 1024, 8 * 1024> httpStorage;
    SC::HttpAsyncClient                                     client;
    SC_TRY(client.init(httpStorage));

    SC::TlsNetworkEvent              networkEvents[16];
    SC::AsyncReadableStream::Request readableRequests[4];
    SC::AsyncWritableStream::Request writableRequests[4];
    SC::TlsNetworkConnection         networkConnection;
    SC_TRY(networkConnection.init(runtime, loop, httpStorage.buffersPool, networkEvents, readableRequests,
                                  writableRequests));

    SC::HttpsNetworkClientOptions options;
    options.tls.verifyMode       = SC::TlsVerifyMode::VerifyPeer;
    const char* endpointOverride = ::getenv("SC_HTTPS_NETWORK_SYSTEM_TRUST_ENDPOINT");
    if (endpointOverride != nullptr and endpointOverride[0] != '\0')
    {
        options.endpointHost = SC::StringSpan::fromNullTerminated(endpointOverride, SC::StringEncoding::Ascii);
    }

    SC::HttpsNetworkClientTransport transport;
    transport.setOptions(options);
    SC_TRY(transport.init(client, networkConnection));

    HttpsBodyCollector collector;
    collector.discardData = true;

    struct Context
    {
        SC::HttpAsyncClient*             client    = nullptr;
        SC::HttpsNetworkClientTransport* transport = nullptr;
        HttpsBodyCollector*              collector = nullptr;
        SC::AsyncEventLoop*              loop      = nullptr;
        SC::AsyncLoopTimeout*            timeout   = nullptr;

        SC::Result clientError = SC::Result(true);

        int  responses = 0;
        bool completed = false;
        bool timedOut  = false;
        bool usedTls   = false;
        bool usedAlpn  = false;

        void finish()
        {
            (void)timeout->unschedule(*loop);
            (void)client->close();
        }

        void onResponse(SC::HttpAsyncClientResponse& response)
        {
            responses++;
            const SC::TlsVersion version = transport->getTlsInfo().negotiatedVersion;
            usedTls                      = version == SC::TlsVersion::TLS12 or version == SC::TlsVersion::TLS13;
            usedAlpn                     = transport->getTlsInfo().applicationProtocol == "http/1.1";

            SC::Function<void(SC::HttpAsyncClientResponse&)> onEnd;
            onEnd.bind<Context, &Context::onBodyEnd>(*this);
            collector->attach(response, SC::move(onEnd));
        }

        void onBodyEnd(SC::HttpAsyncClientResponse& response)
        {
            completed = response.getParser().statusCode == 200;
            finish();
        }

        void onError(SC::Result result)
        {
            clientError = result;
            finish();
        }

        void onTimeout(SC::AsyncLoopTimeout::Result& result)
        {
            if (result.isValid())
            {
                timedOut = true;
                (void)client->close();
            }
        }
    } context;

    SC::AsyncLoopTimeout timeout;
    context.client    = &client;
    context.transport = &transport;
    context.collector = &collector;
    context.loop      = &loop;
    context.timeout   = &timeout;
    client.onResponse.bind<Context, &Context::onResponse>(context);
    client.onError.bind<Context, &Context::onError>(context);
    timeout.callback.bind<Context, &Context::onTimeout>(context);

    SC::Result runResult = timeout.start(loop, SC::TimeMs{30000});
    if (runResult)
    {
        runResult = client.get(loop, url);
    }
    if (runResult)
    {
        runResult = loop.run();
    }

    collector.detach();
    (void)client.close();
    const SC::Result transportClose  = transport.close();
    const SC::Result connectionClose = networkConnection.shutdown();
    const SC::Result loopClose       = loop.close();
    const SC::Result runtimeClose    = runtime.close();

    SC_TRY(runResult);
    SC_TRY(context.clientError);
    SC_TRY(transportClose);
    SC_TRY(connectionClose);
    SC_TRY(loopClose);
    SC_TRY(runtimeClose);
    SC_TRY(SC::Result::Explicit(context.responses == 1 and context.completed and context.usedTls and
                                context.usedAlpn and not context.timedOut));
    return SC::Result(true);
}

static SC::Result runNetworkHttpsLibreSSLInterop(SC::uint16_t port)
{
    SC::String identityPath = SC::StringEncoding::Ascii;
    SC::String peerPemPath  = SC::StringEncoding::Ascii;
    SC::String portString   = SC::StringEncoding::Ascii;
    SC_TRY(SC::StringBuilder::format(identityPath, "/tmp/sc-https-network-client-identity-{}.p12", port));
    SC_TRY(SC::StringBuilder::format(peerPemPath, "/tmp/sc-https-network-client-peer-{}.pem", port));
    SC_TRY(SC::StringBuilder::format(portString, "{}", port));

    char       identityBytes[4096];
    SC::size_t identitySize = 0;
    SC_TRY(decodeBase64({ApiLocalhostPkcs12Base64, sizeof(ApiLocalhostPkcs12Base64) - 1}, identityBytes, identitySize));

    SC::FileDescriptor identityFile;
    SC_TRY(identityFile.open(identityPath.view(), SC::FileOpen::Write));
    SC_TRY(identityFile.write({identityBytes, identitySize}, 0));
    SC_TRY(identityFile.close());

    SC::Process extractor;
    SC_TRY(extractor.exec({"/usr/bin/openssl", "pkcs12", "-in", identityPath.view(), "-out", peerPemPath.view(),
                           "-nodes", "-passin", "pass:test"},
                          SC::Process::StdOut::Ignore(), SC::Process::StdIn(), SC::Process::StdErr::Ignore()));
    SC_TRY(SC::Result::Explicit(extractor.getExitStatus() == 0));

    SC::TlsNetworkRuntime runtime;
    SC_TRY(runtime.init());

    SC::AsyncEventLoop loop;
    SC_TRY(createHttpsTestEventLoop(loop));

    SC::HttpAsyncClientConnection<4, 6, 8 * 1024, 8 * 1024> httpStorage;
    SC::HttpAsyncClient                                     client;
    SC_TRY(client.init(httpStorage));

    SC::TlsNetworkEvent              networkEvents[16];
    SC::AsyncReadableStream::Request readableRequests[4];
    SC::AsyncWritableStream::Request writableRequests[4];
    SC::TlsNetworkConnection         networkConnection;
    SC_TRY(networkConnection.init(runtime, loop, httpStorage.buffersPool, networkEvents, readableRequests,
                                  writableRequests));

    SC::HttpsNetworkClientOptions options;
    options.tls.minimumVersion = SC::TlsVersion::TLS13;
    options.tls.maximumVersion = SC::TlsVersion::TLS13;
    options.tls.caCertificates = {ApiLocalhostPkcs12Certificate, sizeof(ApiLocalhostPkcs12Certificate) - 1};
    options.endpointHost       = "127.0.0.1";

    SC::HttpsNetworkClientTransport transport;
    transport.setOptions(options);
    SC_TRY(transport.init(client, networkConnection));

    HttpsBodyCollector collector;
    collector.discardData = true;

    struct Context
    {
        SC::HttpAsyncClient*             client    = nullptr;
        SC::HttpsNetworkClientTransport* transport = nullptr;
        HttpsBodyCollector*              collector = nullptr;
        SC::AsyncEventLoop*              loop      = nullptr;
        SC::AsyncLoopTimeout*            timeout   = nullptr;

        SC::Result clientError = SC::Result(true);

        int  responses = 0;
        bool completed = false;
        bool timedOut  = false;
        bool usedTls13 = false;
        bool usedAlpn  = false;

        void finish()
        {
            (void)timeout->unschedule(*loop);
            (void)client->close();
        }

        void onResponse(SC::HttpAsyncClientResponse& response)
        {
            responses++;
            SC::Function<void(SC::HttpAsyncClientResponse&)> onEnd;
            onEnd.bind<Context, &Context::onBodyEnd>(*this);
            collector->attach(response, SC::move(onEnd));
        }

        void onBodyEnd(SC::HttpAsyncClientResponse& response)
        {
            completed = response.getParser().statusCode == 200;
            usedTls13 = transport->getTlsInfo().negotiatedVersion == SC::TlsVersion::TLS13;
            usedAlpn  = transport->getTlsInfo().applicationProtocol == "http/1.1";
            finish();
        }

        void onError(SC::Result result)
        {
            clientError = result;
            finish();
        }

        void onTimeout(SC::AsyncLoopTimeout::Result& result)
        {
            if (result.isValid())
            {
                timedOut = true;
                (void)client->close();
            }
        }
    } context;

    SC::AsyncLoopTimeout timeout;
    context.client    = &client;
    context.transport = &transport;
    context.collector = &collector;
    context.loop      = &loop;
    context.timeout   = &timeout;
    client.onResponse.bind<Context, &Context::onResponse>(context);
    client.onError.bind<Context, &Context::onError>(context);
    timeout.callback.bind<Context, &Context::onTimeout>(context);

    SC::Process           server;
    static constexpr char response[] = "HTTP/1.1 200 OK\r\nContent-Length: 2\r\nConnection: close\r\n\r\nOK";
    SC_TRY(server.launch({"/usr/bin/openssl", "s_server", "-accept", portString.view(), "-cert", peerPemPath.view(),
                          "-key", peerPemPath.view(), "-alpn", "http/1.1", "-quiet", "-tls1_3"},
                         SC::Process::StdOut::Ignore(), SC::StringSpan(response), SC::Process::StdErr::Ignore()));
    SC::Thread::Sleep(200);

    SC::String url       = SC::StringEncoding::Ascii;
    SC::Result runResult = SC::Result(true);
    if (not SC::StringBuilder::format(url, "https://api.localhost:{}/", port))
    {
        runResult = SC::Result(false);
    }
    if (runResult)
    {
        runResult = timeout.start(loop, SC::TimeMs{10000});
    }
    if (runResult)
    {
        runResult = client.get(loop, url.view());
    }
    if (runResult)
    {
        runResult = loop.run();
    }

    (void)::kill(server.processID.pid, SIGTERM);
    const SC::Result serverExit = server.waitForExitSync();

    collector.detach();
    (void)client.close();
    const SC::Result transportClose  = transport.close();
    const SC::Result connectionClose = networkConnection.shutdown();
    const SC::Result loopClose       = loop.close();
    const SC::Result runtimeClose    = runtime.close();

    SC_TRY(SC::Result::Explicit(runResult));
    SC_TRY(SC::Result::Explicit(serverExit));
    SC_TRY(SC::Result::Explicit(context.clientError));
    SC_TRY(SC::Result::Explicit(transportClose));
    SC_TRY(SC::Result::Explicit(connectionClose));
    SC_TRY(SC::Result::Explicit(loopClose));
    SC_TRY(SC::Result::Explicit(runtimeClose));
    SC_TRY(SC::Result::Explicit(context.responses == 1));
    SC_TRY(SC::Result::Explicit(context.completed));
    SC_TRY(SC::Result::Explicit(not context.timedOut));
    SC_TRY(SC::Result::Explicit(context.usedTls13));
    SC_TRY(SC::Result::Explicit(context.usedAlpn));
    return SC::Result(true);
}

template <size_t Count>
static SC::Result runNetworkHttpsPeerInterop(SC::uint16_t port)
{
    SC::ProcessEnvironment environment;
    SC::StringSpan         script;
    SC_TRY(environment.get("SC_NETWORK_PEER", script));
    SC::String portString = SC::StringEncoding::Ascii;
    SC_TRY(SC::StringBuilder::format(portString, "{}", port));
    char   identityBytes[4096];
    size_t identitySize = 0;
    SC_TRY(decodeBase64({ApiLocalhostPkcs12Base64, sizeof(ApiLocalhostPkcs12Base64) - 1}, identityBytes, identitySize));

    SC::TlsNetworkRuntime runtime;
    SC_TRY(runtime.init());
    SC_TRY(SC::Result::Explicit(runtime.supportsServerIdentity()));

    SC::TlsPkcs12Identity identityOptions;
    identityOptions.data     = {identityBytes, identitySize};
    identityOptions.password = "test";
    SC::TlsNetworkIdentity identity;
    SC_TRY(identity.init(runtime, identityOptions));

    SC::AsyncEventLoop loop;
    SC_TRY(createHttpsTestEventLoop(loop));

    using ServerConnection = SC::HttpAsyncConnection<4, 6, 8 * 1024, 8 * 1024>;
    ServerConnection    serverStorage[Count];
    SC::HttpAsyncServer server;
    SC_TRY(server.init(SC::Span<ServerConnection>(serverStorage)));

    SC::TlsNetworkConnectionStorage scratch[Count];
    SC::TlsNetworkConnection        connections[Count];
    SC::TlsNetworkConnection*       tlsSlots[Count];
    for (size_t idx = 0; idx < Count; ++idx)
    {
        tlsSlots[idx] = &connections[idx];
        SC_TRY(scratch[idx].init(connections[idx], runtime, loop, serverStorage[idx].buffersPool));
    }

    SC::TlsNetworkEvent       listenerEvents[16];
    SC::TlsNetworkListener    listener;
    SC::TlsNetworkConnection* duplicate[] = {tlsSlots[0], tlsSlots[0]};
    SC_TRY(SC::Result::Explicit(not listener.init(runtime, loop, duplicate, listenerEvents)));
    SC_TRY(listener.init(runtime, loop, tlsSlots, listenerEvents));
    SC_TRY(SC::Result::Explicit(not connections[0].shutdown()));
    SC::TlsNetworkListener competing;
    SC_TRY(SC::Result::Explicit(not competing.init(runtime, loop, tlsSlots, listenerEvents)));

    SC::HttpsNetworkServerConnection networkStorage[Count];
    SC::HttpsNetworkServerTransport  transport;
    networkStorage[0].setStorage(serverStorage[0], connections[1]);
    networkStorage[1].setStorage(serverStorage[1], connections[0]);
    SC_TRY(SC::Result::Explicit(not transport.init(server, listener, networkStorage)));
    for (size_t idx = 0; idx < Count; ++idx)
        networkStorage[idx].setStorage(serverStorage[idx], connections[idx]);
    SC::HttpsNetworkServerOptions options;
    options.tls.minimumVersion = SC::TlsVersion::TLS13;
    options.tls.maximumVersion = SC::TlsVersion::TLS13;
    transport.setOptions(options);
    SC_TRY(transport.init(server, listener, networkStorage));
    options.address = "not-a-numeric-address";
    transport.setOptions(options);
    SC_TRY(SC::Result::Explicit(
        transport.start(loop, port, identity).isError(SC::TlsResultCategory, SC::TlsError::NetworkInvalidBindAddress)));
    SC_TRY(SC::Result::Explicit(not server.isStarted() and not transport.isActive()));
    options.address = "127.0.0.1";
    transport.setOptions(options);

    struct NetworkPeerContext
    {
        SC::HttpsNetworkServerTransport& transport;
        SC::TlsNetworkConnection*        slots;
        ServerConnection*                storage;
        bool                             stopRequested  = false;
        bool                             replaced       = false;
        SC::Result                       responseResult = SC::Result(true);
        SC::Result                       transportError = SC::Result(true);

        int  requests = 0;
        int  refusals = 0;
        bool ready    = false;
        bool timedOut = false;
        bool finished = false;

        size_t countState(SC::TlsNetworkConnection::State state) const
        {
            size_t count = 0;
            for (size_t i = 0; i < Count; ++i)
                if (slots[i].getState() == state)
                    ++count;
            return count;
        }

        void onRequest(SC::HttpConnection& connection)
        {
            const size_t idx  = &connection == &storage[0] ? 0 : 1;
            const auto*  info = transport.getTlsInfo(connection);
            if (not info or info->negotiatedVersion != SC::TlsVersion::TLS13)
            {
                responseResult = SC::Result(false);
                return;
            }
            const auto path = connection.request.getURL();
            if (Count > 2)
            {
                using State = SC::TlsNetworkConnection::State;
                if (path == "/idle")
                    responseResult = connection.response.sendBody(
                        200, countState(State::Idle) ? SC::StringSpan("IDLE") : SC::StringSpan("BUSY"));
                else if (path == "/pending")
                    responseResult = connection.response.sendBody(
                        200, countState(State::Starting) ? SC::StringSpan("WAITING") : SC::StringSpan("BUSY"));
                else if (path == "/stop")
                    stopRequested = countState(State::Starting) == 1 and countState(State::Ready) == Count - 1;
                else
                {
                    ++requests;
                    responseResult = connection.response.sendBody(200, path);
                }
            }
            else if (path == "/network")
            {
                requests++;
                responseResult = connection.response.sendBody(200, "INDEPENDENT");
            }
            else if (path == "/first" and idx == 0)
                responseResult = connection.response.sendBody(200, "FIRST");
            else if (path == "/second" and idx == 1)
                responseResult = connection.response.sendBody(200, "SECOND");
            else if (path == "/idle" and idx == 0)
            {
                if (slots[1].getState() == SC::TlsNetworkConnection::State::Idle)
                    responseResult = connection.response.sendBody(200, "IDLE");
                else
                    responseResult = connection.response.sendBody(200, "BUSY");
            }
            else if (path == "/replacement" and idx == 1)
            {
                replaced       = true;
                responseResult = connection.response.sendBody(200, "REUSED");
            }
            else if (path == "/stop" and idx == 0 and replaced and
                     slots[1].getState() == SC::TlsNetworkConnection::State::Ready)
                stopRequested = true;
            else
                responseResult = SC::Result(false);
        }

        void onError(SC::Result result)
        {
            if (requests == refusals + 1 and
                result.isError(SC::TlsResultCategory, SC::TlsNetworkError::NetworkConnectionNativeConnectionFailed))
            {
                refusals++;
                return;
            }
            transportError = result;
        }
    } context{transport, connections, serverStorage};

    SC::AsyncLoopTimeout timeout;
    timeout.callback  = [&context](SC::AsyncLoopTimeout::Result&) { context.timedOut = true; };
    transport.onReady = [&context](SC::uint16_t) { context.ready = true; };
    transport.onError.bind<NetworkPeerContext, &NetworkPeerContext::onError>(context);
    server.onRequest.bind<NetworkPeerContext, &NetworkPeerContext::onRequest>(context);
    server.onError.bind<NetworkPeerContext, &NetworkPeerContext::onError>(context);

    SC_TRY(timeout.start(loop, SC::TimeMs{Count > 2 ? 110000 : 20000}));
    SC_TRY(transport.start(loop, port, identity));
    SC_TRY(SC::Result::Explicit(not transport.close() and not listener.shutdown()));
    while (not context.ready and context.transportError and not context.timedOut)
        SC_TRY(loop.runOnce());

    SC::AsyncLoopWakeUp finished;
    finished.callback     = [&context](SC::AsyncLoopWakeUp::Result&) { context.finished = true; };
    SC::Result peerResult = SC::Result(true);
    const int  attempts   = Count > 2 ? 1 : 4;
    for (int attempt = 0; attempt < attempts and peerResult and context.transportError and not context.timedOut;
         ++attempt)
    {
        context.finished = false;
        SC::Thread peerThread;
        auto       runPeer = [&](SC::Thread&)
        {
            SC::Process    process;
            SC::StringSpan certificate = ApiLocalhostPkcs12Certificate;
            SC::StringSpan version     = Count > 2      ? SC::StringSpan("stress")
                                         : attempt == 3 ? SC::StringSpan("concurrent")
                                         : attempt == 1 ? SC::StringSpan("TLSv1.2")
                                                        : SC::StringSpan("TLSv1.3");
            peerResult                 = process.exec({"/usr/bin/env", "node", script, portString.view(), version},
                                                      SC::Process::StdOut(), certificate);
            if (peerResult)
                peerResult = SC::Result::Explicit(process.getExitStatus() == 0);
            (void)finished.wakeUp(loop);
        };
        SC_TRY(finished.start(loop));
        SC_TRY(peerThread.start([&runPeer](SC::Thread& thread) { runPeer(thread); }));
        // A peer can finish before the native cancellation barrier returns the slot.
        SC::Result ran = SC::Result(true);
        while (ran and not context.timedOut and
               (not context.finished or context.countState(SC::TlsNetworkConnection::State::Idle) != Count))
        {
            ran = loop.runOnce();
            if (ran and context.stopRequested and transport.isActive())
                ran = transport.stop();
        }
        SC_TRY(peerThread.join());
        SC_TRY(ran);
    }
    if (not context.timedOut)
        SC_TRY(timeout.unschedule(loop));
    if (transport.isActive())
        SC_TRY(transport.stop());
    SC_TRY(loop.run());

    SC_TRY(server.close());
    SC_TRY(listener.close());
    SC_TRY(transport.close());
    // Reclaim the same HTTP and TLS slots and stop a second listener before readiness.
    SC_TRY(server.init(SC::Span<ServerConnection>(serverStorage)));
    SC_TRY(transport.init(server, listener, networkStorage));
    SC_TRY(transport.start(loop, 0, identity));
    SC_TRY(transport.stop());
    SC_TRY(loop.run());
    SC_TRY(server.close());
    SC_TRY(listener.close());
    SC_TRY(transport.close());
    SC_TRY(listener.shutdown());
    for (auto& connection : connections)
        SC_TRY(connection.shutdown());
    SC_TRY(loop.close());
    SC_TRY(identity.close());
    SC_TRY(runtime.close());

    SC_TRY(context.responseResult);
    SC_TRY(context.transportError);
    SC_TRY(peerResult);
    SC_TRY(SC::Result::Explicit(context.ready and context.stopRequested and not context.timedOut));
    SC_TRY(SC::Result::Explicit(Count > 2 ? context.requests == 2032 and context.refusals == 0
                                          : context.requests == 2 and context.refusals == 2));
    return SC::Result(true);
}
#endif
