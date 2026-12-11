// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT

// Include inside the TlsTest constructor.
#if SC_PLATFORM_APPLE
if (test_section("Network.framework runtime loads without transport side effects"))
{
    runTlsTestSection(
        [&]
        {
            TlsNetworkRuntime runtime;
            SC_TEST_EXPECT(runtime.init());
            SC_TEST_EXPECT(runtime.isInitialized());
            SC_TEST_EXPECT(runtime.supportsClient());
            SC_TEST_EXPECT(not runtime.init());
            SC_TEST_EXPECT(runtime.supportsServerIdentity());
            SC_TEST_EXPECT(runtime.close());
            SC_TEST_EXPECT(not runtime.isInitialized());
            SC_TEST_EXPECT(not runtime.supportsServerIdentity());
        });
}

if (test_section("Network.framework imports a memory-only server identity"))
{
    runTlsTestSection(
        [&]
        {
            TlsNetworkRuntime runtime;
            SC_TEST_EXPECT(runtime.init());
            if (runtime.supportsServerIdentity())
            {
                char   identityBytes[4096];
                size_t identitySize = 0;
                SC_TEST_EXPECT(decodeBase64({ApiLocalhostPkcs12Base64, sizeof(ApiLocalhostPkcs12Base64) - 1},
                                            identityBytes, identitySize));

                TlsPkcs12Identity identityOptions;
                identityOptions.data     = {identityBytes, identitySize};
                identityOptions.password = "test";

                TlsNetworkIdentity identity;
                SC_TEST_EXPECT(identity.init(runtime, identityOptions));
                SC_TEST_EXPECT(identity.isInitialized());
                SC_TEST_EXPECT(not runtime.close());
                SC_TEST_EXPECT(identity.close());
                SC_TEST_EXPECT(not identity.isInitialized());
            }
            SC_TEST_EXPECT(runtime.close());
        });
}

if (test_section("Network.framework production event ring is bounded"))
{
    runTlsTestSection(
        [&]
        {
            TlsNetworkEvent     eventStorage[4];
            TlsNetworkEventRing ring;
            SC_TEST_EXPECT(ring.init(eventStorage));
            SC_TEST_EXPECT(ring.capacity() == 3);
            SC_TEST_EXPECT(ring.isEmpty());

            TlsNetworkEvent event;
            event.type = TlsNetworkEventType::ConnectionState;
            SC_TEST_EXPECT(ring.push(event));
            SC_TEST_EXPECT(ring.push(event));
            SC_TEST_EXPECT(ring.push(event));
            SC_TEST_EXPECT(not ring.push(event));
            SC_TEST_EXPECT(ring.hasOverflowed());

            TlsNetworkEvent popped;
            SC_TEST_EXPECT(ring.pop(popped));
            SC_TEST_EXPECT(popped.type == TlsNetworkEventType::ConnectionState);
            SC_TEST_EXPECT(not ring.reset());
            SC_TEST_EXPECT(ring.pop(popped));
            SC_TEST_EXPECT(ring.pop(popped));
            SC_TEST_EXPECT(not ring.pop(popped));
            SC_TEST_EXPECT(ring.reset());
            SC_TEST_EXPECT(not ring.hasOverflowed());
        });
}

