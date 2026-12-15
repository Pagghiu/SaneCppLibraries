// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#pragma once

#if SC_PLATFORM_WINDOWS && defined(SP_PROT_TLS1_3_CLIENT)
namespace SC
{

struct TlsAsyncTestHooks
{
    static Result activate(TlsAsyncTransport& transport) { return transport.activateRecordStreams(); }
    static void   connect(TlsAsyncTransport& transport) { transport.onHandshakeConnected(); }

    static bool shutdownUnchanged(TlsAsyncTransport& transport)
    {
        auto finish = transport.encryptedWritable->eventFinish;
        return not transport.sessionShutdown and not transport.shutdownComplete.isValid() and
               not transport.encryptStream.getSendCloseNotifyOnEnd() and
               not finish.removeListener<TlsAsyncTransport, &TlsAsyncTransport::onEncryptedWritableFinish>(transport);
    }
};
} // namespace SC

#if defined(ISC_REQ_MESSAGES) && defined(ASC_REQ_MESSAGES)
static __declspec(noinline) SC::Result checkSchannel13Rejections(SC::TlsBackend&             backend,
                                                                 const SC::TlsServerOptions& listener,
                                                                 SC::TlsClientOptions        caller)
{
    using namespace SC;
    TlsConnection client;
    TlsConnection server;
    char          wire[4096];
    size_t        size = 0;
    // The test key's self-signed certificate is not installed in Windows trust.
    caller.verifyMode = TlsVerifyMode::VerifyPeer;
    SC_TRY(server.init(backend));
    SC_TRY(server.startServer(listener));
    SC_TRY(client.init(backend));
    SC_TRY(client.startClient(caller));
    const Result trust = completeMemoryBIOHandshake(client, server, wire);
    SC_TRY(Result::Explicit(trust.isError(TlsResultCategory, TlsError::ConnectionSchannelPeerCertificateNotTrusted)));
    SC_TRY(client.close());
    SC_TRY(server.close());

    SC_TRY(client.init(backend));
    SC_TRY(client.startClient(caller));
    SC_TRY(client.produceEncrypted(wire, size));
    SC_TRY(Result::Explicit(size != 0));
    const char   refused[] = {21, 3, 3, 0, 2, 2, 70};
    const Result rejection = client.consumeEncrypted(refused, size);
    SC_TRY(Result::Explicit(rejection.isError(TlsResultCategory, TlsError::ConnectionSchannelHandshakeFailed)));
    SC_TRY(client.produceEncrypted(wire, size));
    SC_TRY(Result::Explicit(size == 0));
    SC_TRY(client.close());

    // Only the following record-layer tests bypass trust for this local pair.
    caller.verifyMode = TlsVerifyMode::InsecureNoVerify;
    for (int scenario = 0; scenario < 2; ++scenario)
    {
        SC_TRY(server.init(backend));
        SC_TRY(server.startServer(listener));
        SC_TRY(client.init(backend));
        SC_TRY(client.startClient(caller));
        SC_TRY(completeMemoryBIOHandshake(client, server, wire));
        SC_TRY(transferEncrypted(server, client, wire));
        SC_TRY(Result::Explicit(TlsTestHooks::schannelInvalidControl(client, scenario == 1)));
        SC_TRY(client.produceEncrypted(wire, size));
        size_t consumed = 0;
        SC_TRY(Result::Explicit(not server.consumeEncrypted({wire, size}, consumed)));
        SC_TRY(server.produceEncrypted({wire, 5}, size));
        SC_TRY(Result::Explicit(size == 5));
        SC_TRY(server.produceEncrypted({wire + 5, 19}, size));
        SC_TRY(Result::Explicit(size == 19));
        SC_TRY(Result::Explicit(TlsTestHooks::schannelFatalAlert(client, {wire, 24}, scenario == 1 ? 47 : 10)));
        SC_TRY(server.produceEncrypted(wire, size));
        SC_TRY(Result::Explicit(size == 0));
        SC_TRY(client.close());
        SC_TRY(server.close());
    }
    return Result(true);
}

