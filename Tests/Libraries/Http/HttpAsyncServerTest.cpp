// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#include "Libraries/Http/HttpAsyncServer.h"
#include "HttpStreamTestHelpers.h"
#include "HttpTestClient.h"
#include "Libraries/AsyncStreams/ZLibTransformStreams.h"
#include "Libraries/Http/HttpAsyncClient.h"
#include "Libraries/Http/Internal/HttpFixedBufferWriter.h"
#include "Libraries/Memory/Buffer.h"
#include "Libraries/Memory/String.h"
#include "Libraries/Strings/StringBuilder.h"
#include "Libraries/Strings/StringView.h"
#include "Libraries/Testing/Testing.h"
namespace SC
{
struct HttpAsyncServerTest;
} // namespace SC

namespace
{
using ClientConnection = SC::HttpAsyncClientConnection<4, 6, 8 * 1024, 8 * 1024>;

using HttpTestHelpers::ChunkedBodyStream;
using HttpTestHelpers::ResponseCollector;

struct RecordedWritableStream : SC::AsyncWritableStream
{
    SC::AsyncWritableStream::Request queue[8];
    SC::Buffer                       output;

    SC::AsyncBufferView::ID                     pendingBufferID;
    SC::Function<void(SC::AsyncBufferView::ID)> pendingCallback;

    RecordedWritableStream() { setWriteQueue(queue); }

    SC::Result append(SC::Span<const char> data)
    {
        SC::GrowableBuffer<SC::Buffer> gb(output);
        SC::HttpStringAppend&          sb = static_cast<SC::HttpStringAppend&>(static_cast<SC::IGrowableBuffer&>(gb));
        return SC::Result(sb.append(data, 0));
    }

    bool flushOne()
    {
        if (not pendingBufferID.isValid())
        {
            return false;
        }

        SC::Span<const char> data;
        SC_ASSERT_RELEASE(getBuffersPool().getReadableData(pendingBufferID, data));
        SC_ASSERT_RELEASE(append(data));

        SC::AsyncBufferView::ID                     savedBufferID = pendingBufferID;
        SC::Function<void(SC::AsyncBufferView::ID)> savedCallback = SC::move(pendingCallback);
        pendingBufferID                                           = {};
        pendingCallback                                           = {};
        getBuffersPool().unrefBuffer(savedBufferID);
        finishedWriting(savedBufferID, SC::move(savedCallback), SC::Result(true));
        return true;
    }

  private:
    virtual SC::Result asyncWrite(SC::AsyncBufferView::ID                     bufferID,
                                  SC::Function<void(SC::AsyncBufferView::ID)> cb) override
    {
        SC_ASSERT_RELEASE(not pendingBufferID.isValid());
        getBuffersPool().refBuffer(bufferID);
        pendingBufferID = bufferID;
        pendingCallback = SC::move(cb);
        return SC::Result(true);
    }
};

struct ProbeHttpResponse : SC::HttpResponse
{
    void setup(SC::Span<char> headers, SC::AsyncWritableStream& stream)
    {
        setHeaderMemory(headers);
        setWritableStream(stream);
        reset();
    }

    void disableKeepAlive() { forceDisableKeepAlive = true; }
};

struct EmptyRequestStream : SC::AsyncReadableStream
{
    SC::AsyncReadableStream::Request queue[2];

    EmptyRequestStream() { setReadQueue(queue); }

  private:
    virtual SC::Result asyncRead() override
    {
        pushEnd();
        return SC::Result(true);
    }
};

struct ManualRequestStream : SC::AsyncReadableStream
{
    SC::AsyncReadableStream::Request queue[2];

    ManualRequestStream() { setReadQueue(queue); }

    SC::Result deliver(SC::StringView data)
    {
        resumeReading();
        SC::AsyncBufferView::ID bufferID;
        SC::Span<char>          storage;
        SC_TRY(getBuffersPool().requestNewBuffer(data.sizeInBytes(), bufferID, storage));
        ::memcpy(storage.data(), data.bytesWithoutTerminator(), data.sizeInBytes());
        const bool pushed = push(bufferID, data.sizeInBytes());
        getBuffersPool().unrefBuffer(bufferID);
        if (pushed)
            reactivate(false);
        return SC::Result(true);
    }

  private:
    virtual SC::Result asyncRead() override { return SC::Result(true); }
};

struct ProbeHttpIncomingMessage : SC::HttpIncomingMessage
{
    void setContentLength(SC::uint64_t bytes)
    {
        setBodyFramingKind(SC::HttpBodyFramingKind::ContentLength);
        setBodyBytesRemaining(bytes);
    }

    void setChunked()
    {
        setBodyFramingKind(SC::HttpBodyFramingKind::Chunked);
        chunkedState          = ChunkedState::Size;
        chunkedChunkSize      = 0;
        chunkedBytesRemaining = 0;
        chunkedSizeHasDigits  = false;
    }

    SC::Result processPrefix(SC::StringSpan data) { return processBodyData(bodyStream, {}, data.toCharSpan(), false); }
};

struct TimeoutGuard
{
    SC::AsyncLoopTimeout timeout;

    SC::Result start(SC::AsyncEventLoop& loop, SC::TimeMs duration)
    {
        timeout.callback = [](SC::AsyncLoopTimeout::Result&)
        { SC_ASSERT_RELEASE("Test never finished. Event loop timeout expired." && false); };
        SC_TRY(timeout.start(loop, duration));
        loop.excludeFromActiveCount(timeout);
        return SC::Result(true);
    }
};

static bool resultHasHttpError(SC::Result result, SC::HttpError expected)
{
    return not result and result.category() == SC::HttpResultCategory and
           result.errorValue() == static_cast<SC::uint32_t>(expected);
}
} // namespace

