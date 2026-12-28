// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#include "Libraries/Http/HttpAsyncClient.h"
#include "HttpStreamTestHelpers.h"
#include "Libraries/AsyncStreams/Internal/ZLibAPI.h"
#include "Libraries/AsyncStreams/ZLibTransformStreams.h"
#include "Libraries/Common/Assert.h"
#include "Libraries/FileSystem/FileSystem.h"
#include "Libraries/Http/HttpAsyncFileServer.h"
#include "Libraries/Http/HttpAsyncServer.h"
#include "Libraries/Memory/Buffer.h"
#include "Libraries/Memory/String.h"
#include "Libraries/Strings/StringBuilder.h"
#include "Libraries/Strings/StringView.h"
#include "Libraries/Testing/Testing.h"

namespace SC
{
struct HttpAsyncClientTest;
}

namespace
{
using ServerConnection = SC::HttpAsyncConnection<3, 3, 8 * 1024, 8 * 1024>;
using ClientConnection = SC::HttpAsyncClientConnection<4, 6, 8 * 1024, 8 * 1024>;
using size_t           = SC::size_t;

static constexpr SC::ResultCategory HttpAsyncClientFixtureCategory = SC::ResultCategory(0x80000000u);
enum class HttpAsyncClientFixtureError : SC::uint32_t
{
    UnexpectedUrl = 1,
    PreflightRejected,
    UnexpectedTransportSetup,
    ExternalConnectorRejected,
    TlsBackendUnavailable,
    TerminalTransportFailure,
};

static constexpr SC::Result fixtureError(HttpAsyncClientFixtureError error)
{
    return SC::Result::Error(HttpAsyncClientFixtureCategory, error);
}

using HttpTestHelpers::ChunkedBodyStream;
using HttpTestHelpers::ResponseCollector;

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

static bool compressionTestsAvailable(SC::TestReport& report)
{
    (void)(report);
    SC::ZLibAPI zlib;
    if (not zlib.load())
    {
        return false;
    }
    zlib.unload();
    return true;
}

static SC::Result decompressForTest(SC::ZLibStream::Algorithm algorithm, SC::Span<const char> input,
                                    SC::Span<char>& decoded)
{
    SC::ZLibStream stream;
    SC_TRY(stream.init(algorithm));

    static char    outputStorage[512];
    SC::Span<char> remaining = outputStorage;
    SC_TRY(stream.process(input, remaining));
    SC_TRY(SC::Result(input.empty()));

    bool streamEnded = false;
    SC_TRY(stream.finalize(remaining, streamEnded));
    SC_TRY(SC::Result(streamEnded));
    decoded = {outputStorage, sizeof(outputStorage) - remaining.sizeInBytes()};
    return SC::Result(true);
}

static bool resultHasHttpError(SC::Result result, SC::HttpError expected)
{
    return not result and result.category() == SC::HttpResultCategory and
           result.errorValue() == static_cast<SC::uint32_t>(expected);
}
} // namespace

struct SC::HttpAsyncClientTest : public SC::TestCase
{
    HttpAsyncClientTest(SC::TestReport& report) : TestCase(report, "HttpAsyncClientTest")
    {
        if (test_section("transport hook ownership"))
        {
            AsyncEventLoop loop;
            SC_TEST_EXPECT(loop.create());
            ClientConnection storage;
            HttpAsyncClient  client;
            SC_TEST_EXPECT(client.init(storage));
            char firstOwner       = 0;
            char replacementOwner = 0;
            SC_TEST_EXPECT(
                client.claimTransport(nullptr).isError(HttpResultCategory, HttpError::TransportOwnerRequired));
            SC_TEST_EXPECT(client.claimTransport(&firstOwner));
            SC_TEST_EXPECT(
                client.claimTransport(&firstOwner).isError(HttpResultCategory, HttpError::TransportAlreadyClaimed));
            SC_TEST_EXPECT(not client.claimTransport(&replacementOwner));
            SC_TEST_EXPECT(client.setTransportPreflight({}, &firstOwner));
            SC_TEST_EXPECT(client.clearTransportSetup(&firstOwner));
            SC_TEST_EXPECT(not client.claimTransport(&replacementOwner));
            unsigned calls           = 0;
            Result   callbackRelease = Result(true);
            struct Context
            {
                HttpAsyncClient& client;
                const void*      owner;
                unsigned&        calls;
                Result&          release;
            } context{client, &firstOwner, calls, callbackRelease};
            SC_TEST_EXPECT(
                client.setTransportPreflight({[&context](const HttpURLParser&) -> Result
                                              {
                                                  context.calls++;
                                                  context.release = context.client.releaseTransport(context.owner);
                                                  return fixtureError(HttpAsyncClientFixtureError::PreflightRejected);
                                              }},
                                             &firstOwner));
            SC_TEST_EXPECT(client.setTransportPreflight({[](const HttpURLParser&) { return Result(true); }})
                               .isError(HttpResultCategory, HttpError::TransportOwnerMismatch));
            SC_TEST_EXPECT(not client.setTransportSetup({}, &replacementOwner));
            SC_TEST_EXPECT(not client.setExternalConnector({}, &replacementOwner));
            SC_TEST_EXPECT(not client.setTransportShutdown({}, &replacementOwner));
            SC_TEST_EXPECT(not client.setTransportClose({}, &replacementOwner));
            SC_TEST_EXPECT(not client.clearTransportSetup());
            SC_TEST_EXPECT(not client.releaseTransport(&replacementOwner));
            SC_TEST_EXPECT(client.get(loop, "http://not-resolvable.invalid/") ==
                           fixtureError(HttpAsyncClientFixtureError::PreflightRejected));
            SC_TEST_EXPECT(calls == 1);
            SC_TEST_EXPECT(callbackRelease.isError(HttpResultCategory, HttpError::TransportMutationRequiresQuiescence));
            SC_TEST_EXPECT(client.releaseTransport(&firstOwner));
            SC_TEST_EXPECT(client.close());
            SC_TEST_EXPECT(client.claimTransport(&replacementOwner));
            SC_TEST_EXPECT(not client.releaseTransport(&firstOwner));
            SC_TEST_EXPECT(client.setTransportSetup({}, &replacementOwner));
            SC_TEST_EXPECT(client.releaseTransport(&replacementOwner));
            SC_TEST_EXPECT(client.setTransportClose({[] {}}));
            SC_TEST_EXPECT(client.claimTransport(&firstOwner)
                               .isError(HttpResultCategory, HttpError::TransportHooksAlreadyConfigured));
            SC_TEST_EXPECT(client.clearTransportSetup());
            SC_TEST_EXPECT(loop.close());
        }
        if (test_section("retired external connector callbacks"))
        {
            AsyncEventLoop loop;
            SC_TEST_EXPECT(loop.create());
            ClientConnection       storage;
            HttpAsyncClient        client;
            unsigned               errors = 0;
            unsigned               closes = 0;
            Function<void(Result)> ready;
            Function<void(Result)> failed;
            SC_TEST_EXPECT(client.init(storage));
            SC_TEST_EXPECT(client.setExternalConnector({[&ready, &failed](HttpAsyncClientExternalConnection& setup)
                                                        {
                                                            ready  = setup.complete;
                                                            failed = setup.fail;
                                                            return Result(true);
                                                        }}));
            SC_TEST_EXPECT(client.setTransportClose({[&closes] { closes++; }}));
            client.onError = [&errors](Result) { errors++; };
            SC_TEST_EXPECT(client.get(loop, "http://example.test/first"));
            auto oldReady   = ready;
            auto oldFailure = failed;
            SC_TEST_EXPECT(client.close());
            SC_TEST_EXPECT(client.get(loop, "http://example.test/second"));
            oldReady(fixtureError(HttpAsyncClientFixtureError::TerminalTransportFailure));
            oldFailure(fixtureError(HttpAsyncClientFixtureError::TerminalTransportFailure));
            SC_TEST_EXPECT(errors == 0);
            SC_TEST_EXPECT(closes == 1);
            ready(fixtureError(HttpAsyncClientFixtureError::TerminalTransportFailure));
            SC_TEST_EXPECT(errors == 1);
            SC_TEST_EXPECT(client.close());
            SC_TEST_EXPECT(closes == 2);
            SC_TEST_EXPECT(loop.close());
        }
        if (test_section("cancel pending connection"))
        {
            AsyncEventLoop loop;
            SC_TEST_EXPECT(loop.create());
            ClientConnection storage;
            HttpAsyncClient  client;
            unsigned         errors = 0;
            SC_TEST_EXPECT(client.init(storage));
            SC_TEST_EXPECT(client.claimTransport(&storage));
            client.onError = [&errors](Result) { errors++; };
            String url     = StringEncoding::Ascii;
            SC_TEST_EXPECT(StringBuilder::format(url, "http://127.0.0.1:{}/", report.mapPort(26145)));
            SC_TEST_EXPECT(client.get(loop, url.view()));
            SC_TEST_EXPECT(
                client.get(loop, url.view()).isError(HttpResultCategory, HttpError::ClientRequestInProgress));
            SC_TEST_EXPECT(client.close());
            SC_TEST_EXPECT(client.close());
            SC_TEST_EXPECT(loop.run());
            SC_TEST_EXPECT(errors == 0);
            SC_TEST_EXPECT(client.releaseTransport(&storage));
            SC_TEST_EXPECT(loop.close());
        }
        if (test_section("collector completion lifetime"))
        {
            collectorCompletionLifetime();
        }
        if (test_section("basic GET"))
        {
            basicGet();
        }
        if (test_section("PUT with span body"))
        {
            putSpanBody();
        }
        if (test_section("request options"))
        {
            requestOptions();
        }
        if (test_section("client preflight errors"))
        {
            clientPreflightErrors();
        }
        if (test_section("client body pool mismatch"))
        {
            clientBodyPoolMismatch();
        }
        if (test_section("request option body helpers"))
        {
            requestOptionBodyHelpers();
        }
        if (test_section("multipart writer validation"))
        {
            multipartWriterValidation();
        }
        if (test_section("PUT with streamed body"))
        {
            putStreamBody();
        }
        if (test_section("PUT with chunked streamed body"))
        {
            putChunkedStreamBody();
        }
        if (test_section("PUT with writable body"))
        {
            putWritableBody();
        }
        if (test_section("keep-alive reuse and origin reconnect"))
        {
            keepAliveAndReconnect();
        }
        if (test_section("transport setup hook defers request"))
        {
            transportSetupHookDefersRequest();
        }
        if (test_section("transport preflight rejects before DNS"))
        {
            transportPreflightRejectsBeforeDNS();
        }
        if (test_section("external connector owns connection establishment"))
        {
            externalConnectorOwnsConnectionEstablishment();
        }
        if (test_section("external connector synchronous failure is reusable"))
        {
            externalConnectorSynchronousFailureIsReusable();
        }
        if (test_section("HTTPS transport setup hook dispatch"))
        {
            httpsTransportSetupHookDispatch();
        }
        if (test_section("HTTPS transport setup reports TLS backend errors"))
        {
            httpsTransportSetupReportsTlsBackendError();
        }
        if (test_section("HTTPS transport failure after setup"))
        {
            httpsTransportFailureAfterSetup();
        }
        if (test_section("HTTPS requires transport adapter"))
        {
            httpsRequiresTransportAdapter();
        }
        if (test_section("zero-length response"))
        {
            zeroLengthResponse();
        }
        if (test_section("chunked response"))
        {
            chunkedResponse();
        }
        if (test_section("chunked response rejects trailers"))
        {
            chunkedResponseRejectsTrailers();
        }
        if (test_section("close-delimited response"))
        {
            closeDelimitedResponse();
        }
        if (test_section("gzip response decompression") and compressionTestsAvailable(report))
        {
            gzipResponseDecompression();
        }
        if (test_section("deflate response decompression") and compressionTestsAvailable(report))
        {
            deflateResponseDecompression();
        }
        if (test_section("gzip request compression") and compressionTestsAvailable(report))
        {
            gzipRequestCompression();
        }
        if (test_section("multipart upload"))
        {
            multipartUpload();
        }
        if (test_section("HEAD response"))
        {
            headResponse();
        }
        if (test_section("common method wrappers"))
        {
            commonMethodWrappers();
        }
    }

    void collectorCompletionLifetime();
    void basicGet();
    void headResponse();
    void commonMethodWrappers();
    void putSpanBody();
    void requestOptions();
    void clientPreflightErrors();
    void clientBodyPoolMismatch();
    void requestOptionBodyHelpers();
    void multipartWriterValidation();
    void putStreamBody();
    void putChunkedStreamBody();
    void putWritableBody();
    void keepAliveAndReconnect();
    void transportSetupHookDefersRequest();
    void transportPreflightRejectsBeforeDNS();
    void externalConnectorOwnsConnectionEstablishment();
    void externalConnectorSynchronousFailureIsReusable();
    void httpsTransportSetupHookDispatch();
    void httpsTransportSetupReportsTlsBackendError();
    void httpsTransportFailureAfterSetup();
    void httpsRequiresTransportAdapter();
    void zeroLengthResponse();
    void chunkedResponse();
    void chunkedResponseRejectsTrailers();
    void closeDelimitedResponse();
    void gzipResponseDecompression();
    void deflateResponseDecompression();
    void gzipRequestCompression();
    void multipartUpload();
};