// Deliver the server flight without completing its write. Finished and the following
// records then reach the handshake pump before it can activate the record streams.
static __declspec(noinline) SC::Result checkSchannel13Handoff(SC::TlsBackend&             backend,
                                                              const SC::TlsServerOptions& listener,
                                                              const SC::TlsClientOptions& caller)
{
    using namespace SC;
    static TlsTestBufferPool<6, 65536> buffers;
    SC_TRY(buffers.init());
    TlsManualEncryptedReadable input;
    FixedTlsEncryptedWritable  output;
    static char                sent[65536];
    static char                flight[65536];
    static char                block[16384] = {};
    output.storage                          = sent;
    output.deferCompletion                  = true;
    SC_TRY(input.init(buffers.pool));
    SC_TRY(output.init(buffers.pool));
    TlsAsyncTransportStorage<> queues;
    TlsAsyncTransport          transport;
    TlsAsyncTransportOptions   settings;
    settings.sendCloseNotifyOnWritableEnd = false;
    TlsConnection client;
    for (int scenario = 0; scenario < 4; ++scenario)
    {
        TlsHandshakePumpEvents events;
        output.used = 0;
        SC_TRY(transport.init(backend, input, output, buffers.pool, queues.queues(), settings));
        transport.onConnected.bind<TlsHandshakePumpEvents, &TlsHandshakePumpEvents::onConnected>(events);
        transport.onError.bind<TlsHandshakePumpEvents, &TlsHandshakePumpEvents::onError>(events);
        SC_TRY(transport.startServer(listener));
        SC_TRY(client.init(backend));
        SC_TRY(client.startClient(caller));
        size_t count = 0;
        SC_TRY(client.produceEncrypted(flight, count));
        SC_TRY(input.emitEncrypted({flight, count}));
        SC_TRY(Result::Explicit(output.pendingWrite.isValid()));
        SC_TRY(client.consumeEncrypted({sent, output.used}, count));
        SC_TRY(Result::Explicit(count == output.used and client.getState() == TlsConnectionState::Connected));
        size_t used = 0;
        SC_TRY(client.produceEncrypted(flight, used));
        SC_TRY(Result::Explicit(used != 0));
        if (scenario == 0)
        {
            for (int i = 0; i < 3; ++i)
            {
                SC_TRY(client.consumePlaintext(block, count));
                SC_TRY(Result::Explicit(count == sizeof(block)));
                SC_TRY(client.produceEncrypted({flight + used, sizeof(flight) - used}, count));
                used += count;
            }
        }
        else if (scenario >= 2)
        {
            if (scenario == 3)
            {
                SC_TRY(input.emitEncrypted({flight, used}));
                used = 0;
            }
            bool closed = false;
            SC_TRY(client.closeSession(closed));
            SC_TRY(Result::Explicit(closed));
            SC_TRY(client.produceEncrypted({flight + used, sizeof(flight) - used}, count));
            used += count;
        }
        SC_TRY(input.emitEncrypted({flight, used}));
        input.eventEnd.emit();
        SC_TRY(Result::Explicit(events.connected == 0));
        for (int i = 0; i < 8 and output.pendingWrite.isValid(); ++i)
            output.completePendingWrite();
        SC_TRY(Result::Explicit(not output.pendingWrite.isValid()));
        if (scenario == 0)
        {
            SC_TRY(
                Result::Explicit(events.connected == 0 and events.errors == 1 and
                                 events.lastError.isError(
                                     TlsResultCategory, TlsError::AsyncHandshakePumpTLSHandshakeInputMadeNoProgress)));
        }
        else if (scenario == 1)
        {
            SC_TRY(Result::Explicit(
                events.connected == 1 and events.errors == 1 and
                events.lastError.isError(TlsResultCategory,
                                         TlsError::AsyncDecryptStreamEncryptedStreamEndedWithoutCloseNotify)));
        }
        else
        {
            SC_TRY(Result::Explicit(events.connected == 1 and events.errors == 0 and
                                    transport.getConnection().hasReceivedCloseNotify()));
        }
        SC_TRY(transport.close());
        SC_TRY(client.close());
    }
    return Result(true);
}
#endif

