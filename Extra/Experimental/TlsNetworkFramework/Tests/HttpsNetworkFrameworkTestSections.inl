// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT

// Include inside the HttpsTest constructor.
#if SC_PLATFORM_APPLE
if (test_section("Network framework adapters serve HTTPS keep-alive"))
{
    char   identityBytes[4096];
    size_t identitySize = 0;
    SC_TEST_EXPECT(
        decodeBase64({ApiLocalhostPkcs12Base64, sizeof(ApiLocalhostPkcs12Base64) - 1}, identityBytes, identitySize));

    TlsNetworkRuntime runtime;
    SC_TEST_EXPECT(runtime.init());
    if (runtime.supportsServerIdentity())
    {
        TlsPkcs12Identity identityOptions;
        identityOptions.data     = {identityBytes, identitySize};
        identityOptions.password = "test";
        TlsNetworkIdentity identity;
        SC_TEST_EXPECT(identity.init(runtime, identityOptions));

        AsyncEventLoop loop;
        SC_TEST_EXPECT(createHttpsTestEventLoop(loop));

        using ServerConnection = HttpAsyncConnection<4, 6, 8 * 1024, 8 * 1024>;
        ServerConnection serverStorage[1];
        HttpAsyncServer  server;
        SC_TEST_EXPECT(server.init(Span<ServerConnection>(serverStorage)));

        TlsNetworkEvent              serverEvents[16];
        AsyncReadableStream::Request serverReadableRequests[4];
        AsyncWritableStream::Request serverWritableRequests[4];
        TlsNetworkConnection         serverTls;
        SC_TEST_EXPECT(serverTls.init(runtime, loop, serverStorage[0].buffersPool, serverEvents, serverReadableRequests,
                                      serverWritableRequests));
        TlsNetworkConnection* serverSlots[] = {&serverTls};

        TlsNetworkEvent    listenerEvents[16];
        TlsNetworkListener listener;
        SC_TEST_EXPECT(listener.init(runtime, loop, serverSlots, listenerEvents));

        HttpsNetworkServerConnection serverNetworkStorage[1];
        serverNetworkStorage[0].setStorage(serverStorage[0], serverTls);
        HttpsNetworkServerTransport serverTransport;
        HttpsNetworkServerOptions   serverOptions;
        serverOptions.tls.minimumVersion = TlsVersion::TLS13;
        serverOptions.tls.maximumVersion = TlsVersion::TLS13;
        serverTransport.setOptions(serverOptions);
        SC_TEST_EXPECT(serverTransport.init(server, listener, serverNetworkStorage));

        HttpAsyncClientConnection<4, 6, 8 * 1024, 8 * 1024> clientStorage;
        HttpAsyncClient                                     client;
        SC_TEST_EXPECT(client.init(clientStorage));

        TlsNetworkEvent              clientEvents[16];
        AsyncReadableStream::Request clientReadableRequests[4];
        AsyncWritableStream::Request clientWritableRequests[4];
        TlsNetworkConnection         clientTls;
        SC_TEST_EXPECT(clientTls.init(runtime, loop, clientStorage.buffersPool, clientEvents, clientReadableRequests,
                                      clientWritableRequests));

        HttpsNetworkClientOptions clientOptions;
        clientOptions.tls.minimumVersion = TlsVersion::TLS13;
        clientOptions.tls.maximumVersion = TlsVersion::TLS13;
        clientOptions.tls.caCertificates = {ApiLocalhostPkcs12Certificate, sizeof(ApiLocalhostPkcs12Certificate) - 1};
        clientOptions.endpointHost       = "127.0.0.1";
        HttpsNetworkClientTransport clientTransport;
        clientTransport.setOptions(clientOptions);
        SC_TEST_EXPECT(clientTransport.init(client, clientTls));

        char               bodyStorage[64];
        HttpsBodyCollector collector;
        collector.storage = bodyStorage;
        String url        = StringEncoding::Ascii;

        AsyncLoopTimeout timeout;
        AsyncLoopTimeout finish;
        struct NetworkHttpsContext
        {
            HttpsTest*                   test            = nullptr;
            AsyncEventLoop*              loop            = nullptr;
            TlsNetworkConnection*        clientTls       = nullptr;
            HttpAsyncClient*             client          = nullptr;
            HttpsNetworkClientTransport* clientTransport = nullptr;
            HttpsNetworkServerTransport* serverTransport = nullptr;
            HttpsBodyCollector*          collector       = nullptr;
            AsyncLoopTimeout*            timeout         = nullptr;
            AsyncLoopTimeout*            finish          = nullptr;
            String*                      url             = nullptr;

            bool listenerReady = false;
            bool serverStopped = false;
            bool timedOut      = false;
            bool errored       = false;

            int responses      = 0;
            int responseEnds   = 0;
            int serverRequests = 0;

            void fail(Result result)
            {
                errored = true;
                test->recordExpectation("Network HTTPS callback", result);
                cancelAll();
            }

            void cancelAll()
            {
                (void)client->close();
                if (not serverStopped)
                {
                    serverStopped = serverTransport->stop();
                }
                (void)clientTls->cancel();
            }

            void onListenerReady(uint16_t port)
            {
                listenerReady        = true;
                const bool formatted = StringBuilder::format(*url, "https://api.localhost:{}/network", port);
                test->recordExpectation("Network HTTPS URL", formatted);
                if (formatted)
                {
                    Result started = client->get(*loop, url->view(), true);
                    test->recordExpectation("Network HTTPS request", started);
                    if (not started)
                    {
                        cancelAll();
                    }
                }
            }

            void onResponse(HttpAsyncClientResponse& newResponse)
            {
                responses++;
                Function<void(HttpAsyncClientResponse&)> onEnd;
                onEnd.bind<NetworkHttpsContext, &NetworkHttpsContext::onBodyEnd>(*this);
                collector->attach(newResponse, move(onEnd));
            }

            void onRequest(HttpConnection& connection)
            {
                serverRequests++;
                test->recordExpectation("Network HTTPS response send", connection.response.sendBody(200, "network"));
            }

            void onBodyEnd(HttpAsyncClientResponse& completedResponse)
            {
                responseEnds++;
                test->recordExpectation("Network HTTPS response status",
                                        completedResponse.getParser().statusCode == 200);
                test->recordExpectation("Network HTTPS response body", bytesEqual(collector->view(), {"network", 7}));
                if (responseEnds == 1)
                {
                    finish->callback.bind<NetworkHttpsContext, &NetworkHttpsContext::onSecondRequest>(*this);
                    test->recordExpectation("Network HTTPS defer second request", finish->start(*loop, TimeMs{0}));
                    return;
                }
                test->recordExpectation("Network HTTPS TLS version",
                                        clientTransport->getTlsInfo().negotiatedVersion == TlsVersion::TLS13);
                test->recordExpectation("Network HTTPS ALPN",
                                        clientTransport->getTlsInfo().applicationProtocol == "http/1.1");
                test->recordExpectation("Network HTTPS timeout cancel", timeout->unschedule(*loop));
                finish->callback.bind<NetworkHttpsContext, &NetworkHttpsContext::onFinish>(*this);
                test->recordExpectation("Network HTTPS deferred finish", finish->start(*loop, TimeMs{0}));
            }

            void onSecondRequest(AsyncLoopTimeout::Result&)
            {
                test->recordExpectation("Network HTTPS reused request", client->get(*loop, url->view(), true));
            }

            void onFinish(AsyncLoopTimeout::Result&)
            {
                test->recordExpectation("Network HTTPS client close", client->close());
                serverStopped = serverTransport->stop();
                test->recordExpectation("Network HTTPS server stop", serverStopped);
            }

            void onTimeout(AsyncLoopTimeout::Result& result)
            {
                if (result.isValid())
                {
                    timedOut = true;
                    cancelAll();
                }
            }
        } context;
        context.test            = this;
        context.loop            = &loop;
        context.clientTls       = &clientTls;
        context.client          = &client;
        context.clientTransport = &clientTransport;
        context.serverTransport = &serverTransport;
        context.collector       = &collector;
        context.timeout         = &timeout;
        context.finish          = &finish;
        context.url             = &url;

        server.onRequest.bind<NetworkHttpsContext, &NetworkHttpsContext::onRequest>(context);
        server.onError.bind<NetworkHttpsContext, &NetworkHttpsContext::fail>(context);
        serverTransport.onReady.bind<NetworkHttpsContext, &NetworkHttpsContext::onListenerReady>(context);
        serverTransport.onError.bind<NetworkHttpsContext, &NetworkHttpsContext::fail>(context);
        client.onResponse.bind<NetworkHttpsContext, &NetworkHttpsContext::onResponse>(context);
        client.onError.bind<NetworkHttpsContext, &NetworkHttpsContext::fail>(context);
        timeout.callback.bind<NetworkHttpsContext, &NetworkHttpsContext::onTimeout>(context);

        SC_TEST_EXPECT(timeout.start(loop, TimeMs{5000}));
        SC_TEST_EXPECT(serverTransport.start(loop, 0, identity));
        SC_TEST_EXPECT(loop.run());

        SC_TEST_EXPECT(context.listenerReady);
        SC_TEST_EXPECT(context.responses == 2);
        SC_TEST_EXPECT(context.responseEnds == 2);
        SC_TEST_EXPECT(context.serverRequests == 2);
        SC_TEST_EXPECT(context.serverStopped);
        SC_TEST_EXPECT(not context.timedOut);
        SC_TEST_EXPECT(not context.errored);
        SC_TEST_EXPECT(collector.valid);
        SC_TEST_EXPECT(not clientTransport.isActive());

        SC_TEST_EXPECT(client.close());
        SC_TEST_EXPECT(server.close());
        SC_TEST_EXPECT(clientTransport.close());
        SC_TEST_EXPECT(listener.close());
        SC_TEST_EXPECT(serverTransport.close());
        SC_TEST_EXPECT(listener.shutdown());
        SC_TEST_EXPECT(clientTls.shutdown());
        SC_TEST_EXPECT(serverTls.shutdown());
        SC_TEST_EXPECT(loop.close());
        SC_TEST_EXPECT(identity.close());
    }
    SC_TEST_EXPECT(runtime.close());
}