void SC::HttpAsyncClientTest::collectorCompletionLifetime()
{
    ChunkedBodyStream stream;
    struct Response : HttpAsyncClientResponse
    {
        Response(AsyncReadableStream& source) { attachReadableStream(source); }
    } response(stream);

    ResponseCollector collector;
    struct Observer
    {
        ResponseCollector*       collector;
        HttpAsyncClientResponse* received                = nullptr;
        int                      completions             = 0;
        bool                     invocationActive        = false;
        bool                     destroyedWhileExecuting = false;
    } observer = {&collector};

    struct Completion
    {
        Observer* observer;
        bool      executing = false;

        Completion(Observer& state) : observer(&state) {}
        Completion(const Completion& other) : observer(other.observer) {}
        ~Completion()
        {
            if (executing and observer->invocationActive)
                observer->destroyedWhileExecuting = true;
        }

        void operator()(HttpAsyncClientResponse& received)
        {
            // Keep only automatic state after detach, even when testing the broken implementation.
            Observer* state         = observer;
            executing               = true;
            state->invocationActive = true;
            state->collector->detach();
            state->received = &received;
            state->completions++;
            state->invocationActive = false;
        }
    };

    for (int cycle = 1; cycle <= 2; ++cycle)
    {
        collector.attach(response, Completion(observer));
        SC_TEST_EXPECT(collector.append(StringSpan("body").toCharSpan()));
        stream.eventEnd.emit();
        SC_TEST_EXPECT(not observer.destroyedWhileExecuting);
        SC_TEST_EXPECT(observer.received == &response);
        SC_TEST_EXPECT(observer.completions == cycle);
        SC_TEST_EXPECT(collector.readable == nullptr and collector.response == nullptr);
        SC_TEST_EXPECT(not collector.onEnd.isValid());
        SC_TEST_EXPECT(collector.view() == "body");
        stream.eventEnd.emit();
        SC_TEST_EXPECT(observer.completions == cycle);
    }
}

void SC::HttpAsyncClientTest::requestOptionBodyHelpers()
{
    HttpAsyncClient::RequestOptions options;
    SC_TEST_EXPECT(options.bodyMode == HttpAsyncClient::RequestOptions::BodyMode::None);

    HttpAsyncClient::Header headers[] = {{"X-Test", "yes"}, {"X-Mode", "options"}};
    SC_TEST_EXPECT(&options.setRequest(HttpParser::Method::HttpPOST, "http://example.com/post", true) == &options);
    SC_TEST_EXPECT(options.method == HttpParser::Method::HttpPOST);
    SC_TEST_EXPECT(options.url == "http://example.com/post");
    SC_TEST_EXPECT(options.keepAlive);
    SC_TEST_EXPECT(&options.setHeaders(headers) == &options);
    SC_TEST_EXPECT(options.headers.sizeInElements() == 2);
    SC_TEST_EXPECT(options.headers[0].name == "X-Test");
    SC_TEST_EXPECT(options.headers[1].value == "options");
    SC_TEST_EXPECT(&options.setKeepAlive(false) == &options);
    SC_TEST_EXPECT(not options.keepAlive);
    SC_TEST_EXPECT(&options.setKeepAlive() == &options);
    SC_TEST_EXPECT(options.keepAlive);

    HttpAsyncClient::RequestOptions* returned = &options.setBody(StringSpan("abc"));
    SC_TEST_EXPECT(returned == &options);
    SC_TEST_EXPECT(options.bodyMode == HttpAsyncClient::RequestOptions::BodyMode::Span);
    SC_TEST_EXPECT(options.body.sizeInBytes() == 3);
    SC_TEST_EXPECT(options.bodyLength == 3);
    SC_TEST_EXPECT(options.bodyStream == nullptr);
    SC_TEST_EXPECT(options.multipartWriter == nullptr);

    ChunkedBodyStream bodyStream;
    SC_TEST_EXPECT(&options.setBody(bodyStream, 42) == &options);
    SC_TEST_EXPECT(options.bodyMode == HttpAsyncClient::RequestOptions::BodyMode::Stream);
    SC_TEST_EXPECT(options.body.empty());
    SC_TEST_EXPECT(options.bodyLength == 42);
    SC_TEST_EXPECT(options.bodyStream == &bodyStream);
    SC_TEST_EXPECT(options.multipartWriter == nullptr);

    HttpMultipartWriter writer;
    SC_TEST_EXPECT(&options.setMultipart(writer) == &options);
    SC_TEST_EXPECT(options.bodyMode == HttpAsyncClient::RequestOptions::BodyMode::Multipart);
    SC_TEST_EXPECT(options.body.empty());
    SC_TEST_EXPECT(options.bodyLength == 0);
    SC_TEST_EXPECT(options.bodyStream == nullptr);
    SC_TEST_EXPECT(options.multipartWriter == &writer);

    SC_TEST_EXPECT(&options.clearBody() == &options);
    SC_TEST_EXPECT(options.bodyMode == HttpAsyncClient::RequestOptions::BodyMode::None);
    SC_TEST_EXPECT(options.body.empty());
    SC_TEST_EXPECT(options.bodyLength == 0);
    SC_TEST_EXPECT(options.bodyStream == nullptr);
    SC_TEST_EXPECT(options.multipartWriter == nullptr);
}

void SC::HttpAsyncClientTest::multipartWriterValidation()
{
    HttpMultipartWriter writer;

    SC_TEST_EXPECT(resultHasHttpError(writer.addField("field", "value"), HttpError::MultipartWriterBoundaryMissing));
    SC_TEST_EXPECT(resultHasHttpError(writer.addFile("field", "ok.txt", StringSpan("body").toCharSpan()),
                                      HttpError::MultipartWriterBoundaryMissing));
    SC_TEST_EXPECT(resultHasHttpError(writer.setBoundary(""), HttpError::MultipartWriterBoundaryEmpty));
    SC_TEST_EXPECT(resultHasHttpError(writer.setBoundary("bad boundary"), HttpError::MultipartWriterBoundaryUnsafe));
    SC_TEST_EXPECT(resultHasHttpError(writer.setBoundary(StringSpan({"\r\n", 2}, false, StringEncoding::Ascii)),
                                      HttpError::MultipartWriterBoundaryUnsafe));
    SC_TEST_EXPECT(resultHasHttpError(
        writer.setBoundary("01234567890123456789012345678901234567890123456789012345678901234567890"),
        HttpError::MultipartBoundaryTooLong));

    SC_TEST_EXPECT(writer.setBoundary("----SCMultipartBoundary"));
    SC_TEST_EXPECT(resultHasHttpError(writer.addField("", "value"), HttpError::MultipartWriterFieldNameEmpty));
    SC_TEST_EXPECT(
        resultHasHttpError(writer.addField("bad\"name", "value"), HttpError::MultipartWriterFieldNameUnsafe));
    SC_TEST_EXPECT(resultHasHttpError(writer.addFile("", "ok.txt", StringSpan("body").toCharSpan()),
                                      HttpError::MultipartWriterFieldNameEmpty));
    SC_TEST_EXPECT(resultHasHttpError(writer.addFile("bad\"name", "ok.txt", StringSpan("body").toCharSpan()),
                                      HttpError::MultipartWriterFieldNameUnsafe));
    SC_TEST_EXPECT(resultHasHttpError(writer.addFile("file", "bad\"name.txt", StringSpan("body").toCharSpan()),
                                      HttpError::MultipartWriterFileNameUnsafe));
    SC_TEST_EXPECT(resultHasHttpError(writer.addFile("file", "bad\\name.txt", StringSpan("body").toCharSpan()),
                                      HttpError::MultipartWriterFileNameUnsafe));
    SC_TEST_EXPECT(
        resultHasHttpError(writer.addFile("file", "ok.txt", StringSpan("body").toCharSpan(), "text/plain\r\nX-Bad: 1"),
                           HttpError::MultipartWriterContentTypeUnsafe));
    SC_TEST_EXPECT(writer.getNumParts() == 0);

    SC_TEST_EXPECT(writer.addField("field", "value"));
    SC_TEST_EXPECT(writer.addFile("file", "safe-name.txt", StringSpan("body").toCharSpan(), "text/plain"));
    SC_TEST_EXPECT(writer.getNumParts() == 2);

    for (size_t idx = writer.getNumParts(); idx < HttpMultipartWriter::MaxParts; ++idx)
    {
        SC_TEST_EXPECT(writer.addField("field", "value"));
    }
    SC_TEST_EXPECT(resultHasHttpError(writer.addField("field", "value"), HttpError::MultipartWriterPartLimitExceeded));
    SC_TEST_EXPECT(resultHasHttpError(writer.addFile("file", "safe-name.txt", StringSpan("body").toCharSpan()),
                                      HttpError::MultipartWriterPartLimitExceeded));
}

void SC::HttpAsyncClientTest::basicGet()
{
    AsyncEventLoop loop;
    SC_TEST_EXPECT(loop.create());

    ServerConnection connections[2];
    HttpAsyncServer  httpServer;
    const uint16_t   port = report.mapPort(26100);
    SC_TEST_EXPECT(httpServer.init(Span<ServerConnection>(connections)));
    SC_TEST_EXPECT(httpServer.start(loop, "127.0.0.1", port));

    httpServer.onRequest = [this](HttpConnection& connection)
    {
        SC_TEST_EXPECT(connection.response.startResponse(200));
        SC_TEST_EXPECT(connection.response.addHeader("Content-Length", "5"));
        SC_TEST_EXPECT(connection.response.sendHeaders());
        SC_TEST_EXPECT(connection.response.getWritableStream().write("hello"));
        SC_TEST_EXPECT(connection.response.end());
    };

    ClientConnection  clientStorage;
    HttpAsyncClient   client;
    ResponseCollector collector;

    TimeoutGuard timeout;
    String       url = StringEncoding::Ascii;
    struct Context
    {
        ResponseCollector& collector;
        HttpAsyncServer&   httpServer;
    } ctx = {collector, httpServer};

    SC_TEST_EXPECT(client.init(clientStorage));
    SC_TEST_EXPECT(StringBuilder::format(url, "http://127.0.0.1:{}/hello", port));

    //! [HttpAsyncClientBasicSnippet]
    client.onResponse = [this, &ctx](HttpAsyncClientResponse& response)
    {
        ctx.collector.attach(response,
                             [this, &ctx](HttpAsyncClientResponse& completedResponse)
                             {
                                 ctx.collector.detach();
                                 SC_TEST_EXPECT(completedResponse.getParser().statusCode == 200);
                                 SC_TEST_EXPECT(StringView(ctx.collector.view()) == "hello");
                                 SC_TEST_EXPECT(ctx.httpServer.stop());
                             });
    };
    client.onError = [this](Result result) { SC_TEST_EXPECT(result); };

    SC_TEST_EXPECT(client.get(loop, url.view()));
    //! [HttpAsyncClientBasicSnippet]

    SC_TEST_EXPECT(
        client.clearTransportSetup().isError(HttpResultCategory, HttpError::TransportMutationRequiresQuiescence));

    SC_TEST_EXPECT(timeout.start(loop, TimeMs{2000}));
    SC_TEST_EXPECT(loop.run());
    SC_TEST_EXPECT(httpServer.close());
    SC_TEST_EXPECT(loop.close());
}

void SC::HttpAsyncClientTest::httpsRequiresTransportAdapter()
{
    AsyncEventLoop loop;
    SC_TEST_EXPECT(loop.create());

    const uint16_t tcpPort       = report.mapPort(8051);
    StringSpan     serverAddress = "127.0.0.1";

    SocketIPAddress nativeAddress;
    SC_TEST_EXPECT(nativeAddress.fromAddressPort(serverAddress, tcpPort));

    SocketDescriptor serverSocket;
    SocketServer     server(serverSocket);
    SC_TEST_EXPECT(serverSocket.create(nativeAddress.getAddressFamily()));
    SC_TEST_EXPECT(server.bind(nativeAddress));
    SC_TEST_EXPECT(server.listen(1));

    ClientConnection clientStorage;
    HttpAsyncClient  client;

    Result error(false);
    SC_TEST_EXPECT(client.init(clientStorage));
    client.onError = [&error](Result result) { error = result; };

    String url = StringEncoding::Ascii;
    SC_TEST_EXPECT(StringBuilder::format(url, "https://127.0.0.1:{}/", tcpPort));

    SC_TEST_EXPECT(client.get(loop, url.view()));
    SC_TEST_EXPECT(loop.run());
    SC_TEST_EXPECT(resultHasHttpError(error, HttpError::ClientHttpsTransportMissing));
    SC_TEST_EXPECT(client.close());
    SC_TEST_EXPECT(server.close());
    SC_TEST_EXPECT(loop.close());
}

void SC::HttpAsyncClientTest::headResponse()
{
    AsyncEventLoop loop;
    SC_TEST_EXPECT(loop.create());

    ServerConnection connections[2];
    HttpAsyncServer  httpServer;
    const uint16_t   port = report.mapPort(26110);
    SC_TEST_EXPECT(httpServer.init(Span<ServerConnection>(connections)));
    SC_TEST_EXPECT(httpServer.start(loop, "127.0.0.1", port));

    httpServer.onRequest = [this](HttpConnection& connection)
    {
        SC_TEST_EXPECT(connection.request.getParser().method == HttpParser::Method::HttpHEAD);
        SC_TEST_EXPECT(connection.response.startResponse(200));
        SC_TEST_EXPECT(connection.response.addHeader("Content-Length", "5"));
        SC_TEST_EXPECT(connection.response.sendHeaders());
        SC_TEST_EXPECT(connection.response.end());
    };

    ClientConnection  clientStorage;
    HttpAsyncClient   client;
    ResponseCollector collector;

    TimeoutGuard timeout;
    String       url = StringEncoding::Ascii;
    struct Context
    {
        ResponseCollector& collector;
        HttpAsyncServer&   httpServer;
    } ctx = {collector, httpServer};

    SC_TEST_EXPECT(client.init(clientStorage));
    SC_TEST_EXPECT(StringBuilder::format(url, "http://127.0.0.1:{}/hello", port));

    client.onResponse = [this, &ctx](HttpAsyncClientResponse& response)
    {
        ctx.collector.attach(response,
                             [this, &ctx](HttpAsyncClientResponse& completedResponse)
                             {
                                 ctx.collector.detach();
                                 SC_TEST_EXPECT(completedResponse.getParser().statusCode == 200);
                                 SC_TEST_EXPECT(ctx.collector.view().isEmpty());
                                 SC_TEST_EXPECT(ctx.httpServer.stop());
                             });
    };
    client.onError = [this](Result result) { SC_TEST_EXPECT(result); };

    SC_TEST_EXPECT(client.head(loop, url.view()));

    SC_TEST_EXPECT(timeout.start(loop, TimeMs{2000}));
    SC_TEST_EXPECT(loop.run());
    SC_TEST_EXPECT(client.close());
    SC_TEST_EXPECT(httpServer.close());
    SC_TEST_EXPECT(loop.close());
}