struct SC::HttpAsyncServerTest : public SC::TestCase
{
    HttpAsyncServerTest(SC::TestReport& report) : TestCase(report, "HttpAsyncServerTest")
    {
        if (test_section("fragmented response headers"))
        {
            AsyncEventLoop loop;
            SC_TEST_EXPECT(loop.create());
            auto check = [&](StringView wire, StringSpan expected, bool eof, bool reject = false)
            {
                for (size_t split = 1; split < wire.sizeInBytes(); split++)
                {
                    ClientConnection       storage;
                    HttpAsyncClient        client;
                    ManualRequestStream    input;
                    RecordedWritableStream output;
                    ResponseCollector      collector;
                    struct BodyEvents
                    {
                        unsigned closes          = 0;
                        bool     closedBeforeEnd = false;
                        unsigned ends            = 0;
                        unsigned errors          = 0;
                    } body;
                    unsigned errors = 0;
                    SC_TEST_EXPECT(input.init(storage.buffersPool));
                    SC_TEST_EXPECT(output.init(storage.buffersPool));
                    SC_TEST_EXPECT(client.init(storage));
                    SC_TEST_EXPECT(client.setTransportClose({[&body] { body.closes++; }}));
                    SC_TEST_EXPECT(
                        client.setExternalConnector({[&input, &output](HttpAsyncClientExternalConnection& setup)
                                                     {
                                                         setup.connection->setTransportStreams(input, output);
                                                         setup.complete(Result(true));
                                                         return Result(true);
                                                     }}));
                    client.onError    = [&errors](Result) { errors++; };
                    client.onResponse = [&collector, &body](HttpAsyncClientResponse& response)
                    {
                        SC_ASSERT_RELEASE(
                            response.getReadableStream().eventError.addListener([&body](Result) { body.errors++; }));
                        collector.attach(response, {[&body](HttpAsyncClientResponse&)
                                                    {
                                                        body.closedBeforeEnd = body.closes != 0;
                                                        body.ends++;
                                                    }});
                    };
                    SC_TEST_EXPECT(client.get(loop, "http://example.test/"));
                    while (output.flushOne()) {}
                    const char* data = wire.bytesWithoutTerminator();
                    SC_TEST_EXPECT(input.deliver(StringView({data, split}, false, StringEncoding::Ascii)));
                    SC_TEST_EXPECT(input.deliver(
                        StringView({data + split, wire.sizeInBytes() - split}, false, StringEncoding::Ascii)));
                    if (eof)
                        input.pushEnd();
                    SC_TEST_EXPECT(errors == (reject ? 1u : 0u));
                    SC_TEST_EXPECT(body.ends == (reject ? 0u : 1u));
                    SC_TEST_EXPECT(not body.closedBeforeEnd);
                    SC_TEST_EXPECT(body.closes == 1);
                    SC_TEST_EXPECT(collector.view() == expected);
                    collector.detach();
                    SC_TEST_EXPECT(client.close());
                    SC_TEST_EXPECT(body.errors == (reject and eof ? 1u : 0u));
                    input.destroy();
                    output.destroy();
                }
            };
            check("HTTP/1.1 200 OK\r\nContent-Length: 3\r\n\r\nabc", "abc", false);
            check("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n3\r\nabc\r\n0\r\n\r\n", "abc", false);
            check("HTTP/1.1 204 No Content\r\n\r\n", "", false);
            check("HTTP/1.1 200 OK\r\nConnection: close\r\n\r\nabc", "abc", true);
            check("HTTP/1.1 200 OK\r\nContent-Length: 0\r\ncontent-length: 1\r\n\r\n", "", false, true);
            check("HTTP/1.1 200 OK\r\nContent-Length: 0\r\nContent-Length: 0\r\n\r\n", "", false, true);
            check("HTTP/1.1 200 OK\r\nContent-Length: \r\n\r\n", "", false, true);
            check("HTTP/1.1 200 OK\r\nContent-Length: 18446744073709551616\r\n\r\n", "", false, true);
            check("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\nTransfer-Encoding: gzip\r\n\r\n", "", false, true);
            check("HTTP/1.1 204 Empty\r\nContent-Length: 0\r\nTransfer-Encoding: chunked\r\n\r\n", "", false, true);
            check("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\nContent-Length: 0\r\n\r\n", "", false, true);
            check("HTTP/1.1 100 Continue\r\n\r\n", "", false, true);
            check("HTTP/1.1 103 Early Hints\r\n\r\n", "", false, true);
            check("HTTP/1.1 200 OK\r\nContent-Length: 4\r\n\r\nabc", "abc", true, true);
            check("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n3\r\nabc\r\n0\r\n", "abc", true, true);
            SC_TEST_EXPECT(loop.close());
            char                   headers[256];
            ProbeHttpResponse      response;
            RecordedWritableStream stream;
            response.setup(headers, stream);
            SC_TEST_EXPECT(response.startResponse(200));
            SC_TEST_EXPECT(not response.addHeader("Content-Length", ""));
            SC_TEST_EXPECT(not response.addHeader("Content-Length", "18446744073709551616"));
            SC_TEST_EXPECT(response.addContentLength(0));
            SC_TEST_EXPECT(not response.addHeader("content-length", "0"));
            SC_TEST_EXPECT(not response.addContentLength(1));
            SC_TEST_EXPECT(not response.addHeader("Transfer-Encoding", "chunked"));
            SC_TEST_EXPECT(not response.setChunkedTransferEncoding());
            SC_TEST_EXPECT(response.addHeader("Connection", "upgrade, CLOSE"));
            response.setKeepAlive(true);
            SC_TEST_EXPECT(not response.getKeepAlive());
        }
        if (test_section("request body retirement"))
        {
            AsyncEventLoop loop;
            SC_TEST_EXPECT(loop.create());
            using Connection = HttpAsyncConnection<3, 3, 1024, 1024>;
            Connection      storage[1];
            HttpAsyncServer server;
            SC_TEST_EXPECT(server.init(Span<Connection>(storage)));
            SC_TEST_EXPECT(server.startExternal(loop));
            struct Events
            {
                unsigned ends     = 0;
                unsigned failures = 0;
                void     ended() { ends++; }
                void     failed(Result) { failures++; }
            };
            auto check = [&](StringView wire, bool empty, bool early)
            {
                ManualRequestStream    input;
                RecordedWritableStream output;
                Events                 events;
                SC_TEST_EXPECT(input.init(storage[0].buffersPool));
                SC_TEST_EXPECT(output.init(storage[0].buffersPool));
                server.onRequest = [&events, early](HttpConnection& connection)
                {
                    auto& body = connection.request.getReadableStream();
                    SC_ASSERT_RELEASE((body.eventEnd.addListener<Events, &Events::ended>(events)));
                    SC_ASSERT_RELEASE((body.eventError.addListener<Events, &Events::failed>(events)));
                    if (early)
                        SC_ASSERT_RELEASE(connection.response.sendBody(200, "done"));
                };
                SC_TEST_EXPECT(server.acceptExternalConnection(storage[0], input, output));
                SC_TEST_EXPECT(input.deliver(wire));
                if (empty)
                {
                    SC_TEST_EXPECT(events.ends == 1);
                    SC_TEST_EXPECT(storage[0].response.sendBody(200, "ok"));
                }
                if (empty or early)
                {
                    while (output.flushOne()) {}
                }
                else
                    input.pushEnd();
                SC_TEST_EXPECT(events.ends == (empty ? 1u : 0u));
                SC_TEST_EXPECT(events.failures == (empty ? 0u : 1u));
                SC_TEST_EXPECT(server.getConnections().getNumActiveConnections() == 0);
            };
            check("POST / HTTP/1.1\r\nContent-Length: 4\r\n\r\nab", false, false);
            check("POST / HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n3\r\nab", false, false);
            check("POST / HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n0\r\n", false, false);
            check("POST / HTTP/1.1\r\nContent-Length: 0\r\nConnection: close\r\n\r\n", true, false);
            check("POST / HTTP/1.1\r\nContent-Length: 4\r\n\r\n", false, true);
            SC_TEST_EXPECT(server.stop());
            SC_TEST_EXPECT(server.close());
            SC_TEST_EXPECT(loop.close());
        }
        if (test_section("paused chunked response"))
        {
            AsyncEventLoop loop;
            SC_TEST_EXPECT(loop.create());
            ClientConnection       storage;
            HttpAsyncClient        client;
            ManualRequestStream    input;
            RecordedWritableStream output;
            ResponseCollector      collector;
            SC_TEST_EXPECT(input.init(storage.buffersPool));
            SC_TEST_EXPECT(output.init(storage.buffersPool));
            SC_TEST_EXPECT(client.init(storage));
            SC_TEST_EXPECT(client.setExternalConnector({[&input, &output](HttpAsyncClientExternalConnection& setup)
                                                        {
                                                            setup.connection->setTransportStreams(input, output);
                                                            setup.complete(Result(true));
                                                            return Result(true);
                                                        }}));
            struct State
            {
                unsigned             ends   = 0;
                unsigned             errors = 0;
                unsigned             reads  = 0;
                AsyncReadableStream* stream = nullptr;
                void                 pauseFirst(AsyncBufferView::ID)
                {
                    if (++reads == 1)
                        stream->pause();
                }
            } state;
            client.onResponse = [&collector, &state](HttpAsyncClientResponse& response)
            {
                state.stream = &response.getReadableStream();
                SC_ASSERT_RELEASE((state.stream->eventData.addListener<State, &State::pauseFirst>(state)));
                SC_ASSERT_RELEASE(state.stream->eventError.addListener([&state](Result) { state.errors++; }));
                collector.attach(response, {[&state](HttpAsyncClientResponse&) { state.ends++; }});
            };
            SC_TEST_EXPECT(client.get(loop, "http://example.test/"));
            while (output.flushOne()) {}
            SC_TEST_EXPECT(input.deliver("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n"));
            SC_TEST_EXPECT(input.deliver("1\r\na\r\n1\r\nb\r\n0\r\n\r\n"));
            SC_TEST_EXPECT(state.errors == 0);
            SC_TEST_EXPECT(state.ends == 0);
            SC_TEST_EXPECT(collector.view() == "a");
            state.stream->resumeReading();
            SC_TEST_EXPECT(collector.view() == "ab");
            SC_TEST_EXPECT(state.ends == 1);
            SC_TEST_EXPECT(state.errors == 0);
            collector.detach();
            SC_TEST_EXPECT(client.close());
            input.destroy();
            output.destroy();
            SC_TEST_EXPECT(loop.close());
        }
        if (test_section("cancel delayed transport setup"))
        {
            AsyncEventLoop loop;
            SC_TEST_EXPECT(loop.create());
            using Connection = HttpAsyncConnection<3, 3, 1024, 1024>;
            Connection             storage[1];
            HttpAsyncServer        server;
            unsigned               errors = 0;
            unsigned               closes = 0;
            Function<void(Result)> ready;
            Function<void(Result)> failed;
            SC_TEST_EXPECT(server.init(Span<Connection>(storage)));
            SC_TEST_EXPECT(server.setTransportSetup({[&ready, &failed](HttpAsyncServerTransportSetup& setup)
                                                     {
                                                         ready  = setup.complete;
                                                         failed = setup.fail;
                                                         return Result(true);
                                                     }}));
            SC_TEST_EXPECT(server.setTransportClose({[&closes](HttpConnection&) { closes++; }}));
            server.onError = [&errors](Result) { errors++; };
            SC_TEST_EXPECT(server.startExternal(loop));
            ManualRequestStream    first;
            RecordedWritableStream firstOutput;
            SC_TEST_EXPECT(first.init(storage[0].buffersPool));
            SC_TEST_EXPECT(firstOutput.init(storage[0].buffersPool));
            SC_TEST_EXPECT(server.acceptExternalConnection(storage[0], first, firstOutput));
            auto oldReady   = ready;
            auto oldFailure = failed;
            failed(Result::Error(HttpResultCategory, HttpError::ServerNotStarted));
            SC_TEST_EXPECT(errors == 1);
            SC_TEST_EXPECT(closes == 1);
            ManualRequestStream    second;
            RecordedWritableStream secondOutput;
            SC_TEST_EXPECT(second.init(storage[0].buffersPool));
            SC_TEST_EXPECT(secondOutput.init(storage[0].buffersPool));
            SC_TEST_EXPECT(server.acceptExternalConnection(storage[0], second, secondOutput));
            oldReady(Result(true));
            SC_TEST_EXPECT(second.canStart());
            oldFailure(Result::Error(HttpResultCategory, HttpError::ServerNotStarted));
            SC_TEST_EXPECT(errors == 1);
            SC_TEST_EXPECT(closes == 1);
            SC_TEST_EXPECT(server.stop());
            ready(Result(true));
            failed(Result::Error(HttpResultCategory, HttpError::ServerNotStarted));
            SC_TEST_EXPECT(server.close());
            SC_TEST_EXPECT(errors == 1);
            SC_TEST_EXPECT(closes == 2);
            SC_TEST_EXPECT(loop.close());
        }
        if (test_section("stop during transport shutdown"))
        {
            struct DelayedInput : ManualRequestStream
            {
                bool   closing = false;
                Result asyncDestroyReadable() override
                {
                    closing = true;
                    return Result(true);
                }
                Result retire() { return finishedDestroyingReadable(); }
            } input;
            AsyncEventLoop loop;
            SC_TEST_EXPECT(loop.create());
            using Connection = HttpAsyncConnection<3, 3, 1024, 1024>;
            Connection             storage[1];
            HttpAsyncServer        server;
            unsigned               closes = 0;
            Function<void(Result)> shutdown;
            RecordedWritableStream output;
            SC_TEST_EXPECT(server.init(Span<Connection>(storage)));
            SC_TEST_EXPECT(server.claimTransport(&storage));
            Function<Result(HttpConnection&, Function<void(Result)>)> deferShutdown = {
                [&shutdown](HttpConnection&, Function<void(Result)> complete) -> Result
                {
                    shutdown = move(complete);
                    return Result(true);
                }};
            SC_TEST_EXPECT(server.setTransportShutdown(move(deferShutdown), &storage));
            SC_TEST_EXPECT(server.setTransportClose({[&closes](HttpConnection&) { closes++; }}, &storage));
            server.onRequest = [](HttpConnection& connection)
            { SC_ASSERT_RELEASE(connection.response.sendEmpty(200)); };
            SC_TEST_EXPECT(server.startExternal(loop));
            SC_TEST_EXPECT(input.init(storage[0].buffersPool));
            SC_TEST_EXPECT(output.init(storage[0].buffersPool));
            SC_TEST_EXPECT(server.acceptExternalConnection(storage[0], input, output));
            SC_TEST_EXPECT(input.deliver("GET / HTTP/1.1\r\nConnection: close\r\n\r\n"));
            while (output.flushOne()) {}
            SC_TEST_EXPECT(shutdown.isValid());
            SC_TEST_EXPECT(server.stop());
            SC_TEST_EXPECT(input.closing);
            SC_TEST_EXPECT(server.getConnections().getNumActiveConnections() == 1);
            SC_TEST_EXPECT(not server.releaseTransport(&storage));
            shutdown(Result(true));
            SC_TEST_EXPECT(closes == 1);
            SC_TEST_EXPECT(input.retire());
            SC_TEST_EXPECT(server.getConnections().getNumActiveConnections() == 0);
            SC_TEST_EXPECT(server.close());
            SC_TEST_EXPECT(server.releaseTransport(&storage));
            SC_TEST_EXPECT(loop.close());
        }
        if (test_section("transport hook ownership"))
        {
            HttpAsyncServer server;
            using Connection = HttpAsyncConnection<2, 2, 1024, 1024>;
            Connection storage[1];
            SC_TEST_EXPECT(server.init(Span<Connection>(storage)));
            char firstOwner       = 0;
            char replacementOwner = 0;
            SC_TEST_EXPECT(
                server.claimTransport(nullptr).isError(HttpResultCategory, HttpError::TransportOwnerRequired));
            SC_TEST_EXPECT(server.claimTransport(&firstOwner));
            SC_TEST_EXPECT(not server.claimTransport(&firstOwner));
            SC_TEST_EXPECT(not server.claimTransport(&replacementOwner));
            SC_TEST_EXPECT(not server.setTransportSetup({}));
            SC_TEST_EXPECT(not server.setTransportReuse({}, &replacementOwner));
            SC_TEST_EXPECT(not server.setTransportShutdown({}, &replacementOwner));
            SC_TEST_EXPECT(not server.setTransportClose({}, &replacementOwner));
            SC_TEST_EXPECT(not server.clearTransportSetup());
            SC_TEST_EXPECT(server.clearTransportSetup(&firstOwner));
            SC_TEST_EXPECT(not server.claimTransport(&replacementOwner));
            AsyncEventLoop loop;
            SC_TEST_EXPECT(loop.create());
            SC_TEST_EXPECT(server.startExternal(loop));
            SC_TEST_EXPECT(server.releaseTransport(&firstOwner)
                               .isError(HttpResultCategory, HttpError::TransportMutationRequiresQuiescence));
            SC_TEST_EXPECT(server.stop());
            SC_TEST_EXPECT(server.releaseTransport(&firstOwner)
                               .isError(HttpResultCategory, HttpError::TransportMutationRequiresQuiescence));
            SC_TEST_EXPECT(server.close());
            SC_TEST_EXPECT(server.releaseTransport(&firstOwner));
            SC_TEST_EXPECT(server.claimTransport(&replacementOwner));
            SC_TEST_EXPECT(not server.releaseTransport(&firstOwner));
            SC_TEST_EXPECT(server.setTransportClose({}, &replacementOwner));
            SC_TEST_EXPECT(server.releaseTransport(&replacementOwner));
            SC_TEST_EXPECT(server.setTransportClose({[](HttpConnection&) {}}));
            SC_TEST_EXPECT(server.claimTransport(&firstOwner)
                               .isError(HttpResultCategory, HttpError::TransportHooksAlreadyConfigured));
            SC_TEST_EXPECT(server.clearTransportSetup());
            SC_TEST_EXPECT(loop.close());
        }
        if (test_section("HttpAsyncServer"))
        {
            httpAsyncServerTest();
        }
        if (test_section("external listener injects accepted streams"))
        {
            externalListenerInjectsAcceptedStreams();
        }
        if (test_section("peer EOF before first request recycles external slot"))
        {
            peerEndBeforeFirstRequestReleasesSlot();
        }
        if (test_section("custom response status"))
        {
            customResponseStatus();
        }
        if (test_section("standard response statuses"))
        {
            standardResponseStatuses();
        }
        if (test_section("empty response helper"))
        {
            emptyResponseHelper();
        }
        if (test_section("response body helpers"))
        {
            responseBodyHelpers();
        }
        if (test_section("response diagnostic messages"))
        {
            responseDiagnosticMessages();
        }
        if (test_section("fixed buffer writer errors"))
        {
            fixedBufferWriterErrors();
        }
        if (test_section("incoming body framing errors"))
        {
            incomingBodyFramingErrors();
        }
        if (test_section("server lifecycle diagnostic messages"))
        {
            serverLifecycleDiagnosticMessages();
        }
        if (test_section("connection pool storage errors"))
        {
            connectionPoolStorageErrors();
        }
        if (test_section("parsed header errors preserve identity"))
        {
            parsedHeaderErrorsPreserveIdentity();
        }
        if (test_section("connection body copy helper"))
        {
            connectionBodyCopyHelper();
        }
        if (test_section("chunked request decoding"))
        {
            chunkedRequestDecoding();
        }
        if (test_section("chunked request rejects trailers"))
        {
            chunkedRequestRejectsTrailers();
        }
        if (test_section("max header size error"))
        {
            maxHeaderSizeError();
        }
        if (test_section("chunked response writing"))
        {
            chunkedResponseWriting();
        }
        if (test_section("chunked client request writing"))
        {
            chunkedClientRequestWriting();
        }
    }
    void httpAsyncServerTest();
    void externalListenerInjectsAcceptedStreams();
    void customResponseStatus();
    void standardResponseStatuses();
    void emptyResponseHelper();
    void responseBodyHelpers();
    void responseDiagnosticMessages();
    void fixedBufferWriterErrors();
    void incomingBodyFramingErrors();
    void serverLifecycleDiagnosticMessages();
    void connectionPoolStorageErrors();
    void parsedHeaderErrorsPreserveIdentity();
    void connectionBodyCopyHelper();
    void peerEndBeforeFirstRequestReleasesSlot();
    void chunkedRequestDecoding();
    void chunkedRequestRejectsTrailers();
    void maxHeaderSizeError();
    void chunkedResponseWriting();
    void chunkedClientRequestWriting();
};