static __declspec(noinline) SC::Result runSchannelAsyncShutdownAdmissionTest(bool server, bool queuedOutput)
{
    using namespace SC;
    TlsBackend backend;
    SC_TRY(backend.init(TlsBackendOptions{TlsBackendKind::Schannel}));

    AsyncBufferView buffers[8];
    char            memory[8 * 256];
    SC_TRY(AsyncBuffersPool::sliceInEqualParts(buffers, memory, 8));
    AsyncBuffersPool pool;
    pool.setBuffers(buffers);
    TlsManualEncryptedReadable input;
    SC_TRY(input.init(pool));
    char                      outputMemory[256];
    FixedTlsEncryptedWritable output;
    output.storage = outputMemory;
    SC_TRY(output.init(pool));

    TlsAsyncTransportStorage<> queues;
    TlsAsyncTransport          transport;
    TlsAsyncTransportOptions   transportOptions;
    transportOptions.sendCloseNotifyOnWritableEnd = false;
    SC_TRY(transport.init(backend, input, output, pool, queues.queues(), transportOptions));
    auto&                connection = transport.getConnection();
    SchannelRecordScript script;
    script.server   = server;
    script.scenario = queuedOutput ? 11 : 2;
    SC_TRY(configureSchannelStep(connection, script, TlsVersion::TLS13));
    const auto clear = MakeDeferred([&] { TlsTestHooks::clearSchannelStep(connection); });
    SC_TRY(configureSchannelRecordCalls(connection));
    SC_TRY(TlsAsyncTestHooks::activate(transport));
    TlsHandshakePumpEvents events;
    transport.onError.bind<TlsHandshakePumpEvents, &TlsHandshakePumpEvents::onError>(events);
    char              received[16];
    FixedTlsCollector collector;
    collector.stream  = &transport.readable();
    collector.storage = received;
    SC_TRY(Result::Explicit(
        transport.readable().eventData.addListener<FixedTlsCollector, &FixedTlsCollector::onData>(collector)));
    SC_TRY(transport.readable().start());

    size_t consumed = 0;
    size_t produced = 0;
    char   plaintext[16];
    SC_TRY(connection.consumeEncrypted(queuedOutput ? Span<const char>{"KRSPDATA", 8} : Span<const char>{"K", 1},
                                       consumed));
    SC_TRY(connection.producePlaintext(plaintext, produced));
    SC_TRY(Result::Explicit(produced == 0 and TlsTestHooks::schannelControlPending(connection)));
    const auto calls       = script.handshakeCalls;
    unsigned   completions = 0;

    Function<void(Result)> complete = [&](Result) { ++completions; };

    const auto shutdown = transport.shutdownSession(move(complete));
    SC_TRY(Result::Explicit(shutdown.isError(TlsResultCategory, TlsError::ConnectionSchannelControlPending)));
    SC_TRY(Result::Explicit(complete.isValid() and completions == 0 and events.errors == 0 and
                            transport.isConnected() and TlsAsyncTestHooks::shutdownUnchanged(transport) and
                            script.closeCalls == 0 and script.handshakeCalls == calls));
    // Rejection must not consume the continuation or prevent subsequent application writes.
    if (queuedOutput)
    {
        char ciphertext[16];
        SC_TRY(connection.produceEncrypted(ciphertext, produced));
        SC_TRY(Result::Explicit(produced == 1 and ciphertext[0] == 'R'));
        SC_TRY(input.emitEncrypted({"Z", 1}));
    }
    else
    {
        SC_TRY(input.emitEncrypted({"TAIL", 4}));
    }
    SC_TRY(Result::Explicit(collector.valid and collector.used == (queuedOutput ? 5u : 4u) and
                            memcmp(received, queuedOutput ? "DATAZ" : "TAIL", collector.used) == 0 and
                            not TlsTestHooks::schannelControlPending(connection)));
    AsyncBufferView::ID writeID;
    Span<char>          writeMemory;
    SC_TRY(pool.requestNewBuffer(1, writeID, writeMemory));
    writeMemory[0] = 'W';
    pool.setNewBufferSize(writeID, 1);
    const auto written = transport.writable().write(writeID);
    pool.unrefBuffer(writeID);
    SC_TRY(written);
    SC_TRY(Result::Explicit(events.errors == 0 and script.encryptCalls == 1 and output.used == 22 and
                            outputMemory[5] == 'W' and script.valid));
    SC_TRY(transport.close());
    SC_TRY(Result::Explicit(script.deleteCalls == 1 and script.pendingDeletes == 0 and completions == 0 and
                            complete.isValid()));
    AsyncBufferView::ID held[8];
    size_t              heldCount = 0;
    const auto          release   = MakeDeferred(
        [&]
        {
            while (heldCount > 0)
                pool.unrefBuffer(held[--heldCount]);
        });
    for (auto& id : held)
    {
        Span<char> available;
        SC_TRY(pool.requestNewBuffer(256, id, available));
        ++heldCount;
    }
    return Result(true);
}