void SC::HttpAsyncClientTest::commonMethodWrappers()
{
    AsyncEventLoop loop;
    SC_TEST_EXPECT(loop.create());

    ServerConnection connections[2];
    HttpAsyncServer  httpServer;
    const uint16_t   port = report.mapPort(26111);
    SC_TEST_EXPECT(httpServer.init(Span<ServerConnection>(connections)));
    SC_TEST_EXPECT(httpServer.start(loop, "127.0.0.1", port));

    struct ServerContext
    {
        HttpAsyncClientTest* test       = nullptr;
        HttpConnection*      connection = nullptr;

        Buffer patchBody;

        int patchRequests   = 0;
        int optionsRequests = 0;
        int deleteRequests  = 0;

        Result append(Span<const char> data)
        {
            GrowableBuffer<Buffer> gb(patchBody);
            HttpStringAppend&      sb = static_cast<HttpStringAppend&>(static_cast<IGrowableBuffer&>(gb));
            return Result(sb.append(data, 0));
        }

        Result sendEmptyResponse(int statusCode)
        {
            SC_TRY(connection->response.startResponse(statusCode));
            SC_TRY(connection->response.addHeader("Content-Length", "0"));
            SC_TRY(connection->response.sendHeaders());
            return connection->response.end();
        }

        void onPatchData(AsyncBufferView::ID bufferID)
        {
            Span<const char> data;
            SC_ASSERT_RELEASE(connection != nullptr);
            SC_ASSERT_RELEASE(connection->request.getReadableStream().getBuffersPool().getReadableData(bufferID, data));
            SC_ASSERT_RELEASE(append(data));
            SC_ASSERT_RELEASE(connection->request.consumeBodyBytes(data.sizeInBytes()));
        }

        void onPatchEnd()
        {
            test->recordExpectation("patch body",
                                    StringView(patchBody.toSpanConst(), false, StringEncoding::Ascii) == "patch");
            test->recordExpectation("patch response", sendEmptyResponse(200));
        }

        explicit ServerContext(HttpAsyncClientTest* testCase) : test(testCase) {}
    } serverContext(this);

    httpServer.onRequest = [this, &serverContext](HttpConnection& connection)
    {
        serverContext.connection = &connection;
        if (connection.request.getParser().method == HttpParser::Method::HttpPATCH)
        {
            serverContext.patchRequests++;
            SC_TEST_EXPECT(connection.request.getRequestTarget() == "/patch");
            const bool addedData =
                connection.request.getReadableStream()
                    .eventData.addListener<ServerContext, &ServerContext::onPatchData>(serverContext);
            const bool addedEnd =
                connection.request.getReadableStream().eventEnd.addListener<ServerContext, &ServerContext::onPatchEnd>(
                    serverContext);
            SC_TEST_EXPECT(addedData);
            SC_TEST_EXPECT(addedEnd);
            return;
        }
        if (connection.request.getParser().method == HttpParser::Method::HttpOPTIONS)
        {
            serverContext.optionsRequests++;
            SC_TEST_EXPECT(connection.request.getRequestTarget() == "/options");
            SC_TEST_EXPECT(serverContext.sendEmptyResponse(204));
            return;
        }
        if (connection.request.getParser().method == HttpParser::Method::HttpDELETE)
        {
            serverContext.deleteRequests++;
            SC_TEST_EXPECT(connection.request.getRequestTarget() == "/delete");
            SC_TEST_EXPECT(serverContext.sendEmptyResponse(204));
            return;
        }
        SC_TEST_EXPECT(false);
    };

    ClientConnection  clientStorage;
    HttpAsyncClient   client;
    ResponseCollector collector;
    TimeoutGuard      timeout;
    AsyncLoopTimeout  deferredStep;

    String patchURL   = StringEncoding::Ascii;
    String optionsURL = StringEncoding::Ascii;
    String deleteURL  = StringEncoding::Ascii;

    int completions = 0;
    struct ClientContext
    {
        enum class DeferredAction : uint8_t
        {
            None,
            Options,
            Delete,
            StopServer,
        };

        HttpAsyncClientTest* test = nullptr;

        HttpAsyncClient&   client;
        ResponseCollector& collector;
        HttpAsyncServer&   httpServer;

        AsyncEventLoop&   loop;
        AsyncLoopTimeout& deferredStep;

        String& patchURL;
        String& optionsURL;
        String& deleteURL;

        int& completions;

        DeferredAction deferredAction = DeferredAction::None;

        Result scheduleDeferred(DeferredAction action)
        {
            deferredAction = action;
            deferredStep.callback.bind<ClientContext, &ClientContext::onDeferred>(*this);
            return deferredStep.start(loop, TimeMs{0});
        }

        void onDeferred(AsyncLoopTimeout::Result&)
        {
            switch (deferredAction)
            {
            case DeferredAction::Options:
                test->recordExpectation("options", client.options(loop, optionsURL.view(), true));
                break;
            case DeferredAction::Delete:
                test->recordExpectation("deleteRequest", client.deleteRequest(loop, deleteURL.view(), true));
                break;
            case DeferredAction::StopServer: test->recordExpectation("stop server", httpServer.stop()); break;
            case DeferredAction::None: break;
            }
            deferredAction = DeferredAction::None;
        }
    } clientContext = {this,         client,   collector,  httpServer, loop,
                       deferredStep, patchURL, optionsURL, deleteURL,  completions};

    SC_TEST_EXPECT(client.init(clientStorage));
    SC_TEST_EXPECT(StringBuilder::format(patchURL, "http://127.0.0.1:{}/patch", port));
    SC_TEST_EXPECT(StringBuilder::format(optionsURL, "http://127.0.0.1:{}/options", port));
    SC_TEST_EXPECT(StringBuilder::format(deleteURL, "http://127.0.0.1:{}/delete", port));

    client.onResponse = [this, &clientContext](HttpAsyncClientResponse& response)
    {
        clientContext.collector.attach(
            response,
            [this, &clientContext](HttpAsyncClientResponse& completedResponse)
            {
                clientContext.collector.detach();
                clientContext.completions++;
                SC_TEST_EXPECT(clientContext.collector.view().isEmpty());
                if (clientContext.completions == 1)
                {
                    SC_TEST_EXPECT(completedResponse.getParser().statusCode == 200);
                    SC_TEST_EXPECT(clientContext.scheduleDeferred(ClientContext::DeferredAction::Options));
                }
                else if (clientContext.completions == 2)
                {
                    SC_TEST_EXPECT(completedResponse.getParser().statusCode == 204);
                    SC_TEST_EXPECT(clientContext.scheduleDeferred(ClientContext::DeferredAction::Delete));
                }
                else
                {
                    SC_TEST_EXPECT(completedResponse.getParser().statusCode == 204);
                    SC_TEST_EXPECT(clientContext.scheduleDeferred(ClientContext::DeferredAction::StopServer));
                }
            });
    };
    client.onError = [this](Result result) { SC_TEST_EXPECT(result); };

    SC_TEST_EXPECT(timeout.start(loop, TimeMs{2000}));
    SC_TEST_EXPECT(client.patch(loop, patchURL.view(), StringSpan("patch"), true));
    SC_TEST_EXPECT(loop.run());
    SC_TEST_EXPECT(serverContext.patchRequests == 1);
    SC_TEST_EXPECT(serverContext.optionsRequests == 1);
    SC_TEST_EXPECT(serverContext.deleteRequests == 1);
    SC_TEST_EXPECT(client.close());
    SC_TEST_EXPECT(httpServer.close());
    SC_TEST_EXPECT(loop.close());
}

void SC::HttpAsyncClientTest::putSpanBody()
{
    StringView     webServerFolder = report.applicationRootDirectory.view();
    AsyncEventLoop loop;
    SC_TEST_EXPECT(loop.create());

    HttpAsyncFileServer::StreamQueue<2> streams[1];

    ServerConnection    connections[1];
    HttpAsyncServer     httpServer;
    HttpAsyncFileServer fileServer;

    const uint16_t port = report.mapPort(26101);

    ThreadPool threadPool;
    if (loop.needsThreadPoolForFileOperations())
    {
        SC_TEST_EXPECT(threadPool.create(2));
    }
    SC_TEST_EXPECT(httpServer.init(Span<ServerConnection>(connections)));
    SC_TEST_EXPECT(httpServer.start(loop, "127.0.0.1", port));
    SC_TEST_EXPECT(fileServer.init(threadPool, loop, webServerFolder));
    struct ServerContext
    {
        HttpAsyncFileServer&                 fileServer;
        HttpAsyncFileServer::StreamQueue<2>* streams;
    } serverCtx          = {fileServer, streams};
    httpServer.onRequest = [this, &serverCtx](HttpConnection& connection)
    {
        SC_TEST_EXPECT(
            serverCtx.fileServer.handleRequest(serverCtx.streams[connection.getConnectionID().getIndex()], connection));
    };

    ClientConnection  clientStorage;
    HttpAsyncClient   client;
    ResponseCollector collector;
    TimeoutGuard      timeout;
    FileSystem        fs;

    String url = StringEncoding::Ascii;
    struct Context
    {
        ResponseCollector& collector;
        HttpAsyncServer&   httpServer;
        FileSystem&        fs;
    } ctx = {collector, httpServer, fs};

    SC_TEST_EXPECT(fs.init(webServerFolder));
    SC_TEST_EXPECT(client.init(clientStorage));
    SC_TEST_EXPECT(StringBuilder::format(url, "http://127.0.0.1:{}/client-put-span.txt", port));

    client.onResponse = [this, &ctx](HttpAsyncClientResponse& response)
    {
        ctx.collector.attach(response,
                             [this, &ctx](HttpAsyncClientResponse& completedResponse)
                             {
                                 ctx.collector.detach();
                                 SC_TEST_EXPECT(completedResponse.getParser().statusCode == 201);
                                 String content;
                                 SC_TEST_EXPECT(ctx.fs.read("client-put-span.txt", content));
                                 SC_TEST_EXPECT(content == "InlineBody");
                                 SC_TEST_EXPECT(ctx.fs.removeFile("client-put-span.txt"));
                                 SC_TEST_EXPECT(ctx.httpServer.stop());
                             });
    };
    client.onError = [this](Result result) { SC_TEST_EXPECT(result); };

    SC_TEST_EXPECT(timeout.start(loop, TimeMs{2000}));
    SC_TEST_EXPECT(client.put(loop, url.view(), StringSpan("InlineBody")));
    SC_TEST_EXPECT(loop.run());
    SC_TEST_EXPECT(fileServer.close());
    SC_TEST_EXPECT(httpServer.close());
    SC_TEST_EXPECT(loop.close());
}

void SC::HttpAsyncClientTest::clientPreflightErrors()
{
    AsyncEventLoop loop;
    SC_TEST_EXPECT(loop.create());

    HttpAsyncClient  client;
    ClientConnection storage;
    SC_TEST_EXPECT(resultHasHttpError(client.get(loop, "http://example.com/"), HttpError::ClientNotInitialized));
    SC_TEST_EXPECT(client.init(storage));
    SC_TEST_EXPECT(resultHasHttpError(client.get(loop, "ftp://example.com/"), HttpError::UnsupportedProtocol));
    SC_TEST_EXPECT(
        resultHasHttpError(client.get(loop, "http://user:pass@example.com/"), HttpError::ClientUserInfoUnsupported));
    SC_TEST_EXPECT(client.close());
    SC_TEST_EXPECT(loop.close());
}

void SC::HttpAsyncClientTest::clientBodyPoolMismatch()
{
    AsyncEventLoop loop;
    SC_TEST_EXPECT(loop.create());

    ServerConnection serverStorage[1];
    HttpAsyncServer  server;
    const uint16_t   port = report.mapPort(26131);
    SC_TEST_EXPECT(server.init(Span<ServerConnection>(serverStorage)));
    SC_TEST_EXPECT(server.start(loop, "127.0.0.1", port));

    ClientConnection  clientStorage;
    ClientConnection  otherStorage;
    HttpAsyncClient   client;
    ChunkedBodyStream bodyStream;
    TimeoutGuard      timeout;
    SC_TEST_EXPECT(client.init(clientStorage));
    SC_TEST_EXPECT(bodyStream.init(otherStorage.buffersPool, StringSpan("x").toCharSpan(), 1));

    Result error(true);
    struct ErrorContext
    {
        HttpAsyncClientTest* test;
        Result*              error;
        HttpAsyncServer*     server;
    } errorContext = {this, &error, &server};
    client.onError = [&errorContext](Result result)
    {
        *errorContext.error = result;
        errorContext.test->recordExpectation("stop after pool mismatch", errorContext.server->stop());
    };

    String url = StringEncoding::Ascii;
    SC_TEST_EXPECT(StringBuilder::format(url, "http://127.0.0.1:{}/pool-mismatch", port));
    HttpAsyncClient::RequestOptions options;
    options.setRequest(HttpParser::Method::HttpPOST, url.view()).setBody(bodyStream, 1);
    SC_TEST_EXPECT(timeout.start(loop, TimeMs{2000}));
    SC_TEST_EXPECT(client.sendRequest(loop, options));
    SC_TEST_EXPECT(loop.run());
    SC_TEST_EXPECT(resultHasHttpError(error, HttpError::ClientBodyStreamPoolMismatch));
    SC_TEST_EXPECT(client.close());
    SC_TEST_EXPECT(server.close());
    SC_TEST_EXPECT(loop.close());
}