void SC::HttpAsyncServerTest::peerEndBeforeFirstRequestReleasesSlot()
{
    AsyncEventLoop loop;
    SC_TEST_EXPECT(loop.create());
    using ServerConnection = HttpAsyncConnection<3, 3, 1024, 1024>;
    ServerConnection connections[1];
    HttpAsyncServer  server;
    SC_TEST_EXPECT(server.init(Span<ServerConnection>(connections)));
    SC_TEST_EXPECT(server.startExternal(loop));
    EmptyRequestStream     readable;
    RecordedWritableStream writable;
    SC_TEST_EXPECT(readable.init(connections[0].buffersPool));
    SC_TEST_EXPECT(writable.init(connections[0].buffersPool));
    size_t requests  = 0;
    size_t errors    = 0;
    server.onRequest = [&requests](HttpConnection&) { requests++; };
    server.onError   = [this, &errors](Result result)
    {
        errors++;
        recordExpectation("EOF regression unexpected server error", result);
    };
    SC_TEST_EXPECT(server.acceptExternalConnection(connections[0], readable, writable));
    const bool recycled = server.getConnections().getNumActiveConnections() == 0;
    SC_TEST_EXPECT(requests == 0);
    SC_TEST_EXPECT(errors == 0);
    SC_TEST_EXPECT(recycled);

    // Reuse the actual slot with fresh streams, including EOF after incomplete headers.
    for (int attempt = 0; attempt < 2; ++attempt)
    {
        ManualRequestStream    partial;
        RecordedWritableStream output;
        const StringView       headers = "GET / HTTP/1.1\r\nHost:";
        SC_TEST_EXPECT(partial.init(connections[0].buffersPool));
        SC_TEST_EXPECT(output.init(connections[0].buffersPool));
        SC_TEST_EXPECT(server.acceptExternalConnection(connections[0], partial, output));
        SC_TEST_EXPECT(partial.deliver(headers));
        recordExpectation("partial header slot active before EOF",
                          server.getConnections().getNumActiveConnections() == 1);
        partial.pushEnd();
        SC_TEST_EXPECT(server.getConnections().getNumActiveConnections() == 0);
        SC_TEST_EXPECT(requests == 0);
        SC_TEST_EXPECT(errors == 0);
    }
    {
        EmptyRequestStream     capacity;
        RecordedWritableStream output;
        SC_TEST_EXPECT(capacity.init(connections[0].buffersPool));
        SC_TEST_EXPECT(output.init(connections[0].buffersPool));
        for (int idx = 0; idx < AsyncReadableStream::MaxListeners; ++idx)
        {
            SC_TEST_EXPECT(capacity.eventEnd.addListener([]() {}));
        }
        SC_TEST_EXPECT(server.acceptExternalConnection(connections[0], capacity, output)
                           .isError(HttpResultCategory, HttpError::ServerEndListenerUnavailable));
        SC_TEST_EXPECT(server.getConnections().getNumActiveConnections() == 0);
        // Every data-listener slot remains available after registration rollback.
        for (int idx = 0; idx < AsyncReadableStream::MaxListeners; ++idx)
        {
            SC_TEST_EXPECT(capacity.eventData.addListener([](AsyncBufferView::ID) {}));
        }
    }
    {
        ManualRequestStream    complete;
        RecordedWritableStream output;
        SC_TEST_EXPECT(complete.init(connections[0].buffersPool));
        SC_TEST_EXPECT(output.init(connections[0].buffersPool));
        server.onRequest = [this, &requests](HttpConnection& connection)
        {
            requests++;
            SC_TEST_EXPECT(connection.request.getURL() == "/");
            SC_TEST_EXPECT(connection.response.sendBody(200, "half-close"));
        };
        SC_TEST_EXPECT(server.acceptExternalConnection(connections[0], complete, output));
        SC_TEST_EXPECT(complete.deliver("GET / HTTP/1.1\r\nHost:"));
        SC_TEST_EXPECT(requests == 0);
        SC_TEST_EXPECT(errors == 0);
        SC_TEST_EXPECT(complete.deliver(" localhost\r\nConnection: close\r\n\r"));
        SC_TEST_EXPECT(requests == 0);
        SC_TEST_EXPECT(errors == 0);
        SC_TEST_EXPECT(complete.deliver("\n"));
        SC_TEST_EXPECT(requests == 1);
        recordExpectation("complete request slot active before half-close",
                          server.getConnections().getNumActiveConnections() == 1);
        complete.pushEnd();
        recordExpectation("complete request slot active after half-close",
                          server.getConnections().getNumActiveConnections() == 1);
        while (output.flushOne()) {}
        SC_TEST_EXPECT(StringView(output.output.toSpanConst(), false, StringEncoding::Ascii).endsWith("half-close"));
        SC_TEST_EXPECT(server.getConnections().getNumActiveConnections() == 0);
        SC_TEST_EXPECT(errors == 0);
    }
    SC_TEST_EXPECT(server.stop());
    SC_TEST_EXPECT(server.close());
    SC_TEST_EXPECT(loop.close());
}