struct SchannelAsyncFixture
{
    SC::TlsBackend backend;

    SC::AsyncBufferView buffers[10];

    char memory[8 * 256];

    SC::AsyncBuffersPool pool;

    TlsManualEncryptedReadable input;
    FixedTlsEncryptedWritable  output;

    char outputMemory[32 * 1024];

    SC::TlsAsyncTransportStorage<> queues;

    SchannelRecordScript  script;
    SC::TlsAsyncTransport transport;

    TlsHandshakePumpEvents events;
    FixedTlsCollector      collector;

    char plaintext[64];

    bool reentered = false;

    unsigned writeCompletions = 0;
    unsigned finishes         = 0;

    SC::Result callbackResult = SC::Result(true);

    void onFinish() { ++finishes; }

    void onReentrantWrite()
    {
        if (reentered)
            return;
        reentered                                            = true;
        SC::Function<void(SC::AsyncBufferView::ID)> complete = [this](SC::AsyncBufferView::ID) { ++writeCompletions; };
        callbackResult = write(transport.writable(), {"W", 1}, SC::move(complete));
        transport.writable().end();
    }

    ~SchannelAsyncFixture() { (void)transport.close(); }

    SC::Result write(SC::AsyncWritableStream& stream, SC::Span<const char> data,
                     SC::Function<void(SC::AsyncBufferView::ID)>&& complete = {})
    {
        SC::AsyncBufferView::ID id;
        SC::Span<char>          available;
        SC_TRY(pool.requestNewBuffer(data.sizeInBytes(), id, available));
        memcpy(available.data(), data.data(), data.sizeInBytes());
        pool.setNewBufferSize(id, data.sizeInBytes());
        const auto result = stream.write(id, SC::move(complete));
        pool.unrefBuffer(id);
        return result;
    }

    SC::Result init(bool server, unsigned scenario)
    {
        using namespace SC;
        SC_TRY(backend.init(TlsBackendOptions{TlsBackendKind::Schannel}));
        SC_TRY(AsyncBuffersPool::sliceInEqualParts({buffers, 8}, memory, 8));
        pool.setBuffers(buffers);
        SC_TRY(input.init(pool));
        output.storage = outputMemory;
        SC_TRY(output.init(pool));
        return connect(server, scenario);
    }