void SC::HttpAsyncClientTest::requestOptions()
{
    StringView     webServerFolder = report.applicationRootDirectory.view();
    AsyncEventLoop loop;
    SC_TEST_EXPECT(loop.create());

    HttpAsyncFileServer::StreamQueue<2> streams[1];

    ServerConnection    connections[1];
    HttpAsyncServer     httpServer;
    HttpAsyncFileServer fileServer;

    const uint16_t port = report.mapPort(26118);

    ThreadPool threadPool;
    if (loop.needsThreadPoolForFileOperations())
    {
        SC_TEST_EXPECT(threadPool.create(2));
    }
    SC_TEST_EXPECT(httpServer.init(Span<ServerConnection>(connections)));
    SC_TEST_EXPECT(httpServer.start(loop, "127.0.0.1", port));
    SC_TEST_EXPECT(fileServer.init(threadPool, loop, webServerFolder));
    struct ServerContext
    {
        HttpAsyncFileServer&                 fileServer;
        HttpAsyncFileServer::StreamQueue<2>* streams;
    } serverCtx          = {fileServer, streams};
    httpServer.onRequest = [this, &serverCtx](HttpConnection& connection)
    {
        StringSpan header;
        SC_TEST_EXPECT(connection.request.getHeader("X-Upload-Mode", header));
        SC_TEST_EXPECT(header == "request-options");
        SC_TEST_EXPECT(
            serverCtx.fileServer.handleRequest(serverCtx.streams[connection.getConnectionID().getIndex()], connection));
    };

    ClientConnection  clientStorage;
    HttpAsyncClient   client;
    ResponseCollector collector;
    TimeoutGuard      timeout;
    FileSystem        fs;

    String url = StringEncoding::Ascii;
    struct Context
    {
        ResponseCollector& collector;
        HttpAsyncServer&   httpServer;
        FileSystem&        fs;
    } ctx = {collector, httpServer, fs};

    SC_TEST_EXPECT(fs.init(webServerFolder));
    SC_TEST_EXPECT(client.init(clientStorage));
    SC_TEST_EXPECT(StringBuilder::format(url, "http://127.0.0.1:{}/client-request-options.txt", port));

    client.onResponse = [this, &ctx](HttpAsyncClientResponse& response)
    {
        ctx.collector.attach(response,
                             [this, &ctx](HttpAsyncClientResponse& completedResponse)
                             {
                                 ctx.collector.detach();
                                 SC_TEST_EXPECT(completedResponse.getParser().statusCode == 201);
                                 String content;
                                 SC_TEST_EXPECT(ctx.fs.read("client-request-options.txt", content));
                                 SC_TEST_EXPECT(content == "OptionsBody");
                                 SC_TEST_EXPECT(ctx.fs.removeFile("client-request-options.txt"));
                                 SC_TEST_EXPECT(ctx.httpServer.stop());
                             });
    };
    client.onError = [this](Result result) { SC_TEST_EXPECT(result); };

    HttpAsyncClient::RequestOptions invalidOptions;
    invalidOptions.method     = HttpParser::Method::HttpPUT;
    invalidOptions.url        = url.view();
    invalidOptions.bodyMode   = HttpAsyncClient::RequestOptions::BodyMode::Stream;
    invalidOptions.bodyLength = 11;
    SC_TEST_EXPECT(resultHasHttpError(client.sendRequest(loop, invalidOptions), HttpError::ClientBodyStreamMissing));
    invalidOptions.bodyMode = HttpAsyncClient::RequestOptions::BodyMode::Multipart;
    SC_TEST_EXPECT(resultHasHttpError(client.sendRequest(loop, invalidOptions), HttpError::MultipartWriterMissing));

    HttpAsyncClient::Header headers[] = {{"X-Upload-Mode", "request-options"}};

    HttpAsyncClient::RequestOptions options;
    options.setRequest(HttpParser::Method::HttpPUT, url.view()).setHeaders(headers);
    options.setBody("OptionsBody");

    SC_TEST_EXPECT(timeout.start(loop, TimeMs{2000}));
    SC_TEST_EXPECT(client.sendRequest(loop, options));
    SC_TEST_EXPECT(loop.run());
    SC_TEST_EXPECT(fileServer.close());
    SC_TEST_EXPECT(httpServer.close());
    SC_TEST_EXPECT(loop.close());
}

void SC::HttpAsyncClientTest::putStreamBody()
{
    StringView     webServerFolder = report.applicationRootDirectory.view();
    AsyncEventLoop loop;
    SC_TEST_EXPECT(loop.create());

    HttpAsyncFileServer::StreamQueue<2> streams[1];

    ServerConnection    connections[1];
    HttpAsyncServer     httpServer;
    HttpAsyncFileServer fileServer;

    const uint16_t port = report.mapPort(26102);

    ThreadPool threadPool;
    if (loop.needsThreadPoolForFileOperations())
    {
        SC_TEST_EXPECT(threadPool.create(2));
    }
    SC_TEST_EXPECT(httpServer.init(Span<ServerConnection>(connections)));
    SC_TEST_EXPECT(httpServer.start(loop, "127.0.0.1", port));
    SC_TEST_EXPECT(fileServer.init(threadPool, loop, webServerFolder));
    struct ServerContext
    {
        HttpAsyncFileServer&                 fileServer;
        HttpAsyncFileServer::StreamQueue<2>* streams;
    } serverCtx          = {fileServer, streams};
    httpServer.onRequest = [this, &serverCtx](HttpConnection& connection)
    {
        SC_TEST_EXPECT(
            serverCtx.fileServer.handleRequest(serverCtx.streams[connection.getConnectionID().getIndex()], connection));
    };

    ClientConnection  clientStorage;
    HttpAsyncClient   client;
    ResponseCollector collector;
    ChunkedBodyStream bodyStream;
    TimeoutGuard      timeout;

    FileSystem fs;
    struct Context
    {
        ResponseCollector& collector;
        HttpAsyncServer&   httpServer;
        FileSystem&        fs;
    } ctx = {collector, httpServer, fs};

    SC_TEST_EXPECT(fs.init(webServerFolder));
    SC_TEST_EXPECT(client.init(clientStorage));
    String url = StringEncoding::Ascii;
    SC_TEST_EXPECT(StringBuilder::format(url, "http://127.0.0.1:{}/client-put-stream.txt", port));
    SC_TEST_EXPECT(bodyStream.init(clientStorage.buffersPool, StringSpan("ChunkedBody").toCharSpan(), 3));

    //! [HttpAsyncClientStreamSnippet]
    client.onPrepareRequest = [this, &bodyStream](HttpAsyncClientRequest& request)
    {
        request.setBody(bodyStream, 11);
        SC_TEST_EXPECT(request.sendHeaders());
    };

    client.onResponse = [this, &ctx](HttpAsyncClientResponse& response)
    {
        ctx.collector.attach(response,
                             [this, &ctx](HttpAsyncClientResponse& completedResponse)
                             {
                                 ctx.collector.detach();
                                 SC_TEST_EXPECT(completedResponse.getParser().statusCode == 201);
                                 String content;
                                 SC_TEST_EXPECT(ctx.fs.read("client-put-stream.txt", content));
                                 SC_TEST_EXPECT(content == "ChunkedBody");
                                 SC_TEST_EXPECT(ctx.fs.removeFile("client-put-stream.txt"));
                                 SC_TEST_EXPECT(ctx.httpServer.stop());
                             });
    };
    client.onError = [this](Result result) { SC_TEST_EXPECT(result); };

    SC_TEST_EXPECT(client.start(loop, HttpParser::Method::HttpPUT, url.view()));
    //! [HttpAsyncClientStreamSnippet]

    SC_TEST_EXPECT(timeout.start(loop, TimeMs{2000}));
    SC_TEST_EXPECT(loop.run());
    SC_TEST_EXPECT(fileServer.close());
    SC_TEST_EXPECT(httpServer.close());
    SC_TEST_EXPECT(loop.close());
}

void SC::HttpAsyncClientTest::putChunkedStreamBody()
{
    AsyncEventLoop loop;
    SC_TEST_EXPECT(loop.create());

    ServerConnection connections[1];
    HttpAsyncServer  httpServer;
    const uint16_t   port = report.mapPort(26111);
    SC_TEST_EXPECT(httpServer.init(Span<ServerConnection>(connections)));
    SC_TEST_EXPECT(httpServer.start(loop, "127.0.0.1", port));

    struct ServerContext
    {
        HttpConnection* connection = nullptr;

        Buffer body;
        bool   responseSent = false;

        Result append(Span<const char> data)
        {
            GrowableBuffer<Buffer> gb(body);
            HttpStringAppend&      sb = static_cast<HttpStringAppend&>(static_cast<IGrowableBuffer&>(gb));
            return Result(sb.append(data, 0));
        }

        void onData(AsyncBufferView::ID bufferID)
        {
            SC_ASSERT_RELEASE(connection != nullptr);
            AsyncReadableStream& readable = connection->request.getReadableStream();
            Span<const char>     data;
            SC_ASSERT_RELEASE(readable.getBuffersPool().getReadableData(bufferID, data));
            SC_ASSERT_RELEASE(append(data));
            SC_ASSERT_RELEASE(connection->request.consumeBodyBytes(data.sizeInBytes()));
        }

        void onEnd()
        {
            SC_ASSERT_RELEASE(connection != nullptr);
            SC_ASSERT_RELEASE(connection->request.getBodyFramingKind() == HttpBodyFramingKind::Chunked);
            SC_ASSERT_RELEASE(StringView(StringSpan(body.toSpanConst(), false, StringEncoding::Ascii)) ==
                              "ChunkedBody");
            responseSent = true;
            SC_ASSERT_RELEASE(connection->response.startResponse(200));
            SC_ASSERT_RELEASE(connection->response.addHeader("Content-Length", "6"));
            SC_ASSERT_RELEASE(connection->response.sendHeaders());
            SC_ASSERT_RELEASE(connection->response.getWritableStream().write("stored"));
            SC_ASSERT_RELEASE(connection->response.end());
        }

        [[nodiscard]] StringSpan view() const { return {body.toSpanConst(), false, StringEncoding::Ascii}; }
    } serverCtx;

    httpServer.onRequest = [this, &serverCtx](HttpConnection& connection)
    {
        serverCtx.connection = &connection;
        const bool addedData =
            connection.request.getReadableStream().eventData.addListener<ServerContext, &ServerContext::onData>(
                serverCtx);
        SC_TEST_EXPECT(addedData);
        const bool addedEnd =
            connection.request.getReadableStream().eventEnd.addListener<ServerContext, &ServerContext::onEnd>(
                serverCtx);
        SC_TEST_EXPECT(addedEnd);
    };

    ClientConnection  clientStorage;
    HttpAsyncClient   client;
    ResponseCollector collector;
    ChunkedBodyStream bodyStream;
    TimeoutGuard      timeout;

    struct Context
    {
        ResponseCollector& collector;
        HttpAsyncServer&   httpServer;
        ServerContext&     serverCtx;
    } ctx = {collector, httpServer, serverCtx};

    SC_TEST_EXPECT(client.init(clientStorage));
    String url = StringEncoding::Ascii;
    SC_TEST_EXPECT(StringBuilder::format(url, "http://127.0.0.1:{}/chunked-upload", port));
    SC_TEST_EXPECT(bodyStream.init(clientStorage.buffersPool, StringSpan("ChunkedBody").toCharSpan(), 3));

    client.onPrepareRequest = [this, &bodyStream](HttpAsyncClientRequest& request)
    {
        SC_TEST_EXPECT(request.setBody(bodyStream));
        SC_TEST_EXPECT(request.sendHeaders());
    };
    client.onResponse = [this, &ctx](HttpAsyncClientResponse& response)
    {
        ctx.collector.attach(response,
                             [this, &ctx](HttpAsyncClientResponse& completedResponse)
                             {
                                 ctx.collector.detach();
                                 SC_TEST_EXPECT(completedResponse.getParser().statusCode == 200);
                                 SC_TEST_EXPECT(StringView(ctx.collector.view()) == "stored");
                                 SC_TEST_EXPECT(StringView(ctx.serverCtx.view()) == "ChunkedBody");
                                 SC_TEST_EXPECT(ctx.httpServer.stop());
                             });
    };
    client.onError = [this](Result result) { SC_TEST_EXPECT(result); };

    SC_TEST_EXPECT(timeout.start(loop, TimeMs{2000}));
    SC_TEST_EXPECT(client.start(loop, HttpParser::Method::HttpPUT, url.view()));
    SC_TEST_EXPECT(loop.run());
    SC_TEST_EXPECT(httpServer.close());
    SC_TEST_EXPECT(loop.close());
}