void SC::HttpAsyncServerTest::externalListenerInjectsAcceptedStreams()
{
    AsyncEventLoop loop;
    SC_TEST_EXPECT(loop.create());

    using ServerConnection = HttpAsyncConnection<3, 3, 8 * 1024, 8 * 1024>;
    ServerConnection connections[1];
    HttpAsyncServer  server;
    SC_TEST_EXPECT(server.init(Span<ServerConnection>(connections)));
    SC_TEST_EXPECT(server.startExternal(loop));
    SC_TEST_EXPECT(server.isStarted());

    const uint16_t   port = report.mapPort(6154);
    SocketIPAddress  address;
    SocketDescriptor listenerSocket;
    SC_TEST_EXPECT(address.fromAddressPort("127.0.0.1", port));
    SC_TEST_EXPECT(loop.createAsyncTCPSocket(address.getAddressFamily(), listenerSocket));
    {
        SocketServer listener(listenerSocket);
        SC_TEST_EXPECT(listener.bind(address));
        SC_TEST_EXPECT(listener.listen(1));
    }

    ResponseCollector collector;
    struct Context
    {
        HttpAsyncServerTest* test       = nullptr;
        HttpAsyncServer*     server     = nullptr;
        ServerConnection*    connection = nullptr;
        AsyncEventLoop*      loop       = nullptr;
        ResponseCollector*   collector  = nullptr;

        bool accepted     = false;
        bool slotRejected = false;

        void onAccept(AsyncSocketAccept::Result& result)
        {
            test->recordExpectation("external accept socket", result.moveTo(connection->socket));
            test->recordExpectation(
                "external accept readable",
                connection->readableSocketStream.init(connection->buffersPool, *loop, connection->socket));
            test->recordExpectation(
                "external accept writable",
                connection->writableSocketStream.init(connection->buffersPool, *loop, connection->socket));
            connection->readableSocketStream.setAutoDestroy(true);
            connection->writableSocketStream.setAutoDestroy(false);
            accepted = server->acceptExternalConnection(*connection, connection->readableSocketStream,
                                                        connection->writableSocketStream);
            slotRejected =
                resultHasHttpError(server->acceptExternalConnection(*connection, connection->readableSocketStream,
                                                                    connection->writableSocketStream),
                                   HttpError::ServerConnectionSlotUnavailable);
        }

        void onResponse(HttpAsyncClientResponse& response)
        {
            Function<void(HttpAsyncClientResponse&)> onEnd;
            onEnd.bind<Context, &Context::onBodyEnd>(*this);
            collector->attach(response, move(onEnd));
        }

        void onBodyEnd(HttpAsyncClientResponse& completedResponse)
        {
            collector->detach();
            test->recordExpectation("external response status", completedResponse.getParser().statusCode == 200);
            test->recordExpectation("external response body", StringView(collector->view()) == "injected");
            test->recordExpectation("external server stop", server->stop());
        }
    } context;
    context.test       = this;
    context.server     = &server;
    context.connection = &connections[0];
    context.loop       = &loop;
    context.collector  = &collector;

    AsyncSocketAccept accept;
    accept.callback.bind<Context, &Context::onAccept>(context);
    SC_TEST_EXPECT(accept.start(loop, listenerSocket));

    server.onRequest = [this](HttpConnection& client)
    {
        SC_TEST_EXPECT(client.response.startResponse(200));
        SC_TEST_EXPECT(client.response.addHeader("Content-Length", "8"));
        SC_TEST_EXPECT(client.response.sendHeaders());
        SC_TEST_EXPECT(client.response.getWritableStream().write("injected"));
        SC_TEST_EXPECT(client.response.end());
    };

    ClientConnection clientStorage;
    HttpAsyncClient  client;
    TimeoutGuard     timeout;
    SC_TEST_EXPECT(client.init(clientStorage));

    String url = StringEncoding::Ascii;
    SC_TEST_EXPECT(StringBuilder::format(url, "http://127.0.0.1:{}/external", port));
    client.onResponse.bind<Context, &Context::onResponse>(context);
    client.onError = [this](Result result) { SC_TEST_EXPECT(result); };

    SC_TEST_EXPECT(timeout.start(loop, TimeMs{2000}));
    SC_TEST_EXPECT(client.get(loop, url.view()));
    SC_TEST_EXPECT(loop.run());
    SC_TEST_EXPECT(context.accepted);
    SC_TEST_EXPECT(context.slotRejected);
    SC_TEST_EXPECT(server.close());
    SC_TEST_EXPECT(client.close());
    SC_TEST_EXPECT(listenerSocket.close());
    SC_TEST_EXPECT(loop.close());
}

void SC::HttpAsyncServerTest::httpAsyncServerTest()
{
    AsyncEventLoop eventLoop;
    SC_TEST_EXPECT(eventLoop.create());

    //! [HttpAsyncServerSnippet]
    constexpr int MAX_CONNECTIONS = 3;        // Max number of concurrent http connections
    constexpr int REQUEST_SLICES  = 2;        // Number of slices of the request buffer for each connection
    constexpr int REQUEST_SIZE    = 1 * 1024; // How many bytes are allocated to stream data for each connection
    constexpr int HEADER_SIZE     = 8 * 1024; // How many bytes are dedicated to hold request and response headers

    // The size of the header and request memory, and length of read/write queues are fixed here, but user can
    // set any arbitrary size for such queues doing the same being done in HttpAsyncConnection constructor.
    using HttpConnectionType = HttpAsyncConnection<REQUEST_SLICES, REQUEST_SLICES, HEADER_SIZE, REQUEST_SIZE>;

    // 1. Memory to hold all http connections (single array for simplicity).
    // WebServerExample (SCExample) shows how to leverage virtual memory, to handle dynamic number of clients
    HttpConnectionType connections[MAX_CONNECTIONS];

    // Initialize and start the http server
    HttpAsyncServer httpServer;
    const uint16_t  serverPort = report.mapPort(6152);
    SC_TEST_EXPECT(httpServer.init(Span<HttpConnectionType>(connections)));
    SC_TEST_EXPECT(httpServer.start(eventLoop, "127.0.0.1", serverPort));

    struct ServerContext
    {
        int numRequests;
    } serverContext = {0};

    // Handle the request and answer accordingly
    httpServer.onRequest = [this, &serverContext](HttpConnection& client)
    {
        HttpRequest&  request  = client.request;
        HttpResponse& response = client.response;
        if (request.getParser().method != HttpParser::Method::HttpGET)
        {
            SC_TEST_EXPECT(response.startResponse(405));
            SC_TEST_EXPECT(response.addHeader("Allow", "GET"));
            SC_TEST_EXPECT(response.sendHeaders());
            SC_TEST_EXPECT(response.end());
            return;
        }
        if (request.getRequestTarget() != "/index.html" and request.getRequestTarget() != "/")
        {
            SC_TEST_EXPECT(response.startResponse(404));
            SC_TEST_EXPECT(response.sendHeaders());
            SC_TEST_EXPECT(response.end());
            return;
        }
        serverContext.numRequests++;
        SC_TEST_EXPECT(response.startResponse(200));
        SC_TEST_EXPECT(response.addHeader("Connection", "close"));
        SC_TEST_EXPECT(response.addHeader("Content-Type", "text/html"));
        SC_TEST_EXPECT(response.addHeader("Server", "SC"));
        SC_TEST_EXPECT(response.addHeader("Date", "Mon, 27 Aug 2023 16:37:00 GMT"));
        SC_TEST_EXPECT(response.addHeader("Last-Modified", "Wed, 27 Aug 2023 16:37:00 GMT"));
        const char sampleHtml[] = "<html>\r\n"
                                  "<body bgcolor=\"#000000\" text=\"#ffffff\">\r\n"
                                  "<h1>This is a title {}!</h1>\r\n"
                                  "We must start from somewhere\r\n"
                                  "</body>\r\n"
                                  "</html>\r\n";

        // Create a "user provided" dynamically allocated string, to show this is possible
        String content;
        SC_TEST_EXPECT(StringBuilder::format(content, sampleHtml, serverContext.numRequests));
        SmallString<16> contentLength;
        SC_TEST_EXPECT(StringBuilder::format(contentLength, "{}", content.view().sizeInBytes()));
        SC_TEST_EXPECT(response.addHeader("Content-Length", contentLength.view()));
        SC_TEST_EXPECT(response.sendHeaders());
        // Note that the system takes ownership of the dynamically allocated user provided string
        // through type erasure and it will invoke its destructor after th write operation will finish,
        // freeing user memory as expected.
        // This write operation succeeds because EXTRA_SLICES allocates one more slot buffer exactly
        // to hold this user provided buffer, that is not part of the "re-usable" buffers created
        // at the beginning of this sample.
        SC_TEST_EXPECT(response.getWritableStream().write(move(content)));
        SC_TEST_EXPECT(response.end());
    };

    //! [HttpAsyncServerSnippet]

    HttpTestClient client[3];
    struct ClientContext
    {
        int numRequests;
        int wantedNumRequests;

        HttpAsyncServer& httpServer;
    } clientContext = {0, 3, httpServer};
    String endpoint = StringEncoding::Ascii;
    SC_TEST_EXPECT(StringBuilder::format(endpoint, "http://127.0.0.1:{}/index.html", serverPort));
    for (int idx = 0; idx < clientContext.wantedNumRequests; ++idx)
    {
        client[idx].callback = [this, &clientContext](HttpTestClient& client)
        {
            StringView response(client.getResponse());
            SC_TEST_EXPECT(response.containsString("This is a title"));
            clientContext.numRequests++;
            if (clientContext.numRequests == clientContext.wantedNumRequests)
            {
                SC_TEST_EXPECT(clientContext.httpServer.stop());
            }
        };
        SC_TEST_EXPECT(client[idx].get(eventLoop, endpoint.view()));
    }

    // Safety timeout against hangs
    AsyncLoopTimeout timeout;
    timeout.callback = [this](AsyncLoopTimeout::Result&)
    { SC_TEST_EXPECT("Test never finished. Event Loop is stuck. Timeout expired." && false); };
    SC_TEST_EXPECT(timeout.start(eventLoop, TimeMs{2000}));
    eventLoop.excludeFromActiveCount(timeout);

    SC_TEST_EXPECT(eventLoop.run());
    SC_TEST_EXPECT(httpServer.close());
    SC_TEST_EXPECT(serverContext.numRequests == clientContext.wantedNumRequests);
    SC_TEST_EXPECT(clientContext.numRequests == clientContext.wantedNumRequests);
    SC_TEST_EXPECT(eventLoop.close());
}

void SC::HttpAsyncServerTest::customResponseStatus()
{
    AsyncEventLoop eventLoop;
    SC_TEST_EXPECT(eventLoop.create());

    using HttpConnectionType = HttpAsyncConnection<2, 2, 8 * 1024, 8 * 1024>;

    HttpConnectionType connections[1];
    HttpAsyncServer    httpServer;
    const uint16_t     serverPort = report.mapPort(6153);
    SC_TEST_EXPECT(httpServer.init(Span<HttpConnectionType>(connections)));
    SC_TEST_EXPECT(httpServer.start(eventLoop, "127.0.0.1", serverPort));

    httpServer.onRequest = [this](HttpConnection& connection)
    {
        bool tcpNoDelay = false;
        SC_TEST_EXPECT(connection.socket.getTcpNoDelay(tcpNoDelay));
        SC_TEST_EXPECT(tcpNoDelay);
        SC_TEST_EXPECT(connection.socket.setTcpNoDelay(false));
        SC_TEST_EXPECT(connection.socket.getTcpNoDelay(tcpNoDelay));
        SC_TEST_EXPECT(not tcpNoDelay);
        SC_TEST_EXPECT(connection.response.startResponse(418, "I'm a Teapot"));
        SC_TEST_EXPECT(connection.response.addHeader("Content-Length", "0"));
        SC_TEST_EXPECT(connection.response.sendHeaders());
        SC_TEST_EXPECT(connection.response.end());
    };

    HttpTestClient client;
    client.callback = [this, &httpServer](HttpTestClient& result)
    {
        StringView response(result.getResponse());
        SC_TEST_EXPECT(response.containsString("418 I'm a Teapot"));
        SC_TEST_EXPECT(httpServer.stop());
    };

    String endpoint = StringEncoding::Ascii;
    SC_TEST_EXPECT(StringBuilder::format(endpoint, "http://127.0.0.1:{}/status", serverPort));
    SC_TEST_EXPECT(client.get(eventLoop, endpoint.view()));

    AsyncLoopTimeout timeout;
    timeout.callback = [this](AsyncLoopTimeout::Result&)
    { SC_TEST_EXPECT("Test never finished. Event Loop is stuck. Timeout expired." && false); };
    SC_TEST_EXPECT(timeout.start(eventLoop, TimeMs{2000}));
    eventLoop.excludeFromActiveCount(timeout);

    SC_TEST_EXPECT(eventLoop.run());
    SC_TEST_EXPECT(httpServer.close());
    SC_TEST_EXPECT(eventLoop.close());
}