if (test_section("Network.framework connection waits for cancellation barrier"))
{
    runTlsTestSection(
        [&]
        {
            TlsNetworkRuntime runtime;
            SC_TEST_EXPECT(runtime.init());

            AsyncEventLoop loop;
            SC_TEST_EXPECT(loop.create());

            AsyncBufferView buffers[4];
            char            bufferMemory[4096];
            SC_TEST_EXPECT(AsyncBuffersPool::sliceInEqualParts(buffers, bufferMemory, 4));
            AsyncBuffersPool buffersPool;
            buffersPool.setBuffers(buffers);

            TlsNetworkEvent              events[8];
            AsyncReadableStream::Request readableRequests[2];
            AsyncWritableStream::Request writableRequests[2];
            TlsNetworkConnection         connection;
            SC_TEST_EXPECT(connection.init(runtime, loop, buffersPool, events, readableRequests, writableRequests));
            SC_TEST_EXPECT(not runtime.close());

            bool closed                 = false;
            connection.onClosed         = [&closed] { closed = true; };
            unsigned readyNotifications = 0;
            unsigned errorNotifications = 0;
            connection.onReady          = [&readyNotifications] { readyNotifications++; };
            connection.onError          = [&errorNotifications](Result) { errorNotifications++; };

            TlsClientOptions options;
            options.serverName = "api.localhost";
            SC_TEST_EXPECT(connection.startClient("127.0.0.1", 9, options));
            SC_TEST_EXPECT(not connection.close());
            SC_TEST_EXPECT(connection.cancel());
            TlsNetworkConnectionTestAccess::dispatchState(connection, 3);
            SC_TEST_EXPECT(connection.getState() == TlsNetworkConnection::State::Cancelling);
            SC_TEST_EXPECT(readyNotifications == 0);
            TlsNetworkConnectionTestAccess::dispatchState(connection, 4);
            SC_TEST_EXPECT(connection.getState() == TlsNetworkConnection::State::Cancelling);
            SC_TEST_EXPECT(errorNotifications == 0);
            SC_TEST_EXPECT(not connection.canClose());
            SC_TEST_EXPECT(loop.run());
            SC_TEST_EXPECT(closed);
            SC_TEST_EXPECT(connection.canClose());
            SC_TEST_EXPECT(connection.close());
            SC_TEST_EXPECT(connection.getState() == TlsNetworkConnection::State::Idle);
            SC_TEST_EXPECT(not runtime.close());
            SC_TEST_EXPECT(connection.shutdown());
            SC_TEST_EXPECT(runtime.close());
            SC_TEST_EXPECT(loop.close());
        });
}

if (test_section("Network.framework listener waits for cancellation barrier"))
{
    runTlsTestSection(
        [&]
        {
            char   identityBytes[4096];
            size_t identitySize = 0;
            SC_TEST_EXPECT(decodeBase64({ApiLocalhostPkcs12Base64, sizeof(ApiLocalhostPkcs12Base64) - 1}, identityBytes,
                                        identitySize));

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
                SC_TEST_EXPECT(loop.create());

                AsyncBufferView buffers[4];
                char            bufferMemory[4096];
                SC_TEST_EXPECT(AsyncBuffersPool::sliceInEqualParts(buffers, bufferMemory, 4));
                AsyncBuffersPool buffersPool;
                buffersPool.setBuffers(buffers);

                TlsNetworkEvent              connectionEvents[8];
                AsyncReadableStream::Request readableRequests[2];
                AsyncWritableStream::Request writableRequests[2];
                TlsNetworkConnection         connection;
                SC_TEST_EXPECT(
                    connection.init(runtime, loop, buffersPool, connectionEvents, readableRequests, writableRequests));
                TlsNetworkConnection* slots[] = {&connection};

                TlsNetworkEvent    listenerEvents[8];
                TlsNetworkListener listener;
                SC_TEST_EXPECT(listener.init(runtime, loop, slots, listenerEvents));

                bool closed       = false;
                listener.onReady  = [&listener](uint16_t) { (void)listener.cancel(); };
                listener.onClosed = [&closed] { closed = true; };

                TlsServerOptions options;
                SC_TEST_EXPECT(listener.start(0, identity, options));
                SC_TEST_EXPECT(not listener.close());
                SC_TEST_EXPECT(loop.run());
                SC_TEST_EXPECT(closed);
                SC_TEST_EXPECT(listener.canClose());
                SC_TEST_EXPECT(listener.close());
                SC_TEST_EXPECT(listener.getState() == TlsNetworkListener::State::Idle);
                SC_TEST_EXPECT(listener.shutdown());
                SC_TEST_EXPECT(connection.shutdown());
                SC_TEST_EXPECT(loop.close());
                SC_TEST_EXPECT(identity.close());
            }
            SC_TEST_EXPECT(runtime.close());
        });
}