void SC::HttpAsyncClientTest::putWritableBody()
{
    AsyncEventLoop loop;
    SC_TEST_EXPECT(loop.create());

    ServerConnection connections[1];
    HttpAsyncServer  httpServer;
    const uint16_t   port = report.mapPort(26108);
    SC_TEST_EXPECT(httpServer.init(Span<ServerConnection>(connections)));
    SC_TEST_EXPECT(httpServer.start(loop, "127.0.0.1", port));

    struct ServerContext
    {
        HttpConnection* connection = nullptr;

        Buffer body;
        bool   responseSent = false;

        Result append(Span<const char> data)
        {
            GrowableBuffer<Buffer> gb(body);
            HttpStringAppend&      sb = static_cast<HttpStringAppend&>(static_cast<IGrowableBuffer&>(gb));
            return Result(sb.append(data, 0));
        }

        void onData(AsyncBufferView::ID bufferID)
        {
            SC_ASSERT_RELEASE(connection != nullptr);
            AsyncReadableStream& readable = connection->request.getReadableStream();
            Span<const char>     data;
            SC_ASSERT_RELEASE(readable.getBuffersPool().getReadableData(bufferID, data));
            SC_ASSERT_RELEASE(data.sizeInBytes() <= connection->request.getBodyBytesRemaining());
            SC_ASSERT_RELEASE(append(data));
            SC_ASSERT_RELEASE(connection->request.consumeBodyBytes(data.sizeInBytes()));
            if (connection->request.getBodyBytesRemaining() == 0 and not responseSent)
            {
                responseSent       = true;
                const bool removed = readable.eventData.removeListener<ServerContext, &ServerContext::onData>(*this);
                SC_ASSERT_RELEASE(removed);
                SC_ASSERT_RELEASE(connection->response.startResponse(200));
                SC_ASSERT_RELEASE(connection->response.addHeader("Content-Length", "6"));
                SC_ASSERT_RELEASE(connection->response.sendHeaders());
                SC_ASSERT_RELEASE(connection->response.getWritableStream().write("stored"));
                SC_ASSERT_RELEASE(connection->response.end());
            }
        }

        [[nodiscard]] StringSpan view() const { return {body.toSpanConst(), false, StringEncoding::Ascii}; }
    } serverCtx;

    httpServer.onRequest = [this, &serverCtx](HttpConnection& connection)
    {
        serverCtx.connection = &connection;
        SC_TEST_EXPECT(connection.request.getBodyBytesRemaining() == 11);
        const bool added =
            connection.request.getReadableStream().eventData.addListener<ServerContext, &ServerContext::onData>(
                serverCtx);
        SC_TEST_EXPECT(added);
    };

    ClientConnection  clientStorage;
    HttpAsyncClient   client;
    ResponseCollector collector;
    TimeoutGuard      timeout;

    String url = StringEncoding::Ascii;
    struct Context
    {
        ResponseCollector& collector;
        HttpAsyncServer&   httpServer;
        ServerContext&     serverCtx;
    } ctx = {collector, httpServer, serverCtx};

    SC_TEST_EXPECT(client.init(clientStorage));
    SC_TEST_EXPECT(StringBuilder::format(url, "http://127.0.0.1:{}/writable", port));

    client.onPrepareRequest = [this](HttpAsyncClientRequest& request)
    {
        SC_TEST_EXPECT(request.setExpectedBodyLength(11));
        SC_TEST_EXPECT(request.sendHeaders());
        SC_TEST_EXPECT(request.getWritableStream().write("ChunkedBody"));
        SC_TEST_EXPECT(request.end());
    };
    client.onResponse = [this, &ctx](HttpAsyncClientResponse& response)
    {
        ctx.collector.attach(response,
                             [this, &ctx](HttpAsyncClientResponse& completedResponse)
                             {
                                 ctx.collector.detach();
                                 SC_TEST_EXPECT(completedResponse.getParser().statusCode == 200);
                                 SC_TEST_EXPECT(StringView(ctx.collector.view()) == "stored");
                                 SC_TEST_EXPECT(StringView(ctx.serverCtx.view()) == "ChunkedBody");
                                 SC_TEST_EXPECT(ctx.httpServer.stop());
                             });
    };
    client.onError = [this](Result result) { SC_TEST_EXPECT(result); };

    SC_TEST_EXPECT(timeout.start(loop, TimeMs{2000}));
    SC_TEST_EXPECT(client.start(loop, HttpParser::Method::HttpPUT, url.view()));
    SC_TEST_EXPECT(loop.run());
    SC_TEST_EXPECT(httpServer.close());
    SC_TEST_EXPECT(loop.close());
}

void SC::HttpAsyncClientTest::keepAliveAndReconnect()
{
    AsyncEventLoop loop;
    SC_TEST_EXPECT(loop.create());

    ServerConnection server1Connections[2];
    ServerConnection server2Connections[2];
    HttpAsyncServer  server1;
    HttpAsyncServer  server2;
    const uint16_t   port1 = report.mapPort(26103);
    const uint16_t   port2 = report.mapPort(26104);
    SC_TEST_EXPECT(server1.init(Span<ServerConnection>(server1Connections)));
    SC_TEST_EXPECT(server2.init(Span<ServerConnection>(server2Connections)));
    SC_TEST_EXPECT(server1.start(loop, "127.0.0.1", port1));
    SC_TEST_EXPECT(server2.start(loop, "127.0.0.1", port2));

    int server1Requests = 0;
    int server2Requests = 0;

    struct TransportShutdown
    {
        AsyncEventLoop&        loop;
        int&                   secondOriginRequests;
        AsyncLoopTimeout       step;
        Function<void(Result)> complete;

        uint32_t calls                       = 0;
        bool     completed                   = false;
        bool     reconnectedBeforeCompletion = false;

        Result start(Function<void(Result)> callback)
        {
            calls++;
            complete = move(callback);
            step.callback.bind<TransportShutdown, &TransportShutdown::onStep>(*this);
            return step.start(loop, TimeMs{0});
        }

        void onStep(AsyncLoopTimeout::Result&)
        {
            reconnectedBeforeCompletion     = secondOriginRequests != 0;
            completed                       = true;
            Function<void(Result)> callback = move(complete);
            callback(Result(true));
        }
    } transportShutdown{loop, server2Requests, {}, {}};

    server1.onRequest = [this, &server1Requests](HttpConnection& connection)
    {
        server1Requests++;
        SC_TEST_EXPECT(connection.response.startResponse(200));
        SC_TEST_EXPECT(connection.response.addHeader("Content-Length", "5"));
        SC_TEST_EXPECT(connection.response.sendHeaders());
        SC_TEST_EXPECT(connection.response.getWritableStream().write("first"));
        SC_TEST_EXPECT(connection.response.end());
    };
    server2.onRequest = [this, &server2Requests](HttpConnection& connection)
    {
        server2Requests++;
        SC_TEST_EXPECT(connection.response.startResponse(200));
        SC_TEST_EXPECT(connection.response.addHeader("Content-Length", "6"));
        SC_TEST_EXPECT(connection.response.sendHeaders());
        SC_TEST_EXPECT(connection.response.getWritableStream().write("second"));
        SC_TEST_EXPECT(connection.response.end());
    };

    ClientConnection  clientStorage;
    HttpAsyncClient   client;
    ResponseCollector collector;
    TimeoutGuard      timeout;
    AsyncLoopTimeout  deferredStep;

    String url1 = StringEncoding::Ascii;
    String url2 = StringEncoding::Ascii;

    int completions = 0;
    struct Context
    {
        enum class DeferredAction : uint8_t
        {
            None,
            RepeatFirstRequest,
            SecondOriginRequest,
            StopServers,
        };

        ResponseCollector& collector;

        HttpAsyncClient& client;
        HttpAsyncServer& server1;
        HttpAsyncServer& server2;

        String& url1;
        String& url2;

        int& completions;
        int& server1Requests;
        int& server2Requests;

        AsyncEventLoop&   loop;
        AsyncLoopTimeout& deferredStep;

        DeferredAction deferredAction = DeferredAction::None;

        Result scheduleDeferred(DeferredAction action)
        {
            deferredAction = action;
            deferredStep.callback.bind<Context, &Context::onDeferred>(*this);
            SC_TRY(deferredStep.start(loop, TimeMs{0}));
            return Result(true);
        }

        void onDeferred(AsyncLoopTimeout::Result&)
        {
            switch (deferredAction)
            {
            case DeferredAction::RepeatFirstRequest:
                SC_ASSERT_RELEASE(client.clearTransportSetup().isError(HttpResultCategory,
                                                                       HttpError::TransportMutationRequiresQuiescence));
                SC_ASSERT_RELEASE(client.get(loop, url1.view(), true));
                break;
            case DeferredAction::SecondOriginRequest: SC_ASSERT_RELEASE(client.get(loop, url2.view(), true)); break;
            case DeferredAction::StopServers:
                SC_ASSERT_RELEASE(server1.stop());
                SC_ASSERT_RELEASE(server2.stop());
                break;
            case DeferredAction::None: break;
            }
            deferredAction = DeferredAction::None;
        }
    } ctx = {collector,   client,          server1,         server2, url1,        url2,
             completions, server1Requests, server2Requests, loop,    deferredStep};

    SC_TEST_EXPECT(client.init(clientStorage));
    Function<Result(Function<void(Result)>)> shutdown = {[&transportShutdown](Function<void(Result)> complete) -> Result
                                                         { return transportShutdown.start(move(complete)); }};
    SC_TEST_EXPECT(client.setTransportShutdown(move(shutdown)));
    SC_TEST_EXPECT(StringBuilder::format(url1, "http://127.0.0.1:{}/first", port1));
    SC_TEST_EXPECT(StringBuilder::format(url2, "http://127.0.0.1:{}/second", port2));

    client.onResponse = [this, &ctx](HttpAsyncClientResponse& response)
    {
        ctx.collector.attach(response,
                             [this, &ctx](HttpAsyncClientResponse& completedResponse)
                             {
                                 ctx.collector.detach();
                                 ctx.completions++;
                                 if (ctx.completions == 1)
                                 {
                                     SC_TEST_EXPECT(completedResponse.getParser().statusCode == 200);
                                     SC_TEST_EXPECT(StringView(ctx.collector.view()) == "first");
                                     SC_TEST_EXPECT(ctx.scheduleDeferred(Context::DeferredAction::RepeatFirstRequest));
                                 }
                                 else if (ctx.completions == 2)
                                 {
                                     SC_TEST_EXPECT(StringView(ctx.collector.view()) == "first");
                                     SC_TEST_EXPECT(ctx.scheduleDeferred(Context::DeferredAction::SecondOriginRequest));
                                 }
                                 else
                                 {
                                     SC_TEST_EXPECT(StringView(ctx.collector.view()) == "second");
                                     SC_TEST_EXPECT(ctx.server1Requests == 2);
                                     SC_TEST_EXPECT(ctx.server2Requests == 1);
                                     SC_TEST_EXPECT(ctx.scheduleDeferred(Context::DeferredAction::StopServers));
                                 }
                             });
    };
    client.onError = [this](Result result) { SC_TEST_EXPECT(result); };

    SC_TEST_EXPECT(timeout.start(loop, TimeMs{3000}));
    SC_TEST_EXPECT(client.get(loop, url1.view(), true));
    SC_TEST_EXPECT(loop.run());
    SC_TEST_EXPECT(server1.close());
    SC_TEST_EXPECT(server2.close());
    SC_TEST_EXPECT(transportShutdown.calls == 1);
    SC_TEST_EXPECT(transportShutdown.completed);
    SC_TEST_EXPECT(not transportShutdown.reconnectedBeforeCompletion);
    SC_TEST_EXPECT(loop.close());
}

void SC::HttpAsyncClientTest::transportSetupHookDefersRequest()
{
    AsyncEventLoop loop;
    SC_TEST_EXPECT(loop.create());

    ServerConnection connections[1];
    HttpAsyncServer  httpServer;
    const uint16_t   port = report.mapPort(26124);
    SC_TEST_EXPECT(httpServer.init(Span<ServerConnection>(connections)));
    SC_TEST_EXPECT(httpServer.start(loop, "127.0.0.1", port));

    ClientConnection  clientStorage;
    HttpAsyncClient   client;
    ResponseCollector collector;
    TimeoutGuard      timeout;

    String url = StringEncoding::Ascii;

    struct Context
    {
        HttpAsyncClientTest* test = nullptr;

        ResponseCollector* collector = nullptr;
        HttpAsyncServer*   server    = nullptr;

        AsyncLoopTimeout completeDelay;

        Function<void(Result)> completeTransport;

        bool setupCalled       = false;
        bool setupCompleted    = false;
        bool requestAfterSetup = false;

        Result onSetup(HttpAsyncClientTransportSetup& setup)
        {
            test->recordExpectation("transport setup connection", setup.connection != nullptr);
            test->recordExpectation("transport setup loop", setup.eventLoop != nullptr);
            test->recordExpectation("transport setup url", setup.url != nullptr and setup.url->protocol == "http");
            test->recordExpectation("transport setup native socket", setup.nativeSocket != SocketDescriptor::Invalid);
            test->recordExpectation("transport setup complete", setup.complete.isValid());
            test->recordExpectation("transport setup fail", setup.fail.isValid());

            setupCalled       = true;
            completeTransport = setup.complete;

            completeDelay.callback.bind<Context, &Context::onCompleteDelay>(*this);
            return completeDelay.start(*setup.eventLoop, TimeMs{1});
        }

        void onCompleteDelay(AsyncLoopTimeout::Result&)
        {
            setupCompleted = true;
            completeTransport(Result(true));
        }
    } ctx;

    ctx.test      = this;
    ctx.collector = &collector;
    ctx.server    = &httpServer;

    httpServer.onRequest = [this, &ctx](HttpConnection& connection)
    {
        ctx.requestAfterSetup = ctx.setupCompleted;
        SC_TEST_EXPECT(connection.response.startResponse(200));
        SC_TEST_EXPECT(connection.response.addHeader("Content-Length", "5"));
        SC_TEST_EXPECT(connection.response.sendHeaders());
        SC_TEST_EXPECT(connection.response.getWritableStream().write("ready"));
        SC_TEST_EXPECT(connection.response.end());
    };

    SC_TEST_EXPECT(client.init(clientStorage));
    SC_TEST_EXPECT(client.setTransportSetup(
        {[&ctx](HttpAsyncClientTransportSetup& setup) -> Result { return ctx.onSetup(setup); }}));
    SC_TEST_EXPECT(StringBuilder::format(url, "http://127.0.0.1:{}/deferred", port));

    client.onResponse = [this, &ctx](HttpAsyncClientResponse& response)
    {
        ctx.collector->attach(response,
                              [this, &ctx](HttpAsyncClientResponse& completedResponse)
                              {
                                  ctx.collector->detach();
                                  SC_TEST_EXPECT(completedResponse.getParser().statusCode == 200);
                                  SC_TEST_EXPECT(StringView(ctx.collector->view()) == "ready");
                                  SC_TEST_EXPECT(ctx.setupCalled);
                                  SC_TEST_EXPECT(ctx.setupCompleted);
                                  SC_TEST_EXPECT(ctx.requestAfterSetup);
                                  SC_TEST_EXPECT(ctx.server->stop());
                              });
    };
    client.onError = [this](Result result) { SC_TEST_EXPECT(result); };

    SC_TEST_EXPECT(timeout.start(loop, TimeMs{2000}));
    SC_TEST_EXPECT(client.get(loop, url.view()));
    SC_TEST_EXPECT(loop.run());
    SC_TEST_EXPECT(httpServer.close());
    SC_TEST_EXPECT(client.close());
    SC_TEST_EXPECT(loop.close());
}