void SC::HttpAsyncServerTest::standardResponseStatuses()
{
    struct ProbeResponse : public HttpResponse
    {
        using HttpOutgoingMessage::setHeaderMemory;

        [[nodiscard]] StringSpan written() const { return {responseHeaders.written(), false, StringEncoding::Ascii}; }
    };

    struct StatusCase
    {
        int        code;
        StringSpan statusLine;
    };

    const StatusCase cases[] = {
        {100, "HTTP/1.1 100 Continue\r\n"},
        {206, "HTTP/1.1 206 Partial Content\r\n"},
        {301, "HTTP/1.1 301 Moved Permanently\r\n"},
        {302, "HTTP/1.1 302 Found\r\n"},
        {304, "HTTP/1.1 304 Not Modified\r\n"},
        {403, "HTTP/1.1 403 Forbidden\r\n"},
        {416, "HTTP/1.1 416 Range Not Satisfiable\r\n"},
        {500, "HTTP/1.1 500 Internal Server Error\r\n"},
    };

    for (const StatusCase& statusCase : cases)
    {
        char          headerStorage[128];
        ProbeResponse response;
        response.setHeaderMemory(headerStorage);
        SC_TEST_EXPECT(response.startResponse(statusCase.code));
        SC_TEST_EXPECT(response.written() == statusCase.statusLine);
    }
}

void SC::HttpAsyncServerTest::emptyResponseHelper()
{
    AsyncEventLoop eventLoop;
    SC_TEST_EXPECT(eventLoop.create());

    using HttpConnectionType = HttpAsyncConnection<2, 2, 8 * 1024, 8 * 1024>;

    HttpConnectionType connections[1];
    HttpAsyncServer    httpServer;
    const uint16_t     serverPort = report.mapPort(6157);
    SC_TEST_EXPECT(httpServer.init(Span<HttpConnectionType>(connections)));
    SC_TEST_EXPECT(httpServer.start(eventLoop, "127.0.0.1", serverPort));

    httpServer.onRequest = [this](HttpConnection& connection) { SC_TEST_EXPECT(connection.response.sendEmpty(204)); };

    HttpTestClient client;
    client.callback = [this, &httpServer](HttpTestClient& result)
    {
        StringView response(result.getResponse());
        SC_TEST_EXPECT(response.containsString("204 No Content"));
        SC_TEST_EXPECT(response.containsString("Content-Length: 0"));
        SC_TEST_EXPECT(httpServer.stop());
    };

    String endpoint = StringEncoding::Ascii;
    SC_TEST_EXPECT(StringBuilder::format(endpoint, "http://127.0.0.1:{}/empty", serverPort));
    SC_TEST_EXPECT(client.get(eventLoop, endpoint.view()));

    AsyncLoopTimeout timeout;
    timeout.callback = [this](AsyncLoopTimeout::Result&)
    { SC_TEST_EXPECT("Test never finished. Event Loop is stuck. Timeout expired." && false); };
    SC_TEST_EXPECT(timeout.start(eventLoop, TimeMs{2000}));
    eventLoop.excludeFromActiveCount(timeout);

    SC_TEST_EXPECT(eventLoop.run());
    SC_TEST_EXPECT(httpServer.close());
    SC_TEST_EXPECT(eventLoop.close());
}

void SC::HttpAsyncServerTest::chunkedRequestDecoding()
{
    AsyncEventLoop eventLoop;
    SC_TEST_EXPECT(eventLoop.create());

    using HttpConnectionType = HttpAsyncConnection<2, 2, 8 * 1024, 8 * 1024>;

    HttpConnectionType connections[1];
    HttpAsyncServer    httpServer;
    const uint16_t     serverPort = report.mapPort(6154);
    SC_TEST_EXPECT(httpServer.init(Span<HttpConnectionType>(connections)));
    SC_TEST_EXPECT(httpServer.start(eventLoop, "127.0.0.1", serverPort));

    struct ServerContext
    {
        HttpAsyncServerTest* test;
        HttpConnection*      connection;
        HttpAsyncServer*     httpServer;
        Buffer               body;

        Result append(Span<const char> data)
        {
            GrowableBuffer<Buffer> gb(body);
            HttpStringAppend&      sb = static_cast<HttpStringAppend&>(static_cast<IGrowableBuffer&>(gb));
            return Result(sb.append(data, 0));
        }

        void onData(AsyncBufferView::ID bufferID)
        {
            SC_ASSERT_RELEASE(connection != nullptr);
            Span<const char> data;
            SC_ASSERT_RELEASE(connection->request.getReadableStream().getBuffersPool().getReadableData(bufferID, data));
            SC_ASSERT_RELEASE(append(data));
            SC_ASSERT_RELEASE(connection->request.consumeBodyBytes(data.sizeInBytes()));
        }

        void onEnd()
        {
            SC_ASSERT_RELEASE(connection != nullptr);
            test->recordExpectation("chunked request framing",
                                    connection->request.getBodyFramingKind() == HttpBodyFramingKind::Chunked);
            test->recordExpectation("decoded chunked request body",
                                    StringSpan(body.toSpanConst(), false, StringEncoding::Ascii) == "hello world");
            test->recordExpectation("startResponse", connection->response.startResponse(200));
            test->recordExpectation("addHeader", connection->response.addHeader("Content-Length", "0"));
            test->recordExpectation("sendHeaders", connection->response.sendHeaders());
            test->recordExpectation("end response", connection->response.end());
        }
    } serverContext = {this, nullptr, &httpServer, {}};

    httpServer.onRequest = [this, &serverContext](HttpConnection& client)
    {
        serverContext.connection = &client;
        const bool addedData =
            client.request.getReadableStream().eventData.addListener<ServerContext, &ServerContext::onData>(
                serverContext);
        SC_TEST_EXPECT(addedData);
        const bool addedEnd =
            client.request.getReadableStream().eventEnd.addListener<ServerContext, &ServerContext::onEnd>(
                serverContext);
        SC_TEST_EXPECT(addedEnd);
    };

    HttpTestClient client;
    String         endpoint = StringEncoding::Ascii;
    SC_TEST_EXPECT(StringBuilder::format(endpoint, "http://127.0.0.1:{}/chunked", serverPort));
    constexpr StringView request = "PUT /chunked HTTP/1.1\r\n"
                                   "Host: 127.0.0.1\r\n"
                                   "Transfer-Encoding: chunked\r\n"
                                   "\r\n"
                                   "5\r\nhello\r\n6\r\n world\r\n0\r\n\r\n";

    client.callback = [this, &httpServer](HttpTestClient& clientRef)
    {
        StringView response(clientRef.getResponse());
        SC_TEST_EXPECT(response.containsString("200 OK"));
        SC_TEST_EXPECT(httpServer.stop());
    };
    SC_TEST_EXPECT(client.sendRaw(eventLoop, endpoint.view(), request));

    AsyncLoopTimeout timeout;
    timeout.callback = [this](AsyncLoopTimeout::Result&)
    { SC_TEST_EXPECT("Test never finished. Event Loop is stuck. Timeout expired." && false); };
    SC_TEST_EXPECT(timeout.start(eventLoop, TimeMs{2000}));
    eventLoop.excludeFromActiveCount(timeout);

    SC_TEST_EXPECT(eventLoop.run());
    SC_TEST_EXPECT(httpServer.close());
    SC_TEST_EXPECT(eventLoop.close());
}

void SC::HttpAsyncServerTest::chunkedRequestRejectsTrailers()
{
    AsyncEventLoop eventLoop;
    SC_TEST_EXPECT(eventLoop.create());

    using HttpConnectionType = HttpAsyncConnection<2, 2, 8 * 1024, 8 * 1024>;

    HttpConnectionType connections[1];
    HttpAsyncServer    httpServer;
    const uint16_t     serverPort = report.mapPort(6155);
    SC_TEST_EXPECT(httpServer.init(Span<HttpConnectionType>(connections)));
    SC_TEST_EXPECT(httpServer.start(eventLoop, "127.0.0.1", serverPort));

    struct ServerContext
    {
        bool sawRequest = false;
        bool sawEnd     = false;
        bool sawError   = false;

        void onEnd() { sawEnd = true; }
    } serverContext;

    httpServer.onError = [this, &serverContext](Result result)
    {
        serverContext.sawError = true;
        SC_TEST_EXPECT(resultHasHttpError(result, HttpError::ChunkTrailersUnsupported));
    };

    httpServer.onRequest = [this, &serverContext](HttpConnection& client)
    {
        serverContext.sawRequest = true;
        const bool addedEnd =
            client.request.getReadableStream().eventEnd.addListener<ServerContext, &ServerContext::onEnd>(
                serverContext);
        SC_TEST_EXPECT(addedEnd);
    };

    HttpTestClient client;
    String         endpoint = StringEncoding::Ascii;
    SC_TEST_EXPECT(StringBuilder::format(endpoint, "http://127.0.0.1:{}/chunked-trailer", serverPort));
    constexpr StringView request = "PUT /chunked-trailer HTTP/1.1\r\n"
                                   "Host: 127.0.0.1\r\n"
                                   "Transfer-Encoding: chunked\r\n"
                                   "\r\n"
                                   "5\r\nhello\r\n0\r\nX-Test: yes\r\n\r\n";

    client.callback = [this, &httpServer](HttpTestClient& clientRef)
    {
        StringView response(clientRef.getResponse());
        SC_TEST_EXPECT(not response.containsString("200 OK"));
        SC_TEST_EXPECT(httpServer.stop());
    };
    SC_TEST_EXPECT(client.sendRaw(eventLoop, endpoint.view(), request));

    AsyncLoopTimeout timeout;
    timeout.callback = [this](AsyncLoopTimeout::Result&)
    { SC_TEST_EXPECT("Test never finished. Event Loop is stuck. Timeout expired." && false); };
    SC_TEST_EXPECT(timeout.start(eventLoop, TimeMs{2000}));
    eventLoop.excludeFromActiveCount(timeout);

    SC_TEST_EXPECT(eventLoop.run());
    SC_TEST_EXPECT(serverContext.sawRequest);
    SC_TEST_EXPECT(not serverContext.sawEnd);
    SC_TEST_EXPECT(serverContext.sawError);
    SC_TEST_EXPECT(httpServer.close());
    SC_TEST_EXPECT(eventLoop.close());
}