    SC::Result connect(bool server, unsigned scenario)
    {
        using namespace SC;
        TlsAsyncTransportOptions options;
        options.sendCloseNotifyOnWritableEnd = false;
        SC_TRY(transport.init(backend, input, output, pool, queues.queues(), options));
        auto& connection = transport.getConnection();
        script           = {};
        script.server    = server;
        script.scenario  = scenario;
        events           = {};
        collector.used   = 0;
        collector.valid  = true;
        output.used      = 0;
        SC_TRY(configureSchannelStep(connection, script, TlsVersion::TLS13));
        SC_TRY(configureSchannelRecordCalls(connection));
        transport.onConnected.bind<TlsHandshakePumpEvents, &TlsHandshakePumpEvents::onConnected>(events);
        transport.onError.bind<TlsHandshakePumpEvents, &TlsHandshakePumpEvents::onError>(events);
        TlsAsyncTestHooks::connect(transport);
        SC_TRY(Result::Explicit(events.connected == 1 and events.errors == 0));
        collector.stream  = &transport.readable();
        collector.storage = plaintext;
        (void)transport.readable().eventData.removeListener<FixedTlsCollector, &FixedTlsCollector::onData>(collector);
        SC_TRY(Result::Explicit(
            transport.readable().eventData.addListener<FixedTlsCollector, &FixedTlsCollector::onData>(collector)));
        return transport.readable().start();
    }

    SC::Result reclaimed()
    {
        SC::AsyncBufferView::ID held[8];
        size_t                  count   = 0;
        const auto              release = SC::MakeDeferred(
            [&]
            {
                while (count > 0)
                    pool.unrefBuffer(held[--count]);
            });
        for (auto& id : held)
        {
            SC::Span<char> available;
            SC_TRY(pool.requestNewBuffer(256, id, available));
            ++count;
        }
        return SC::Result(true);
    }
};