void SC::HttpAsyncClientTest::transportPreflightRejectsBeforeDNS()
{
    AsyncEventLoop loop;
    SC_TEST_EXPECT(loop.create());

    ClientConnection clientStorage;
    HttpAsyncClient  client;
    SC_TEST_EXPECT(client.init(clientStorage));

    bool preflightCalled = false;
    bool setupCalled     = false;
    SC_TEST_EXPECT(
        client.setTransportPreflight({[&preflightCalled](const HttpURLParser& url) -> Result
                                      {
                                          preflightCalled = true;
                                          if (url.hostname != "not-resolvable.invalid")
                                              return fixtureError(HttpAsyncClientFixtureError::UnexpectedUrl);
                                          return fixtureError(HttpAsyncClientFixtureError::PreflightRejected);
                                      }}));
    SC_TEST_EXPECT(client.setTransportSetup({[&setupCalled](HttpAsyncClientTransportSetup&) -> Result
                                             {
                                                 setupCalled = true;
                                                 return fixtureError(
                                                     HttpAsyncClientFixtureError::UnexpectedTransportSetup);
                                             }}));

    const Result result = client.get(loop, "https://not-resolvable.invalid/");
    SC_TEST_EXPECT(result.isError(HttpAsyncClientFixtureCategory, HttpAsyncClientFixtureError::PreflightRejected));
    SC_TEST_EXPECT(preflightCalled);
    SC_TEST_EXPECT(not setupCalled);
    SC_TEST_EXPECT(client.close());
    SC_TEST_EXPECT(loop.close());
}

void SC::HttpAsyncClientTest::externalConnectorOwnsConnectionEstablishment()
{
    AsyncEventLoop loop;
    SC_TEST_EXPECT(loop.create());

    ServerConnection connections[1];
    HttpAsyncServer  httpServer;
    const uint16_t   port = report.mapPort(26130);
    SC_TEST_EXPECT(httpServer.init(Span<ServerConnection>(connections)));
    SC_TEST_EXPECT(httpServer.start(loop, "127.0.0.1", port));

    ClientConnection  clientStorage;
    HttpAsyncClient   client;
    ResponseCollector collector;
    TimeoutGuard      timeout;

    struct Context
    {
        HttpAsyncClientTest* test      = nullptr;
        ResponseCollector*   collector = nullptr;
        HttpAsyncServer*     server    = nullptr;

        HttpConnectionBase* connection = nullptr;
        AsyncEventLoop*     loop       = nullptr;
        AsyncSocketConnect  connect;

        Function<void(Result)> complete;
        Function<void(Result)> fail;

        bool connectorCalled = false;
        bool connected       = false;
        bool setupCalled     = false;

        Result onConnect(HttpAsyncClientExternalConnection& request)
        {
            test->recordExpectation("external connector connection", request.connection != nullptr);
            test->recordExpectation("external connector loop", request.eventLoop != nullptr);
            test->recordExpectation("external connector URL",
                                    request.url != nullptr and request.url->hostname == "not-resolvable.invalid");
            test->recordExpectation("external connector complete", request.complete.isValid());
            test->recordExpectation("external connector fail", request.fail.isValid());

            connectorCalled = true;
            connection      = request.connection;
            loop            = request.eventLoop;
            complete        = move(request.complete);
            fail            = move(request.fail);

            SocketIPAddress address;
            SC_TRY(address.fromAddressPort("127.0.0.1", request.url->port));
            SC_TRY(loop->createAsyncTCPSocket(address.getAddressFamily(), connection->socket));
            connect.callback.bind<Context, &Context::onConnected>(*this);
            return connect.start(*loop, connection->socket, address);
        }

        void onConnected(AsyncSocketConnect::Result& result)
        {
            if (not result.isValid())
            {
                fail(result.isValid());
                return;
            }
            Result initialized =
                connection->readableSocketStream.init(connection->buffersPool, *loop, connection->socket);
            if (initialized)
            {
                initialized = connection->writableSocketStream.init(connection->buffersPool, *loop, connection->socket);
            }
            if (not initialized)
            {
                fail(initialized);
                return;
            }
            connection->resetTransportStreams();
            connected = true;
            complete(Result(true));
        }
    } context;

    context.test      = this;
    context.collector = &collector;
    context.server    = &httpServer;

    httpServer.onRequest = [this](HttpConnection& connection)
    {
        SC_TEST_EXPECT(connection.response.startResponse(200));
        SC_TEST_EXPECT(connection.response.addHeader("Content-Length", "8"));
        SC_TEST_EXPECT(connection.response.sendHeaders());
        SC_TEST_EXPECT(connection.response.getWritableStream().write("external"));
        SC_TEST_EXPECT(connection.response.end());
    };

    SC_TEST_EXPECT(client.init(clientStorage));
    SC_TEST_EXPECT(client.setExternalConnector(
        {[&context](HttpAsyncClientExternalConnection& request) -> Result { return context.onConnect(request); }}));
    SC_TEST_EXPECT(client.setTransportSetup({[&context](HttpAsyncClientTransportSetup&) -> Result
                                             {
                                                 context.setupCalled = true;
                                                 return fixtureError(
                                                     HttpAsyncClientFixtureError::UnexpectedTransportSetup);
                                             }}));

    String url = StringEncoding::Ascii;
    SC_TEST_EXPECT(StringBuilder::format(url, "http://not-resolvable.invalid:{}/external", port));
    client.onResponse = [this, &context](HttpAsyncClientResponse& response)
    {
        context.collector->attach(response,
                                  [this, &context](HttpAsyncClientResponse& completedResponse)
                                  {
                                      context.collector->detach();
                                      SC_TEST_EXPECT(completedResponse.getParser().statusCode == 200);
                                      SC_TEST_EXPECT(StringView(context.collector->view()) == "external");
                                      SC_TEST_EXPECT(context.connectorCalled);
                                      SC_TEST_EXPECT(context.connected);
                                      SC_TEST_EXPECT(not context.setupCalled);
                                      SC_TEST_EXPECT(context.server->stop());
                                  });
    };
    client.onError = [this](Result result) { SC_TEST_EXPECT(result); };

    SC_TEST_EXPECT(timeout.start(loop, TimeMs{2000}));
    SC_TEST_EXPECT(client.get(loop, url.view()));
    SC_TEST_EXPECT(loop.run());
    SC_TEST_EXPECT(httpServer.close());
    SC_TEST_EXPECT(client.close());
    SC_TEST_EXPECT(loop.close());
}

void SC::HttpAsyncClientTest::externalConnectorSynchronousFailureIsReusable()
{
    AsyncEventLoop loop;
    SC_TEST_EXPECT(loop.create());

    ClientConnection clientStorage;
    HttpAsyncClient  client;
    SC_TEST_EXPECT(client.init(clientStorage));

    uint32_t connectorCalls  = 0;
    uint32_t errorCallbacks  = 0;
    uint32_t transportCloses = 0;
    bool     transportOwned  = false;
    SC_TEST_EXPECT(
        client.setExternalConnector({[&connectorCalls, &transportOwned](HttpAsyncClientExternalConnection&) -> Result
                                     {
                                         connectorCalls++;
                                         transportOwned = true;
                                         return fixtureError(HttpAsyncClientFixtureError::ExternalConnectorRejected);
                                     }}));
    SC_TEST_EXPECT(client.setTransportClose({[&transportCloses, &transportOwned]
                                             {
                                                 if (transportOwned)
                                                 {
                                                     transportCloses++;
                                                     transportOwned = false;
                                                 }
                                             }}));
    client.onError = [&errorCallbacks](Result) { errorCallbacks++; };

    const Result first = client.get(loop, "http://example.invalid/first");
    SC_TEST_EXPECT(
        first.isError(HttpAsyncClientFixtureCategory, HttpAsyncClientFixtureError::ExternalConnectorRejected));
    SC_TEST_EXPECT(not transportOwned);
    SC_TEST_EXPECT(transportCloses == 1);

    const Result second = client.get(loop, "http://example.invalid/second");
    SC_TEST_EXPECT(
        second.isError(HttpAsyncClientFixtureCategory, HttpAsyncClientFixtureError::ExternalConnectorRejected));
    SC_TEST_EXPECT(connectorCalls == 2);
    SC_TEST_EXPECT(not transportOwned);
    SC_TEST_EXPECT(transportCloses == 2);
    SC_TEST_EXPECT(errorCallbacks == 0);

    SC_TEST_EXPECT(client.close());
    SC_TEST_EXPECT(loop.close());
}

void SC::HttpAsyncClientTest::httpsTransportSetupHookDispatch()
{
    AsyncEventLoop loop;
    SC_TEST_EXPECT(loop.create());

    ServerConnection connections[1];
    HttpAsyncServer  httpServer;
    const uint16_t   port = report.mapPort(26125);
    SC_TEST_EXPECT(httpServer.init(Span<ServerConnection>(connections)));
    SC_TEST_EXPECT(httpServer.start(loop, "127.0.0.1", port));

    ClientConnection  clientStorage;
    HttpAsyncClient   client;
    ResponseCollector collector;
    TimeoutGuard      timeout;

    String url = StringEncoding::Ascii;

    struct Context
    {
        HttpAsyncClientTest* test = nullptr;

        ResponseCollector* collector = nullptr;
        HttpAsyncServer*   server    = nullptr;

        bool setupCalled = false;

        Result onSetup(HttpAsyncClientTransportSetup& setup)
        {
            test->recordExpectation("https transport setup connection", setup.connection != nullptr);
            test->recordExpectation("https transport setup loop", setup.eventLoop != nullptr);
            test->recordExpectation("https transport setup url",
                                    setup.url != nullptr and setup.url->protocol == "https");
            test->recordExpectation("https transport setup native socket",
                                    setup.nativeSocket != SocketDescriptor::Invalid);
            test->recordExpectation("https transport setup complete", setup.complete.isValid());
            test->recordExpectation("https transport setup fail", setup.fail.isValid());

            setupCalled = true;
            setup.complete(Result(true));
            return Result(true);
        }
    } ctx;

    ctx.test      = this;
    ctx.collector = &collector;
    ctx.server    = &httpServer;

    httpServer.onRequest = [this](HttpConnection& connection)
    {
        SC_TEST_EXPECT(connection.response.startResponse(200));
        SC_TEST_EXPECT(connection.response.addHeader("Content-Length", "5"));
        SC_TEST_EXPECT(connection.response.sendHeaders());
        SC_TEST_EXPECT(connection.response.getWritableStream().write("https"));
        SC_TEST_EXPECT(connection.response.end());
    };

    SC_TEST_EXPECT(client.init(clientStorage));
    SC_TEST_EXPECT(client.setTransportSetup(
        {[&ctx](HttpAsyncClientTransportSetup& setup) -> Result { return ctx.onSetup(setup); }}));
    SC_TEST_EXPECT(StringBuilder::format(url, "https://127.0.0.1:{}/hook", port));

    client.onResponse = [this, &ctx](HttpAsyncClientResponse& response)
    {
        ctx.collector->attach(response,
                              [this, &ctx](HttpAsyncClientResponse& completedResponse)
                              {
                                  ctx.collector->detach();
                                  SC_TEST_EXPECT(completedResponse.getParser().statusCode == 200);
                                  SC_TEST_EXPECT(StringView(ctx.collector->view()) == "https");
                                  SC_TEST_EXPECT(ctx.setupCalled);
                                  SC_TEST_EXPECT(ctx.server->stop());
                              });
    };
    client.onError = [this](Result result) { SC_TEST_EXPECT(result); };

    SC_TEST_EXPECT(timeout.start(loop, TimeMs{2000}));
    SC_TEST_EXPECT(client.get(loop, url.view()));
    SC_TEST_EXPECT(loop.run());
    SC_TEST_EXPECT(httpServer.close());
    SC_TEST_EXPECT(client.close());
    SC_TEST_EXPECT(loop.close());
}

void SC::HttpAsyncClientTest::httpsTransportSetupReportsTlsBackendError()
{
    AsyncEventLoop loop;
    SC_TEST_EXPECT(loop.create());

    ServerConnection connections[1];
    HttpAsyncServer  httpServer;
    const uint16_t   port = report.mapPort(26126);
    SC_TEST_EXPECT(httpServer.init(Span<ServerConnection>(connections)));
    SC_TEST_EXPECT(httpServer.start(loop, "127.0.0.1", port));

    ClientConnection clientStorage;
    HttpAsyncClient  client;
    TimeoutGuard     timeout;

    String url = StringEncoding::Ascii;

    struct Context
    {
        HttpAsyncClientTest* test   = nullptr;
        HttpAsyncServer*     server = nullptr;

        bool setupCalled          = false;
        bool errorCalled          = false;
        bool errorIdentityMatched = false;

        Result onSetup(HttpAsyncClientTransportSetup& setup)
        {
            test->recordExpectation("https tls error setup connection", setup.connection != nullptr);
            test->recordExpectation("https tls error setup loop", setup.eventLoop != nullptr);
            test->recordExpectation("https tls error setup url",
                                    setup.url != nullptr and setup.url->protocol == "https");
            test->recordExpectation("https tls error setup native socket",
                                    setup.nativeSocket != SocketDescriptor::Invalid);
            test->recordExpectation("https tls error setup complete", setup.complete.isValid());
            test->recordExpectation("https tls error setup fail", setup.fail.isValid());

            setupCalled = true;
            return fixtureError(HttpAsyncClientFixtureError::TlsBackendUnavailable);
        }
    } ctx;

    ctx.test   = this;
    ctx.server = &httpServer;

    httpServer.onRequest = [this](HttpConnection&) { SC_TEST_EXPECT(false); };

    SC_TEST_EXPECT(client.init(clientStorage));
    SC_TEST_EXPECT(client.setTransportSetup(
        {[&ctx](HttpAsyncClientTransportSetup& setup) -> Result { return ctx.onSetup(setup); }}));
    SC_TEST_EXPECT(StringBuilder::format(url, "https://127.0.0.1:{}/tls-error", port));

    client.onResponse = [this](HttpAsyncClientResponse&) { SC_TEST_EXPECT(false); };
    client.onError    = [this, &ctx](Result result)
    {
        ctx.errorCalled = true;
        ctx.errorIdentityMatched =
            result.isError(HttpAsyncClientFixtureCategory, HttpAsyncClientFixtureError::TlsBackendUnavailable);
        SC_TEST_EXPECT(ctx.server->stop());
    };

    SC_TEST_EXPECT(timeout.start(loop, TimeMs{2000}));
    SC_TEST_EXPECT(client.get(loop, url.view()));
    SC_TEST_EXPECT(loop.run());
    SC_TEST_EXPECT(ctx.setupCalled);
    SC_TEST_EXPECT(ctx.errorCalled);
    SC_TEST_EXPECT(ctx.errorIdentityMatched);
    SC_TEST_EXPECT(httpServer.close());
    SC_TEST_EXPECT(client.close());
    SC_TEST_EXPECT(loop.close());
}