void SC::HttpAsyncServerTest::maxHeaderSizeError()
{
    AsyncEventLoop eventLoop;
    SC_TEST_EXPECT(eventLoop.create());

    using HttpConnectionType = HttpAsyncConnection<2, 2, 8 * 1024, 8 * 1024>;

    HttpConnectionType connections[1];
    HttpAsyncServer    httpServer;
    const uint16_t     serverPort = report.mapPort(6156);
    SC_TEST_EXPECT(httpServer.init(Span<HttpConnectionType>(connections)));
    httpServer.setMaxHeaderSize(64);
    SC_TEST_EXPECT(httpServer.getMaxHeaderSize() == 64);
    SC_TEST_EXPECT(httpServer.start(eventLoop, "127.0.0.1", serverPort));

    struct ServerContext
    {
        bool sawRequest = false;
        bool sawError   = false;
    } serverContext;

    httpServer.onRequest = [&serverContext](HttpConnection&) { serverContext.sawRequest = true; };
    httpServer.onError   = [this, &serverContext](Result result)
    {
        serverContext.sawError = true;
        SC_TEST_EXPECT(not result and result.category() == HttpResultCategory and
                       result.errorValue() == static_cast<uint32_t>(HttpError::HeaderSizeLimitExceeded));
    };

    HttpTestClient client;
    String         endpoint = StringEncoding::Ascii;
    SC_TEST_EXPECT(StringBuilder::format(endpoint, "http://127.0.0.1:{}", serverPort));
    constexpr StringView request = "GET /oversized HTTP/1.1\r\n"
                                   "Host: 127.0.0.1\r\n"
                                   "X-Large: 01234567890123456789012345678901234567890123456789\r\n"
                                   "\r\n";

    client.callback = [this, &httpServer](HttpTestClient&) { SC_TEST_EXPECT(httpServer.stop()); };
    SC_TEST_EXPECT(client.sendRaw(eventLoop, endpoint.view(), request));

    AsyncLoopTimeout timeout;
    timeout.callback = [this](AsyncLoopTimeout::Result&)
    { SC_TEST_EXPECT("Test never finished. Event Loop is stuck. Timeout expired." && false); };
    SC_TEST_EXPECT(timeout.start(eventLoop, TimeMs{2000}));
    eventLoop.excludeFromActiveCount(timeout);

    SC_TEST_EXPECT(eventLoop.run());
    SC_TEST_EXPECT(not serverContext.sawRequest);
    SC_TEST_EXPECT(serverContext.sawError);
    SC_TEST_EXPECT(httpServer.close());
    SC_TEST_EXPECT(eventLoop.close());
}

void SC::HttpAsyncServerTest::responseBodyHelpers()
{
    {
        SC::AsyncBufferView  buffers[4] = {};
        SC::AsyncBuffersPool pool;
        pool.setBuffers(buffers);

        RecordedWritableStream writable;
        SC_TEST_EXPECT(writable.init(pool));

        ProbeHttpResponse response;
        char              headers[256] = {0};
        response.setup(headers, writable);

        SC_TEST_EXPECT(response.sendText(200, "hello"));
        while (writable.flushOne()) {}

        constexpr StringView expected = "HTTP/1.1 200 OK\r\n"
                                        "Content-Type: text/plain; charset=utf-8\r\n"
                                        "Content-Length: 5\r\n"
                                        "Connection: keep-alive\r\n"
                                        "\r\n"
                                        "hello";
        SC_TEST_EXPECT(StringSpan(writable.output.toSpanConst(), false, StringEncoding::Ascii) == expected);
    }

    {
        SC::AsyncBufferView  buffers[4] = {};
        SC::AsyncBuffersPool pool;
        pool.setBuffers(buffers);

        RecordedWritableStream writable;
        SC_TEST_EXPECT(writable.init(pool));

        ProbeHttpResponse response;
        char              headers[256] = {0};
        response.setup(headers, writable);

        SC_TEST_EXPECT(response.sendRedirect(302, "/new-place"));
        while (writable.flushOne()) {}

        constexpr StringView expected = "HTTP/1.1 302 Found\r\n"
                                        "Content-Length: 0\r\n"
                                        "Location: /new-place\r\n"
                                        "Connection: keep-alive\r\n"
                                        "\r\n";
        SC_TEST_EXPECT(StringSpan(writable.output.toSpanConst(), false, StringEncoding::Ascii) == expected);
    }

    {
        SC::AsyncBufferView  buffers[4] = {};
        SC::AsyncBuffersPool pool;
        pool.setBuffers(buffers);

        RecordedWritableStream writable;
        SC_TEST_EXPECT(writable.init(pool));

        ProbeHttpResponse response;
        char              headers[256] = {0};
        response.setup(headers, writable);
        SC_TEST_EXPECT(not response.sendRedirect(200, "/not-a-redirect"));

        ProbeHttpResponse emptyLocationResponse;
        emptyLocationResponse.setup(headers, writable);
        SC_TEST_EXPECT(not emptyLocationResponse.sendRedirect(302, ""));
    }

    {
        SC::AsyncBufferView  buffers[4] = {};
        SC::AsyncBuffersPool pool;
        pool.setBuffers(buffers);

        RecordedWritableStream writable;
        SC_TEST_EXPECT(writable.init(pool));

        ProbeHttpResponse response;
        char              headers[256] = {0};
        response.setup(headers, writable);

        SC_TEST_EXPECT(response.sendMethodNotAllowed("GET, POST"));
        while (writable.flushOne()) {}

        constexpr StringView expected = "HTTP/1.1 405 Method Not Allowed\r\n"
                                        "Content-Length: 0\r\n"
                                        "Allow: GET, POST\r\n"
                                        "Connection: keep-alive\r\n"
                                        "\r\n";
        SC_TEST_EXPECT(StringSpan(writable.output.toSpanConst(), false, StringEncoding::Ascii) == expected);
    }

    {
        SC::AsyncBufferView  buffers[4] = {};
        SC::AsyncBuffersPool pool;
        pool.setBuffers(buffers);

        RecordedWritableStream writable;
        SC_TEST_EXPECT(writable.init(pool));

        ProbeHttpResponse response;
        char              headers[256] = {0};
        response.setup(headers, writable);

        SC_TEST_EXPECT(response.sendJson(200, "{\"ok\":true}"));
        while (writable.flushOne()) {}

        constexpr StringView expected = "HTTP/1.1 200 OK\r\n"
                                        "Content-Type: application/json\r\n"
                                        "Content-Length: 11\r\n"
                                        "Connection: keep-alive\r\n"
                                        "\r\n"
                                        "{\"ok\":true}";
        SC_TEST_EXPECT(StringSpan(writable.output.toSpanConst(), false, StringEncoding::Ascii) == expected);
    }

    {
        SC::AsyncBufferView  buffers[4] = {};
        SC::AsyncBuffersPool pool;
        pool.setBuffers(buffers);

        RecordedWritableStream writable;
        SC_TEST_EXPECT(writable.init(pool));

        ProbeHttpResponse response;
        char              headers[256] = {0};
        response.setup(headers, writable);

        SC_TEST_EXPECT(response.startBody(201, 4, "application/json"));
        SC_TEST_EXPECT(response.addHeader("X-Test", "yes"));
        SC_TEST_EXPECT(response.sendHeaders());
        SC_TEST_EXPECT(response.getWritableStream().write("true"));
        SC_TEST_EXPECT(response.end());
        while (writable.flushOne()) {}

        constexpr StringView expected = "HTTP/1.1 201 Created\r\n"
                                        "Content-Type: application/json\r\n"
                                        "Content-Length: 4\r\n"
                                        "X-Test: yes\r\n"
                                        "Connection: keep-alive\r\n"
                                        "\r\n"
                                        "true";
        SC_TEST_EXPECT(StringSpan(writable.output.toSpanConst(), false, StringEncoding::Ascii) == expected);
    }

    {
        SC::AsyncBufferView  buffers[1] = {};
        SC::AsyncBuffersPool pool;
        pool.setBuffers(buffers);

        RecordedWritableStream writable;
        SC_TEST_EXPECT(writable.init(pool));

        ProbeHttpResponse response;
        char              headers[256] = {0};
        response.setup(headers, writable);

        SC_TEST_EXPECT(not response.sendBody(200, "body", "text/plain"));
    }
}

void SC::HttpAsyncServerTest::incomingBodyFramingErrors()
{
    ProbeHttpIncomingMessage incoming;
    incoming.setContentLength(3);
    SC_TEST_EXPECT(resultHasHttpError(incoming.consumeBodyBytes(4), HttpError::BodyExceedsContentLength));
    SC_TEST_EXPECT(incoming.getBodyBytesRemaining() == 3);
    SC_TEST_EXPECT(incoming.consumeBodyBytes(2));
    SC_TEST_EXPECT(incoming.getBodyBytesRemaining() == 1);
    SC_TEST_EXPECT(resultHasHttpError(incoming.consumeBodyBytes(2), HttpError::BodyExceedsContentLength));

    incoming.setChunked();
    SC_TEST_EXPECT(resultHasHttpError(incoming.processPrefix("G"), HttpError::ChunkSizeInvalid));
    incoming.setChunked();
    SC_TEST_EXPECT(resultHasHttpError(incoming.processPrefix("FFFFFFFFFFFFFFFFF"), HttpError::ChunkSizeOverflow));
    incoming.setChunked();
    SC_TEST_EXPECT(resultHasHttpError(incoming.processPrefix("1\rx"), HttpError::ChunkHeaderMalformed));
    incoming.setChunked();
    SC_TEST_EXPECT(resultHasHttpError(incoming.processPrefix("0\r\n\rx"), HttpError::ChunkTrailerTerminatorMalformed));
    incoming.setChunked();
    SC_TEST_EXPECT(resultHasHttpError(incoming.processPrefix("0\r\n\r\nx"), HttpError::PipelinedBodyUnsupported));
}

