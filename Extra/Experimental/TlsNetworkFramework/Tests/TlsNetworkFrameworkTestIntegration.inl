// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT

// Include before the TlsTest declaration in Tests/Libraries/Tls/TlsTest.cpp.
#if SC_PLATFORM_APPLE
#include "../Libraries/Tls/Internal/TlsNetworkListener.h"

namespace SC
{
struct TlsNetworkConnectionTestAccess
{
    static void dispatchState(TlsNetworkConnection& connection, int32_t state)
    {
        TlsNetworkEvent event;
        event.type  = TlsNetworkEventType::ConnectionState;
        event.state = state;
        connection.processEvent(event);
    }
};
} // namespace SC

#include "TlsNetworkFrameworkPrototype.inl"

struct TlsNetworkExchange
{
    SC::Result firstError = SC::Result(true);

    struct TraceEntry
    {
        const char* event;
        int         clientState;
        int         serverState;
    } traceEntries[32];
    unsigned traceCount = 0;

    void trace(const char* event)
    {
        if (traceCount < 32)
            traceEntries[traceCount++] = {event, client == nullptr ? -1 : static_cast<int>(client->getState()),
                                          server == nullptr ? -1 : static_cast<int>(server->getState())};
    }
    SC::AsyncEventLoop*       loop                = nullptr;
    SC::TlsNetworkListener*   listener            = nullptr;
    SC::TlsNetworkConnection* client              = nullptr;
    SC::TlsNetworkConnection* server              = nullptr;
    SC::AsyncLoopTimeout*     timeout             = nullptr;
    SC::AsyncLoopTimeout*     cancellationTimeout = nullptr;

    bool valid                    = true;
    bool exchanged                = false;
    bool listenerReady            = false;
    bool accepted                 = false;
    bool clientReady              = false;
    bool serverReady              = false;
    bool clientMetadata           = false;
    bool serverMetadata           = false;
    bool serverData               = false;
    bool clientData               = false;
    bool clientWritten            = false;
    bool serverWritten            = false;
    bool serverBufferRetained     = false;
    bool errored                  = false;
    bool timedOut                 = false;
    bool clientListenerAdded      = false;
    bool clientEndListenerAdded   = false;
    bool clientCloseListenerAdded = false;
    bool clientReadStarted        = false;
    bool clientWriteQueued        = false;
    bool expectError              = false;
    bool cancelOnReady            = false;
    bool timeoutOnReady           = false;
    bool cancelIssued             = false;
    bool cancellationTimedOut     = false;
    bool earlyCloseRejected       = false;
    bool clientClosed             = false;
    bool clientEOF                = false;
    bool clientReadableClosed     = false;
    bool serverFinalRequested     = false;
    bool serverFinalized          = false;

    SC::StringSpan serverName = "api.localhost";

    void fail()
    {
        trace("fail");
        printf("TLS cancellation failure mode=%d/%d error=%u\n", cancelOnReady, timeoutOnReady,
               firstError.errorValue());
        for (unsigned index = 0; index < traceCount; ++index)
            printf("  %s %d/%d\n", traceEntries[index].event, traceEntries[index].clientState,
                   traceEntries[index].serverState);
        valid = false;
        cancelAll();
    }

    void cancelAll()
    {
        if (client != nullptr)
        {
            (void)client->cancel();
        }
        if (server != nullptr)
        {
            (void)server->cancel();
        }
        if (listener != nullptr)
        {
            (void)listener->cancel();
        }
    }

    void onListenerReady(uint16_t port)
    {
        listenerReady = true;
        client->onReady.bind<TlsNetworkExchange, &TlsNetworkExchange::onClientReady>(*this);
        client->onError.bind<TlsNetworkExchange, &TlsNetworkExchange::onError>(*this);
        client->onClosed.bind<TlsNetworkExchange, &TlsNetworkExchange::onClientClosed>(*this);

        SC::StringSpan       protocol = "sc-tls-test";
        SC::TlsClientOptions options;
        options.serverName     = serverName;
        options.verifyMode     = SC::TlsVerifyMode::VerifyPeer;
        options.caCertificates = {ApiLocalhostPkcs12Certificate, sizeof(ApiLocalhostPkcs12Certificate) - 1};
        options.alpnProtocols  = {&protocol, 1};
        if (not client->startClient("127.0.0.1", port, options))
        {
            fail();
        }
    }

    void onAccepted(SC::TlsNetworkConnection& newConnection)
    {
        accepted = true;
        server   = &newConnection;
        server->onReady.bind<TlsNetworkExchange, &TlsNetworkExchange::onServerReady>(*this);
        server->onError.bind<TlsNetworkExchange, &TlsNetworkExchange::onError>(*this);
    }