void SC::HttpAsyncClientTest::httpsTransportFailureAfterSetup()
{
    AsyncEventLoop loop;
    SC_TEST_EXPECT(loop.create());

    ServerConnection connections[1];
    HttpAsyncServer  httpServer;
    const uint16_t   port = report.mapPort(26127);
    SC_TEST_EXPECT(httpServer.init(Span<ServerConnection>(connections)));
    SC_TEST_EXPECT(httpServer.start(loop, "127.0.0.1", port));

    ClientConnection clientStorage;
    HttpAsyncClient  client;
    TimeoutGuard     timeout;

    struct Context
    {
        HttpAsyncClientTest* test   = nullptr;
        HttpAsyncServer*     server = nullptr;

        AsyncLoopTimeout       failDelay;
        Function<void(Result)> failTransport;

        bool setupCalled = false;
        bool errorCalled = false;

        Result onSetup(HttpAsyncClientTransportSetup& setup)
        {
            test->recordExpectation("terminal transport failure callback", setup.fail.isValid());
            setupCalled   = true;
            failTransport = move(setup.fail);
            setup.complete(Result(true));
            failDelay.callback.bind<Context, &Context::onFailDelay>(*this);
            return failDelay.start(*setup.eventLoop, TimeMs{1});
        }

        void onFailDelay(AsyncLoopTimeout::Result&)
        {
            failTransport(fixtureError(HttpAsyncClientFixtureError::TerminalTransportFailure));
        }
    } context;

    context.test   = this;
    context.server = &httpServer;

    httpServer.onRequest = [](HttpConnection&) {};

    SC_TEST_EXPECT(client.init(clientStorage));
    SC_TEST_EXPECT(client.setTransportSetup(
        {[&context](HttpAsyncClientTransportSetup& setup) -> Result { return context.onSetup(setup); }}));

    client.onResponse = [this](HttpAsyncClientResponse&) { SC_TEST_EXPECT(false); };
    client.onError    = [this, &context](Result result)
    {
        context.errorCalled = true;
        SC_TEST_EXPECT(
            result.isError(HttpAsyncClientFixtureCategory, HttpAsyncClientFixtureError::TerminalTransportFailure));
        SC_TEST_EXPECT(context.server->stop());
    };

    String url = StringEncoding::Ascii;
    SC_TEST_EXPECT(StringBuilder::format(url, "https://127.0.0.1:{}/terminal-transport-failure", port));
    SC_TEST_EXPECT(timeout.start(loop, TimeMs{2000}));
    SC_TEST_EXPECT(client.get(loop, url.view()));
    SC_TEST_EXPECT(loop.run());
    SC_TEST_EXPECT(context.setupCalled);
    SC_TEST_EXPECT(context.errorCalled);
    SC_TEST_EXPECT(httpServer.close());
    SC_TEST_EXPECT(client.close());
    SC_TEST_EXPECT(loop.close());
}

void SC::HttpAsyncClientTest::zeroLengthResponse()
{
    AsyncEventLoop loop;
    SC_TEST_EXPECT(loop.create());

    ServerConnection connections[1];
    HttpAsyncServer  httpServer;
    const uint16_t   port = report.mapPort(26105);
    SC_TEST_EXPECT(httpServer.init(Span<ServerConnection>(connections)));
    SC_TEST_EXPECT(httpServer.start(loop, "127.0.0.1", port));

    httpServer.onRequest = [this](HttpConnection& connection)
    {
        SC_TEST_EXPECT(connection.response.startResponse(200));
        SC_TEST_EXPECT(connection.response.addHeader("Content-Length", "0"));
        SC_TEST_EXPECT(connection.response.sendHeaders());
        SC_TEST_EXPECT(connection.response.end());
    };

    ClientConnection  clientStorage;
    HttpAsyncClient   client;
    ResponseCollector collector;
    TimeoutGuard      timeout;
    struct Context
    {
        ResponseCollector& collector;
        HttpAsyncServer&   httpServer;
    } ctx = {collector, httpServer};

    SC_TEST_EXPECT(client.init(clientStorage));
    String url = StringEncoding::Ascii;
    SC_TEST_EXPECT(StringBuilder::format(url, "http://127.0.0.1:{}/empty", port));

    client.onResponse = [this, &ctx](HttpAsyncClientResponse& response)
    {
        ctx.collector.attach(response,
                             [this, &ctx](HttpAsyncClientResponse& completedResponse)
                             {
                                 ctx.collector.detach();
                                 SC_TEST_EXPECT(completedResponse.getParser().statusCode == 200);
                                 SC_TEST_EXPECT(ctx.collector.view().sizeInBytes() == 0);
                                 SC_TEST_EXPECT(ctx.httpServer.stop());
                             });
    };
    client.onError = [this](Result result) { SC_TEST_EXPECT(result); };

    SC_TEST_EXPECT(timeout.start(loop, TimeMs{2000}));
    SC_TEST_EXPECT(client.get(loop, url.view()));
    SC_TEST_EXPECT(loop.run());
    SC_TEST_EXPECT(httpServer.close());
    SC_TEST_EXPECT(loop.close());
}

void SC::HttpAsyncClientTest::chunkedResponse()
{
    AsyncEventLoop loop;
    SC_TEST_EXPECT(loop.create());

    ServerConnection connections[1];
    HttpAsyncServer  httpServer;
    const uint16_t   port = report.mapPort(26106);
    SC_TEST_EXPECT(httpServer.init(Span<ServerConnection>(connections)));
    SC_TEST_EXPECT(httpServer.start(loop, "127.0.0.1", port));

    httpServer.onRequest = [this](HttpConnection& connection)
    {
        SC_TEST_EXPECT(connection.response.startResponse(200));
        SC_TEST_EXPECT(connection.response.setChunkedTransferEncoding());
        SC_TEST_EXPECT(connection.response.sendHeaders());
        SC_TEST_EXPECT(connection.response.getWritableStream().write("hello"));
        SC_TEST_EXPECT(connection.response.getWritableStream().write(" world"));
        SC_TEST_EXPECT(connection.response.end());
    };

    ClientConnection  clientStorage;
    HttpAsyncClient   client;
    ResponseCollector collector;
    TimeoutGuard      timeout;
    struct Context
    {
        ResponseCollector& collector;
        HttpAsyncServer&   httpServer;
    } ctx = {collector, httpServer};

    SC_TEST_EXPECT(client.init(clientStorage));
    String url = StringEncoding::Ascii;
    SC_TEST_EXPECT(StringBuilder::format(url, "http://127.0.0.1:{}/chunked", port));

    client.onResponse = [this, &ctx](HttpAsyncClientResponse& response)
    {
        SC_TEST_EXPECT(response.getBodyFramingKind() == HttpBodyFramingKind::Chunked);
        ctx.collector.attach(response,
                             [this, &ctx](HttpAsyncClientResponse& completedResponse)
                             {
                                 ctx.collector.detach();
                                 SC_TEST_EXPECT(completedResponse.getParser().statusCode == 200);
                                 SC_TEST_EXPECT(ctx.collector.view() == "hello world");
                                 SC_TEST_EXPECT(ctx.httpServer.stop());
                             });
    };
    client.onError = [this](Result result) { SC_TEST_EXPECT(result); };

    SC_TEST_EXPECT(timeout.start(loop, TimeMs{2000}));
    SC_TEST_EXPECT(client.get(loop, url.view()));
    SC_TEST_EXPECT(loop.run());
    SC_TEST_EXPECT(httpServer.close());
    SC_TEST_EXPECT(loop.close());
}

void SC::HttpAsyncClientTest::chunkedResponseRejectsTrailers()
{
    AsyncEventLoop loop;
    SC_TEST_EXPECT(loop.create());

    ServerConnection connections[1];
    HttpAsyncServer  httpServer;
    const uint16_t   port = report.mapPort(26109);
    SC_TEST_EXPECT(httpServer.init(Span<ServerConnection>(connections)));
    SC_TEST_EXPECT(httpServer.start(loop, "127.0.0.1", port));

    httpServer.onRequest = [this](HttpConnection& connection)
    {
        SC_TEST_EXPECT(connection.response.startResponse(200));
        SC_TEST_EXPECT(connection.response.addHeader("Transfer-Encoding", "chunked"));
        SC_TEST_EXPECT(connection.response.sendHeaders());
        SC_TEST_EXPECT(connection.response.getWritableStream().write("5\r\nhello\r\n0\r\nX-Test: yes\r\n\r\n"));
        SC_TEST_EXPECT(connection.response.end());
    };

    ClientConnection clientStorage;
    HttpAsyncClient  client;
    TimeoutGuard     timeout;
    struct Context
    {
        bool             sawError;
        HttpAsyncServer& httpServer;
    } ctx = {false, httpServer};

    SC_TEST_EXPECT(client.init(clientStorage));
    String url = StringEncoding::Ascii;
    SC_TEST_EXPECT(StringBuilder::format(url, "http://127.0.0.1:{}/chunked-trailer", port));

    client.onResponse = [this](HttpAsyncClientResponse&) {};
    client.onError    = [this, &ctx](Result result)
    {
        ctx.sawError = true;
        SC_TEST_EXPECT(resultHasHttpError(result, HttpError::ChunkTrailersUnsupported));
        SC_TEST_EXPECT(ctx.httpServer.stop());
    };

    SC_TEST_EXPECT(timeout.start(loop, TimeMs{2000}));
    SC_TEST_EXPECT(client.get(loop, url.view()));
    SC_TEST_EXPECT(loop.run());
    SC_TEST_EXPECT(ctx.sawError);
    SC_TEST_EXPECT(httpServer.close());
    SC_TEST_EXPECT(loop.close());
}

void SC::HttpAsyncClientTest::closeDelimitedResponse()
{
    AsyncEventLoop loop;
    SC_TEST_EXPECT(loop.create());

    ServerConnection connections[1];
    HttpAsyncServer  httpServer;
    const uint16_t   port = report.mapPort(26110);
    SC_TEST_EXPECT(httpServer.init(Span<ServerConnection>(connections)));
    SC_TEST_EXPECT(httpServer.start(loop, "127.0.0.1", port));

    httpServer.onRequest = [this](HttpConnection& connection)
    {
        connection.response.setKeepAlive(false);
        SC_TEST_EXPECT(connection.response.startResponse(200));
        SC_TEST_EXPECT(connection.response.sendHeaders());
        SC_TEST_EXPECT(connection.response.getWritableStream().write("goodbye"));
        SC_TEST_EXPECT(connection.response.end());
    };

    ClientConnection  clientStorage;
    HttpAsyncClient   client;
    ResponseCollector collector;
    TimeoutGuard      timeout;
    struct Context
    {
        ResponseCollector& collector;
        HttpAsyncServer&   httpServer;
    } ctx = {collector, httpServer};

    SC_TEST_EXPECT(client.init(clientStorage));
    String url = StringEncoding::Ascii;
    SC_TEST_EXPECT(StringBuilder::format(url, "http://127.0.0.1:{}/close-delimited", port));

    client.onResponse = [this, &ctx](HttpAsyncClientResponse& response)
    {
        SC_TEST_EXPECT(response.getBodyFramingKind() == HttpBodyFramingKind::CloseDelimited);
        ctx.collector.attach(response,
                             [this, &ctx](HttpAsyncClientResponse& completedResponse)
                             {
                                 ctx.collector.detach();
                                 SC_TEST_EXPECT(completedResponse.getParser().statusCode == 200);
                                 SC_TEST_EXPECT(ctx.collector.view() == "goodbye");
                                 SC_TEST_EXPECT(ctx.httpServer.stop());
                             });
    };
    client.onError = [this](Result result) { SC_TEST_EXPECT(result); };

    SC_TEST_EXPECT(timeout.start(loop, TimeMs{2000}));
    SC_TEST_EXPECT(client.get(loop, url.view()));
    SC_TEST_EXPECT(loop.run());
    SC_TEST_EXPECT(httpServer.close());
    SC_TEST_EXPECT(loop.close());
}