void SC::HttpAsyncServerTest::fixedBufferWriterErrors()
{
    char                      storage[8] = {};
    SC::HttpFixedBufferWriter writer;
    writer.reset(storage);

    SC_TEST_EXPECT(resultHasHttpError(writer.appendLiteral("123456789", HttpError::HeaderOutputTooSmall),
                                      HttpError::HeaderOutputTooSmall));
    SC_TEST_EXPECT(writer.writtenBytes() == 0);
    SC_TEST_EXPECT(writer.appendLiteral("12345678", HttpError::HeaderOutputTooSmall));
    SC_TEST_EXPECT(writer.writtenBytes() == sizeof(storage));
    SC_TEST_EXPECT(resultHasHttpError(writer.appendLiteral("x", HttpError::MultipartBodyOutputTooSmall),
                                      HttpError::MultipartBodyOutputTooSmall));
    SC_TEST_EXPECT(writer.writtenBytes() == sizeof(storage));

    writer.reset(storage);
    SC_TEST_EXPECT(resultHasHttpError(writer.appendContentLength(42, HttpError::HeaderOutputTooSmall),
                                      HttpError::HeaderOutputTooSmall));
}

void SC::HttpAsyncServerTest::responseDiagnosticMessages()
{
    SC::AsyncBufferView  buffers[2] = {};
    SC::AsyncBuffersPool pool;
    pool.setBuffers(buffers);

    RecordedWritableStream writable;
    SC_TEST_EXPECT(writable.init(pool));

    char headers[256] = {0};

    {
        ProbeHttpResponse response;
        response.setup(headers, writable);
        SC_TEST_EXPECT(resultHasHttpError(response.addHeader("X-Test", "before-start"), HttpError::HeaderStartMissing));
        SC_TEST_EXPECT(resultHasHttpError(response.end(), HttpError::HeadersNotSent));
    }

    {
        ProbeHttpResponse response;
        response.setup(headers, writable);
        SC_TEST_EXPECT(resultHasHttpError(response.startResponse(99, "Bad"), HttpError::ResponseStatusInvalid));
        SC_TEST_EXPECT(resultHasHttpError(response.startResponse(777), HttpError::ResponseStatusUnsupported));
        SC_TEST_EXPECT(resultHasHttpError(response.startResponse(200, ""), HttpError::ResponseReasonPhraseEmpty));
    }

    {
        ProbeHttpResponse response;
        response.setup(headers, writable);
        SC_TEST_EXPECT(response.startResponse(414));
        constexpr char status[] = "HTTP/1.1 414 URI Too Long\r\n";
        SC_TEST_EXPECT(StringSpan({headers, sizeof(status) - 1}, false, StringEncoding::Ascii) == status);
    }

    {
        ProbeHttpResponse response;
        response.setup(headers, writable);
        SC_TEST_EXPECT(
            resultHasHttpError(response.startResponse(200, "Bad\rReason"), HttpError::ResponseReasonPhraseInvalid));
    }

    {
        ProbeHttpResponse response;
        response.setup(headers, writable);
        SC_TEST_EXPECT(
            resultHasHttpError(response.sendRedirect(200, "/not-a-redirect"), HttpError::RedirectStatusInvalid));
    }

    {
        ProbeHttpResponse response;
        response.setup(headers, writable);
        SC_TEST_EXPECT(resultHasHttpError(response.sendRedirect(302, ""), HttpError::RedirectLocationEmpty));
    }

    {
        ProbeHttpResponse response;
        response.setup(headers, writable);
        SC_TEST_EXPECT(response.startResponse(200));
        SC_TEST_EXPECT(resultHasHttpError(response.startResponse(201), HttpError::MessageStartAlreadyWritten));
        response.disableKeepAlive();
        SC_TEST_EXPECT(
            resultHasHttpError(response.addHeader("Connection", "keep-alive"), HttpError::KeepAliveDisabled));
        SC_TEST_EXPECT(response.setChunkedTransferEncoding());
        SC_TEST_EXPECT(
            resultHasHttpError(response.addContentLength(3), HttpError::ContentLengthTransferEncodingConflict));
    }
}

void SC::HttpAsyncServerTest::parsedHeaderErrorsPreserveIdentity()
{
    char                            storage[128] = {};
    HttpParsedHeaders               headers;
    HttpIncomingMessage::BodyStream source;
    headers.reset(HttpParser::Type::Request, storage);

    const Span<const char> malformed      = StringSpan("X / HTTP/1.1\r\n\r\n").toCharSpan();
    const auto             onParserResult = [](const HttpParser&) -> Result { return Result(true); };
    const Result first = headers.writeHeaders(sizeof(storage), malformed, source, {}, false, false, onParserResult);
    SC_TEST_EXPECT(resultHasHttpError(first, HttpError::ParserMethodMalformed));

    const Result repeated = headers.writeHeaders(sizeof(storage), malformed, source, {}, false, false, onParserResult);
    SC_TEST_EXPECT(resultHasHttpError(repeated, HttpError::ParserMethodMalformed));

    headers.reset(HttpParser::Type::Request, storage);
    const Result valid = headers.writeHeaders(sizeof(storage), StringSpan("GET / HTTP/1.1\r\n\r\n").toCharSpan(),
                                              source, {}, false, false, onParserResult);
    SC_TEST_EXPECT(valid);
    SC_TEST_EXPECT(headers.headersEndReceived);
}

void SC::HttpAsyncServerTest::connectionPoolStorageErrors()
{
    HttpConnection                     connections[2];
    HttpConnectionsPool::Memory        memory;
    HttpConnectionsPool::Configuration conf;
    conf.readQueueSize     = 1;
    conf.writeQueueSize    = 1;
    conf.buffersQueueSize  = 1;
    conf.headerBytesLength = 1;
    conf.streamBytesLength = 1;

    Span<HttpConnection> one(connections, 1);
    conf.readQueueSize = 0;
    SC_TEST_EXPECT(resultHasHttpError(memory.assignTo(conf, one), HttpError::PoolReadQueueConfigurationInvalid));
    conf.readQueueSize    = 1;
    conf.buffersQueueSize = 0;
    SC_TEST_EXPECT(resultHasHttpError(memory.assignTo(conf, one), HttpError::PoolBufferQueueConfigurationInvalid));
    conf.buffersQueueSize = 1;

    AsyncReadableStream::Request readQueue[1];
    AsyncWritableStream::Request writeQueue[1];
    AsyncBufferView              buffers[1];
    char                         headerStorage[1];
    char                         streamStorage[1];

    SC_TEST_EXPECT(resultHasHttpError(memory.assignTo(conf, one), HttpError::PoolReadQueueStorageTooSmall));
    memory.allReadQueue = readQueue;
    SC_TEST_EXPECT(resultHasHttpError(memory.assignTo(conf, one), HttpError::PoolWriteQueueStorageTooSmall));
    memory.allWriteQueue = writeQueue;
    SC_TEST_EXPECT(resultHasHttpError(memory.assignTo(conf, one), HttpError::PoolBufferQueueStorageTooSmall));
    memory.allBuffers = buffers;
    SC_TEST_EXPECT(resultHasHttpError(memory.assignTo(conf, one), HttpError::PoolHeaderStorageTooSmall));
    memory.allHeaders = headerStorage;
    SC_TEST_EXPECT(resultHasHttpError(memory.assignTo(conf, one), HttpError::PoolStreamStorageTooSmall));
    memory.allStreams = streamStorage;

    HttpConnectionsPool::Configuration huge = conf;
    huge.readQueueSize                      = static_cast<size_t>(-1) / 2 + 1;
    huge.buffersQueueSize                   = huge.readQueueSize;
    SC_TEST_EXPECT(resultHasHttpError(memory.assignTo(huge, Span<HttpConnection>(connections, 2)),
                                      HttpError::PoolReadQueueStorageTooSmall));

    SC_TEST_EXPECT(memory.assignTo(conf, one));
    HttpConnectionsPool pool;
    SC_TEST_EXPECT(pool.init(one));
    HttpConnection::ID id;
    SC_TEST_EXPECT(pool.activateNew(id));
    SC_TEST_EXPECT(resultHasHttpError(pool.init(one), HttpError::PoolActiveConnectionsRemain));
    SC_TEST_EXPECT(resultHasHttpError(pool.close(), HttpError::PoolActiveConnectionsRemain));
    SC_TEST_EXPECT(pool.deactivate(id));
    SC_TEST_EXPECT(pool.close());

    HttpConnectionsPool emptyHeaderPool;
    SC_TEST_EXPECT(resultHasHttpError(emptyHeaderPool.init(Span<HttpConnection>(connections + 1, 1)),
                                      HttpError::PoolHeaderStorageEmpty));
}

void SC::HttpAsyncServerTest::serverLifecycleDiagnosticMessages()
{
    {
        HttpConnection  connection;
        HttpAsyncServer server;
        SC_TEST_EXPECT(
            resultHasHttpError(server.init(Span<HttpConnection>(&connection, 1)), HttpError::ServerReadQueueEmpty));
    }

    {
        HttpConnection               connection;
        AsyncReadableStream::Request readQueue[1];
        HttpAsyncServer              server;
        connection.readableSocketStream.setReadQueue(readQueue);
        SC_TEST_EXPECT(
            resultHasHttpError(server.init(Span<HttpConnection>(&connection, 1)), HttpError::ServerWriteQueueEmpty));
    }

    {
        HttpConnection               connection;
        AsyncReadableStream::Request readQueue[1];
        AsyncWritableStream::Request writeQueue[1];
        HttpAsyncServer              server;
        connection.readableSocketStream.setReadQueue(readQueue);
        connection.writableSocketStream.setWriteQueue(writeQueue);
        SC_TEST_EXPECT(
            resultHasHttpError(server.init(Span<HttpConnection>(&connection, 1)), HttpError::ServerBufferPoolEmpty));
    }

    AsyncEventLoop eventLoop;
    SC_TEST_EXPECT(eventLoop.create());

    HttpAsyncServer uninitializedServer;
    SC_TEST_EXPECT(resultHasHttpError(uninitializedServer.start(eventLoop, "127.0.0.1", report.mapPort(6169)),
                                      HttpError::ServerNotInitialized));
    SC_TEST_EXPECT(resultHasHttpError(uninitializedServer.startExternal(eventLoop), HttpError::ServerNotInitialized));
    SC_TEST_EXPECT(resultHasHttpError(uninitializedServer.stop(), HttpError::ServerNotStarted));
    SC_TEST_EXPECT(resultHasHttpError(uninitializedServer.close(), HttpError::ServerStopRequired));

    using HttpConnectionType = HttpAsyncConnection<2, 2, 8 * 1024, 8 * 1024>;

    HttpConnectionType connections[1];
    HttpAsyncServer    httpServer;
    const uint16_t     serverPort = report.mapPort(6170);
    SC_TEST_EXPECT(httpServer.init(Span<HttpConnectionType>(connections)));
    SC_TEST_EXPECT(httpServer.start(eventLoop, "127.0.0.1", serverPort));
    SC_TEST_EXPECT(resultHasHttpError(httpServer.start(eventLoop, "127.0.0.1", report.mapPort(6171)),
                                      HttpError::ServerAlreadyStarted));
    SC_TEST_EXPECT(resultHasHttpError(httpServer.startExternal(eventLoop), HttpError::ServerAlreadyStarted));
    SC_TEST_EXPECT(
        resultHasHttpError(httpServer.acceptExternalConnection(connections[0], connections[0].readableSocketStream,
                                                               connections[0].writableSocketStream),
                           HttpError::ServerExternalListenerRequired));
    SC_TEST_EXPECT(httpServer.stop());
    SC_TEST_EXPECT(httpServer.close());
    SC_TEST_EXPECT(eventLoop.close());
}