if (test_section("Network.framework private transport exchanges plaintext"))
{
    runTlsTestSection(
        [&]
        {
            char   identityBytes[4096];
            size_t identitySize = 0;
            SC_TEST_EXPECT(decodeBase64({ApiLocalhostPkcs12Base64, sizeof(ApiLocalhostPkcs12Base64) - 1}, identityBytes,
                                        identitySize));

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
                SC_TEST_EXPECT(loop.create());

                AsyncBufferView clientBuffers[10];
                char            clientMemory[8192];
                SC_TEST_EXPECT(AsyncBuffersPool::sliceInEqualParts({clientBuffers, 8}, clientMemory, 8));
                AsyncBuffersPool clientPool;
                clientPool.setBuffers(clientBuffers);

                AsyncBufferView serverBuffers[10];
                char            serverMemory[8192];
                SC_TEST_EXPECT(AsyncBuffersPool::sliceInEqualParts({serverBuffers, 8}, serverMemory, 8));
                AsyncBuffersPool serverPool;
                serverPool.setBuffers(serverBuffers);

                TlsNetworkEvent              clientEvents[16];
                AsyncReadableStream::Request clientReadableRequests[4];
                AsyncWritableStream::Request clientWritableRequests[4];
                TlsNetworkConnection         client;
                SC_TEST_EXPECT(client.init(runtime, loop, clientPool, clientEvents, clientReadableRequests,
                                           clientWritableRequests));

                TlsNetworkEvent              serverEvents[16];
                AsyncReadableStream::Request serverReadableRequests[4];
                AsyncWritableStream::Request serverWritableRequests[4];
                TlsNetworkConnection         server;
                SC_TEST_EXPECT(server.init(runtime, loop, serverPool, serverEvents, serverReadableRequests,
                                           serverWritableRequests));
                TlsNetworkConnection* slots[] = {&server};

                TlsNetworkEvent    listenerEvents[16];
                TlsNetworkListener listener;
                SC_TEST_EXPECT(listener.init(runtime, loop, slots, listenerEvents));

                AsyncLoopTimeout   timeout;
                AsyncLoopTimeout   cancellationTimeout;
                TlsNetworkExchange exchange;
                exchange.loop     = &loop;
                exchange.listener = &listener;
                exchange.client   = &client;
                exchange.timeout  = &timeout;
                listener.onReady.bind<TlsNetworkExchange, &TlsNetworkExchange::onListenerReady>(exchange);
                listener.onAccepted.bind<TlsNetworkExchange, &TlsNetworkExchange::onAccepted>(exchange);
                listener.onError.bind<TlsNetworkExchange, &TlsNetworkExchange::onError>(exchange);
                timeout.callback = [&exchange](AsyncLoopTimeout::Result& result) { exchange.onTimeout(result); };
                SC_TEST_EXPECT(timeout.start(loop, TimeMs{5000}));

                StringSpan       protocol = "sc-tls-test";
                TlsServerOptions options;
                options.minimumVersion = TlsVersion::TLS13;
                options.maximumVersion = TlsVersion::TLS13;
                options.alpnProtocols  = {&protocol, 1};
                SC_TEST_EXPECT(listener.start(0, identity, options));
                SC_TEST_EXPECT(loop.run());
                SC_TEST_EXPECT(exchange.listenerReady);
                SC_TEST_EXPECT(exchange.accepted);
                SC_TEST_EXPECT(exchange.clientReady);
                SC_TEST_EXPECT(exchange.serverReady);
                SC_TEST_EXPECT(exchange.clientMetadata);
                SC_TEST_EXPECT(exchange.serverMetadata);
                SC_TEST_EXPECT(exchange.clientListenerAdded);
                SC_TEST_EXPECT(exchange.clientEndListenerAdded);
                SC_TEST_EXPECT(exchange.clientCloseListenerAdded);
                SC_TEST_EXPECT(exchange.clientReadStarted);
                SC_TEST_EXPECT(exchange.clientWriteQueued);
                SC_TEST_EXPECT(exchange.clientWritten);
                SC_TEST_EXPECT(exchange.serverData);
                SC_TEST_EXPECT(exchange.serverWritten);
                SC_TEST_EXPECT(exchange.serverBufferRetained);
                SC_TEST_EXPECT(exchange.serverFinalRequested);
                SC_TEST_EXPECT(exchange.serverFinalized);
                SC_TEST_EXPECT(exchange.clientData);
                SC_TEST_EXPECT(exchange.clientEOF);
                SC_TEST_EXPECT(exchange.clientReadableClosed);
                SC_TEST_EXPECT(not exchange.errored);
                SC_TEST_EXPECT(not exchange.timedOut);
                SC_TEST_EXPECT(exchange.valid);
                SC_TEST_EXPECT(exchange.exchanged);
                SC_TEST_EXPECT(exchange.queueFull);
                SC_TEST_EXPECT(exchange.completedWrites == 3);
                SC_TEST_EXPECT(exchange.writeOrder == 1234);
                SC_TEST_EXPECT(exchange.received == 13);

                SC_TEST_EXPECT(listener.close());
                SC_TEST_EXPECT(client.close());
                SC_TEST_EXPECT(server.close());

                for (int scenario = 0; scenario < 2; ++scenario)
                {
                    TlsNetworkExchange rejected;
                    rejected.loop     = &loop;
                    rejected.listener = &listener;
                    rejected.client   = &client;
                    rejected.timeout  = &timeout;
                    if (scenario == 0)
                        rejected.serverName = "wrong.localhost";
                    else
                        rejected.useFixtureAnchor = false;
                    rejected.expectError = true;
                    listener.onReady.bind<TlsNetworkExchange, &TlsNetworkExchange::onListenerReady>(rejected);
                    listener.onAccepted.bind<TlsNetworkExchange, &TlsNetworkExchange::onAccepted>(rejected);
                    listener.onError.bind<TlsNetworkExchange, &TlsNetworkExchange::onError>(rejected);
                    timeout.callback = [&rejected](AsyncLoopTimeout::Result& result) { rejected.onTimeout(result); };
                    SC_TEST_EXPECT(timeout.start(loop, TimeMs{5000}));
                    SC_TEST_EXPECT(listener.start(0, identity, options));
                    SC_TEST_EXPECT(loop.run());
                    SC_TEST_EXPECT(rejected.listenerReady);
                    SC_TEST_EXPECT(rejected.accepted);
                    SC_TEST_EXPECT(rejected.errored);
                    SC_TEST_EXPECT(rejected.clientClosed);
                    SC_TEST_EXPECT(not rejected.clientReady);
                    SC_TEST_EXPECT(not rejected.exchanged);
                    SC_TEST_EXPECT(not rejected.timedOut);
                    SC_TEST_EXPECT(listener.close());
                    SC_TEST_EXPECT(client.close());
                    SC_TEST_EXPECT(server.close());
                }

                TlsNetworkExchange timedOut;
                timedOut.loop                = &loop;
                timedOut.listener            = &listener;
                timedOut.client              = &client;
                timedOut.timeout             = &timeout;
                timedOut.cancellationTimeout = &cancellationTimeout;
                timedOut.timeoutOnReady      = true;
                listener.onReady.bind<TlsNetworkExchange, &TlsNetworkExchange::onListenerReady>(timedOut);
                listener.onAccepted.bind<TlsNetworkExchange, &TlsNetworkExchange::onAccepted>(timedOut);
                listener.onError.bind<TlsNetworkExchange, &TlsNetworkExchange::onError>(timedOut);
                timeout.callback = [&timedOut](AsyncLoopTimeout::Result& result) { timedOut.onTimeout(result); };
                SC_TEST_EXPECT(timeout.start(loop, TimeMs{5000}));
                SC_TEST_EXPECT(listener.start(0, identity, options));
                SC_TEST_EXPECT(loop.run());
                SC_TEST_EXPECT(timedOut.listenerReady);
                SC_TEST_EXPECT(timedOut.accepted);
                SC_TEST_EXPECT(timedOut.clientReady);
                SC_TEST_EXPECT(timedOut.clientReadStarted);
                SC_TEST_EXPECT(timedOut.clientWriteQueued);
                SC_TEST_EXPECT(timedOut.cancellationTimedOut);
                SC_TEST_EXPECT(timedOut.cancelIssued);
                SC_TEST_EXPECT(timedOut.earlyCloseRejected);
                SC_TEST_EXPECT(timedOut.clientClosed);
                SC_TEST_EXPECT(not timedOut.errored);
                SC_TEST_EXPECT(not timedOut.timedOut);
                SC_TEST_EXPECT(timedOut.valid);
                SC_TEST_EXPECT(listener.close());
                SC_TEST_EXPECT(client.close());
                SC_TEST_EXPECT(server.close());

                TlsNetworkExchange cancelled;
                cancelled.loop          = &loop;
                cancelled.listener      = &listener;
                cancelled.client        = &client;
                cancelled.timeout       = &timeout;
                cancelled.cancelOnReady = true;
                listener.onReady.bind<TlsNetworkExchange, &TlsNetworkExchange::onListenerReady>(cancelled);
                listener.onAccepted.bind<TlsNetworkExchange, &TlsNetworkExchange::onAccepted>(cancelled);
                listener.onError.bind<TlsNetworkExchange, &TlsNetworkExchange::onError>(cancelled);
                timeout.callback = [&cancelled](AsyncLoopTimeout::Result& result) { cancelled.onTimeout(result); };
                SC_TEST_EXPECT(timeout.start(loop, TimeMs{5000}));
                SC_TEST_EXPECT(listener.start(0, identity, options));
                SC_TEST_EXPECT(loop.run());
                SC_TEST_EXPECT(cancelled.listenerReady);
                SC_TEST_EXPECT(cancelled.accepted);
                SC_TEST_EXPECT(cancelled.clientReady);
                SC_TEST_EXPECT(cancelled.clientReadStarted);
                SC_TEST_EXPECT(cancelled.clientWriteQueued);
                SC_TEST_EXPECT(cancelled.cancelIssued);
                SC_TEST_EXPECT(cancelled.earlyCloseRejected);
                SC_TEST_EXPECT(cancelled.clientClosed);
                SC_TEST_EXPECT(not cancelled.errored);
                SC_TEST_EXPECT(not cancelled.timedOut);
                SC_TEST_EXPECT(cancelled.valid);
                SC_TEST_EXPECT(listener.close());
                SC_TEST_EXPECT(client.close());
                SC_TEST_EXPECT(server.close());

                SC_TEST_EXPECT(listener.shutdown());
                SC_TEST_EXPECT(client.shutdown());
                SC_TEST_EXPECT(server.shutdown());
                SC_TEST_EXPECT(loop.close());
                SC_TEST_EXPECT(identity.close());
            }
            SC_TEST_EXPECT(runtime.close());
        });
}

if (test_section("Network.framework transport-owned lifecycle prototype (opt-in)"))
{
    runTlsTestSection(
        [&]
        {
#if defined(__BLOCKS__)
            const char* enabled = ::getenv("SC_TLS_RUN_NETWORK_FRAMEWORK_PROTOTYPE");
            if (enabled != nullptr and strcmp(enabled, "1") == 0)
            {
                SC_TEST_EXPECT(runNetworkFrameworkLifecyclePrototype());
            }
            else
            {
                SC_TEST_EXPECT(true);
            }
#else
            SC_TEST_EXPECT(false);
#endif
        });
}

if (test_section("Network.framework established peer EOF prototype (opt-in)", Execute::OnlyExplicit))
{
    runTlsTestSection(
        [&]
        {
#if defined(__BLOCKS__)
            const char* enabled = ::getenv("SC_TLS_RUN_NETWORK_FRAMEWORK_PROTOTYPE");
            if (enabled != nullptr and strcmp(enabled, "1") == 0)
            {
                SC_TEST_EXPECT(runNetworkFrameworkPeerEOFPrototype());
            }
            else
            {
                SC_TEST_EXPECT(true);
            }
#else
            SC_TEST_EXPECT(false);
#endif
        });
}
#endif