if (test_section("Network framework client uses independent system trust", Execute::OnlyExplicit))
{
    const char* enabled = ::getenv("SC_HTTPS_RUN_NETWORK_SYSTEM_TRUST_INTEROP");
    if (enabled != nullptr and strcmp(enabled, "1") == 0)
    {
        SC_TEST_EXPECT(runNetworkHttpsSystemTrustInterop("https://example.com/"));
    }
    else
    {
        SC_TEST_EXPECT(true);
    }
}

if (test_section("Network framework client verifies independent TLS13 server", Execute::OnlyExplicit))
{
    SC_TEST_EXPECT(runNetworkHttpsClientInterop(report.mapPort(9072), false));
}

if (test_section("Network framework client requests keep-alive from independent TLS13 server", Execute::OnlyExplicit))
{
    SC_TEST_EXPECT(runNetworkHttpsClientInterop(report.mapPort(9072), true));
}

if (test_section("Network framework TLS13 server rejects TLS12 and recovers", Execute::OnlyExplicit))
{
    SC_TEST_EXPECT(runNetworkHttpsPeerInterop<2>(report.mapPort(9071)));
}

if (test_section("fixed TLS13 server reuses concurrent connections", Execute::OnlyExplicit))
{
    using Fixed = HttpsServer<2, TlsVersion::TLS13>;
    using Mixed = HttpsNegotiatingServer<2>;
    static_assert(sizeof(Mixed) == sizeof(Fixed), "Negotiation should not reserve socket storage");
    SC_TEST_EXPECT(runFixedHttpsServer<Fixed>(report.mapPort(9073), Fixed::forVersion(TlsVersion::TLS13)));
    SC_TEST_EXPECT(runFixedHttpsServer<Mixed>(report.mapPort(9076), Mixed::forNegotiation()));
}
if (test_section("Network framework HTTPS connection stress", Execute::OnlyExplicit))
{
    SC_TEST_EXPECT(runNetworkHttpsPeerInterop<16>(report.mapPort(9071)));
}
#endif