static __declspec(noinline) SC::Result runSchannelAsyncControlTest(bool server, unsigned scenario)
{
    using namespace SC;
    SchannelAsyncFixture fixture;
    const unsigned       recordScenario = scenario == 0 or scenario == 8    ? 2
                                          : scenario == 1                   ? 3
                                          : scenario == 5 or scenario == 10 ? 7
                                          : scenario == 6 or scenario == 11 ? 17
                                                                            : 11;
    SC_TRY(fixture.init(server, recordScenario));
    unsigned completions = 0;

    Function<void(AsyncBufferView::ID)> completed = [&](AsyncBufferView::ID) { ++completions; };
    if (scenario == 13)
    {
        char payload[20000];
        for (size_t idx = 0; idx < sizeof(payload); ++idx)
            payload[idx] = static_cast<char>((idx * 17 + idx / 97) % 251);
        fixture.output.deferCompletion = true;
        SC_TRY(fixture.transport.writable().write(AsyncBufferView(Span<const char>{payload, sizeof(payload)}),
                                                  move(completed)));
        SC_TRY(Result::Explicit(fixture.output.pendingWrite.isValid() and fixture.script.encryptCalls == 1 and
                                completions == 0));
        fixture.output.deferCompletion = false;
        fixture.output.completePendingWrite();
        SC_TRY(Result::Explicit(completions == 1 and fixture.events.errors == 0 and fixture.script.encryptCalls == 2 and
                                fixture.output.used == sizeof(payload) + 42));
        size_t offset        = 0;
        size_t payloadOffset = 0;
        for (size_t length : {size_t(16384), size_t(3616)})
        {
            SC_TRY(Result::Explicit(memcmp(fixture.outputMemory + offset, "HHHHH", 5) == 0));
            offset += 5;
            SC_TRY(Result::Explicit(memcmp(fixture.outputMemory + offset, payload + payloadOffset, length) == 0));
            offset += length;
            payloadOffset += length;
            for (size_t idx = 0; idx < 16; ++idx)
                SC_TRY(Result::Explicit(fixture.outputMemory[offset++] == 'T'));
        }
        SC_TRY(fixture.transport.close());
        return fixture.reclaimed();
    }
    if (scenario == 14)
    {
        TlsAsyncDecryptStream        decoder;
        AsyncReadableStream::Request reads[4];
        AsyncWritableStream::Request writes[4];
        SC_TRY(decoder.init(fixture.pool, fixture.transport.getConnection(), reads, writes));
        FixedTlsCollector received;
        char              memory[16];
        received.stream  = &decoder;
        received.storage = memory;
        SC_TRY(
            Result::Explicit(decoder.eventData.addListener<FixedTlsCollector, &FixedTlsCollector::onData>(received)));
        SC_TRY(Result::Explicit(
            decoder.AsyncReadableStream::eventError
                .addListener<TlsHandshakePumpEvents, &TlsHandshakePumpEvents::onError>(fixture.events)));
        SC_TRY(decoder.AsyncReadableStream::start());
        size_t consumed = 0;
        SC_TRY(fixture.transport.getConnection().consumeEncrypted({"TAIL", 4}, consumed));
        decoder.AsyncReadableStream::resumeReading();
        SC_TRY(Result::Explicit(received.used == 4));
        AsyncBufferView::ID held[8];
        size_t              count   = 0;
        const auto          release = MakeDeferred(
            [&]
            {
                while (count > 0)
                    fixture.pool.unrefBuffer(held[--count]);
            });
        for (auto& id : held)
        {
            Span<char> available;
            SC_TRY(fixture.pool.requestNewBuffer(256, id, available));
            ++count;
        }
        decoder.AsyncReadableStream::resumeReading();
        SC_TRY(fixture.transport.getConnection().consumeEncrypted({"MORE", 4}, consumed));
        while (count > 0)
            fixture.pool.unrefBuffer(held[--count]);
        decoder.AsyncReadableStream::resumeReading();
        SC_TRY(Result::Explicit(received.valid and received.used == 8 and memcmp(memory, "TAILMORE", 8) == 0 and
                                fixture.events.errors == 0));
        decoder.AsyncReadableStream::destroy();
        decoder.AsyncWritableStream::destroy();
        SC_TRY(fixture.transport.close());
        return fixture.reclaimed();
    }
    if (scenario == 12)
    {
        SC_TRY(Result::Explicit(
            fixture.output.eventDrain.addListener<SchannelAsyncFixture, &SchannelAsyncFixture::onReentrantWrite>(
                fixture)));
        SC_TRY(Result::Explicit(
            fixture.transport.writable().eventFinish.addListener<SchannelAsyncFixture, &SchannelAsyncFixture::onFinish>(
                fixture)));
        SC_TRY(fixture.input.emitEncrypted({"KRSPDATA", 8}));
        SC_TRY(fixture.callbackResult);
        SC_TRY(Result::Explicit(fixture.reentered and fixture.writeCompletions == 1 and fixture.finishes == 1 and
                                fixture.output.used == 23 and fixture.outputMemory[0] == 'R' and
                                fixture.outputMemory[6] == 'W' and fixture.events.errors == 0 and
                                fixture.events.connected == 1));
        SC_TRY(fixture.transport.close());
        return fixture.reclaimed();
    }
    if (scenario == 6 or scenario == 11)
    {
        if (scenario == 11)
            fixture.transport.onError = [&fixture](Result result)
            {
                fixture.events.onError(result);
                (void)fixture.transport.close();
            };
        SC_TRY(Result::Explicit(TlsTestHooks::queueSchannelOutput(fixture.transport.getConnection(), {"OLD", 3})));
        SC_TRY(fixture.input.emitEncrypted({"KTAIL", 5}));
        SC_TRY(Result::Explicit(fixture.events.errors == 1 and fixture.output.used == 0 and
                                fixture.events.lastError.isError(
                                    TlsResultCategory, TlsError::ConnectionSchannelControlVersionUnavailable) and
                                not fixture.transport.isConnected()));
        if (scenario == 11)
        {
            SC_TRY(Result::Explicit(fixture.script.deleteCalls == 1));
            return fixture.reclaimed();
        }
        const auto handshakes = fixture.script.handshakeCalls;
        const auto decrypts   = fixture.script.decryptCalls;
        SC_TRY(fixture.input.emitEncrypted({"IGNORED", 7}));
        SC_TRY(fixture.write(fixture.transport.writable(), {"W", 1}, move(completed)));
        SC_TRY(Result::Explicit(fixture.events.errors == 1 and completions == 0 and fixture.script.encryptCalls == 0 and
                                fixture.script.handshakeCalls == handshakes and
                                fixture.script.decryptCalls == decrypts and fixture.output.used == 0));
        SC_TRY(fixture.transport.close());
        SC_TRY(Result::Explicit(fixture.script.deleteCalls == 1));
        SC_TRY(fixture.connect(server, 3));
        SC_TRY(fixture.input.emitEncrypted({"KTAIL", 5}));
        SC_TRY(Result::Explicit(fixture.events.errors == 0 and fixture.events.connected == 1 and
                                fixture.collector.used == 4 and memcmp(fixture.plaintext, "TAIL", 4) == 0 and
                                fixture.output.used == 1 and fixture.outputMemory[0] == 'R'));
        SC_TRY(fixture.transport.close());
        SC_TRY(Result::Explicit(fixture.script.deleteCalls == 1));
        return fixture.reclaimed();
    }
    if (scenario == 10)
    {
        SC_TRY(Result::Explicit(fixture.transport.readable().eventData.addListener(
            [&fixture](AsyncBufferView::ID)
            {
                if (not fixture.reentered)
                {
                    fixture.reentered = true;
                    fixture.transport.readable().resumeReading();
                    if (not fixture.input.emitEncrypted({"MORE", 4}))
                        fixture.collector.valid = false;
                }
            })));
        SC_TRY(fixture.input.emitEncrypted({"AKTAIL", 6}));
        SC_TRY(Result::Explicit(fixture.reentered and fixture.collector.valid and fixture.collector.used == 9 and
                                memcmp(fixture.plaintext, "ATAILMORE", 9) == 0 and fixture.events.connected == 1 and
                                fixture.events.errors == 0 and fixture.script.valid));
        SC_TRY(fixture.transport.close());
        SC_TRY(Result::Explicit(fixture.script.deleteCalls == 1));
        return fixture.reclaimed();
    }
    if (scenario == 7)
    {
        SC_TRY(Result::Explicit(fixture.output.eventDrain.addListener([&] { (void)fixture.transport.close(); })));
        SC_TRY(fixture.input.emitEncrypted({"KRSPDATA", 8}));
        SC_TRY(Result::Explicit(fixture.events.errors == 0 and fixture.output.used == 1 and
                                fixture.outputMemory[0] == 'R' and fixture.collector.used == 0 and
                                fixture.script.deleteCalls == 1 and not fixture.transport.isConnected()));
        return fixture.reclaimed();
    }
    if (scenario == 8 or scenario == 9)
    {
        if (scenario == 9)
            fixture.output.deferCompletion = true;
        SC_TRY(fixture.input.emitEncrypted(scenario == 8 ? Span<const char>{"K", 1} : Span<const char>{"KRSPDATA", 8}));
        if (scenario == 8)
            SC_TRY(fixture.write(fixture.transport.writable(), {"W", 1}, move(completed)));
        SC_TRY(fixture.transport.close());
        SC_TRY(Result::Explicit(fixture.script.deleteCalls == 1 and completions == 0 and fixture.events.errors == 0));
        if (scenario == 9)
        {
            SC_TRY(Result::Explicit(fixture.output.pendingWrite.isValid()));
            const auto handshakes          = fixture.script.handshakeCalls;
            const auto decrypts            = fixture.script.decryptCalls;
            fixture.output.deferCompletion = false;
            fixture.output.completePendingWrite();
            SC_TRY(Result::Explicit(fixture.events.errors == 0 and fixture.script.handshakeCalls == handshakes and
                                    fixture.script.decryptCalls == decrypts));
        }
        SC_TRY(fixture.reclaimed());
        SC_TRY(fixture.connect(server, 3));
        SC_TRY(fixture.input.emitEncrypted({"KTAIL", 5}));
        SC_TRY(Result::Explicit(fixture.events.connected == 1 and fixture.events.errors == 0 and
                                fixture.collector.used == 4 and memcmp(fixture.plaintext, "TAIL", 4) == 0 and
                                fixture.output.used == 1 and fixture.outputMemory[0] == 'R'));
        SC_TRY(fixture.transport.close());
        SC_TRY(Result::Explicit(fixture.script.deleteCalls == 1));
        return fixture.reclaimed();
    }
    AsyncBufferView::ID held[6];
    size_t              count   = 0;
    const auto          release = MakeDeferred(
        [&]
        {
            while (count > 0)
                fixture.pool.unrefBuffer(held[--count]);
        });
    if (scenario == 4)
    {
        fixture.output.deferCompletion = true;
        SC_TRY(fixture.write(fixture.output, {"OLD", 3}));
        for (auto& id : held)
        {
            Span<char> available;
            SC_TRY(fixture.pool.requestNewBuffer(256, id, available));
            ++count;
        }
    }
    else if (scenario == 3)
        fixture.output.deferCompletion = true;
    else if (scenario == 5)
    {
        SC_TRY(Result::Explicit(fixture.transport.readable().eventData.addListener(
            [&](AsyncBufferView::ID) { (void)fixture.transport.close(); })));
    }
    const Span<const char> frame = scenario == 0   ? Span<const char>{"K", 1}
                                   : scenario == 1 ? Span<const char>{"KTAIL", 5}
                                   : scenario == 5 ? Span<const char>{"AKTAIL", 6}
                                                   : Span<const char>{"KRSPDATA", 8};
    SC_TRY(fixture.input.emitEncrypted(frame));
    if (scenario == 0)
    {
        SC_TRY(fixture.write(fixture.transport.writable(), {"W", 1}, move(completed)));
        Function<void(AsyncBufferView::ID)> second = [&](AsyncBufferView::ID) { ++completions; };
        SC_TRY(fixture.write(fixture.transport.writable(), {"V", 1}, move(second)));
        SC_TRY(Result::Explicit(completions == 0 and fixture.events.errors == 0 and fixture.script.encryptCalls == 0));
        unsigned finishes = 0;
        SC_TRY(Result::Explicit(fixture.transport.writable().eventFinish.addListener([&finishes] { ++finishes; })));
        fixture.transport.writable().end();
        SC_TRY(Result::Explicit(finishes == 0));
        SC_TRY(fixture.input.emitEncrypted({"TAIL", 4}));
        SC_TRY(Result::Explicit(completions == 2 and finishes == 1 and fixture.script.encryptCalls == 2 and
                                fixture.output.used == 44 and fixture.outputMemory[5] == 'W' and
                                fixture.outputMemory[27] == 'V'));
    }
    else if (scenario == 3 or scenario == 4)
    {
        SC_TRY(Result::Explicit(fixture.output.pendingWrite.isValid()));
        fixture.output.deferCompletion = false;
        fixture.output.completePendingWrite();
        while (count > 0)
            fixture.pool.unrefBuffer(held[--count]);
    }
    const char* expected = scenario == 0 or scenario == 1 ? "TAIL" : scenario == 5 ? "A" : "DATA";
    SC_TRY(Result::Explicit(fixture.collector.valid and fixture.collector.used == strlen(expected) and
                            memcmp(fixture.plaintext, expected, fixture.collector.used) == 0));
    SC_TRY(Result::Explicit(fixture.events.connected == 1 and fixture.events.errors == 0 and fixture.script.valid));
    if (scenario > 0 and scenario < 5)
    {
        const auto prefix = scenario == 4 ? 3u : 0u;
        SC_TRY(Result::Explicit(fixture.output.used == prefix + 1 and fixture.outputMemory[prefix] == 'R' and
                                not TlsTestHooks::schannelControlPending(fixture.transport.getConnection())));
    }
    SC_TRY(fixture.transport.close());
    SC_TRY(Result::Explicit(fixture.script.deleteCalls == 1));
    return fixture.reclaimed();
}
#endif