    void onClientReady()
    {
        trace("client-ready");
        clientReady = true;

        const SC::TlsBackendInfo& info = client->getInfo();
        clientMetadata                 = info.backend == SC::TlsBackendKind::NetworkFramework and
                         info.negotiatedVersion == SC::TlsVersion::TLS13 and info.negotiatedProtocol == "TLSv1.3" and
                         info.applicationProtocol == "sc-tls-test";
        SC::Function<void(SC::AsyncBufferView::ID)> written;
        written.bind<TlsNetworkExchange, &TlsNetworkExchange::onClientWritten>(*this);
        clientListenerAdded =
            client->readable().eventData.addListener<TlsNetworkExchange, &TlsNetworkExchange::onClientData>(*this);
        clientEndListenerAdded =
            client->readable().eventEnd.addListener<TlsNetworkExchange, &TlsNetworkExchange::onClientEnd>(*this);
        clientCloseListenerAdded =
            client->readable().eventClose.addListener<TlsNetworkExchange, &TlsNetworkExchange::onClientReadableClose>(
                *this);
        clientReadStarted = client->readable().start();
        clientWriteQueued = client->writable().write(SC::AsyncBufferView("PING"), SC::move(written));
        if (not clientListenerAdded or not clientEndListenerAdded or not clientCloseListenerAdded or
            not clientReadStarted or not clientWriteQueued)
        {
            fail();
        }
        else if (cancelOnReady)
        {
            cancelIssued       = client->cancel();
            earlyCloseRejected = not client->close();
            if (not cancelIssued or not earlyCloseRejected)
            {
                fail();
            }
        }
        else if (timeoutOnReady)
        {
            cancellationTimeout->callback = [this](SC::AsyncLoopTimeout::Result& result)
            { onCancellationTimeout(result); };
            if (not cancellationTimeout->start(*loop, SC::TimeMs{0}))
            {
                fail();
            }
        }
    }

    void onServerReady()
    {
        trace("server-ready");
        serverReady = true;

        const SC::TlsBackendInfo& info = server->getInfo();
        serverMetadata                 = info.backend == SC::TlsBackendKind::NetworkFramework and
                         info.negotiatedVersion == SC::TlsVersion::TLS13 and info.negotiatedProtocol == "TLSv1.3" and
                         info.applicationProtocol == "sc-tls-test";
        if (not server->readable().eventData.addListener<TlsNetworkExchange, &TlsNetworkExchange::onServerData>(
                *this) or
            not server->readable().start())
        {
            fail();
        }
    }

    void onServerData(SC::AsyncBufferView::ID bufferID)
    {
        trace("server-data");
        serverData = true;
        SC::Span<const char>                        data;
        SC::Function<void(SC::AsyncBufferView::ID)> written;
        written.bind<TlsNetworkExchange, &TlsNetworkExchange::onServerWritten>(*this);
        SC::AsyncBuffersPool&   pool = server->writable().getBuffersPool();
        SC::AsyncBufferView::ID outputID;
        SC::Span<char>          output;
        if (not server->readable().getBuffersPool().getReadableData(bufferID, data) or data.sizeInBytes() != 4 or
            memcmp(data.data(), "PING", 4) != 0)
        {
            fail();
            return;
        }
        // Cancellation deliberately abandons the exchange, including any queued peer response.
        if (cancelOnReady or timeoutOnReady)
            return;
        if (not pool.requestNewBuffer(4, outputID, output))
        {
            fail();
            return;
        }
        memcpy(output.data(), "PONG", 4);
        pool.setNewBufferSize(outputID, 4);
        const bool finishListener =
            server->writable().eventFinish.addListener<TlsNetworkExchange, &TlsNetworkExchange::onServerFinish>(*this);
        serverFinalRequested = server->finishWritesAndClose(outputID, SC::move(written));
        pool.unrefBuffer(outputID);

        SC::AsyncBufferView::ID scratchID;
        SC::Span<char>          scratch;
        const bool              allocated = pool.requestNewBuffer(4, scratchID, scratch);
        if (allocated)
        {
            serverBufferRetained = not(scratchID == outputID);
            memcpy(scratch.data(), "FAIL", 4);
            pool.unrefBuffer(scratchID);
        }
        if (not finishListener or not serverFinalRequested or not allocated or not serverBufferRetained)
        {
            fail();
        }
    }

    void onClientData(SC::AsyncBufferView::ID bufferID)
    {
        trace("client-data");
        clientData = true;
        SC::Span<const char> data;
        if (not client->readable().getBuffersPool().getReadableData(bufferID, data) or data.sizeInBytes() != 4 or
            memcmp(data.data(), "PONG", 4) != 0)
        {
            fail();
            return;
        }
        exchanged = true;
    }

    void onClientEnd()
    {
        clientEOF = true;
        maybeCompletePeerEOF();
    }

    void onClientReadableClose() { clientReadableClosed = true; }

    void maybeCompletePeerEOF()
    {
        if (clientEOF and serverFinalized)
        {
            if (timeout->isActive())
            {
                (void)timeout->unschedule(*loop);
            }
            cancelAll();
        }
    }

    void onClientWritten(SC::AsyncBufferView::ID) { clientWritten = true; }

    void onServerWritten(SC::AsyncBufferView::ID) { serverWritten = true; }

    void onServerFinish()
    {
        serverFinalized = true;
        maybeCompletePeerEOF();
    }

    void onClientClosed()
    {
        trace("client-closed");
        clientClosed = true;
        if (cancelOnReady or timeoutOnReady)
        {
            if (timeout->isActive())
            {
                (void)timeout->unschedule(*loop);
            }
            cancelAll();
        }
    }

    void onCancellationTimeout(SC::AsyncLoopTimeout::Result&)
    {
        trace("cancel-timeout");
        cancellationTimedOut = true;
        cancelIssued         = client->cancel();
        earlyCloseRejected   = not client->close();
        if (not cancelIssued or not earlyCloseRejected)
        {
            fail();
        }
    }

    void onError(SC::Result result)
    {
        if (firstError)
            firstError = result;
        trace("error");
        errored = true;
        if (timeout->isActive())
        {
            (void)timeout->unschedule(*loop);
        }
        if (expectError)
        {
            cancelAll();
        }
        else
        {
            fail();
        }
    }

    void onTimeout(SC::AsyncLoopTimeout::Result&)
    {
        timedOut = true;
        fail();
    }
};
#endif