void SC::HttpAsyncServerTest::connectionBodyCopyHelper()
{
    AsyncEventLoop eventLoop;
    SC_TEST_EXPECT(eventLoop.create());

    using HttpConnectionType = HttpAsyncConnection<2, 2, 8 * 1024, 8 * 1024>;

    HttpConnectionType connections[1];
    HttpAsyncServer    httpServer;
    const uint16_t     serverPort = report.mapPort(6158);
    SC_TEST_EXPECT(httpServer.init(Span<HttpConnectionType>(connections)));
    SC_TEST_EXPECT(httpServer.start(eventLoop, "127.0.0.1", serverPort));

    httpServer.onRequest = [this](HttpConnection& connection)
    {
        char body[] = {'c', 'o', 'p', 'y'};
        SC_TEST_EXPECT(connection.sendJsonCopy(201, {{body, sizeof(body)}, false, StringEncoding::Ascii}));
        body[0] = 'x';
    };

    HttpTestClient client;
    client.callback = [this, &httpServer](HttpTestClient& result)
    {
        StringView response(result.getResponse());
        SC_TEST_EXPECT(response.containsString("201 Created"));
        SC_TEST_EXPECT(response.containsString("Content-Type: application/json"));
        SC_TEST_EXPECT(response.containsString("Content-Length: 4"));
        SC_TEST_EXPECT(response.containsString("\r\n\r\ncopy"));
        SC_TEST_EXPECT(not response.containsString("\r\n\r\nxopy"));
        SC_TEST_EXPECT(httpServer.stop());
    };

    String endpoint = StringEncoding::Ascii;
    SC_TEST_EXPECT(StringBuilder::format(endpoint, "http://127.0.0.1:{}/copy", serverPort));
    SC_TEST_EXPECT(client.get(eventLoop, endpoint.view()));

    AsyncLoopTimeout timeout;
    timeout.callback = [this](AsyncLoopTimeout::Result&)
    { SC_TEST_EXPECT("Test never finished. Event Loop is stuck. Timeout expired." && false); };
    SC_TEST_EXPECT(timeout.start(eventLoop, TimeMs{2000}));
    eventLoop.excludeFromActiveCount(timeout);

    SC_TEST_EXPECT(eventLoop.run());
    SC_TEST_EXPECT(httpServer.close());
    SC_TEST_EXPECT(eventLoop.close());
}

void SC::HttpAsyncServerTest::chunkedResponseWriting()
{
    struct RecordingWritableStream : AsyncWritableStream
    {
        AsyncWritableStream::Request queue[8];
        Buffer                       output;

        AsyncBufferView::ID                 pendingBufferID;
        Function<void(AsyncBufferView::ID)> pendingCallback;

        RecordingWritableStream() { setWriteQueue(queue); }

        Result append(Span<const char> data)
        {
            GrowableBuffer<Buffer> gb(output);
            HttpStringAppend&      sb = static_cast<HttpStringAppend&>(static_cast<IGrowableBuffer&>(gb));
            return Result(sb.append(data, 0));
        }

        bool flushOne()
        {
            if (not pendingBufferID.isValid())
            {
                return false;
            }

            Span<const char> data;
            SC_ASSERT_RELEASE(getBuffersPool().getReadableData(pendingBufferID, data));
            SC_ASSERT_RELEASE(append(data));

            AsyncBufferView::ID                 savedBufferID = pendingBufferID;
            Function<void(AsyncBufferView::ID)> savedCallback = move(pendingCallback);
            pendingBufferID                                   = {};
            pendingCallback                                   = {};
            getBuffersPool().unrefBuffer(savedBufferID);
            finishedWriting(savedBufferID, move(savedCallback), Result(true));
            return true;
        }

      private:
        virtual Result asyncWrite(AsyncBufferView::ID bufferID, Function<void(AsyncBufferView::ID)> cb) override
        {
            SC_ASSERT_RELEASE(not pendingBufferID.isValid());
            getBuffersPool().refBuffer(bufferID);
            pendingBufferID = bufferID;
            pendingCallback = move(cb);
            return Result(true);
        }
    };

    struct ProbeResponse : HttpResponse
    {
        void setup(Span<char> headers, AsyncWritableStream& stream)
        {
            setHeaderMemory(headers);
            setWritableStream(stream);
            reset();
        }
    };

    AsyncBufferView  buffers[8] = {};
    AsyncBuffersPool pool;
    pool.setBuffers(buffers);

    RecordingWritableStream writable;
    SC_TEST_EXPECT(writable.init(pool));

    ProbeResponse response;
    char          headers[256] = {0};
    response.setup(headers, writable);

    SC_TEST_EXPECT(response.startResponse(200));
    SC_TEST_EXPECT(response.setChunkedTransferEncoding());
    SC_TEST_EXPECT(response.sendHeaders());
    SC_TEST_EXPECT(response.getWritableStream().write("hello"));
    SC_TEST_EXPECT(response.getWritableStream().write(" world"));
    SC_TEST_EXPECT(response.end());

    while (writable.flushOne()) {}

    constexpr StringView expected = "HTTP/1.1 200 OK\r\n"
                                    "Transfer-Encoding: chunked\r\n"
                                    "Connection: keep-alive\r\n"
                                    "\r\n"
                                    "5\r\nhello\r\n"
                                    "6\r\n world\r\n"
                                    "0\r\n\r\n";
    SC_TEST_EXPECT(StringSpan(writable.output.toSpanConst(), false, StringEncoding::Ascii) == expected);
}

void SC::HttpAsyncServerTest::chunkedClientRequestWriting()
{
    struct RecordingWritableStream : AsyncWritableStream
    {
        AsyncWritableStream::Request queue[8];
        Buffer                       output;

        AsyncBufferView::ID                 pendingBufferID;
        Function<void(AsyncBufferView::ID)> pendingCallback;

        RecordingWritableStream() { setWriteQueue(queue); }

        Result append(Span<const char> data)
        {
            GrowableBuffer<Buffer> gb(output);
            HttpStringAppend&      sb = static_cast<HttpStringAppend&>(static_cast<IGrowableBuffer&>(gb));
            return Result(sb.append(data, 0));
        }

        bool flushOne()
        {
            if (not pendingBufferID.isValid())
            {
                return false;
            }

            Span<const char> data;
            SC_ASSERT_RELEASE(getBuffersPool().getReadableData(pendingBufferID, data));
            SC_ASSERT_RELEASE(append(data));

            AsyncBufferView::ID                 savedBufferID = pendingBufferID;
            Function<void(AsyncBufferView::ID)> savedCallback = move(pendingCallback);
            pendingBufferID                                   = {};
            pendingCallback                                   = {};
            getBuffersPool().unrefBuffer(savedBufferID);
            finishedWriting(savedBufferID, move(savedCallback), Result(true));
            return true;
        }

      private:
        virtual Result asyncWrite(AsyncBufferView::ID bufferID, Function<void(AsyncBufferView::ID)> cb) override
        {
            SC_ASSERT_RELEASE(not pendingBufferID.isValid());
            getBuffersPool().refBuffer(bufferID);
            pendingBufferID = bufferID;
            pendingCallback = move(cb);
            return Result(true);
        }
    };

    struct ProbeRequest : HttpAsyncClientRequest
    {
        void setup(Span<char> headers, AsyncWritableStream& stream)
        {
            setHeaderMemory(headers);
            setWritableStream(stream);
            reset();
        }
    };

    AsyncBufferView  buffers[8] = {};
    AsyncBuffersPool pool;
    pool.setBuffers(buffers);

    RecordingWritableStream writable;
    SC_TEST_EXPECT(writable.init(pool));

    ProbeRequest request;
    char         headers[256] = {0};
    request.setup(headers, writable);

    ChunkedBodyStream bodyStream;
    SC_TEST_EXPECT(bodyStream.init(pool, StringSpan("ChunkedBody").toCharSpan(), 3));

    HttpContentEncoding parsedEncoding = HttpContentEncoding::Identity;
    SC_TEST_EXPECT(
        resultHasHttpError(httpContentEncodingFromHeader("br", parsedEncoding), HttpError::ContentEncodingUnsupported));
    SyncZLibTransformStream compressor;
    SC_TEST_EXPECT(resultHasHttpError(request.setCompressedBody(bodyStream, compressor, HttpContentEncoding::Identity),
                                      HttpError::CompressedBodyEncodingInvalid));

    SC_TEST_EXPECT(request.startRequest(HttpParser::Method::HttpPUT, "/chunked"));
    SC_TEST_EXPECT(resultHasHttpError(request.startRequest(HttpParser::Method::HttpPOST, "/again"),
                                      HttpError::MessageStartAlreadyWritten));
    SC_TEST_EXPECT(request.addHeader("Host", "127.0.0.1"));
    SC_TEST_EXPECT(request.setBody(bodyStream));
    SC_TEST_EXPECT(request.sendHeaders());

    ProbeRequest        invalidRequest;
    HttpMultipartWriter missingBoundary;
    char                invalidHeaders[256] = {};
    invalidRequest.setup(invalidHeaders, writable);
    SC_TEST_EXPECT(invalidRequest.startRequest(HttpParser::Method::HttpPOST, "/multipart"));
    invalidRequest.setMultipart(missingBoundary);
    SC_TEST_EXPECT(resultHasHttpError(invalidRequest.sendHeaders(), HttpError::MultipartWriterBoundaryMissing));

    AsyncPipeline pipeline;
    pipeline.source   = &bodyStream;
    pipeline.sinks[0] = &request.getWritableStream();
    SC_TEST_EXPECT(pipeline.pipe());
    SC_TEST_EXPECT(pipeline.start());
    while (writable.flushOne()) {}

    SC_TEST_EXPECT(request.end());
    while (writable.flushOne()) {}

    constexpr StringView expected = "PUT /chunked HTTP/1.1\r\n"
                                    "Host: 127.0.0.1\r\n"
                                    "Transfer-Encoding: chunked\r\n"
                                    "User-Agent: SC\r\n"
                                    "Connection: keep-alive\r\n"
                                    "\r\n"
                                    "3\r\nChu\r\n"
                                    "3\r\nnke\r\n"
                                    "3\r\ndBo\r\n"
                                    "2\r\ndy\r\n"
                                    "0\r\n\r\n";
    SC_TEST_EXPECT(StringSpan(writable.output.toSpanConst(), false, StringEncoding::Ascii) == expected);
}

namespace SC
{
void runHttpAsyncServerTest(SC::TestReport& report) { HttpAsyncServerTest test(report); }
} // namespace SC