void SC::HttpAsyncClientTest::gzipResponseDecompression()
{
    static constexpr uint8_t compressedGzip[] = {0x1F, 0x8B, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00,
                                                 0x00, 0x13, 0x2B, 0x49, 0x2D, 0x2E, 0x01, 0x00,
                                                 0x0C, 0x7E, 0x7F, 0xD8, 0x04, 0x00, 0x00, 0x00};

    AsyncEventLoop loop;
    SC_TEST_EXPECT(loop.create());

    ServerConnection connections[1];
    HttpAsyncServer  httpServer;
    const uint16_t   port = report.mapPort(26111);
    SC_TEST_EXPECT(httpServer.init(Span<ServerConnection>(connections)));
    SC_TEST_EXPECT(httpServer.start(loop, "127.0.0.1", port));

    httpServer.onRequest = [this](HttpConnection& connection)
    {
        String contentLength = StringEncoding::Ascii;
        SC_TEST_EXPECT(StringBuilder::format(contentLength, "{}", sizeof(compressedGzip)));
        SC_TEST_EXPECT(connection.response.startResponse(200));
        SC_TEST_EXPECT(connection.response.addHeader("Content-Encoding", "gzip"));
        SC_TEST_EXPECT(connection.response.addHeader("Content-Length", contentLength.view()));
        SC_TEST_EXPECT(connection.response.sendHeaders());
        const Span<const char> body = Span<const uint8_t>(compressedGzip).reinterpret_as_span_of<const char>();
        SC_TEST_EXPECT(connection.response.getWritableStream().write(AsyncBufferView(body)));
        SC_TEST_EXPECT(connection.response.end());
    };

    ClientConnection clientStorage;
    HttpAsyncClient  client;
    SC_TEST_EXPECT(client.init(clientStorage));

    SyncZLibTransformStream      decoder;
    AsyncReadableStream::Request decoderReadQueue[4];
    AsyncWritableStream::Request decoderWriteQueue[4];
    SC_TEST_EXPECT(decoder.init(clientStorage.buffersPool, decoderReadQueue, decoderWriteQueue));
    client.setResponseDecompression(decoder);

    ResponseCollector collector;
    TimeoutGuard      timeout;
    String            url = StringEncoding::Ascii;
    struct Context
    {
        ResponseCollector& collector;
        HttpAsyncServer&   httpServer;
    } ctx = {collector, httpServer};

    SC_TEST_EXPECT(StringBuilder::format(url, "http://127.0.0.1:{}/gzip", port));
    client.onResponse = [this, &ctx](HttpAsyncClientResponse& response)
    {
        ctx.collector.attach(response,
                             [this, &ctx](HttpAsyncClientResponse& completedResponse)
                             {
                                 ctx.collector.detach();
                                 SC_TEST_EXPECT(completedResponse.getParser().statusCode == 200);
                                 SC_TEST_EXPECT(ctx.collector.view() == "test");
                                 SC_TEST_EXPECT(ctx.httpServer.stop());
                             });
    };
    client.onError = [this](Result result) { SC_TEST_EXPECT(result); };

    SC_TEST_EXPECT(timeout.start(loop, TimeMs{2000}));
    SC_TEST_EXPECT(client.get(loop, url.view()));
    SC_TEST_EXPECT(loop.run());
    SC_TEST_EXPECT(httpServer.close());
    SC_TEST_EXPECT(loop.close());
}

void SC::HttpAsyncClientTest::deflateResponseDecompression()
{
    static constexpr uint8_t compressedDeflate[] = {0x2B, 0x49, 0x2D, 0x2E, 0x01, 0x00};

    AsyncEventLoop loop;
    SC_TEST_EXPECT(loop.create());

    ServerConnection connections[1];
    HttpAsyncServer  httpServer;
    const uint16_t   port = report.mapPort(26112);
    SC_TEST_EXPECT(httpServer.init(Span<ServerConnection>(connections)));
    SC_TEST_EXPECT(httpServer.start(loop, "127.0.0.1", port));

    httpServer.onRequest = [this](HttpConnection& connection)
    {
        String contentLength = StringEncoding::Ascii;
        SC_TEST_EXPECT(StringBuilder::format(contentLength, "{}", sizeof(compressedDeflate)));
        SC_TEST_EXPECT(connection.response.startResponse(200));
        SC_TEST_EXPECT(connection.response.addHeader("Content-Encoding", "deflate"));
        SC_TEST_EXPECT(connection.response.addHeader("Content-Length", contentLength.view()));
        SC_TEST_EXPECT(connection.response.sendHeaders());
        const Span<const char> body = Span<const uint8_t>(compressedDeflate).reinterpret_as_span_of<const char>();
        SC_TEST_EXPECT(connection.response.getWritableStream().write(AsyncBufferView(body)));
        SC_TEST_EXPECT(connection.response.end());
    };

    ClientConnection clientStorage;
    HttpAsyncClient  client;
    SC_TEST_EXPECT(client.init(clientStorage));

    SyncZLibTransformStream      decoder;
    AsyncReadableStream::Request decoderReadQueue[4];
    AsyncWritableStream::Request decoderWriteQueue[4];
    SC_TEST_EXPECT(decoder.init(clientStorage.buffersPool, decoderReadQueue, decoderWriteQueue));
    client.setResponseDecompression(decoder);

    ResponseCollector collector;
    TimeoutGuard      timeout;
    String            url = StringEncoding::Ascii;
    struct Context
    {
        ResponseCollector& collector;
        HttpAsyncServer&   httpServer;
    } ctx = {collector, httpServer};

    SC_TEST_EXPECT(StringBuilder::format(url, "http://127.0.0.1:{}/deflate", port));
    client.onResponse = [this, &ctx](HttpAsyncClientResponse& response)
    {
        ctx.collector.attach(response,
                             [this, &ctx](HttpAsyncClientResponse& completedResponse)
                             {
                                 ctx.collector.detach();
                                 SC_TEST_EXPECT(completedResponse.getParser().statusCode == 200);
                                 SC_TEST_EXPECT(ctx.collector.view() == "test");
                                 SC_TEST_EXPECT(ctx.httpServer.stop());
                             });
    };
    client.onError = [this](Result result) { SC_TEST_EXPECT(result); };

    SC_TEST_EXPECT(timeout.start(loop, TimeMs{2000}));
    SC_TEST_EXPECT(client.get(loop, url.view()));
    SC_TEST_EXPECT(loop.run());
    SC_TEST_EXPECT(httpServer.close());
    SC_TEST_EXPECT(loop.close());
}

void SC::HttpAsyncClientTest::gzipRequestCompression()
{
    AsyncEventLoop loop;
    SC_TEST_EXPECT(loop.create());

    ServerConnection connections[1];
    HttpAsyncServer  httpServer;
    const uint16_t   port = report.mapPort(26113);
    SC_TEST_EXPECT(httpServer.init(Span<ServerConnection>(connections)));
    SC_TEST_EXPECT(httpServer.start(loop, "127.0.0.1", port));

    struct ServerContext
    {
        HttpAsyncClientTest* test;
        HttpConnection*      connection = nullptr;
        HttpAsyncServer*     httpServer = nullptr;
        Buffer               compressedBody;

        Result append(Span<const char> data)
        {
            GrowableBuffer<Buffer> gb(compressedBody);
            HttpStringAppend&      sb = static_cast<HttpStringAppend&>(static_cast<IGrowableBuffer&>(gb));
            return Result(sb.append(data, 0));
        }

        void onData(AsyncBufferView::ID bufferID)
        {
            Span<const char> data;
            SC_ASSERT_RELEASE(connection != nullptr);
            SC_ASSERT_RELEASE(connection->request.getReadableStream().getBuffersPool().getReadableData(bufferID, data));
            SC_ASSERT_RELEASE(append(data));
            SC_ASSERT_RELEASE(connection->request.consumeBodyBytes(data.sizeInBytes()));
        }

        void onEnd()
        {
            StringSpan contentEncoding;
            test->recordExpectation("request content encoding",
                                    connection->request.getHeader("Content-Encoding", contentEncoding) and
                                        contentEncoding == "gzip");
            test->recordExpectation("request transfer encoding",
                                    connection->request.getBodyFramingKind() == HttpBodyFramingKind::Chunked);

            Span<char> decoded;
            test->recordExpectation(
                "decompress request body",
                decompressForTest(ZLibStream::DecompressGZip, compressedBody.toSpanConst(), decoded));
            test->recordExpectation("decoded request body",
                                    StringView(decoded, false, StringEncoding::Ascii) == "compressed hello");

            test->recordExpectation("startResponse", connection->response.startResponse(200));
            test->recordExpectation("addHeader", connection->response.addHeader("Content-Length", "0"));
            test->recordExpectation("sendHeaders", connection->response.sendHeaders());
            test->recordExpectation("end response", connection->response.end());
        }
    } serverContext = {this, nullptr, &httpServer, {}};

    httpServer.onRequest = [this, &serverContext](HttpConnection& connection)
    {
        serverContext.connection = &connection;
        const bool addedData =
            connection.request.getReadableStream().eventData.addListener<ServerContext, &ServerContext::onData>(
                serverContext);
        SC_TEST_EXPECT(addedData);
        const bool addedEnd =
            connection.request.getReadableStream().eventEnd.addListener<ServerContext, &ServerContext::onEnd>(
                serverContext);
        SC_TEST_EXPECT(addedEnd);
    };

    ClientConnection clientStorage;
    HttpAsyncClient  client;
    SC_TEST_EXPECT(client.init(clientStorage));

    ChunkedBodyStream bodyStream;
    SC_TEST_EXPECT(bodyStream.init(clientStorage.buffersPool, StringSpan("compressed hello").toCharSpan(), 4));

    SyncZLibTransformStream      compressor;
    AsyncReadableStream::Request compressorReadQueue[4];
    AsyncWritableStream::Request compressorWriteQueue[4];
    SC_TEST_EXPECT(compressor.init(clientStorage.buffersPool, compressorReadQueue, compressorWriteQueue));

    TimeoutGuard timeout;
    String       url = StringEncoding::Ascii;
    SC_TEST_EXPECT(StringBuilder::format(url, "http://127.0.0.1:{}/compressed-upload", port));

    struct ClientPrepareContext
    {
        HttpAsyncClientTest*     test;
        ChunkedBodyStream*       bodyStream;
        SyncZLibTransformStream* compressor;

        void onPrepare(HttpAsyncClientRequest& request)
        {
            test->recordExpectation("set compressed body",
                                    request.setCompressedBody(*bodyStream, *compressor, HttpContentEncoding::GZip));
            test->recordExpectation("send compressed headers", request.sendHeaders());
        }
    } prepareContext = {this, &bodyStream, &compressor};

    client.onPrepareRequest.bind<ClientPrepareContext, &ClientPrepareContext::onPrepare>(prepareContext);
    client.onResponse = [this, &httpServer](HttpAsyncClientResponse& response)
    {
        ResponseCollector* unusedCollector = nullptr;
        (void)(unusedCollector);
        SC_TEST_EXPECT(response.getParser().statusCode == 200);
        SC_TEST_EXPECT(httpServer.stop());
    };
    client.onError = [this](Result result) { SC_TEST_EXPECT(result); };

    SC_TEST_EXPECT(timeout.start(loop, TimeMs{2000}));
    SC_TEST_EXPECT(client.start(loop, HttpParser::Method::HttpPUT, url.view()));
    SC_TEST_EXPECT(loop.run());
    SC_TEST_EXPECT(httpServer.close());
    SC_TEST_EXPECT(loop.close());
}

void SC::HttpAsyncClientTest::multipartUpload()
{
    StringView     webServerFolder = report.applicationRootDirectory.view();
    AsyncEventLoop loop;
    SC_TEST_EXPECT(loop.create());

    HttpAsyncFileServer::StreamQueue<2> streams[1];

    ServerConnection    connections[1];
    HttpAsyncServer     httpServer;
    HttpAsyncFileServer fileServer;

    const uint16_t port = report.mapPort(26107);

    ThreadPool threadPool;
    if (loop.needsThreadPoolForFileOperations())
    {
        SC_TEST_EXPECT(threadPool.create(2));
    }
    SC_TEST_EXPECT(httpServer.init(Span<ServerConnection>(connections)));
    SC_TEST_EXPECT(httpServer.start(loop, "127.0.0.1", port));
    SC_TEST_EXPECT(fileServer.init(threadPool, loop, webServerFolder));
    struct ServerContext
    {
        HttpAsyncFileServer&                 fileServer;
        HttpAsyncFileServer::StreamQueue<2>* streams;
    } serverCtx = {fileServer, streams};

    httpServer.onRequest = [this, &serverCtx](HttpConnection& connection)
    {
        SC_TEST_EXPECT(
            serverCtx.fileServer.handleRequest(serverCtx.streams[connection.getConnectionID().getIndex()], connection));
    };

    ClientConnection  clientStorage;
    HttpAsyncClient   client;
    ResponseCollector collector;
    TimeoutGuard      timeout;
    FileSystem        fs;
    struct Context
    {
        ResponseCollector& collector;
        HttpAsyncServer&   httpServer;
        FileSystem&        fs;
    } ctx = {collector, httpServer, fs};

    SC_TEST_EXPECT(fs.init(webServerFolder));
    SC_TEST_EXPECT(client.init(clientStorage));
    String url = StringEncoding::Ascii;
    SC_TEST_EXPECT(StringBuilder::format(url, "http://127.0.0.1:{}/upload", port));
    HttpMultipartWriter writer;
    SC_TEST_EXPECT(writer.setBoundary("----SCMultipartBoundary"));
    SC_TEST_EXPECT(writer.addFile("file", "multipart-public.txt", StringSpan("MultipartContent").toCharSpan()));

    client.onResponse = [this, &ctx](HttpAsyncClientResponse& response)
    {
        ctx.collector.attach(response,
                             [this, &ctx](HttpAsyncClientResponse& completedResponse)
                             {
                                 ctx.collector.detach();
                                 SC_TEST_EXPECT(completedResponse.getParser().statusCode == 201);
                                 String content;
                                 SC_TEST_EXPECT(ctx.fs.read("multipart-public.txt", content));
                                 SC_TEST_EXPECT(content == "MultipartContent");
                                 SC_TEST_EXPECT(ctx.fs.removeFile("multipart-public.txt"));
                                 SC_TEST_EXPECT(ctx.httpServer.stop());
                             });
    };
    client.onError = [this](Result result) { SC_TEST_EXPECT(result); };

    SC_TEST_EXPECT(timeout.start(loop, TimeMs{2000}));
    SC_TEST_EXPECT(client.postMultipart(loop, url.view(), writer));
    SC_TEST_EXPECT(loop.run());
    SC_TEST_EXPECT(fileServer.close());
    SC_TEST_EXPECT(httpServer.close());
    SC_TEST_EXPECT(loop.close());
}

namespace SC
{
void runHttpAsyncClientTest(SC::TestReport& report) { HttpAsyncClientTest test(report); }
} // namespace SC
