// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#include "Libraries/HttpClient/HttpClient.h"
#include "Libraries/AsyncStreams/AsyncStreams.h"
#include "Libraries/Common/Deferred.h"
#include "Libraries/Http/HttpAsyncServer.h"
#include "Libraries/HttpClient/HttpClientAsync.h"
#include "Libraries/HttpClient/HttpClientScheduler.h"
#include "Libraries/HttpClient/HttpClientSession.h"
#include "Libraries/HttpClient/Internal/HttpClientThreading.h"
#include "Libraries/Memory/String.h"
#include "Libraries/Socket/Socket.h"
#include "Libraries/Strings/StringBuilder.h"
#include "Libraries/Strings/StringView.h"
#include "Libraries/Testing/Testing.h"
#include "Libraries/Threading/Atomic.h"
#include "Libraries/Threading/Threading.h"
#include "Libraries/Time/Time.h"

#if SC_PLATFORM_LINUX || SC_PLATFORM_NETBSD || SC_PLATFORM_FREEBSD || SC_PLATFORM_OPENBSD
#include "Libraries/HttpClient/Internal/HttpClientLibCurlAPI.h"
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if SC_PLATFORM_LINUX || SC_PLATFORM_NETBSD || SC_PLATFORM_FREEBSD || SC_PLATFORM_OPENBSD
#include <limits.h>
#endif

namespace SC
{
struct HttpClientTest;
struct HttpClientThreadingTest;
} // namespace SC

namespace
{
using ServerConnection     = SC::HttpAsyncConnection<3, 3, 8 * 1024, 8 * 1024>;
using AsyncClientOperation = SC::HttpClientAsyncT<SC::AsyncEventLoop, SC::AsyncStreams>;
} // namespace

struct SC::HttpClientTest : public SC::TestCase
{
    // Both the loopback server and blocking client report expectations.
    HttpClientLocalMutex expectationMutex;

    template <typename T>
    bool recordExpectation(StringSpan expression, T status)
    {
        expectationMutex.lock();
        const bool passed = TestCase::recordExpectation(expression, status);
        expectationMutex.unlock();
        return passed;
    }

    HttpClientTest(SC::TestReport& report) : TestCase(report, "HttpClientTest")
    {
#if SC_PLATFORM_LINUX || SC_PLATFORM_NETBSD || SC_PLATFORM_FREEBSD || SC_PLATFORM_OPENBSD
        if (const char* fixture = ::getenv("SC_TEST_HTTP_LIBCURL_FIXTURE"))
        {
            if (test_section("libcurl runtime fixture"))
                libcurlRuntimeFixture(StringSpan::fromNullTerminated(fixture, StringEncoding::Ascii));
            return;
        }
#endif
        if (test_section("request policy names"))
        {
            requestPolicyNames();
        }
        if (test_section("response header helpers"))
        {
            responseHeaderHelpers();
        }
        if (test_section("init and close"))
        {
            initAndClose();
        }
        if (test_section("capabilities"))
        {
            capabilities();
        }
        if (test_section("backend policy preflight"))
        {
            backendPolicyPreflight();
        }
        if (test_section("operation memory validation"))
        {
            operationMemoryValidation();
        }
        if (test_section("blocking GET local"))
        {
            blockingGet();
        }
        if (test_section("blocking response buffer overflow"))
        {
            blockingResponseBufferOverflow();
        }
        if (test_section("blocking response header buffer overflow"))
        {
            blockingResponseHeaderBufferOverflow();
        }
#if SC_PLATFORM_APPLE
        if (test_section("close waits for native callback"))
        {
            closeWaitsForNativeCallback();
        }
#endif
        if (test_section("blocking truncated response"))
        {
            blockingTruncatedResponse();
        }
        if (test_section("blocking bodyless response"))
        {
            blockingBodylessResponse();
        }
        if (test_section("blocking POST local"))
        {
            blockingPost();
        }
        if (test_section("custom headers"))
        {
            blockingCustomHeaders();
        }
        if (test_section("request header validation"))
        {
            requestHeaderValidation();
        }
        if (test_section("content coding policy"))
        {
            contentCodingPolicy();
        }
        if (test_section("session layer"))
        {
            sessionLayer();
        }
        if (test_section("timeout"))
        {
            blockingTimeout();
        }
        if (test_section("redirect policy"))
        {
            redirectPolicy();
        }
        if (test_section("protocol preference"))
        {
            protocolPreference();
        }
        if (test_section("https and http2 local fixture"))
        {
            httpsAndHttp2LocalFixture();
        }
        if (test_section("proxy options"))
        {
            proxyOptions();
        }
        if (test_section("cancel"))
        {
            cancelRequest();
        }
        if (test_section("method coverage"))
        {
            methodCoverage();
        }
        if (test_section("streamed body size validation"))
        {
            streamedBodySizeValidation();
        }
        if (test_section("request body callback contract"))
        {
            requestBodyCallbackContract();
        }
        if (test_section("request body framing validation"))
        {
            requestBodyFramingValidation();
        }
        if (test_section("chunked upload local"))
        {
            chunkedUpload();
        }
        if (test_section("final response and immediate reuse"))
            finalResponseAndReuse();
        if (test_section("restart from terminal callbacks"))
            restartFromTerminalCallbacks();
        if (test_section("cancel stalled network upload"))
            cancelStalledNetworkUpload();
        if (test_section("cancel waiting upload"))
            cancelWaitingUpload();
        if (test_section("poll GET local"))
        {
            pollGet();
        }
        if (test_section("poll concurrent GETs"))
        {
            pollConcurrentGets();
        }
        if (test_section("operation scheduler"))
        {
            operationScheduler();
        }
        if (test_section("operation scheduler validation"))
        {
            operationSchedulerValidation();
        }
        if (test_section("async GET local"))
        {
            asyncGet();
        }
        if (test_section("async concurrent GETs"))
        {
            asyncConcurrentGets();
        }
        if (test_section("async download large"))
        {
            asyncDownloadLarge();
        }
        if (test_section("async upload pipeline"))
        {
            asyncUploadPipeline();
        }
    }

    struct TestServer
    {
        AsyncEventLoop&  loop;
        ServerConnection connections[8];
        HttpAsyncServer  server;
        uint16_t         port = 0;
        String           endpoint;
        AsyncLoopWakeUp  wakeUpStop;

        TestServer(AsyncEventLoop& loopValue) : loop(loopValue) { endpoint = String(StringEncoding::Ascii); }

        Result start(TestReport& testReport)
        {
            port = testReport.mapPort(6152);
            SC_TRY(server.init(Span<ServerConnection>(connections)));
            server.setDefaultKeepAlive(false);
            wakeUpStop.callback = [this](AsyncLoopWakeUp::Result& result)
            {
                (void)server.stop();
                result.reactivateRequest(false);
            };
            SC_TRY(wakeUpStop.start(loop));
            SC_TRY(server.start(loop, "127.0.0.1", port));
            SC_TRY(StringBuilder::format(endpoint, "http://127.0.0.1:{}", port));
            return Result(true);
        }

        Result scheduleStop() { return wakeUpStop.wakeUp(loop); }
    };

    template <size_t ResponseBytes, size_t NumResponseBuffers, size_t EventQueueSize, size_t HeaderBytes,
              size_t ScratchBytes>
    struct CoreOperationMemory
    {
        HttpClientResponseBuffer  responseBuffers[NumResponseBuffers];
        HttpClientOperationEvent  eventQueue[EventQueueSize];
        HttpClientOperationMemory memory;

        char responseMemory[ResponseBytes];
        char responseHeaders[HeaderBytes];
        char responseMetadata[4096];
        char backendScratch[ScratchBytes];

        CoreOperationMemory()
        {
            memory.responseBuffers      = {responseBuffers, NumResponseBuffers};
            memory.responseBufferMemory = {responseMemory, sizeof(responseMemory)};
            memory.eventQueue           = {eventQueue, EventQueueSize};
            memory.responseHeaders      = {responseHeaders, sizeof(responseHeaders)};
            memory.responseMetadata     = {responseMetadata, sizeof(responseMetadata)};
            memory.backendScratch       = {backendScratch, sizeof(backendScratch)};
        }
    };

    template <size_t ResponseBytes, size_t NumResponseBuffers, size_t EventQueueSize, size_t RequestWriteQueueSize,
              size_t HeaderBytes, size_t ScratchBytes>
    struct AsyncOperationMemory
    {
        HttpClientResponseBuffer     coreResponseBuffers[NumResponseBuffers];
        HttpClientOperationEvent     eventQueue[EventQueueSize];
        AsyncBufferView              asyncResponseBuffers[NumResponseBuffers];
        AsyncReadableStream::Request responseReadQueue[NumResponseBuffers];
        AsyncWritableStream::Request requestWriteQueue[RequestWriteQueueSize];
        HttpClientOperationMemory    coreMemory;

        HttpClientAsyncOperationMemoryT<AsyncStreams> asyncMemory;

        char responseMemory[ResponseBytes];
        char responseHeaders[HeaderBytes];
        char responseMetadata[4096];
        char backendScratch[ScratchBytes];

        AsyncOperationMemory()
        {
            coreMemory.responseBuffers      = {coreResponseBuffers, NumResponseBuffers};
            coreMemory.responseBufferMemory = {responseMemory, sizeof(responseMemory)};
            coreMemory.eventQueue           = {eventQueue, EventQueueSize};
            coreMemory.responseHeaders      = {responseHeaders, sizeof(responseHeaders)};
            coreMemory.responseMetadata     = {responseMetadata, sizeof(responseMetadata)};
            coreMemory.backendScratch       = {backendScratch, sizeof(backendScratch)};

            asyncMemory.responseBuffers      = {asyncResponseBuffers, NumResponseBuffers};
            asyncMemory.responseBufferMemory = {responseMemory, sizeof(responseMemory)};
            asyncMemory.responseReadQueue    = {responseReadQueue, NumResponseBuffers};
            asyncMemory.requestWriteQueue    = {requestWriteQueue, RequestWriteQueueSize};
        }
    };

    template <size_t BufferBytes, size_t NumBuffers>
    struct UploadBuffers
    {
        AsyncBufferView              buffers[NumBuffers];
        AsyncReadableStream::Request readQueue[NumBuffers];
        char                         memory[BufferBytes];
        AsyncBuffersPool             pool;

        UploadBuffers()
        {
            pool.setBuffers({buffers, NumBuffers});
            SC_ASSERT_RELEASE(
                AsyncBuffersPool::sliceInEqualParts({buffers, NumBuffers}, {memory, sizeof(memory)}, NumBuffers));
        }
    };

    struct PollResponseCollector final : public HttpClientOperationListener
    {
        Span<char> bodyBuffer;

        size_t bodyLength = 0;
        bool   completed  = false;
        Result finalRes   = Result(true);
        int    headCount  = 0;

        virtual void onResponseHead(HttpClientResponse&) override { headCount += 1; }

        virtual void onResponseBody(Span<const char> data) override
        {
            const size_t remaining = bodyBuffer.sizeInBytes() - bodyLength;
            const size_t toCopy    = data.sizeInBytes() < remaining ? data.sizeInBytes() : remaining;
            if (toCopy > 0)
            {
                memcpy(bodyBuffer.data() + bodyLength, data.data(), toCopy);
                bodyLength += toCopy;
            }
        }

        virtual void onResponseComplete() override { completed = true; }

        virtual void onError(Result error) override
        {
            completed = true;
            finalRes  = error;
        }
    };

    struct AsyncResponseCollector
    {
        AsyncClientOperation* operation = nullptr;
        Span<char>            bodyBuffer;

        size_t bodyLength = 0;
        bool   completed  = false;
        Result finalRes   = Result(true);
        int    headCount  = 0;

        void onHead(HttpClientResponse&) { headCount += 1; }

        void onData(AsyncBufferView::ID bufferID)
        {
            Span<const char> data;
            SC_ASSERT_RELEASE(operation->getResponseBodyStream().getBuffersPool().getReadableData(bufferID, data));
            const size_t remaining = bodyBuffer.sizeInBytes() - bodyLength;
            const size_t toCopy    = data.sizeInBytes() < remaining ? data.sizeInBytes() : remaining;
            if (toCopy > 0)
            {
                memcpy(bodyBuffer.data() + bodyLength, data.data(), toCopy);
                bodyLength += toCopy;
            }
        }

        void onEnd() { completed = true; }

        void onError(Result error)
        {
            completed = true;
            finalRes  = error;
        }
    };

    struct AsyncEndCollector
    {
        bool*   completed = nullptr;
        Result* finalRes  = nullptr;

        void onEnd() { *completed = true; }
        void onError(Result error)
        {
            *completed = true;
            *finalRes  = error;
        }
    };

    void initAndClose()
    {
        HttpClient client;
        SC_TEST_EXPECT(client.init());
        SC_TEST_EXPECT(client.init().isError(HttpClientResultCategory, HttpClientError::ClientAlreadyInitialized));

        CoreOperationMemory<64 * 1024, 8, 16, 4096, 16 * 1024> coreMemory;
        HttpClientOperation                                    operation;
        SC_TEST_EXPECT(operation.init(client, coreMemory.memory));
        SC_TEST_EXPECT(operation.init(client, coreMemory.memory)
                           .isError(HttpClientResultCategory, HttpClientError::OperationAlreadyInitialized));
        SC_TEST_EXPECT(operation.close());
        SC_TEST_EXPECT(operation.cancel().isError(HttpClientResultCategory, HttpClientError::OperationNotInitialized));
        SC_TEST_EXPECT(operation.poll(0).isError(HttpClientResultCategory, HttpClientError::OperationNotInitialized));
        HttpClientRequest  request;
        HttpClientResponse response;
        SC_TEST_EXPECT(operation.start(request, response)
                           .isError(HttpClientResultCategory, HttpClientError::OperationNotInitialized));

        AsyncEventLoop loop;
        SC_TEST_EXPECT(loop.create());

        AsyncOperationMemory<64 * 1024, 8, 16, 8, 4096, 16 * 1024> asyncMemory;
        AsyncClientOperation                                       asyncOperation;
        SC_TEST_EXPECT(asyncOperation.start(request, response)
                           .isError(HttpClientResultCategory, HttpClientError::AsyncNotInitialized));
        auto missingAsyncMemory            = asyncMemory.asyncMemory;
        missingAsyncMemory.responseBuffers = {};
        SC_TEST_EXPECT(asyncOperation.init(client, loop, asyncMemory.coreMemory, missingAsyncMemory)
                           .isError(HttpClientResultCategory, HttpClientError::AsyncResponseBuffersMissing));
        missingAsyncMemory                   = asyncMemory.asyncMemory;
        missingAsyncMemory.responseReadQueue = {};
        SC_TEST_EXPECT(asyncOperation.init(client, loop, asyncMemory.coreMemory, missingAsyncMemory)
                           .isError(HttpClientResultCategory, HttpClientError::AsyncResponseReadQueueMissing));
        missingAsyncMemory                   = asyncMemory.asyncMemory;
        missingAsyncMemory.requestWriteQueue = {};
        SC_TEST_EXPECT(asyncOperation.init(client, loop, asyncMemory.coreMemory, missingAsyncMemory)
                           .isError(HttpClientResultCategory, HttpClientError::AsyncRequestWriteQueueMissing));
        SC_TEST_EXPECT(asyncOperation.init(client, loop, {}, asyncMemory.asyncMemory)
                           .isError(HttpClientResultCategory, HttpClientError::ResponseBuffersMissing));
        SC_TEST_EXPECT(not asyncOperation.isInitialized());
        SC_TEST_EXPECT(asyncOperation.init(client, loop, asyncMemory.coreMemory, asyncMemory.asyncMemory));
        SC_TEST_EXPECT(asyncOperation.init(client, loop, asyncMemory.coreMemory, asyncMemory.asyncMemory)
                           .isError(HttpClientResultCategory, HttpClientError::AsyncAlreadyInitialized));

        request.body.framing = HttpClientRequestBody::SizedStream;
        SC_TEST_EXPECT(asyncOperation.start(request, response)
                           .isError(HttpClientResultCategory, HttpClientError::AsyncRequestBodyPoolMissing));

        bool              errorSeen = false;
        Result            forwarded(true);
        AsyncEndCollector errorCollector = {&errorSeen, &forwarded};
        const bool        errorListenerAdded =
            asyncOperation.getResponseBodyStream()
                .eventError.addListener<AsyncEndCollector, &AsyncEndCollector::onError>(errorCollector);
        SC_TEST_EXPECT(errorListenerAdded);
        char oversized[8193] = {};
        asyncOperation.onResponseBody({oversized, sizeof(oversized)});
        SC_TEST_EXPECT(errorSeen);
        SC_TEST_EXPECT(forwarded.isError(AsyncStreamsResultCategory, AsyncStreamsError::NoReusableBuffer));
        SC_TEST_EXPECT(asyncOperation.close());

        SC_TEST_EXPECT(client.close());
        SC_TEST_EXPECT(operation.init(client, coreMemory.memory)
                           .isError(HttpClientResultCategory, HttpClientError::OperationClientNotInitialized));
        SC_TEST_EXPECT(loop.close());

        const HttpClientCapabilities    capabilities       = HttpClient::getCapabilities();
        HttpClientCapabilities::Feature requiredFeatures[] = {HttpClientCapabilities::MultipleOperationsPerClient,
                                                              HttpClientCapabilities::FixedRequestBody};
        {
            HttpClient requiredClient;
            SC_TEST_EXPECT(requiredClient.init(requiredFeatures));
            SC_TEST_EXPECT(requiredClient.close());
        }
        {
            HttpClient requiredClient;
            SC_TEST_EXPECT(requiredClient.init(capabilities.backend, requiredFeatures));
            SC_TEST_EXPECT(requiredClient.close());
        }
        {
            HttpClient                      rejectedClient;
            HttpClientCapabilities::Feature unsupportedFeatures[] = {HttpClientCapabilities::ContentCodingPolicy};
            SC_TEST_EXPECT(not rejectedClient.init(unsupportedFeatures));
            SC_TEST_EXPECT(not rejectedClient.isInitialized());
            SC_TEST_EXPECT(rejectedClient.close());
        }
        {
            HttpClient rejectedClient;
            SC_TEST_EXPECT(not rejectedClient.init(static_cast<HttpClientCapabilities::Backend>(0xFF)));
            SC_TEST_EXPECT(not rejectedClient.isInitialized());
            SC_TEST_EXPECT(rejectedClient.close());
        }
    }

#if SC_PLATFORM_LINUX || SC_PLATFORM_NETBSD || SC_PLATFORM_FREEBSD || SC_PLATFORM_OPENBSD
    void libcurlRuntimeFixture(StringView fixture)
    {
        const bool available = fixture == "basic" or fixture == "tls" or fixture == "http2";
        const bool tls       = fixture == "tls";
        const bool http2     = fixture == "http2";
        SC_TEST_EXPECT(available or fixture == "missing" or fixture == "incomplete");
        HttpClientLibCurlLoader loader;
        SC_TEST_EXPECT(loader.init() == available);
        SC_TEST_EXPECT(loader.supportsFeature(CURL_VERSION_SSL) == tls);
        SC_TEST_EXPECT(loader.supportsFeature(CURL_VERSION_HTTP2) == http2);
        loader.close();
        SC_TEST_EXPECT(not loader.isValid());
        SC_TEST_EXPECT(not loader.supportsFeature(CURL_VERSION_SSL));
        SC_TEST_EXPECT(not loader.supportsFeature(CURL_VERSION_HTTP2));

        const auto capabilities = HttpClient::getCapabilities();
        SC_TEST_EXPECT(capabilities.backend == HttpClientCapabilities::LibCurl);
        SC_TEST_EXPECT(capabilities.tlsCustomCaPath == tls);
        SC_TEST_EXPECT(capabilities.protocolHttp2Required == http2);
        HttpClient client;
        const auto initialized = client.init(HttpClientCapabilities::LibCurl);
        if (available)
            SC_TEST_EXPECT(initialized);
        else
            SC_TEST_EXPECT(initialized.isError(HttpClientResultCategory, HttpClientError::RequiredBackendUnavailable));
        SC_TEST_EXPECT(client.isInitialized() == available);
        if (tls)
        {
            CoreOperationMemory<1024, 1, 2, 1024, 1024> memory;
            HttpClientOperation                         operation;
            HttpClientResponse                          response;
            HttpClientRequest                           request;
            request.url                            = "https://localhost/"_a8;
            request.options.tls.caCertificatesPath = "/test/ca.pem"_a8;
            SC_TEST_EXPECT(operation.init(client, memory.memory));
            SC_TEST_EXPECT(operation.start(request, response)
                               .isError(HttpClientResultCategory, HttpClientError::TransportConfigurationFailed));
            SC_TEST_EXPECT(not operation.isRequestInFlight());
            SC_TEST_EXPECT(operation.close());
        }
        SC_TEST_EXPECT(client.close());
    }
#endif

    void capabilities()
    {
        const HttpClientCapabilities capabilities = HttpClient::getCapabilities();

#if SC_PLATFORM_APPLE
        SC_TEST_EXPECT(capabilities.backend == HttpClientCapabilities::AppleURLSession);
        SC_TEST_EXPECT(capabilities.hasBackend(HttpClientCapabilities::AppleURLSession));
        SC_TEST_EXPECT(capabilities.requireBackend(HttpClientCapabilities::AppleURLSession));
        SC_TEST_EXPECT(strcmp(capabilities.getBackendName(), "apple-url-session") == 0);
        SC_TEST_EXPECT(strcmp(HttpClientCapabilities::getBackendName(capabilities.backend), "apple-url-session") == 0);
#elif SC_PLATFORM_LINUX || SC_PLATFORM_NETBSD || SC_PLATFORM_FREEBSD || SC_PLATFORM_OPENBSD
        SC_TEST_EXPECT(capabilities.backend == HttpClientCapabilities::LibCurl);
        SC_TEST_EXPECT(capabilities.hasBackend(HttpClientCapabilities::LibCurl));
        SC_TEST_EXPECT(capabilities.requireBackend(HttpClientCapabilities::LibCurl));
        SC_TEST_EXPECT(strcmp(capabilities.getBackendName(), "libcurl") == 0);
        SC_TEST_EXPECT(strcmp(HttpClientCapabilities::getBackendName(capabilities.backend), "libcurl") == 0);
#elif SC_PLATFORM_WINDOWS
        SC_TEST_EXPECT(capabilities.backend == HttpClientCapabilities::WinHttp);
        SC_TEST_EXPECT(capabilities.hasBackend(HttpClientCapabilities::WinHttp));
        SC_TEST_EXPECT(capabilities.requireBackend(HttpClientCapabilities::WinHttp));
        SC_TEST_EXPECT(strcmp(capabilities.getBackendName(), "winhttp") == 0);
        SC_TEST_EXPECT(strcmp(HttpClientCapabilities::getBackendName(capabilities.backend), "winhttp") == 0);
#else
        SC_TEST_EXPECT(capabilities.backend == HttpClientCapabilities::Unsupported);
        SC_TEST_EXPECT(capabilities.hasBackend(HttpClientCapabilities::Unsupported));
        SC_TEST_EXPECT(capabilities.requireBackend(HttpClientCapabilities::Unsupported));
        SC_TEST_EXPECT(strcmp(capabilities.getBackendName(), "unsupported") == 0);
        SC_TEST_EXPECT(strcmp(HttpClientCapabilities::getBackendName(capabilities.backend), "unsupported") == 0);
#endif
        SC_TEST_EXPECT(not capabilities.hasBackend(static_cast<HttpClientCapabilities::Backend>(0xFF)));
        SC_TEST_EXPECT(capabilities.requireBackend(static_cast<HttpClientCapabilities::Backend>(0xFF))
                           .isError(HttpClientResultCategory, HttpClientError::RequiredBackendUnavailable));

        SC_TEST_EXPECT(
            strcmp(HttpClientCapabilities::getFeatureName(HttpClientCapabilities::MultipleOperationsPerClient),
                   "multiple-operations-per-client") == 0);
        SC_TEST_EXPECT(
            strcmp(HttpClientCapabilities::getFeatureName(HttpClientCapabilities::ProxyHttp), "proxy-http") == 0);
        SC_TEST_EXPECT(strcmp(HttpClientCapabilities::getFeatureName(HttpClientCapabilities::ContentCodingPolicy),
                              "content-coding-policy") == 0);
        SC_TEST_EXPECT(
            strcmp(HttpClientCapabilities::getFeatureName(static_cast<HttpClientCapabilities::Feature>(0xFF)),
                   "unknown") == 0);

        if (capabilities.backend == HttpClientCapabilities::Unsupported)
        {
            SC_TEST_EXPECT(not capabilities.multipleOperationsPerClient);
            SC_TEST_EXPECT(not capabilities.fixedRequestBody);
            SC_TEST_EXPECT(not capabilities.sizedStreamRequestBody);
            SC_TEST_EXPECT(not capabilities.chunkedStreamRequestBody);
            SC_TEST_EXPECT(not capabilities.redirectPolicy);
            SC_TEST_EXPECT(not capabilities.supports(HttpClientCapabilities::MultipleOperationsPerClient));
            SC_TEST_EXPECT(not capabilities.supports(HttpClientCapabilities::ContentCodingPolicy));
            return;
        }

        SC_TEST_EXPECT(capabilities.multipleOperationsPerClient);
        SC_TEST_EXPECT(capabilities.fixedRequestBody);
        SC_TEST_EXPECT(capabilities.sizedStreamRequestBody);
        SC_TEST_EXPECT(capabilities.chunkedStreamRequestBody);
        SC_TEST_EXPECT(capabilities.redirectPolicy);
        SC_TEST_EXPECT(not capabilities.contentCodingPolicy);
        SC_TEST_EXPECT(capabilities.supports(HttpClientCapabilities::MultipleOperationsPerClient));
        SC_TEST_EXPECT(capabilities.supports(HttpClientCapabilities::FixedRequestBody));
        SC_TEST_EXPECT(capabilities.supports(HttpClientCapabilities::SizedStreamRequestBody));
        SC_TEST_EXPECT(capabilities.supports(HttpClientCapabilities::ChunkedStreamRequestBody));
        SC_TEST_EXPECT(capabilities.supports(HttpClientCapabilities::RedirectPolicy));
        SC_TEST_EXPECT(not capabilities.supports(HttpClientCapabilities::ContentCodingPolicy));
        HttpClientCapabilities::Feature commonRequired[] = {HttpClientCapabilities::MultipleOperationsPerClient,
                                                            HttpClientCapabilities::FixedRequestBody,
                                                            HttpClientCapabilities::RedirectPolicy};
        SC_TEST_EXPECT(capabilities.supportsAll(commonRequired));
        SC_TEST_EXPECT(capabilities.requireFeatures(commonRequired));
        HttpClientCapabilities::Feature http2PreferredRequired[] = {HttpClientCapabilities::ProtocolHttp2Preferred};
        SC_TEST_EXPECT(capabilities.supportsAll(http2PreferredRequired) == capabilities.protocolHttp2Preferred);
        if (capabilities.protocolHttp2Preferred)
        {
            SC_TEST_EXPECT(capabilities.requireFeatures(http2PreferredRequired));
        }
        else
        {
            SC_TEST_EXPECT(capabilities.requireFeatures(http2PreferredRequired)
                               .isError(HttpClientResultCategory, HttpClientError::RequiredFeatureUnsupported));
        }
        HttpClientCapabilities::Feature unsupportedRequired[] = {HttpClientCapabilities::ContentCodingPolicy};
        SC_TEST_EXPECT(not capabilities.supportsAll(unsupportedRequired));
        SC_TEST_EXPECT(capabilities.requireFeatures(unsupportedRequired)
                           .isError(HttpClientResultCategory, HttpClientError::RequiredFeatureUnsupported));

        {
            HttpClientCapabilities unavailable;
            auto                   expectUnsupported = [&](HttpClientRequestOptions options, HttpClientError error)
            { SC_TEST_EXPECT(unavailable.requireRequestOptions(options).isError(HttpClientResultCategory, error)); };
            HttpClientRequestOptions options;
            options.redirect.mode = HttpClientRequestRedirectOptions::FollowAll;
            expectUnsupported(options, HttpClientError::RedirectPolicyUnsupported);
            options                     = {};
            options.protocol.preference = HttpClientRequestProtocolOptions::Http11Only;
            expectUnsupported(options, HttpClientError::Http11OnlyUnsupported);
            options.protocol.preference = HttpClientRequestProtocolOptions::Http2Preferred;
            expectUnsupported(options, HttpClientError::Http2PreferredUnsupported);
            options.protocol.preference = HttpClientRequestProtocolOptions::Http2Required;
            expectUnsupported(options, HttpClientError::Http2RequiredUnsupported);
            options                = {};
            options.tls.verifyPeer = false;
            expectUnsupported(options, HttpClientError::TlsDisablePeerVerificationUnsupported);
            options                        = {};
            options.tls.caCertificatesPath = "/tmp/ca.pem"_a8;
            expectUnsupported(options, HttpClientError::TlsCustomCaPathUnsupported);
            options            = {};
            options.proxy.mode = HttpClientRequestProxyOptions::NoProxy;
            expectUnsupported(options, HttpClientError::NoProxyPolicyUnsupported);
            options.proxy.mode = HttpClientRequestProxyOptions::Http;
            options.proxy.url  = "http://127.0.0.1:1"_a8;
            expectUnsupported(options, HttpClientError::HttpProxyPolicyUnsupported);
            unavailable.proxyHttp       = true;
            options.proxy.authorization = "Basic dGVzdA=="_a8;
            expectUnsupported(options, HttpClientError::ProxyAuthorizationUnsupported);
            unavailable.proxyAuthorization = true;
            options.proxy.bypassList       = "127.0.0.1"_a8;
            expectUnsupported(options, HttpClientError::ProxyBypassListUnsupported);
        }

        {
            HttpClientRequestOptions options;
            SC_TEST_EXPECT(capabilities.supportsRequestOptions(options));
            SC_TEST_EXPECT(capabilities.requireRequestOptions(options));
        }
        {
            HttpClientRequestOptions options;
            options.redirect.mode = HttpClientRequestRedirectOptions::FollowAll;
            SC_TEST_EXPECT(capabilities.supportsRequestOptions(options) == capabilities.redirectPolicy);
            SC_TEST_EXPECT(static_cast<bool>(capabilities.requireRequestOptions(options)) ==
                           capabilities.redirectPolicy);
        }
        {
            HttpClientRequestOptions options;
            options.protocol.preference = HttpClientRequestProtocolOptions::Http2Preferred;
            SC_TEST_EXPECT(capabilities.supportsRequestOptions(options) == capabilities.protocolHttp2Preferred);
            SC_TEST_EXPECT(static_cast<bool>(capabilities.requireRequestOptions(options)) ==
                           capabilities.protocolHttp2Preferred);
        }
        {
            HttpClientRequestOptions options;
            options.protocol.preference = HttpClientRequestProtocolOptions::Http2Required;
            SC_TEST_EXPECT(capabilities.supportsRequestOptions(options) == capabilities.protocolHttp2Required);
            SC_TEST_EXPECT(static_cast<bool>(capabilities.requireRequestOptions(options)) ==
                           capabilities.protocolHttp2Required);
        }
        {
            HttpClientRequestOptions options;
            options.tls.verifyPeer = false;
            SC_TEST_EXPECT(capabilities.supportsRequestOptions(options) == capabilities.tlsDisablePeerVerification);
            SC_TEST_EXPECT(static_cast<bool>(capabilities.requireRequestOptions(options)) ==
                           capabilities.tlsDisablePeerVerification);
        }
        {
            HttpClientRequestOptions options;
            options.protocol.preference = static_cast<HttpClientRequestProtocolOptions::Preference>(0xFF);
            SC_TEST_EXPECT(not capabilities.supportsRequestOptions(options));
            SC_TEST_EXPECT(not capabilities.requireRequestOptions(options));
        }
        {
            HttpClientRequestOptions options;
            options.proxy.mode = static_cast<HttpClientRequestProxyOptions::Mode>(0xFF);
            SC_TEST_EXPECT(not capabilities.supportsRequestOptions(options));
            SC_TEST_EXPECT(not capabilities.requireRequestOptions(options));
        }
        {
            static const char BadCaPath[] = {'/', 't', 'm', 'p', '/', 's', 'c', '\0', 'c', 'a'};

            HttpClientRequestOptions options;
            options.tls.caCertificatesPath = {{BadCaPath, sizeof(BadCaPath)}, false, StringEncoding::Ascii};
            SC_TEST_EXPECT(not capabilities.supportsRequestOptions(options));
            SC_TEST_EXPECT(not capabilities.requireRequestOptions(options));

            HttpClientRequest request;
            request.url                            = "https://127.0.0.1:1/preflight"_a8;
            request.options.tls.caCertificatesPath = options.tls.caCertificatesPath;
            SC_TEST_EXPECT(not request.validate());
        }

#if SC_PLATFORM_APPLE
        SC_TEST_EXPECT(not capabilities.protocolHttp11Only);
        SC_TEST_EXPECT(not capabilities.protocolHttp2Required);
        SC_TEST_EXPECT(not capabilities.tlsDisablePeerVerification);
        SC_TEST_EXPECT(not capabilities.tlsCustomCaPath);
        SC_TEST_EXPECT(not capabilities.proxyNoProxy);
        SC_TEST_EXPECT(not capabilities.proxyHttp);
        SC_TEST_EXPECT(not capabilities.proxyAuthorization);
        SC_TEST_EXPECT(not capabilities.proxyBypassList);
        SC_TEST_EXPECT(not capabilities.supports(HttpClientCapabilities::ProtocolHttp11Only));
        SC_TEST_EXPECT(not capabilities.supports(HttpClientCapabilities::ProtocolHttp2Required));
        SC_TEST_EXPECT(not capabilities.supports(HttpClientCapabilities::ProxyHttp));
        SC_TEST_EXPECT(not capabilities.supports(HttpClientCapabilities::ProxyAuthorization));
        SC_TEST_EXPECT(not capabilities.supports(HttpClientCapabilities::ProxyBypassList));
#elif SC_PLATFORM_LINUX || SC_PLATFORM_NETBSD || SC_PLATFORM_FREEBSD || SC_PLATFORM_OPENBSD
        HttpClientLibCurlLoader curl;
        SC_TEST_EXPECT(curl.init());
        const bool curlSupportsHttp2 = curl.supportsFeature(CURL_VERSION_HTTP2);
        const bool curlSupportsTls   = curl.supportsFeature(CURL_VERSION_SSL);
        curl.close();

        SC_TEST_EXPECT(capabilities.protocolHttp11Only);
        SC_TEST_EXPECT(capabilities.protocolHttp2Preferred == curlSupportsHttp2);
        SC_TEST_EXPECT(capabilities.protocolHttp2Required == curlSupportsHttp2);
        SC_TEST_EXPECT(capabilities.tlsDisablePeerVerification == curlSupportsTls);
        SC_TEST_EXPECT(capabilities.tlsCustomCaPath == curlSupportsTls);
        SC_TEST_EXPECT(capabilities.proxyNoProxy);
        SC_TEST_EXPECT(capabilities.proxyHttp);
        SC_TEST_EXPECT(capabilities.proxyAuthorization);
        SC_TEST_EXPECT(capabilities.proxyBypassList);
        SC_TEST_EXPECT(capabilities.supports(HttpClientCapabilities::ProtocolHttp11Only));
        SC_TEST_EXPECT(capabilities.supports(HttpClientCapabilities::ProtocolHttp2Preferred) == curlSupportsHttp2);
        SC_TEST_EXPECT(capabilities.supports(HttpClientCapabilities::ProtocolHttp2Required) == curlSupportsHttp2);
        SC_TEST_EXPECT(capabilities.supports(HttpClientCapabilities::TlsDisablePeerVerification) == curlSupportsTls);
        SC_TEST_EXPECT(capabilities.supports(HttpClientCapabilities::TlsCustomCaPath) == curlSupportsTls);
        SC_TEST_EXPECT(capabilities.supports(HttpClientCapabilities::ProxyHttp));
        SC_TEST_EXPECT(capabilities.supports(HttpClientCapabilities::ProxyAuthorization));
        SC_TEST_EXPECT(capabilities.supports(HttpClientCapabilities::ProxyBypassList));
#elif SC_PLATFORM_WINDOWS
        SC_TEST_EXPECT(capabilities.protocolHttp11Only);
        SC_TEST_EXPECT(capabilities.protocolHttp2Required);
        SC_TEST_EXPECT(capabilities.tlsDisablePeerVerification);
        SC_TEST_EXPECT(not capabilities.tlsCustomCaPath);
        SC_TEST_EXPECT(capabilities.proxyNoProxy);
        SC_TEST_EXPECT(capabilities.proxyHttp);
        SC_TEST_EXPECT(capabilities.proxyAuthorization);
        SC_TEST_EXPECT(capabilities.proxyBypassList);
        SC_TEST_EXPECT(capabilities.supports(HttpClientCapabilities::ProtocolHttp11Only));
        SC_TEST_EXPECT(capabilities.supports(HttpClientCapabilities::ProtocolHttp2Required));
        SC_TEST_EXPECT(not capabilities.supports(HttpClientCapabilities::TlsCustomCaPath));
        SC_TEST_EXPECT(capabilities.supports(HttpClientCapabilities::ProxyHttp));
        SC_TEST_EXPECT(capabilities.supports(HttpClientCapabilities::ProxyAuthorization));
        SC_TEST_EXPECT(capabilities.supports(HttpClientCapabilities::ProxyBypassList));
#endif
    }

    void requestPolicyNames()
    {
        {
            HttpClientRequest request;
            request.method = HttpClientRequest::HttpPOST;
            SC_TEST_EXPECT(strcmp(request.getMethodName(), "POST") == 0);
            SC_TEST_EXPECT(strcmp(HttpClientRequest::getMethodName(HttpClientRequest::HttpGET), "GET") == 0);
            SC_TEST_EXPECT(strcmp(HttpClientRequest::getMethodName(HttpClientRequest::HttpPUT), "PUT") == 0);
            SC_TEST_EXPECT(strcmp(HttpClientRequest::getMethodName(HttpClientRequest::HttpHEAD), "HEAD") == 0);
            SC_TEST_EXPECT(strcmp(HttpClientRequest::getMethodName(HttpClientRequest::HttpDELETE), "DELETE") == 0);
            SC_TEST_EXPECT(strcmp(HttpClientRequest::getMethodName(HttpClientRequest::HttpPATCH), "PATCH") == 0);
            SC_TEST_EXPECT(strcmp(HttpClientRequest::getMethodName(HttpClientRequest::HttpOPTIONS), "OPTIONS") == 0);
            SC_TEST_EXPECT(
                strcmp(HttpClientRequest::getMethodName(static_cast<HttpClientRequest::Method>(0xFF)), "UNKNOWN") == 0);
        }
        {
            HttpClientRequestBody body;
            body.framing = HttpClientRequestBody::ChunkedStream;
            SC_TEST_EXPECT(strcmp(body.getFramingName(), "chunked-stream") == 0);
            SC_TEST_EXPECT(
                strcmp(HttpClientRequestBody::getFramingName(HttpClientRequestBody::FixedSize), "fixed-size") == 0);
            SC_TEST_EXPECT(
                strcmp(HttpClientRequestBody::getFramingName(HttpClientRequestBody::SizedStream), "sized-stream") == 0);
            SC_TEST_EXPECT(
                strcmp(HttpClientRequestBody::getFramingName(static_cast<HttpClientRequestBody::Framing>(0xFF)),
                       "unknown") == 0);
        }
        {
            HttpClientRequestRedirectOptions redirect;
            redirect.mode = HttpClientRequestRedirectOptions::FollowAll;
            SC_TEST_EXPECT(strcmp(redirect.getModeName(), "follow-all") == 0);
            SC_TEST_EXPECT(
                strcmp(HttpClientRequestRedirectOptions::getModeName(HttpClientRequestRedirectOptions::NoRedirects),
                       "no-redirects") == 0);
            SC_TEST_EXPECT(
                strcmp(HttpClientRequestRedirectOptions::getModeName(HttpClientRequestRedirectOptions::FollowGetHead),
                       "follow-get-head") == 0);
            SC_TEST_EXPECT(strcmp(HttpClientRequestRedirectOptions::getModeName(
                                      static_cast<HttpClientRequestRedirectOptions::Mode>(0xFF)),
                                  "unknown") == 0);
        }
        {
            HttpClientRequestProtocolOptions protocol;
            protocol.preference = HttpClientRequestProtocolOptions::Http2Preferred;
            SC_TEST_EXPECT(strcmp(protocol.getPreferenceName(), "h2-preferred") == 0);
            SC_TEST_EXPECT(
                strcmp(HttpClientRequestProtocolOptions::getPreferenceName(HttpClientRequestProtocolOptions::Default),
                       "default") == 0);
            SC_TEST_EXPECT(strcmp(HttpClientRequestProtocolOptions::getPreferenceName(
                                      HttpClientRequestProtocolOptions::Http11Only),
                                  "http/1.1-only") == 0);
            SC_TEST_EXPECT(strcmp(HttpClientRequestProtocolOptions::getPreferenceName(
                                      HttpClientRequestProtocolOptions::Http2Required),
                                  "h2-required") == 0);
            SC_TEST_EXPECT(strcmp(HttpClientRequestProtocolOptions::getPreferenceName(
                                      static_cast<HttpClientRequestProtocolOptions::Preference>(0xFF)),
                                  "unknown") == 0);
        }
        {
            HttpClientRequestProxyOptions proxy;
            proxy.mode = HttpClientRequestProxyOptions::NoProxy;
            SC_TEST_EXPECT(strcmp(proxy.getModeName(), "no-proxy") == 0);
            SC_TEST_EXPECT(strcmp(HttpClientRequestProxyOptions::getModeName(HttpClientRequestProxyOptions::Default),
                                  "default") == 0);
            SC_TEST_EXPECT(
                strcmp(HttpClientRequestProxyOptions::getModeName(HttpClientRequestProxyOptions::Http), "http") == 0);
            SC_TEST_EXPECT(strcmp(HttpClientRequestProxyOptions::getModeName(
                                      static_cast<HttpClientRequestProxyOptions::Mode>(0xFF)),
                                  "unknown") == 0);
        }
    }

    void backendPolicyPreflight()
    {
        const HttpClientCapabilities capabilities = HttpClient::getCapabilities();

        HttpClient client;
        SC_TEST_EXPECT(client.init());

        CoreOperationMemory<64 * 1024, 8, 16, 4096, 16 * 1024> memory;
        HttpClientOperation                                    operation;
        SC_TEST_EXPECT(operation.init(client, memory.memory));

        auto expectRejected = [&](HttpClientRequest& request, HttpClientError expectedError)
        {
            HttpClientResponse response;
            request.url                               = "https://127.0.0.1:1/preflight"_a8;
            request.options.timeouts.requestTimeoutMs = 1;
            SC_TEST_EXPECT(operation.start(request, response).isError(HttpClientResultCategory, expectedError));
            SC_TEST_EXPECT(not operation.isRequestInFlight());
        };

        if (not capabilities.protocolHttp11Only)
        {
            HttpClientRequest request;
            request.options.protocol.preference = HttpClientRequestProtocolOptions::Http11Only;
            expectRejected(request, HttpClientError::Http11OnlyUnsupported);
        }
        if (not capabilities.protocolHttp2Required)
        {
            HttpClientRequest request;
            request.options.protocol.preference = HttpClientRequestProtocolOptions::Http2Required;
            expectRejected(request, HttpClientError::Http2RequiredUnsupported);
        }
        if (not capabilities.protocolHttp2Preferred)
        {
            HttpClientRequest request;
            request.options.protocol.preference = HttpClientRequestProtocolOptions::Http2Preferred;
            expectRejected(request, HttpClientError::Http2PreferredUnsupported);
        }
        if (not capabilities.tlsDisablePeerVerification)
        {
            HttpClientRequest request;
            request.options.tls.verifyPeer = false;
            expectRejected(request, HttpClientError::TlsDisablePeerVerificationUnsupported);
        }
        if (not capabilities.tlsCustomCaPath)
        {
            HttpClientRequest request;
            request.options.tls.caCertificatesPath = "/tmp/sc-http-client-test-ca.pem"_a8;
            expectRejected(request, HttpClientError::TlsCustomCaPathUnsupported);
        }
        if (not capabilities.proxyNoProxy)
        {
            HttpClientRequest request;
            request.options.proxy.mode = HttpClientRequestProxyOptions::NoProxy;
            expectRejected(request, HttpClientError::NoProxyPolicyUnsupported);
        }
        if (not capabilities.proxyHttp)
        {
            HttpClientRequest request;
            request.options.proxy.mode = HttpClientRequestProxyOptions::Http;
            request.options.proxy.url  = "http://127.0.0.1:1"_a8;
            expectRejected(request, HttpClientError::HttpProxyPolicyUnsupported);
        }

        SC_TEST_EXPECT(operation.close());
        SC_TEST_EXPECT(client.close());
    }

    void operationMemoryValidation()
    {
        HttpClient client;
        SC_TEST_EXPECT(client.init());

        HttpClientResponseBuffer responseBuffers[2] = {};
        HttpClientOperationEvent eventQueue[2]      = {};
        char                     responseHeaders[64];
        char                     responseMetadata[64];
        char                     tinyResponseMetadata[4];
        char                     responseMemory[2];
        char                     singleResponseBuffer[1];

        {
            HttpClientOperationMemory memory;
            HttpClientOperation       operation;
            SC_TEST_EXPECT(operation.init(client, memory)
                               .isError(HttpClientResultCategory, HttpClientError::ResponseBuffersMissing));
            SC_TEST_EXPECT(not operation.isInitialized());
        }
        {
            HttpClientOperationMemory memory;
            memory.responseBuffers  = {responseBuffers, 2};
            memory.eventQueue       = {eventQueue, 2};
            memory.responseHeaders  = {responseHeaders, sizeof(responseHeaders)};
            memory.responseMetadata = {responseMetadata, sizeof(responseMetadata)};

            HttpClientOperation operation;
            SC_TEST_EXPECT(
                operation.init(client, memory).isError(HttpClientResultCategory, HttpClientError::ResponseBufferEmpty));
            SC_TEST_EXPECT(not operation.isInitialized());
        }
        {
            HttpClientOperationMemory memory;
            memory.responseBuffers      = {responseBuffers, 2};
            memory.responseBufferMemory = {singleResponseBuffer, sizeof(singleResponseBuffer)};
            memory.eventQueue           = {eventQueue, 2};
            memory.responseHeaders      = {responseHeaders, sizeof(responseHeaders)};
            memory.responseMetadata     = {responseMetadata, sizeof(responseMetadata)};

            HttpClientOperation operation;
            SC_TEST_EXPECT(operation.init(client, memory)
                               .isError(HttpClientResultCategory, HttpClientError::ResponseBufferMemoryTooSmall));
            SC_TEST_EXPECT(not operation.isInitialized());
        }
        {
            HttpClientOperationMemory memory;
            memory.responseBuffers      = {responseBuffers, 2};
            memory.responseBufferMemory = {responseMemory, sizeof(responseMemory)};
            memory.responseHeaders      = {responseHeaders, sizeof(responseHeaders)};
            memory.responseMetadata     = {responseMetadata, sizeof(responseMetadata)};

            HttpClientOperation operation;
            SC_TEST_EXPECT(operation.init(client, memory)
                               .isError(HttpClientResultCategory, HttpClientError::OperationEventQueueMissing));
            memory.eventQueue      = {eventQueue, 2};
            memory.responseHeaders = {};
            SC_TEST_EXPECT(operation.init(client, memory)
                               .isError(HttpClientResultCategory, HttpClientError::OperationResponseHeadersMissing));
            memory.responseHeaders  = {responseHeaders, sizeof(responseHeaders)};
            memory.responseMetadata = {};
            SC_TEST_EXPECT(operation.init(client, memory)
                               .isError(HttpClientResultCategory, HttpClientError::OperationResponseMetadataMissing));
        }
        {
            HttpClientOperationMemory memory;
            memory.responseBuffers      = {responseBuffers, 2};
            memory.responseBufferMemory = {responseMemory, sizeof(responseMemory)};
            memory.eventQueue           = {eventQueue, 2};
            memory.responseHeaders      = {responseHeaders, sizeof(responseHeaders)};
            memory.responseMetadata     = {responseMetadata, sizeof(responseMetadata)};

            HttpClientOperation operation;
            SC_TEST_EXPECT(operation.init(client, memory));
            SC_TEST_EXPECT(operation.isInitialized());

            size_t     bufferIndex = 0;
            Span<char> data;
            SC_TEST_EXPECT(operation.allocateResponseBuffer(3, bufferIndex, data)
                               .isError(HttpClientResultCategory, HttpClientError::ResponseBufferCapacityInsufficient));
            SC_TEST_EXPECT(operation.allocateResponseBuffer(1, bufferIndex, data)
                               .isError(HttpClientResultCategory, HttpClientError::RequestCancelled));
            SC_TEST_EXPECT(operation.copyResponseEffectiveUrl("abc"_a8).isError(
                HttpClientResultCategory, HttpClientError::OperationResponseMissing));

            HttpClientOperationEvent invalidEvent;
            invalidEvent.type        = HttpClientOperationEvent::Type::ResponseData;
            invalidEvent.bufferIndex = 2;
            SC_TEST_EXPECT(operation.enqueueEvent(invalidEvent));
            SC_TEST_EXPECT(
                operation.poll(0).isError(HttpClientResultCategory, HttpClientError::ResponseBufferIndexInvalid));
            SC_TEST_EXPECT(operation.close());
        }
        {
            HttpClientOperationMemory memory;
            memory.responseBuffers      = {responseBuffers, 2};
            memory.responseBufferMemory = {responseMemory, sizeof(responseMemory)};
            memory.eventQueue           = {eventQueue, 2};
            memory.responseHeaders      = {responseHeaders, sizeof(responseHeaders)};
            memory.responseMetadata     = {tinyResponseMetadata, sizeof(tinyResponseMetadata)};

            HttpClientRequest  request;
            HttpClientResponse response;
            request.url = "http://127.0.0.1/metadata-overflow"_a8;

            HttpClientOperation operation;
            SC_TEST_EXPECT(operation.init(client, memory));
            SC_TEST_EXPECT(operation.start(request, response, nullptr)
                               .isError(HttpClientResultCategory, HttpClientError::ResponseMetadataTooSmall));
            SC_TEST_EXPECT(not operation.isRequestInFlight());
            SC_TEST_EXPECT(operation.close());
        }

        SC_TEST_EXPECT(client.close());
    }

    template <typename Respond, typename ExecuteClient>
    void runBlockingScenario(Respond respond, ExecuteClient executeClient)
    {
        AsyncEventLoop loop;
        SC_TEST_EXPECT(loop.create());
        TestServer server(loop);
        SC_TEST_EXPECT(server.start(report));
        server.server.onRequest = respond;

        struct WorkerContext
        {
            TestServer*    server;
            ExecuteClient* execute;
        } context{&server, &executeClient};

        Thread clientThread;
        SC_TEST_EXPECT(clientThread.start(
            [this, &context](Thread&)
            {
                HttpClient client;
                SC_TEST_EXPECT(client.init());
                (*context.execute)(context.server->endpoint.view());
                SC_TEST_EXPECT(client.close());
                SC_TEST_EXPECT(context.server->scheduleStop());
            }));
        SC_TEST_EXPECT(loop.run());
        (void)clientThread.join();
        SC_TEST_EXPECT(server.server.close());
        SC_TEST_EXPECT(loop.close());
    }

    void blockingGet()
    {
        runBlockingScenario(
            [this](HttpConnection& client)
            {
                SC_TEST_EXPECT(client.request.getParser().method == HttpParser::Method::HttpGET);
                SC_TEST_EXPECT(client.response.startResponse(200));
                SC_TEST_EXPECT(client.response.addHeader("Content-Length"_a8, "9"_a8));
                SC_TEST_EXPECT(client.response.sendHeaders());
                SC_TEST_EXPECT(client.response.getWritableStream().write("Hello GET"));
                SC_TEST_EXPECT(client.response.end());
            },
            [this](StringView endpoint)
            {
                CoreOperationMemory<64 * 1024, 8, 16, 4096, 16 * 1024> memory;

                HttpClientRequest  request;
                HttpClientResponse response;
                char               body[1024] = {};
                size_t             bodyLength = 0;

                request.url = endpoint;
                SC_TEST_EXPECT(
                    HttpClient::executeBlocking(request, response, {body, sizeof(body)}, bodyLength, memory.memory));
                SC_TEST_EXPECT(response.statusCode == 200);
                SC_TEST_EXPECT(StringView({body, bodyLength}, false, StringEncoding::Ascii) == "Hello GET");
            });
    }

    void httpsAndHttp2LocalFixture()
    {
#if SC_COMPILER_MSVC
#pragma warning(push)
#pragma warning(disable : 4996) // getenv
#endif
        const char* url       = ::getenv("SC_TEST_HTTP_TLS_URL");
        const char* ca        = ::getenv("SC_TEST_HTTP_TLS_CA");
        const char* badCa     = ::getenv("SC_TEST_HTTP_TLS_BAD_CA");
        const char* wrongHost = ::getenv("SC_TEST_HTTP_TLS_WRONG_HOST_URL");
#if SC_COMPILER_MSVC
#pragma warning(pop)
#endif
        if (not url and not ca and not badCa and not wrongHost)
        {
            report.console.printLine("Skipping TLS/HTTP2 transfer fixture: fixture environment is not configured");
            return;
        }
        SC_TEST_EXPECT(url and ca and badCa and wrongHost);
        if (not url or not ca or not badCa or not wrongHost)
            return;

        HttpClient client;
        SC_TEST_EXPECT(client.init());
        const HttpClientCapabilities capabilities = HttpClient::getCapabilities();
        SC_TEST_EXPECT(capabilities.tlsCustomCaPath and capabilities.protocolHttp2Required);

        CoreOperationMemory<64 * 1024, 8, 16, 4096, 16 * 1024> memory;

        HttpClientRequest  request;
        HttpClientResponse response;

        char   body[1024] = {};
        size_t bodyLength = 0;

        request.url = StringSpan::fromNullTerminated(url, StringEncoding::Utf8);

        request.options.tls.caCertificatesPath    = StringSpan::fromNullTerminated(ca, StringEncoding::Utf8);
        request.options.protocol.preference       = HttpClientRequestProtocolOptions::Http2Required;
        request.options.timeouts.requestTimeoutMs = 5000;
        request.options.proxy.mode                = HttpClientRequestProxyOptions::NoProxy;
        SC_TEST_EXPECT(HttpClient::executeBlocking(request, response, {body, sizeof(body)}, bodyLength, memory.memory));
        SC_TEST_EXPECT(response.statusCode == 200);
        SC_TEST_EXPECT(response.isHttp2());
        SC_TEST_EXPECT(StringView({body, bodyLength}, false, StringEncoding::Ascii) == "filc-tls-http2");

        request.options.tls.caCertificatesPath = StringSpan::fromNullTerminated(badCa, StringEncoding::Utf8);

        bodyLength = 0;
        SC_TEST_EXPECT(HttpClient::executeBlocking(request, response, {body, sizeof(body)}, bodyLength, memory.memory)
                           .isError(HttpClientResultCategory, HttpClientError::TransportFailed));
        SC_TEST_EXPECT(bodyLength == 0);
        SC_TEST_EXPECT(response.statusCode == 0);

        request.url = StringSpan::fromNullTerminated(wrongHost, StringEncoding::Utf8);

        request.options.tls.caCertificatesPath = StringSpan::fromNullTerminated(ca, StringEncoding::Utf8);

        bodyLength = 0;
        SC_TEST_EXPECT(HttpClient::executeBlocking(request, response, {body, sizeof(body)}, bodyLength, memory.memory)
                           .isError(HttpClientResultCategory, HttpClientError::TransportFailed));
        SC_TEST_EXPECT(bodyLength == 0);
        SC_TEST_EXPECT(response.statusCode == 0);
        SC_TEST_EXPECT(client.close());
    }

    void blockingResponseBufferOverflow()
    {
        runBlockingScenario(
            [this](HttpConnection& client)
            {
                SC_TEST_EXPECT(client.response.startResponse(200));
                SC_TEST_EXPECT(client.response.addHeader("Content-Length"_a8, "9"_a8));
                SC_TEST_EXPECT(client.response.sendHeaders());
                SC_TEST_EXPECT(client.response.getWritableStream().write("Hello GET"));
                SC_TEST_EXPECT(client.response.end());
            },
            [this](StringView endpoint)
            {
                CoreOperationMemory<64 * 1024, 8, 16, 4096, 16 * 1024> memory;

                HttpClientRequest  request;
                HttpClientResponse response;
                char               body[4]    = {};
                size_t             bodyLength = 0;

                request.url = endpoint;
                SC_TEST_EXPECT(
                    HttpClient::executeBlocking(request, response, {body, sizeof(body)}, bodyLength, memory.memory)
                        .isError(HttpClientResultCategory, HttpClientError::BlockingResponseBodyBufferTooSmall));
                SC_TEST_EXPECT(bodyLength == sizeof(body));
                SC_TEST_EXPECT(StringView({body, bodyLength}, false, StringEncoding::Ascii) == "Hell");
            });
    }

    void blockingResponseHeaderBufferOverflow()
    {
        runBlockingScenario(
            [this](HttpConnection& client)
            {
                SC_TEST_EXPECT(client.response.startResponse(200));
                SC_TEST_EXPECT(client.response.addHeader("X-Large-Header"_a8,
                                                         "abcdefghijklmnopqrstuvwxyzabcdefghijklmnopqrstuvwxyz"_a8));
                SC_TEST_EXPECT(client.response.addHeader("Content-Length"_a8, "2"_a8));
                SC_TEST_EXPECT(client.response.sendHeaders());
                SC_TEST_EXPECT(client.response.getWritableStream().write("OK"));
                SC_TEST_EXPECT(client.response.end());
            },
            [this](StringView endpoint)
            {
                CoreOperationMemory<64 * 1024, 8, 16, 24, 16 * 1024> memory;

                HttpClientRequest  request;
                HttpClientResponse response;
                char               body[16]   = {};
                size_t             bodyLength = 0;

                request.url = endpoint;
                SC_TEST_EXPECT(
                    HttpClient::executeBlocking(request, response, {body, sizeof(body)}, bodyLength, memory.memory)
                        .isError(HttpClientResultCategory, HttpClientError::ResponseHeadersTooSmall));
                SC_TEST_EXPECT(response.headersLength <= response.headers.sizeInBytes());

#if SC_PLATFORM_APPLE
                // A failed native response must produce one terminal event, even when reusing the operation.
                struct ErrorListener final : HttpClientOperationListener
                {
                    size_t terminalCount = 0;
                    Result result        = Result(true);

                    void onResponseComplete() override { ++terminalCount; }
                    void onError(Result error) override
                    {
                        ++terminalCount;
                        result = error;
                    }
                } listener;

                HttpClient client;
                SC_TEST_EXPECT(client.init());
                HttpClientOperation operation;
                SC_TEST_EXPECT(operation.init(client, memory.memory));
                for (size_t requestIndex = 0; requestIndex < 5; ++requestIndex)
                {
                    listener.terminalCount = 0;
                    listener.result        = Result(true);
                    SC_TEST_EXPECT(operation.start(request, response, &listener));
                    while (operation.isRequestInFlight())
                    {
                        SC_TEST_EXPECT(operation.poll(50));
                    }
                    SC_TEST_EXPECT(operation.poll());
                    SC_TEST_EXPECT(listener.terminalCount == 1);
                    SC_TEST_EXPECT(
                        listener.result.isError(HttpClientResultCategory, HttpClientError::ResponseHeadersTooSmall));
                }
                SC_TEST_EXPECT(operation.close());
                SC_TEST_EXPECT(client.close());
#endif
            });
    }

#if SC_PLATFORM_APPLE
    void closeWaitsForNativeCallback()
    {
        runBlockingScenario(
            [this](HttpConnection& client)
            {
                SC_TEST_EXPECT(client.response.startResponse(204));
                SC_TEST_EXPECT(client.response.sendHeaders());
                SC_TEST_EXPECT(client.response.end());
            },
            [this](StringView endpoint)
            {
                struct BlockingNotifier final : HttpClientOperationNotifier
                {
                    size_t       notifications = 0;
                    Atomic<bool> entered       = false;
                    EventObject  resume;

                    void notifyHttpClientOperation(HttpClientOperation&) override
                    {
                        // Hold the completion callback after it has published its event.
                        if (++notifications == 2)
                        {
                            entered.store(true);
                            resume.wait();
                        }
                    }
                } notifier;

                CoreOperationMemory<1024, 2, 4, 4096, 4096> memory;

                HttpClient client;
                SC_TEST_EXPECT(client.init());
                HttpClientOperation operation;
                SC_TEST_EXPECT(operation.init(client, memory.memory));
                operation.setNotifier(&notifier);

                HttpClientRequest  request;
                HttpClientResponse response;
                request.url = endpoint;
                SC_TEST_EXPECT(operation.start(request, response));

                for (size_t attempt = 0; attempt < 5000 and not notifier.entered.load(); ++attempt)
                {
                    Thread::Sleep(1);
                }
                const bool callbackEntered = notifier.entered.load();
                SC_TEST_EXPECT(callbackEntered);
                if (callbackEntered)
                {
                    SC_TEST_EXPECT(operation.poll());
                    SC_TEST_EXPECT(not operation.isRequestInFlight());

                    struct CloseContext
                    {
                        HttpClientOperation& operation;
                        EventObject          closeStarted{};
                        Atomic<bool>         closeFinished = false;
                        Result               closeResult   = Result(false);
                    } context{operation};
                    Thread       closer;
                    const Result started = closer.start(
                        [&context](Thread&)
                        {
                            context.closeStarted.signal();
                            context.closeResult = context.operation.close();
                            context.closeFinished.store(true);
                        });
                    SC_TEST_EXPECT(started);
                    if (started)
                    {
                        context.closeStarted.wait();
                        Thread::Sleep(100);
                        SC_TEST_EXPECT(not context.closeFinished.load());
                        notifier.resume.signal();
                        SC_TEST_EXPECT(closer.join());
                        SC_TEST_EXPECT(context.closeResult);
                    }
                }
                notifier.resume.signal();
                SC_TEST_EXPECT(operation.close());
                SC_TEST_EXPECT(client.close());
            });
    }
#endif

    void blockingTruncatedResponse()
    {
        for (size_t caseIndex = 0; caseIndex < 2; ++caseIndex)
        {
            struct Scenario
            {
                bool sendPrefix;
                bool responseSent = false;
            } scenario{caseIndex != 0};
            runBlockingScenario(
                [this, &scenario](HttpConnection& client)
                {
                    SC_TEST_EXPECT(client.response.startResponse(200));
                    SC_TEST_EXPECT(client.response.addHeader("Content-Length"_a8, "9"_a8));
                    SC_TEST_EXPECT(client.response.sendHeaders());
                    if (scenario.sendPrefix)
                    {
                        SC_TEST_EXPECT(client.response.getWritableStream().write("OK"));
                    }
                    SC_TEST_EXPECT(client.response.end());
                    scenario.responseSent = true;
                },
                [this](StringView endpoint)
                {
                    CoreOperationMemory<64 * 1024, 8, 16, 4096, 16 * 1024> memory;

                    HttpClientRequest  request;
                    HttpClientResponse response;
                    char               body[64]   = {};
                    size_t             bodyLength = 0;

                    request.url = endpoint;
                    const Result result =
                        HttpClient::executeBlocking(request, response, {body, sizeof(body)}, bodyLength, memory.memory);
                    SC_TEST_EXPECT(not result);
#if SC_PLATFORM_WINDOWS
                    SC_TEST_EXPECT(result.isError(HttpClientResultCategory, HttpClientError::ResponseBodyReadFailed));
                    SC_TEST_EXPECT(response.statusCode == 200);
                    uint64_t declaredLength = 0;
                    SC_TEST_EXPECT(response.getContentLength(declaredLength));
                    SC_TEST_EXPECT(declaredLength == 9);
#endif
                    SC_TEST_EXPECT(bodyLength < 9);
                });
            SC_TEST_EXPECT(scenario.responseSent);
        }
    }

    void blockingBodylessResponse()
    {
        for (size_t caseIndex = 0; caseIndex < 3; ++caseIndex)
        {
            struct Scenario
            {
                HttpClientRequest::Method method;

                int statusCode;
            } scenario{caseIndex == 0 ? HttpClientRequest::HttpHEAD : HttpClientRequest::HttpGET,
                       caseIndex == 0 ? 200 : (caseIndex == 1 ? 304 : 204)};

            runBlockingScenario(
                [this, &scenario](HttpConnection& client)
                {
                    SC_TEST_EXPECT(client.response.startResponse(scenario.statusCode));
                    if (scenario.statusCode != 204)
                    {
                        SC_TEST_EXPECT(client.response.addHeader("Content-Length"_a8, "9"_a8));
                    }
                    SC_TEST_EXPECT(client.response.sendHeaders());
                    SC_TEST_EXPECT(client.response.end());
                },
                [this, &scenario](StringView endpoint)
                {
                    CoreOperationMemory<64 * 1024, 8, 16, 4096, 16 * 1024> memory;

                    HttpClientRequest  request;
                    HttpClientResponse response;
                    char               body[64]   = {};
                    size_t             bodyLength = 0;

                    request.url    = endpoint;
                    request.method = scenario.method;
                    SC_TEST_EXPECT(HttpClient::executeBlocking(request, response, {body, sizeof(body)}, bodyLength,
                                                               memory.memory));
                    SC_TEST_EXPECT(response.statusCode == scenario.statusCode);
                    SC_TEST_EXPECT(bodyLength == 0);
                });
        }
    }

    void blockingPost()
    {
        struct UploadCollector
        {
            HttpConnection* connection = nullptr;

            char   received[9]  = {};
            size_t receivedSize = 0;

            void onData(AsyncBufferView::ID bufferID)
            {
                AsyncReadableStream& readable = connection->request.getReadableStream();
                Span<const char>     data;
                SC_ASSERT_RELEASE(readable.getBuffersPool().getReadableData(bufferID, data));
                SC_ASSERT_RELEASE(receivedSize + data.sizeInBytes() <= sizeof(received));
                memcpy(received + receivedSize, data.data(), data.sizeInBytes());
                receivedSize += data.sizeInBytes();
                SC_ASSERT_RELEASE(connection->request.consumeBodyBytes(data.sizeInBytes()));
            }

            void onEnd()
            {
                SC_ASSERT_RELEASE(receivedSize == sizeof(received));
                SC_ASSERT_RELEASE(connection->response.startResponse(200));
                SC_ASSERT_RELEASE(connection->response.addHeader("Content-Length"_a8, "2"_a8));
                SC_ASSERT_RELEASE(connection->response.sendHeaders());
                SC_ASSERT_RELEASE(connection->response.getWritableStream().write("OK"));
                SC_ASSERT_RELEASE(connection->response.end());
            }
        } upload;

        runBlockingScenario(
            [this, &upload](HttpConnection& client)
            {
                SC_TEST_EXPECT(client.request.getParser().method == HttpParser::Method::HttpPOST);
                SC_TEST_EXPECT(client.request.getBodyBytesRemaining() == 9);
                upload.connection = &client;
                // Reply only after draining the upload, so closing cannot reset an unread request body.
                const bool dataListenerAdded =
                    client.request.getReadableStream().eventData.addListener<UploadCollector, &UploadCollector::onData>(
                        upload);
                SC_TEST_EXPECT(dataListenerAdded);
                const bool endListenerAdded =
                    client.request.getReadableStream().eventEnd.addListener<UploadCollector, &UploadCollector::onEnd>(
                        upload);
                SC_TEST_EXPECT(endListenerAdded);
            },
            [this](StringView endpoint)
            {
                CoreOperationMemory<64 * 1024, 8, 16, 4096, 16 * 1024> memory;

                HttpClientRequest  request;
                HttpClientResponse response;
                char               body[1024] = {};
                size_t             bodyLength = 0;

                request.url        = endpoint;
                request.method     = HttpClientRequest::HttpPOST;
                request.body.bytes = {"HelloBody", 9};

                SC_TEST_EXPECT(
                    HttpClient::executeBlocking(request, response, {body, sizeof(body)}, bodyLength, memory.memory));
                SC_TEST_EXPECT(response.statusCode == 200);
                SC_TEST_EXPECT(StringView({body, bodyLength}, false, StringEncoding::Ascii) == "OK");
            });
        SC_TEST_EXPECT(upload.receivedSize == sizeof(upload.received));
        SC_TEST_EXPECT(memcmp(upload.received, "HelloBody", sizeof(upload.received)) == 0);
    }

    void blockingCustomHeaders()
    {
        runBlockingScenario(
            [this](HttpConnection& client)
            {
                StringView headerName;
                SC_TEST_EXPECT(client.request.getHeader("X-Test"_a8, headerName));
                SC_TEST_EXPECT(headerName == "HeaderValue");
                StringView emptyHeader;
                SC_TEST_EXPECT(client.request.getHeader("X-Empty-Request"_a8, emptyHeader));
                SC_TEST_EXPECT(emptyHeader.sizeInBytes() == 0);

                SC_TEST_EXPECT(client.response.startResponse(200));
                SC_TEST_EXPECT(client.response.addHeader("Content-Length"_a8, "0"_a8));
                SC_TEST_EXPECT(client.response.sendHeaders());
                SC_TEST_EXPECT(client.response.end());
            },
            [this](StringView endpoint)
            {
                CoreOperationMemory<64 * 1024, 8, 16, 4096, 16 * 1024> memory;

                HttpClientHeader  headers[] = {{"X-Test"_a8, "HeaderValue"_a8}, {"X-Empty-Request"_a8, ""_a8}};
                HttpClientRequest request;
                request.url     = endpoint;
                request.headers = headers;

                HttpClientResponse response;
                char               body[64]   = {};
                size_t             bodyLength = 0;

                SC_TEST_EXPECT(
                    HttpClient::executeBlocking(request, response, {body, sizeof(body)}, bodyLength, memory.memory));
                SC_TEST_EXPECT(response.statusCode == 200);
            });
    }

    void requestHeaderValidation()
    {
        HttpClient client;
        SC_TEST_EXPECT(client.init());

        CoreOperationMemory<64 * 1024, 8, 16, 4096, 16 * 1024> memory;
        HttpClientOperation                                    operation;
        SC_TEST_EXPECT(operation.init(client, memory.memory));

        {
            HttpClientRequest request;
            request.url = "http://127.0.0.1:1/valid-request"_a8;
            SC_TEST_EXPECT(request.validate());
        }
        {
            HttpClientRequest request;
            request.url = "HTTPS://example.test/valid-request"_a8;
            SC_TEST_EXPECT(request.validate());
        }

        auto expectUrlRejected = [&](StringSpan url, HttpClientError expectedError)
        {
            HttpClientRequest  request;
            HttpClientResponse response;

            request.url             = url;
            const Result validation = request.validate();
            SC_TEST_EXPECT(validation.isError(HttpClientResultCategory, expectedError));
            const Result start = operation.start(request, response);
            SC_TEST_EXPECT(start.isError(HttpClientResultCategory, expectedError));
            SC_TEST_EXPECT(not operation.isRequestInFlight());
        };

        {
            expectUrlRejected(""_a8, HttpClientError::RequestUrlEmpty);
            expectUrlRejected("ftp://127.0.0.1:1/invalid-url"_a8, HttpClientError::RequestUrlSchemeUnsupported);
        }
        {
            expectUrlRejected("http://"_a8, HttpClientError::RequestUrlHostEmpty);
        }
        {
            expectUrlRejected("https:///missing-host"_a8, HttpClientError::RequestUrlHostEmpty);
        }
        {
            expectUrlRejected("http://127.0.0.1:1/bad url"_a8, HttpClientError::RequestUrlUnsafe);
        }
        {
            static const char BadUrl[] = {'h', 't', 't', 'p', ':', '/', '/', 'b', 'a', 'd', '\0', 'h', 'o', 's', 't'};
            expectUrlRejected({{BadUrl, sizeof(BadUrl)}, false, StringEncoding::Ascii},
                              HttpClientError::RequestUrlUnsafe);
        }

        auto expectRejected = [&](HttpClientHeader& header, HttpClientError expectedError)
        {
            HttpClientRequest  request;
            HttpClientResponse response;

            request.url             = "http://127.0.0.1:1/invalid-header"_a8;
            request.headers         = {&header, 1};
            const Result validation = request.validate();
            SC_TEST_EXPECT(not validation);
            SC_TEST_EXPECT(validation.category() == HttpClientResultCategory);
            SC_TEST_EXPECT(validation.errorValue() == static_cast<uint32_t>(expectedError));
            const Result start = operation.start(request, response);
            SC_TEST_EXPECT(not start);
            SC_TEST_EXPECT(start.category() == HttpClientResultCategory);
            SC_TEST_EXPECT(start.errorValue() == static_cast<uint32_t>(expectedError));
        };

        {
            HttpClientHeader header = {""_a8, "value"_a8};
            expectRejected(header, HttpClientError::RequestHeaderNameEmpty);
        }
        {
            HttpClientHeader header = {"Bad Header"_a8, "value"_a8};
            expectRejected(header, HttpClientError::RequestHeaderNameInvalid);
        }
        {
            HttpClientHeader header = {"Bad:Header"_a8, "value"_a8};
            expectRejected(header, HttpClientError::RequestHeaderNameInvalid);
        }
        {
            HttpClientHeader header = {"Bad\rHeader"_a8, "value"_a8};
            expectRejected(header, HttpClientError::RequestHeaderNameInvalid);
        }
        {
            HttpClientHeader header = {"X-Test"_a8, "bad\r\nvalue"_a8};
            expectRejected(header, HttpClientError::RequestHeaderValueInvalid);
        }
        {
            static const char BadValue[] = {'b', 'a', 'd', '\0', 'v', 'a', 'l', 'u', 'e'};
            HttpClientHeader  header     = {"X-Test"_a8, {{BadValue, sizeof(BadValue)}, false, StringEncoding::Ascii}};
            expectRejected(header, HttpClientError::RequestHeaderValueInvalid);
        }

        {
            HttpClientRequest  request;
            HttpClientResponse response;

            request.url    = "http://127.0.0.1:1/invalid-method"_a8;
            request.method = static_cast<HttpClientRequest::Method>(0xFF);
            SC_TEST_EXPECT(request.validate().isError(HttpClientResultCategory, HttpClientError::RequestMethodInvalid));
            SC_TEST_EXPECT(operation.start(request, response)
                               .isError(HttpClientResultCategory, HttpClientError::RequestMethodInvalid));
        }

        SC_TEST_EXPECT(operation.close());
        SC_TEST_EXPECT(client.close());
    }

    void responseHeaderHelpers()
    {
        static const char RawHeaders[] = "HTTP/1.1 200 OK\r\n"
                                         "Content-Type: text/plain\r\n"
                                         "Set-Cookie: a=1\r\n"
                                         "set-cookie: b=2\r\n"
                                         "Malformed-Header\r\n"
                                         ": missing-name\r\n"
                                         "X-Empty:\r\n"
                                         "Location: /next\r\n"
                                         "Transfer-Encoding: gzip, chunked\r\n"
                                         "Content-Length: 42\r\n"
                                         "Content-Encoding: gzip, br\r\n"
                                         "WWW-Authenticate: Basic realm=\"origin\"\r\n"
                                         "Proxy-Authenticate: Basic realm=\"proxy\"\r\n"
                                         "\r\n";

        HttpClientResponse response;
        response.headers            = {RawHeaders, sizeof(RawHeaders) - 1};
        response.headersLength      = sizeof(RawHeaders) - 1;
        response.statusCode         = 200;
        response.negotiatedProtocol = HttpClientResponse::Protocol::Http2;
        SC_TEST_EXPECT(not response.isInformationalStatus());
        SC_TEST_EXPECT(response.isSuccessfulStatus());
        SC_TEST_EXPECT(not response.isRedirectStatus());
        SC_TEST_EXPECT(not response.isClientErrorStatus());
        SC_TEST_EXPECT(not response.isServerErrorStatus());
        SC_TEST_EXPECT(not response.isErrorStatus());
        response.statusCode = 101;
        SC_TEST_EXPECT(response.isInformationalStatus());
        response.statusCode = 302;
        SC_TEST_EXPECT(response.isRedirectStatus());
        response.statusCode = 404;
        SC_TEST_EXPECT(response.isClientErrorStatus());
        SC_TEST_EXPECT(response.isErrorStatus());
        response.statusCode = 503;
        SC_TEST_EXPECT(response.isServerErrorStatus());
        SC_TEST_EXPECT(response.isErrorStatus());
        response.statusCode = 200;
        SC_TEST_EXPECT(strcmp(response.getProtocolName(), "h2") == 0);
        SC_TEST_EXPECT(strcmp(HttpClientResponse::getProtocolName(HttpClientResponse::Protocol::Http11), "http/1.1") ==
                       0);
        SC_TEST_EXPECT(strcmp(HttpClientResponse::getProtocolName(HttpClientResponse::Protocol::Unknown), "unknown") ==
                       0);
        SC_TEST_EXPECT(strcmp(HttpClientResponse::getProtocolName(static_cast<HttpClientResponse::Protocol>(0xFF)),
                              "unknown") == 0);

        HttpClientResponseHeaderIterator iterator;
        HttpClientHeader                 header;

        SC_TEST_EXPECT(response.getNextHeader(iterator, header));
        SC_TEST_EXPECT(header.name == "Content-Type"_a8);
        SC_TEST_EXPECT(header.value == "text/plain"_a8);

        SC_TEST_EXPECT(response.getNextHeader(iterator, header));
        SC_TEST_EXPECT(header.name == "Set-Cookie"_a8);
        SC_TEST_EXPECT(header.value == "a=1"_a8);

        SC_TEST_EXPECT(response.getNextHeader(iterator, header));
        SC_TEST_EXPECT(header.name == "set-cookie"_a8);
        SC_TEST_EXPECT(header.value == "b=2"_a8);

        SC_TEST_EXPECT(response.getNextHeader(iterator, header));
        SC_TEST_EXPECT(header.name == "X-Empty"_a8);
        SC_TEST_EXPECT(header.value.sizeInBytes() == 0);

        SC_TEST_EXPECT(response.getNextHeader(iterator, header));
        SC_TEST_EXPECT(header.name == "Location"_a8);
        SC_TEST_EXPECT(header.value == "/next"_a8);

        SC_TEST_EXPECT(response.getNextHeader(iterator, header));
        SC_TEST_EXPECT(header.name == "Transfer-Encoding"_a8);
        SC_TEST_EXPECT(header.value == "gzip, chunked"_a8);

        SC_TEST_EXPECT(response.getNextHeader(iterator, header));
        SC_TEST_EXPECT(header.name == "Content-Length"_a8);
        SC_TEST_EXPECT(header.value == "42"_a8);

        SC_TEST_EXPECT(response.getNextHeader(iterator, header));
        SC_TEST_EXPECT(header.name == "Content-Encoding"_a8);
        SC_TEST_EXPECT(header.value == "gzip, br"_a8);

        SC_TEST_EXPECT(response.getNextHeader(iterator, header));
        SC_TEST_EXPECT(header.name == "WWW-Authenticate"_a8);
        SC_TEST_EXPECT(header.value == "Basic realm=\"origin\""_a8);

        SC_TEST_EXPECT(response.getNextHeader(iterator, header));
        SC_TEST_EXPECT(header.name == "Proxy-Authenticate"_a8);
        SC_TEST_EXPECT(header.value == "Basic realm=\"proxy\""_a8);

        SC_TEST_EXPECT(not response.getNextHeader(iterator, header));

        response.headersLength = response.headers.sizeInBytes() + 16;
        iterator               = {};
        SC_TEST_EXPECT(response.getNextHeader(iterator, header));
        SC_TEST_EXPECT(header.name == "Content-Type"_a8);
        SC_TEST_EXPECT(header.value == "text/plain"_a8);

        response.headers       = {};
        response.headersLength = 16;
        iterator               = {};
        SC_TEST_EXPECT(not response.getNextHeader(iterator, header));

        response.headers       = {RawHeaders, sizeof(RawHeaders) - 1};
        response.headersLength = sizeof(RawHeaders) - 1;

        HttpClientResponseHeaderIterator cookieIterator;
        StringSpan                       value;
        SC_TEST_EXPECT(response.findNextHeader("set-cookie"_a8, cookieIterator, value));
        SC_TEST_EXPECT(value == "a=1"_a8);
        SC_TEST_EXPECT(response.findNextHeader("Set-Cookie"_a8, cookieIterator, value));
        SC_TEST_EXPECT(value == "b=2"_a8);
        SC_TEST_EXPECT(not response.findNextHeader("Set-Cookie"_a8, cookieIterator, value));

        SC_TEST_EXPECT(response.getHeader("CONTENT-TYPE"_a8, value));
        SC_TEST_EXPECT(value == "text/plain"_a8);
        SC_TEST_EXPECT(response.hasHeader("content-type"_a8));
        SC_TEST_EXPECT(response.hasHeader("x-empty"_a8));
        SC_TEST_EXPECT(not response.hasHeader("missing"_a8));
        SC_TEST_EXPECT(response.getContentType(value));
        SC_TEST_EXPECT(value == "text/plain"_a8);
        SC_TEST_EXPECT(response.getContentEncoding(value));
        SC_TEST_EXPECT(value == "gzip, br"_a8);
        SC_TEST_EXPECT(response.getTransferEncoding(value));
        SC_TEST_EXPECT(value == "gzip, chunked"_a8);
        SC_TEST_EXPECT(response.getLocation(value));
        SC_TEST_EXPECT(value == "/next"_a8);
        SC_TEST_EXPECT(response.getWwwAuthenticate(value));
        SC_TEST_EXPECT(value == "Basic realm=\"origin\""_a8);
        SC_TEST_EXPECT(response.getProxyAuthenticate(value));
        SC_TEST_EXPECT(value == "Basic realm=\"proxy\""_a8);

        HttpClientContentCodingIterator contentCodingIterator;
        HttpClientContentCoding         contentCoding;
        SC_TEST_EXPECT(response.getNextContentCoding(contentCodingIterator, contentCoding));
        SC_TEST_EXPECT(contentCoding.name == "gzip"_a8);
        SC_TEST_EXPECT(contentCoding.type == HttpClientContentCoding::GZip);
        SC_TEST_EXPECT(strcmp(HttpClientContentCoding::getName(contentCoding.type), "gzip") == 0);
        SC_TEST_EXPECT(response.getNextContentCoding(contentCodingIterator, contentCoding));
        SC_TEST_EXPECT(contentCoding.name == "br"_a8);
        SC_TEST_EXPECT(contentCoding.type == HttpClientContentCoding::Brotli);
        SC_TEST_EXPECT(strcmp(HttpClientContentCoding::getName(contentCoding.type), "br") == 0);
        SC_TEST_EXPECT(not response.getNextContentCoding(contentCodingIterator, contentCoding));
        SC_TEST_EXPECT(response.hasContentCoding(HttpClientContentCoding::GZip));
        SC_TEST_EXPECT(response.hasContentCoding(HttpClientContentCoding::Brotli));
        SC_TEST_EXPECT(not response.hasContentCoding(HttpClientContentCoding::Deflate));

        HttpClientTransferCodingIterator transferCodingIterator;
        HttpClientTransferCoding         transferCoding;
        SC_TEST_EXPECT(response.getNextTransferCoding(transferCodingIterator, transferCoding));
        SC_TEST_EXPECT(transferCoding.name == "gzip"_a8);
        SC_TEST_EXPECT(transferCoding.type == HttpClientTransferCoding::GZip);
        SC_TEST_EXPECT(strcmp(HttpClientTransferCoding::getName(transferCoding.type), "gzip") == 0);
        SC_TEST_EXPECT(response.getNextTransferCoding(transferCodingIterator, transferCoding));
        SC_TEST_EXPECT(transferCoding.name == "chunked"_a8);
        SC_TEST_EXPECT(transferCoding.isChunked());
        SC_TEST_EXPECT(strcmp(HttpClientTransferCoding::getName(transferCoding.type), "chunked") == 0);
        SC_TEST_EXPECT(not response.getNextTransferCoding(transferCodingIterator, transferCoding));
        SC_TEST_EXPECT(response.hasTransferCoding(HttpClientTransferCoding::GZip));
        SC_TEST_EXPECT(response.hasTransferCoding(HttpClientTransferCoding::Chunked));
        SC_TEST_EXPECT(not response.hasTransferCoding(HttpClientTransferCoding::Deflate));

        uint64_t contentLength = 0;
        SC_TEST_EXPECT(response.getContentLength(contentLength));
        SC_TEST_EXPECT(contentLength == 42);
        SC_TEST_EXPECT(response.isHttp2());
        SC_TEST_EXPECT(not response.isHttp11());

        static const char InvalidLengthHeaders[] = "HTTP/1.1 200 OK\r\n"
                                                   "Content-Length: 42x\r\n"
                                                   "\r\n";
        response.headers                         = {InvalidLengthHeaders, sizeof(InvalidLengthHeaders) - 1};
        response.headersLength                   = sizeof(InvalidLengthHeaders) - 1;
        contentLength                            = 7;
        SC_TEST_EXPECT(not response.getContentLength(contentLength));
        SC_TEST_EXPECT(contentLength == 7);

        static const char RepeatedContentEncodingHeaders[] = "HTTP/1.1 200 OK\r\n"
                                                             "Content-Encoding: , deflate, sc-test\r\n"
                                                             "Content-Encoding: identity\r\n"
                                                             "\r\n";
        response.headers       = {RepeatedContentEncodingHeaders, sizeof(RepeatedContentEncodingHeaders) - 1};
        response.headersLength = sizeof(RepeatedContentEncodingHeaders) - 1;
        contentCodingIterator  = {};
        SC_TEST_EXPECT(response.getNextContentCoding(contentCodingIterator, contentCoding));
        SC_TEST_EXPECT(contentCoding.name == "deflate"_a8);
        SC_TEST_EXPECT(contentCoding.type == HttpClientContentCoding::Deflate);
        SC_TEST_EXPECT(response.getNextContentCoding(contentCodingIterator, contentCoding));
        SC_TEST_EXPECT(contentCoding.name == "sc-test"_a8);
        SC_TEST_EXPECT(contentCoding.type == HttpClientContentCoding::Unknown);
        SC_TEST_EXPECT(response.getNextContentCoding(contentCodingIterator, contentCoding));
        SC_TEST_EXPECT(contentCoding.name == "identity"_a8);
        SC_TEST_EXPECT(contentCoding.isIdentity());
        SC_TEST_EXPECT(not response.getNextContentCoding(contentCodingIterator, contentCoding));
        SC_TEST_EXPECT(response.hasContentCoding(HttpClientContentCoding::Unknown));
        SC_TEST_EXPECT(response.hasContentCoding(HttpClientContentCoding::Identity));
        SC_TEST_EXPECT(HttpClientContentCoding::parseName("X-GZIP"_a8) == HttpClientContentCoding::GZip);
        SC_TEST_EXPECT(HttpClientContentCoding::parseName("x-compress"_a8) == HttpClientContentCoding::Compress);

        static const char RepeatedTransferEncodingHeaders[] = "HTTP/1.1 200 OK\r\n"
                                                              "Transfer-Encoding: , deflate, sc-test\r\n"
                                                              "Transfer-Encoding: chunked\r\n"
                                                              "\r\n";
        response.headers       = {RepeatedTransferEncodingHeaders, sizeof(RepeatedTransferEncodingHeaders) - 1};
        response.headersLength = sizeof(RepeatedTransferEncodingHeaders) - 1;
        transferCodingIterator = {};
        SC_TEST_EXPECT(response.getNextTransferCoding(transferCodingIterator, transferCoding));
        SC_TEST_EXPECT(transferCoding.name == "deflate"_a8);
        SC_TEST_EXPECT(transferCoding.type == HttpClientTransferCoding::Deflate);
        SC_TEST_EXPECT(response.getNextTransferCoding(transferCodingIterator, transferCoding));
        SC_TEST_EXPECT(transferCoding.name == "sc-test"_a8);
        SC_TEST_EXPECT(transferCoding.type == HttpClientTransferCoding::Unknown);
        SC_TEST_EXPECT(response.getNextTransferCoding(transferCodingIterator, transferCoding));
        SC_TEST_EXPECT(transferCoding.name == "chunked"_a8);
        SC_TEST_EXPECT(transferCoding.isChunked());
        SC_TEST_EXPECT(not response.getNextTransferCoding(transferCodingIterator, transferCoding));
        SC_TEST_EXPECT(response.hasTransferCoding(HttpClientTransferCoding::Unknown));
        SC_TEST_EXPECT(response.hasTransferCoding(HttpClientTransferCoding::Chunked));
        SC_TEST_EXPECT(HttpClientTransferCoding::parseName("X-GZIP"_a8) == HttpClientTransferCoding::GZip);
        SC_TEST_EXPECT(HttpClientTransferCoding::parseName("x-compress"_a8) == HttpClientTransferCoding::Compress);
        SC_TEST_EXPECT(strcmp(HttpClientTransferCoding::getName(HttpClientTransferCoding::Unknown), "unknown") == 0);

        HttpClientContentCoding::Type acceptedCodings[] = {HttpClientContentCoding::GZip,
                                                           HttpClientContentCoding::Deflate};
        char                          acceptEncodingScratch[32];
        StringSpan                    acceptEncoding;
        SC_TEST_EXPECT(HttpClientContentCoding::writeAcceptEncoding(
            acceptedCodings, {acceptEncodingScratch, sizeof(acceptEncodingScratch)}, acceptEncoding));
        SC_TEST_EXPECT(acceptEncoding == "gzip, deflate"_a8);

        HttpClientContentCoding::Type unknownCodings[] = {HttpClientContentCoding::Unknown};
        SC_TEST_EXPECT(HttpClientContentCoding::writeAcceptEncoding(
                           {}, {acceptEncodingScratch, sizeof(acceptEncodingScratch)}, acceptEncoding)
                           .isError(HttpClientResultCategory, HttpClientError::ContentCodingListEmpty));
        SC_TEST_EXPECT(HttpClientContentCoding::writeAcceptEncoding(
                           unknownCodings, {acceptEncodingScratch, sizeof(acceptEncodingScratch)}, acceptEncoding)
                           .isError(HttpClientResultCategory, HttpClientError::ContentCodingUnknown));
        char tinyAcceptEncodingScratch[4];
        SC_TEST_EXPECT(
            HttpClientContentCoding::writeAcceptEncoding(
                acceptedCodings, {tinyAcceptEncodingScratch, sizeof(tinyAcceptEncodingScratch)}, acceptEncoding)
                .isError(HttpClientResultCategory, HttpClientError::AcceptEncodingOutputTooSmall));
    }

    void contentCodingPolicy()
    {
        runBlockingScenario(
            [this](HttpConnection& client)
            {
                StringView acceptEncoding;
                SC_TEST_EXPECT(client.request.getHeader("Accept-Encoding"_a8, acceptEncoding));
                SC_TEST_EXPECT(acceptEncoding == "sc-test"_a8);

                SC_TEST_EXPECT(client.response.startResponse(200));
                SC_TEST_EXPECT(client.response.addHeader("Content-Encoding"_a8, "sc-test"_a8));
                SC_TEST_EXPECT(client.response.addHeader("Content-Length"_a8, "4"_a8));
                SC_TEST_EXPECT(client.response.sendHeaders());
                SC_TEST_EXPECT(client.response.getWritableStream().write("RAW!"));
                SC_TEST_EXPECT(client.response.end());
            },
            [this](StringView endpoint)
            {
                CoreOperationMemory<64 * 1024, 8, 16, 4096, 16 * 1024> memory;

                HttpClientHeader  header = {"Accept-Encoding"_a8, "sc-test"_a8};
                HttpClientRequest request;
                request.url     = endpoint;
                request.headers = {&header, 1};

                HttpClientResponse response;
                char               body[64]   = {};
                size_t             bodyLength = 0;

                SC_TEST_EXPECT(
                    HttpClient::executeBlocking(request, response, {body, sizeof(body)}, bodyLength, memory.memory));
                SC_TEST_EXPECT(response.statusCode == 200);
                SC_TEST_EXPECT(StringView({body, bodyLength}, false, StringEncoding::Ascii) == "RAW!");
                StringSpan contentEncoding;
                SC_TEST_EXPECT(response.getContentEncoding(contentEncoding));
                SC_TEST_EXPECT(contentEncoding == "sc-test"_a8);
                HttpClientContentCodingIterator contentCodingIterator;
                HttpClientContentCoding         contentCoding;
                SC_TEST_EXPECT(response.getNextContentCoding(contentCodingIterator, contentCoding));
                SC_TEST_EXPECT(contentCoding.name == "sc-test"_a8);
                SC_TEST_EXPECT(contentCoding.type == HttpClientContentCoding::Unknown);
                SC_TEST_EXPECT(not response.getNextContentCoding(contentCodingIterator, contentCoding));
            });
    }

    void sessionLayer()
    {
        HttpClientSessionCookie         cookies[4];
        HttpClientSessionAuthCacheEntry authEntries[2];
        HttpClientHeader                requestHeaders[4];
        char                            headerScratch[256];
        char                            stateScratch[512];
        char                            basicAuthorizationScratch[64];

        HttpClientSessionMemory sessionMemory;
        sessionMemory.cookies        = {cookies, 4};
        sessionMemory.authEntries    = {authEntries, 2};
        sessionMemory.requestHeaders = {requestHeaders, 4};
        sessionMemory.headerScratch  = {headerScratch, sizeof(headerScratch)};
        sessionMemory.stateScratch   = {stateScratch, sizeof(stateScratch)};

        HttpClientSession session;
        auto              expectSessionError = [&](Result result, HttpClientError error)
        {
            SC_TEST_EXPECT(not result);
            SC_TEST_EXPECT(result.category() == HttpClientResultCategory);
            SC_TEST_EXPECT(result.errorValue() == static_cast<uint32_t>(error));
        };
        HttpClientSessionMemory missingHeaderMemory = sessionMemory;
        missingHeaderMemory.requestHeaders          = {};
        expectSessionError(session.init(missingHeaderMemory), HttpClientError::SessionRequestHeadersMissing);
        SC_TEST_EXPECT(session.init(sessionMemory));
        expectSessionError(session.init(sessionMemory), HttpClientError::SessionAlreadyInitialized);

        static const char RawHeaders[] = "HTTP/1.1 200 OK\r\n"
                                         "Set-Cookie: sid=abc; Path=/api; HttpOnly\r\n"
                                         "Set-Cookie: global=1; Domain=.example.test; Path=/; Secure\r\n"
                                         "\r\n";

        HttpClientRequest responseRequest;
        responseRequest.url = "https://example.test/api/login"_a8;

        HttpClientResponse response;
        response.headers       = {RawHeaders, sizeof(RawHeaders) - 1};
        response.headersLength = sizeof(RawHeaders) - 1;

        SC_TEST_EXPECT(session.captureResponse(responseRequest, response));
        SC_TEST_EXPECT(session.getNumCookies() == 2);
        HttpClientSessionCookie cookie;
        SC_TEST_EXPECT(session.findCookie("sid"_a8, "example.test"_a8, "/api"_a8, cookie));
        SC_TEST_EXPECT(cookie.value == "abc"_a8);
        SC_TEST_EXPECT(cookie.domain == "example.test"_a8);
        SC_TEST_EXPECT(cookie.path == "/api"_a8);
        SC_TEST_EXPECT((cookie.flags & HttpClientSessionCookie::HttpOnly) != 0);
        SC_TEST_EXPECT(session.hasCookie("sid"_a8, "example.test"_a8, "/api"_a8));
        SC_TEST_EXPECT(session.findCookie("GLOBAL"_a8, "example.test"_a8, "/"_a8, cookie));
        SC_TEST_EXPECT(cookie.value == "1"_a8);
        SC_TEST_EXPECT((cookie.flags & HttpClientSessionCookie::Secure) != 0);
        SC_TEST_EXPECT((cookie.flags & HttpClientSessionCookie::DomainCookie) != 0);
        SC_TEST_EXPECT(not session.findCookie("missing"_a8, "example.test"_a8, "/"_a8, cookie));
        SC_TEST_EXPECT(not session.hasCookie("missing"_a8, "example.test"_a8, "/"_a8));

        static const char  RejectedCookieHeaders[] = "HTTP/1.1 200 OK\r\n"
                                                     "Set-Cookie: escaped=1; Domain=other.test\r\n"
                                                     "\r\n";
        HttpClientResponse rejectedCookieResponse;
        rejectedCookieResponse.headers       = {RejectedCookieHeaders, sizeof(RejectedCookieHeaders) - 1};
        rejectedCookieResponse.headersLength = sizeof(RejectedCookieHeaders) - 1;
        SC_TEST_EXPECT(session.captureResponse(responseRequest, rejectedCookieResponse));
        SC_TEST_EXPECT(session.getNumCookies() == 2);

        static const char ScopedCookieHeaders[] = "HTTP/1.1 200 OK\r\n"
                                                  "Set-Cookie: scoped=1\r\n"
                                                  "\r\n";
        HttpClientRequest portResponseRequest;
        portResponseRequest.url = "https://example.test:8443/api/login"_a8;
        HttpClientResponse scopedCookieResponse;
        scopedCookieResponse.headers       = {ScopedCookieHeaders, sizeof(ScopedCookieHeaders) - 1};
        scopedCookieResponse.headersLength = sizeof(ScopedCookieHeaders) - 1;
        SC_TEST_EXPECT(session.captureResponse(portResponseRequest, scopedCookieResponse));
        SC_TEST_EXPECT(session.findCookie("scoped"_a8, "example.test"_a8, "/api"_a8, cookie));

        static const char InsecureCookieHeaders[] = "HTTP/1.1 200 OK\r\n"
                                                    "Set-Cookie: insecure=1; Secure\r\n"
                                                    "Set-Cookie: global=attacker; Domain=.example.test; Path=/\r\n"
                                                    "\r\n";
        HttpClientRequest insecureResponseRequest;
        insecureResponseRequest.url = "http://example.test/api/login"_a8;
        HttpClientResponse insecureCookieResponse;
        insecureCookieResponse.headers       = {InsecureCookieHeaders, sizeof(InsecureCookieHeaders) - 1};
        insecureCookieResponse.headersLength = sizeof(InsecureCookieHeaders) - 1;
        SC_TEST_EXPECT(session.captureResponse(insecureResponseRequest, insecureCookieResponse));
        SC_TEST_EXPECT(not session.hasCookie("insecure"_a8, "example.test"_a8, "/api"_a8));
        SC_TEST_EXPECT(session.findCookie("global"_a8, "example.test"_a8, "/"_a8, cookie));
        SC_TEST_EXPECT(cookie.value == "1"_a8);
        SC_TEST_EXPECT((cookie.flags & HttpClientSessionCookie::Secure) != 0);

        static const char IpDomainCookieHeaders[] = "HTTP/1.1 200 OK\r\n"
                                                    "Set-Cookie: escaped=1; Domain=0.0.1\r\n"
                                                    "\r\n";
        HttpClientRequest ipResponseRequest;
        ipResponseRequest.url = "https://127.0.0.1/api/login"_a8;
        HttpClientResponse ipDomainCookieResponse;
        ipDomainCookieResponse.headers       = {IpDomainCookieHeaders, sizeof(IpDomainCookieHeaders) - 1};
        ipDomainCookieResponse.headersLength = sizeof(IpDomainCookieHeaders) - 1;
        SC_TEST_EXPECT(session.captureResponse(ipResponseRequest, ipDomainCookieResponse));
        SC_TEST_EXPECT(not session.hasCookie("escaped"_a8, "0.0.1"_a8, "/api"_a8));

        static const char  MalformedCookieHeaders[] = "HTTP/1.1 200 OK\r\n"
                                                      "Set-Cookie: bad name=1\r\n"
                                                      "Set-Cookie: quote=\"unterminated\r\n"
                                                      "Set-Cookie: nul=bad\0value\r\n"
                                                      "\r\n";
        HttpClientResponse malformedCookieResponse;
        malformedCookieResponse.headers       = {MalformedCookieHeaders, sizeof(MalformedCookieHeaders) - 1};
        malformedCookieResponse.headersLength = sizeof(MalformedCookieHeaders) - 1;
        SC_TEST_EXPECT(session.captureResponse(responseRequest, malformedCookieResponse));
        SC_TEST_EXPECT(session.getNumCookies() == 3);
        SC_TEST_EXPECT(not session.hasCookie("quote"_a8, "example.test"_a8, "/api"_a8));
        SC_TEST_EXPECT(not session.hasCookie("nul"_a8, "example.test"_a8, "/api"_a8));

        StringSpan basicAuthorization;
        SC_TEST_EXPECT(HttpClientSession::makeBasicAuthorization(
            "test"_a8, "secret"_a8, {basicAuthorizationScratch, sizeof(basicAuthorizationScratch)},
            basicAuthorization));
        SC_TEST_EXPECT(basicAuthorization == "Basic dGVzdDpzZWNyZXQ="_a8);
        char       tinyAuthorizationScratch[8];
        StringSpan tinyAuthorization;
        expectSessionError(HttpClientSession::makeBasicAuthorization(
                               "test"_a8, "secret"_a8, {tinyAuthorizationScratch, sizeof(tinyAuthorizationScratch)},
                               tinyAuthorization),
                           HttpClientError::SessionBasicOutputTooSmall);
        expectSessionError(HttpClientSession::makeBasicAuthorization(
                               "bad:name"_a8, "secret"_a8,
                               {basicAuthorizationScratch, sizeof(basicAuthorizationScratch)}, tinyAuthorization),
                           HttpClientError::SessionBasicUsernameColonInvalid);
        SC_TEST_EXPECT(session.addAuthorization("https://example.test"_a8, basicAuthorization));
        SC_TEST_EXPECT(session.getNumAuthorizations() == 1);
        StringSpan cachedAuthorization;
        SC_TEST_EXPECT(session.findAuthorization("HTTPS://EXAMPLE.TEST"_a8, cachedAuthorization));
        SC_TEST_EXPECT(cachedAuthorization == "Basic dGVzdDpzZWNyZXQ="_a8);
        SC_TEST_EXPECT(session.hasAuthorization("https://example.test"_a8));
        SC_TEST_EXPECT(not session.hasAuthorization("https://other.test"_a8));
        {
            expectSessionError(session.addAuthorization("https://bad.example.test"_a8, "Basic bad\r\n"_a8),
                               HttpClientError::SessionAuthorizationInvalid);
            static const char BadAuthorization[] = {'B', 'a', 's', 'i', 'c', ' ', 'b', 'a', 'd', '\0'};
            SC_TEST_EXPECT(not session.addAuthorization(
                "https://bad.example.test"_a8,
                {{BadAuthorization, sizeof(BadAuthorization)}, false, StringEncoding::Ascii}));
            SC_TEST_EXPECT(session.getNumAuthorizations() == 1);
            SC_TEST_EXPECT(not session.hasAuthorization("https://bad.example.test"_a8));
        }
        {
            expectSessionError(session.addAuthorization("ftp://bad.example.test"_a8, basicAuthorization),
                               HttpClientError::SessionAuthOriginInvalid);
            expectSessionError(session.addAuthorization("https://bad.example.test/path"_a8, basicAuthorization),
                               HttpClientError::SessionAuthOriginPathUnsupported);
            SC_TEST_EXPECT(not session.addAuthorization("https://bad.example.test?query"_a8, basicAuthorization));
            SC_TEST_EXPECT(not session.addAuthorization("https://bad.example.test#fragment"_a8, basicAuthorization));
            static const char BadOrigin[] = {'h', 't', 't', 'p', ':', '/', '/', 'b', 'a', 'd', '\0'};
            SC_TEST_EXPECT(not session.addAuthorization({{BadOrigin, sizeof(BadOrigin)}, false, StringEncoding::Ascii},
                                                        basicAuthorization));
            SC_TEST_EXPECT(session.getNumAuthorizations() == 1);
        }

        static const char  RawOriginChallengeHeaders[] = "HTTP/1.1 401 Unauthorized\r\n"
                                                         "WWW-Authenticate: Digest realm=\"ignored\", "
                                                         "Basic charset=\"UTF-8\", realm=\"origin,zone\"\r\n"
                                                         "\r\n";
        HttpClientResponse originChallengeResponse;
        originChallengeResponse.statusCode    = 401;
        originChallengeResponse.headers       = {RawOriginChallengeHeaders, sizeof(RawOriginChallengeHeaders) - 1};
        originChallengeResponse.headersLength = sizeof(RawOriginChallengeHeaders) - 1;

        HttpClientSessionAuthChallenge challenge;
        SC_TEST_EXPECT(HttpClientSession::findBasicAuthChallenge(originChallengeResponse,
                                                                 HttpClientSessionAuthChallenge::Origin, challenge));
        SC_TEST_EXPECT(challenge.target == HttpClientSessionAuthChallenge::Origin);
        SC_TEST_EXPECT(challenge.scheme == HttpClientSessionAuthChallenge::Basic);
        SC_TEST_EXPECT(strcmp(challenge.getTargetName(), "origin") == 0);
        SC_TEST_EXPECT(strcmp(challenge.getSchemeName(), "basic") == 0);
        SC_TEST_EXPECT(challenge.realm == "origin,zone"_a8);

        StringSpan challengeAuthorization;
        SC_TEST_EXPECT(HttpClientSession::makeBasicAuthorizationForChallenge(
            originChallengeResponse, HttpClientSessionAuthChallenge::Origin, "test"_a8, "secret"_a8,
            {basicAuthorizationScratch, sizeof(basicAuthorizationScratch)}, challengeAuthorization));
        SC_TEST_EXPECT(challengeAuthorization == "Basic dGVzdDpzZWNyZXQ="_a8);

        static const char  RawProxyChallengeHeaders[] = "HTTP/1.1 407 Proxy Authentication Required\r\n"
                                                        "Proxy-Authenticate: Basic realm=proxy\r\n"
                                                        "\r\n";
        HttpClientResponse proxyChallengeResponse;
        proxyChallengeResponse.statusCode    = 407;
        proxyChallengeResponse.headers       = {RawProxyChallengeHeaders, sizeof(RawProxyChallengeHeaders) - 1};
        proxyChallengeResponse.headersLength = sizeof(RawProxyChallengeHeaders) - 1;

        SC_TEST_EXPECT(HttpClientSession::findBasicAuthChallenge(proxyChallengeResponse,
                                                                 HttpClientSessionAuthChallenge::Proxy, challenge));
        SC_TEST_EXPECT(challenge.target == HttpClientSessionAuthChallenge::Proxy);
        SC_TEST_EXPECT(challenge.scheme == HttpClientSessionAuthChallenge::Basic);
        SC_TEST_EXPECT(strcmp(challenge.getTargetName(), "proxy") == 0);
        SC_TEST_EXPECT(
            strcmp(HttpClientSessionAuthChallenge::getSchemeName(HttpClientSessionAuthChallenge::Unsupported),
                   "unsupported") == 0);
        SC_TEST_EXPECT(strcmp(HttpClientSessionAuthChallenge::getTargetName(
                                  static_cast<HttpClientSessionAuthChallenge::Target>(0xFF)),
                              "unknown") == 0);
        SC_TEST_EXPECT(strcmp(HttpClientSessionAuthChallenge::getSchemeName(
                                  static_cast<HttpClientSessionAuthChallenge::Scheme>(0xFF)),
                              "unknown") == 0);
        const HttpClientSessionAuthChallenge::Target invalidChallengeTarget =
            static_cast<HttpClientSessionAuthChallenge::Target>(0xFF);
        HttpClientSessionAuthChallenge invalidChallenge;
        SC_TEST_EXPECT(not HttpClientSession::findBasicAuthChallenge(originChallengeResponse, invalidChallengeTarget,
                                                                     invalidChallenge));
        expectSessionError(HttpClientSession::makeBasicAuthorizationForChallenge(
                               originChallengeResponse, invalidChallengeTarget, "test"_a8, "secret"_a8,
                               {basicAuthorizationScratch, sizeof(basicAuthorizationScratch)}, challengeAuthorization),
                           HttpClientError::SessionAuthChallengeTargetInvalid);
        SC_TEST_EXPECT(challenge.realm == "proxy"_a8);
        SC_TEST_EXPECT(HttpClientSession::makeBasicAuthorizationForChallenge(
            proxyChallengeResponse, HttpClientSessionAuthChallenge::Proxy, "test"_a8, "secret"_a8,
            {basicAuthorizationScratch, sizeof(basicAuthorizationScratch)}, challengeAuthorization));

        proxyChallengeResponse.statusCode = 200;
        SC_TEST_EXPECT(not HttpClientSession::makeBasicAuthorizationForChallenge(
            proxyChallengeResponse, HttpClientSessionAuthChallenge::Proxy, "test"_a8, "secret"_a8,
            {basicAuthorizationScratch, sizeof(basicAuthorizationScratch)}, challengeAuthorization));

        static const char  RawDigestOnlyChallengeHeaders[] = "HTTP/1.1 401 Unauthorized\r\n"
                                                             "WWW-Authenticate: Digest realm=\"ignored\"\r\n"
                                                             "\r\n";
        HttpClientResponse digestOnlyChallengeResponse;
        digestOnlyChallengeResponse.statusCode    = 401;
        digestOnlyChallengeResponse.headers       = {RawDigestOnlyChallengeHeaders,
                                                     sizeof(RawDigestOnlyChallengeHeaders) - 1};
        digestOnlyChallengeResponse.headersLength = sizeof(RawDigestOnlyChallengeHeaders) - 1;
        SC_TEST_EXPECT(not HttpClientSession::findBasicAuthChallenge(
            digestOnlyChallengeResponse, HttpClientSessionAuthChallenge::Origin, challenge));

        HttpClientHeader  sourceHeader = {"X-Test"_a8, "1"_a8};
        HttpClientRequest source;
        source.url     = "https://example.test/api/list"_a8;
        source.headers = {&sourceHeader, 1};

        HttpClientRequest prepared;
        SC_TEST_EXPECT(session.prepareRequest(source, prepared));
        SC_TEST_EXPECT(prepared.headers.sizeInElements() == 3);
        SC_TEST_EXPECT(prepared.headers[0].name == "X-Test"_a8);
        SC_TEST_EXPECT(prepared.headers[1].name == "Cookie"_a8);
        SC_TEST_EXPECT(prepared.headers[1].value == "sid=abc; global=1; scoped=1"_a8);
        SC_TEST_EXPECT(prepared.headers[2].name == "Authorization"_a8);
        SC_TEST_EXPECT(prepared.headers[2].value == "Basic dGVzdDpzZWNyZXQ="_a8);

        HttpClientRequest siblingPathSource;
        siblingPathSource.url = "https://example.test/apix/list"_a8;
        SC_TEST_EXPECT(session.prepareRequest(siblingPathSource, prepared));
        SC_TEST_EXPECT(prepared.headers.sizeInElements() == 2);
        SC_TEST_EXPECT(prepared.headers[0].name == "Cookie"_a8);
        SC_TEST_EXPECT(prepared.headers[0].value == "global=1"_a8);

        HttpClientRequest httpSource;
        httpSource.url = "http://sub.example.test/api/list"_a8;
        SC_TEST_EXPECT(session.prepareRequest(httpSource, prepared));
        SC_TEST_EXPECT(prepared.headers.empty());

        HttpClientHeader  callerCookie = {"Cookie"_a8, "manual=1"_a8};
        HttpClientRequest manualCookieSource;
        manualCookieSource.url     = "https://example.test/api/list"_a8;
        manualCookieSource.headers = {&callerCookie, 1};
        SC_TEST_EXPECT(session.prepareRequest(manualCookieSource, prepared));
        SC_TEST_EXPECT(prepared.headers.sizeInElements() == 2);
        SC_TEST_EXPECT(prepared.headers[0].value == "manual=1"_a8);
        SC_TEST_EXPECT(prepared.headers[1].name == "Authorization"_a8);
        SC_TEST_EXPECT(prepared.headers[1].value == "Basic dGVzdDpzZWNyZXQ="_a8);

        auto expectSessionUrlRejected = [&](StringSpan url)
        {
            HttpClientRequest invalidSource;
            invalidSource.url = url;
            expectSessionError(session.prepareRequest(invalidSource, prepared),
                               HttpClientError::SessionRequestUrlInvalid);
            expectSessionError(session.captureResponse(invalidSource, response),
                               HttpClientError::SessionRequestUrlInvalid);
        };

        {
            expectSessionUrlRejected("ftp://example.test/api/list"_a8);
        }
        {
            expectSessionUrlRejected("http://"_a8);
        }
        {
            expectSessionUrlRejected("https:///missing-host"_a8);
        }
        {
            expectSessionUrlRejected("https://example.test/bad url"_a8);
        }
        {
            static const char BadUrl[] = {'h', 't', 't', 'p', ':', '/', '/', 'b', 'a', 'd', '\0', 'h', 'o', 's', 't'};
            expectSessionUrlRejected({{BadUrl, sizeof(BadUrl)}, false, StringEncoding::Ascii});
        }

        session.clearAuthorizations();
        SC_TEST_EXPECT(session.getNumAuthorizations() == 0);
        SC_TEST_EXPECT(not session.findAuthorization("https://example.test"_a8, cachedAuthorization));
        SC_TEST_EXPECT(session.prepareRequest(source, prepared));
        SC_TEST_EXPECT(prepared.headers.sizeInElements() == 2);
        SC_TEST_EXPECT(prepared.headers[0].name == "X-Test"_a8);
        SC_TEST_EXPECT(prepared.headers[1].name == "Cookie"_a8);
        SC_TEST_EXPECT(prepared.headers[1].value == "sid=abc; global=1; scoped=1"_a8);

        session.clearCookies();
        SC_TEST_EXPECT(session.getNumCookies() == 0);
        SC_TEST_EXPECT(not session.findCookie("sid"_a8, "example.test"_a8, "/api"_a8, cookie));
        SC_TEST_EXPECT(not session.hasCookie("sid"_a8, "example.test"_a8, "/api"_a8));
        SC_TEST_EXPECT(session.prepareRequest(source, prepared));
        SC_TEST_EXPECT(prepared.headers.sizeInElements() == 1);
        SC_TEST_EXPECT(prepared.headers[0].name == "X-Test"_a8);

        {
            HttpClientSessionAuthCacheEntry tinyAuthEntries[1];
            HttpClientHeader                tinyRequestHeaders[1];
            char                            tinyStateScratch[24];

            HttpClientSessionMemory tinyMemory;
            tinyMemory.authEntries    = tinyAuthEntries;
            tinyMemory.requestHeaders = tinyRequestHeaders;
            tinyMemory.stateScratch   = tinyStateScratch;

            HttpClientSession tinySession;
            SC_TEST_EXPECT(tinySession.init(tinyMemory));
            SC_TEST_EXPECT(not tinySession.addAuthorization("https://example.test"_a8, "Basic x"_a8));
            SC_TEST_EXPECT(tinySession.getNumAuthorizations() == 0);
            SC_TEST_EXPECT(tinySession.addAuthorization("https://a"_a8, "Basic x"_a8));
            SC_TEST_EXPECT(tinySession.findAuthorization("https://a"_a8, cachedAuthorization));
            SC_TEST_EXPECT(cachedAuthorization == "Basic x"_a8);
            SC_TEST_EXPECT(not tinySession.addAuthorization("https://a"_a8, "Basic replacement"_a8));
            SC_TEST_EXPECT(tinySession.findAuthorization("https://a"_a8, cachedAuthorization));
            SC_TEST_EXPECT(cachedAuthorization == "Basic x"_a8);
        }

        {
            HttpClientSessionCookie tinyCookies[1];
            HttpClientHeader        tinyRequestHeaders[1];
            char                    tinyStateScratch[18];

            HttpClientSessionMemory tinyMemory;
            tinyMemory.cookies        = tinyCookies;
            tinyMemory.requestHeaders = tinyRequestHeaders;
            tinyMemory.stateScratch   = tinyStateScratch;

            HttpClientSession tinySession;
            SC_TEST_EXPECT(tinySession.init(tinyMemory));

            static const char  OversizedCookieHeaders[] = "HTTP/1.1 200 OK\r\n"
                                                          "Set-Cookie: long=123456789\r\n"
                                                          "\r\n";
            HttpClientResponse oversizedCookieResponse;
            oversizedCookieResponse.headers       = {OversizedCookieHeaders, sizeof(OversizedCookieHeaders) - 1};
            oversizedCookieResponse.headersLength = sizeof(OversizedCookieHeaders) - 1;
            expectSessionError(tinySession.captureResponse(responseRequest, oversizedCookieResponse),
                               HttpClientError::SessionStateStorageTooSmall);
            SC_TEST_EXPECT(tinySession.getNumCookies() == 0);

            static const char  RecoverableCookieHeaders[] = "HTTP/1.1 200 OK\r\n"
                                                            "Set-Cookie: x=1\r\n"
                                                            "\r\n";
            HttpClientResponse recoverableCookieResponse;
            recoverableCookieResponse.headers       = {RecoverableCookieHeaders, sizeof(RecoverableCookieHeaders) - 1};
            recoverableCookieResponse.headersLength = sizeof(RecoverableCookieHeaders) - 1;
            SC_TEST_EXPECT(tinySession.captureResponse(responseRequest, recoverableCookieResponse));
            SC_TEST_EXPECT(tinySession.findCookie("x"_a8, "example.test"_a8, "/api"_a8, cookie));
            SC_TEST_EXPECT(cookie.value == "1"_a8);

            static const char  FullCookieHeaders[] = "HTTP/1.1 200 OK\r\n"
                                                     "Set-Cookie: y=1\r\n"
                                                     "\r\n";
            HttpClientResponse fullCookieResponse;
            fullCookieResponse.headers       = {FullCookieHeaders, sizeof(FullCookieHeaders) - 1};
            fullCookieResponse.headersLength = sizeof(FullCookieHeaders) - 1;
            expectSessionError(tinySession.captureResponse(responseRequest, fullCookieResponse),
                               HttpClientError::SessionCookieCacheFull);
            SC_TEST_EXPECT(tinySession.getNumCookies() == 1);
        }

        HttpClientSessionRetryPolicy policy;
        policy.maxAttempts = 3;
        HttpClientSessionRetryState retryState;
        SC_TEST_EXPECT(not retryState.isStarted());
        SC_TEST_EXPECT(retryState.hasAttemptsRemaining());
        SC_TEST_EXPECT(retryState.getRemainingAttempts() == 1);
        SC_TEST_EXPECT(HttpClientSession::isIdempotentMethod(HttpClientRequest::HttpGET));
        SC_TEST_EXPECT(HttpClientSession::isIdempotentMethod(HttpClientRequest::HttpOPTIONS));
        SC_TEST_EXPECT(not HttpClientSession::isIdempotentMethod(HttpClientRequest::HttpPOST));
        SC_TEST_EXPECT(not HttpClientSession::isIdempotentMethod(static_cast<HttpClientRequest::Method>(0xFF)));
        SC_TEST_EXPECT(HttpClientSession::isRetryableStatusCode(503));
        SC_TEST_EXPECT(HttpClientSession::isRetryableStatusCode(429));
        SC_TEST_EXPECT(not HttpClientSession::isRetryableStatusCode(404));
        HttpClientSessionRetryPolicy invalidPolicy;
        invalidPolicy.maxAttempts = 0;
        expectSessionError(session.beginRetry(retryState, source, invalidPolicy),
                           HttpClientError::SessionRetryAttemptsInvalid);
        SC_TEST_EXPECT(not retryState.isStarted());
        SC_TEST_EXPECT(session.beginRetry(retryState, source, policy));
        SC_TEST_EXPECT(retryState.isStarted());
        SC_TEST_EXPECT(retryState.hasAttemptsRemaining());
        SC_TEST_EXPECT(retryState.getRemainingAttempts() == 2);
        response.statusCode = 503;
        SC_TEST_EXPECT(session.shouldRetry(retryState, Result(true), &response));
        SC_TEST_EXPECT(retryState.attemptsStarted == 2);
        SC_TEST_EXPECT(retryState.getRemainingAttempts() == 1);
        const Result transportFailure = Result::Error(HttpClientResultCategory, HttpClientError::RequestCancelled);
        SC_TEST_EXPECT(session.shouldRetry(retryState, transportFailure, nullptr));
        SC_TEST_EXPECT(retryState.attemptsStarted == 3);
        SC_TEST_EXPECT(not retryState.hasAttemptsRemaining());
        SC_TEST_EXPECT(retryState.getRemainingAttempts() == 0);
        SC_TEST_EXPECT(not session.shouldRetry(retryState, Result(true), &response));

        HttpClientRequest postSource;
        postSource.method     = HttpClientRequest::HttpPOST;
        postSource.url        = "https://example.test/api/list"_a8;
        postSource.body.bytes = {"body", 4};
        SC_TEST_EXPECT(session.beginRetry(retryState, postSource, policy));
        SC_TEST_EXPECT(not session.shouldRetry(retryState, transportFailure, nullptr));

        policy.retryNonIdempotentReplayableBody = true;
        SC_TEST_EXPECT(session.beginRetry(retryState, postSource, policy));
        SC_TEST_EXPECT(session.shouldRetry(retryState, transportFailure, nullptr));

        session.clear();
        SC_TEST_EXPECT(session.getNumCookies() == 0);
        SC_TEST_EXPECT(session.getNumAuthorizations() == 0);
    }

    void blockingTimeout()
    {
        AsyncEventLoop loop;
        SC_TEST_EXPECT(loop.create());

        TestServer server(loop);
        SC_TEST_EXPECT(server.start(report));
        server.server.onRequest = [](HttpConnection&) {};

        AsyncLoopTimeout backupTimeout;
        backupTimeout.callback = [this, &server](AsyncLoopTimeout::Result&) { SC_TEST_EXPECT(server.scheduleStop()); };
        SC_TEST_EXPECT(backupTimeout.start(loop, 500_ms));

        Thread clientThread;
        SC_TEST_EXPECT(clientThread.start(
            [&](Thread&)
            {
                HttpClient client;
                SC_TEST_EXPECT(client.init());

                CoreOperationMemory<64 * 1024, 8, 16, 4096, 16 * 1024> memory;

                HttpClientRequest  request;
                HttpClientResponse response;
                char               body[64]   = {};
                size_t             bodyLength = 0;

                request.url                               = server.endpoint.view();
                request.options.timeouts.requestTimeoutMs = 100;

                SC_TEST_EXPECT(not HttpClient::executeBlocking(request, response, {body, sizeof(body)}, bodyLength,
                                                               memory.memory));
                SC_TEST_EXPECT(client.close());
            }));

        SC_TEST_EXPECT(loop.run());
        (void)clientThread.join();
        SC_TEST_EXPECT(server.server.close());
        SC_TEST_EXPECT(loop.close());
    }

    void redirectPolicy()
    {
        struct DummyBodyProvider final : public HttpClientRequestBodyProvider
        {
            Result pullRequestBody(Span<char>, size_t& bytesWritten, bool& endReached) override
            {
                bytesWritten = 0;
                endReached   = true;
                return Result(true);
            }
        };
        DummyBodyProvider dummyBodyProvider;

        HttpClient client;
        SC_TEST_EXPECT(client.init());

        CoreOperationMemory<64 * 1024, 8, 16, 4096, 16 * 1024> memory;
        HttpClientOperation                                    operation;
        SC_TEST_EXPECT(operation.init(client, memory.memory));

        {
            HttpClientRequest request;
            request.url                   = "http://127.0.0.1:1/redirect"_a8;
            request.options.redirect.mode = static_cast<HttpClientRequestRedirectOptions::Mode>(0xFF);

            HttpClientResponse response;
            SC_TEST_EXPECT(
                request.validate().isError(HttpClientResultCategory, HttpClientError::RequestRedirectModeInvalid));
            SC_TEST_EXPECT(operation.start(request, response)
                               .isError(HttpClientResultCategory, HttpClientError::RequestRedirectModeInvalid));
        }

        {
            HttpClientRequest request;
            request.url                   = "http://127.0.0.1:1/redirect"_a8;
            request.method                = HttpClientRequest::HttpPOST;
            request.options.redirect.mode = HttpClientRequestRedirectOptions::FollowGetHead;

            HttpClientResponse response;
            SC_TEST_EXPECT(
                request.validate().isError(HttpClientResultCategory, HttpClientError::RequestRedirectMethodInvalid));
            SC_TEST_EXPECT(operation.start(request, response)
                               .isError(HttpClientResultCategory, HttpClientError::RequestRedirectMethodInvalid));
        }

        {
            HttpClientRequest request;
            request.url                   = "http://127.0.0.1:1/redirect"_a8;
            request.method                = HttpClientRequest::HttpPOST;
            request.options.redirect.mode = HttpClientRequestRedirectOptions::FollowAll;
            request.body.provider         = &dummyBodyProvider;
            request.body.sizeInBytes      = 4;
            request.body.canReplay        = true;
            request.body.framing          = HttpClientRequestBody::SizedStream;

            HttpClientResponse response;
            SC_TEST_EXPECT(request.validate().isError(HttpClientResultCategory,
                                                      HttpClientError::RequestRedirectBodyNotReplayable));
            SC_TEST_EXPECT(operation.start(request, response)
                               .isError(HttpClientResultCategory, HttpClientError::RequestRedirectBodyNotReplayable));
        }

        SC_TEST_EXPECT(operation.close());
        SC_TEST_EXPECT(client.close());
    }

    void protocolPreference()
    {
        HttpClient client;
        SC_TEST_EXPECT(client.init());

        CoreOperationMemory<64 * 1024, 8, 16, 4096, 16 * 1024> memory;
        HttpClientOperation                                    operation;
        SC_TEST_EXPECT(operation.init(client, memory.memory));

        {
            HttpClientRequest  request;
            HttpClientResponse response;

            request.url                         = "http://127.0.0.1:1/protocol"_a8;
            request.options.protocol.preference = static_cast<HttpClientRequestProtocolOptions::Preference>(0xFF);

            SC_TEST_EXPECT(request.validate().isError(HttpClientResultCategory,
                                                      HttpClientError::RequestProtocolPreferenceInvalid));
            SC_TEST_EXPECT(operation.start(request, response)
                               .isError(HttpClientResultCategory, HttpClientError::RequestProtocolPreferenceInvalid));
        }

#if SC_PLATFORM_APPLE
        {
            HttpClientRequest  request;
            HttpClientResponse response;

            request.url                         = "http://127.0.0.1:1/protocol"_a8;
            request.options.protocol.preference = HttpClientRequestProtocolOptions::Http11Only;

            SC_TEST_EXPECT(not operation.start(request, response));
        }

        {
            HttpClientRequest  request;
            HttpClientResponse response;

            request.url                         = "http://127.0.0.1:1/protocol"_a8;
            request.options.protocol.preference = HttpClientRequestProtocolOptions::Http2Required;

            SC_TEST_EXPECT(not operation.start(request, response));
        }
#endif

        SC_TEST_EXPECT(operation.close());
        SC_TEST_EXPECT(client.close());

        AsyncEventLoop loop;
        SC_TEST_EXPECT(loop.create());

        TestServer server(loop);
        SC_TEST_EXPECT(server.start(report));
        server.server.onRequest = [this](HttpConnection& httpConnection)
        {
            SC_TEST_EXPECT(httpConnection.response.startResponse(200));
            SC_TEST_EXPECT(httpConnection.response.addHeader("Content-Length"_a8, "2"_a8));
            SC_TEST_EXPECT(httpConnection.response.sendHeaders());
            SC_TEST_EXPECT(httpConnection.response.getWritableStream().write("OK"));
            SC_TEST_EXPECT(httpConnection.response.end());
        };

        Thread       clientThread;
        const Result clientStartResult = clientThread.start(
            [&](Thread&)
            {
                HttpClient localClient;
                SC_TEST_EXPECT(localClient.init());

                CoreOperationMemory<64 * 1024, 8, 16, 4096, 16 * 1024> localMemory;

                {
                    HttpClientRequest  request;
                    HttpClientResponse response;
                    char               body[64]   = {};
                    size_t             bodyLength = 0;

                    request.url                         = server.endpoint.view();
                    request.options.protocol.preference = HttpClientRequestProtocolOptions::Http2Preferred;

                    const Result result = HttpClient::executeBlocking(request, response, {body, sizeof(body)},
                                                                      bodyLength, localMemory.memory);
                    if (HttpClient::getCapabilities().protocolHttp2Preferred)
                    {
                        SC_TEST_EXPECT(result);
                        SC_TEST_EXPECT(response.statusCode == 200);
                        SC_TEST_EXPECT(StringView({body, bodyLength}, false, StringEncoding::Ascii) == "OK");
                        SC_TEST_EXPECT(response.negotiatedProtocol == HttpClientResponse::Protocol::Http11 or
                                       response.negotiatedProtocol == HttpClientResponse::Protocol::Unknown);
                    }
                    else
                    {
                        SC_TEST_EXPECT(
                            result.isError(HttpClientResultCategory, HttpClientError::Http2PreferredUnsupported));
                    }
                }

#if !SC_PLATFORM_APPLE
                {
                    HttpClientRequest  request;
                    HttpClientResponse response;
                    char               body[64]   = {};
                    size_t             bodyLength = 0;

                    request.url                         = server.endpoint.view();
                    request.options.protocol.preference = HttpClientRequestProtocolOptions::Http11Only;

                    SC_TEST_EXPECT(HttpClient::executeBlocking(request, response, {body, sizeof(body)}, bodyLength,
                                                               localMemory.memory));
                    SC_TEST_EXPECT(response.statusCode == 200);
                    SC_TEST_EXPECT(response.negotiatedProtocol == HttpClientResponse::Protocol::Http11);
                }
#endif

                SC_TEST_EXPECT(localClient.close());
                SC_TEST_EXPECT(server.scheduleStop());
            });
        SC_TEST_EXPECT(clientStartResult);

        SC_TEST_EXPECT(loop.run());
        (void)clientThread.join();
        SC_TEST_EXPECT(server.server.close());
        SC_TEST_EXPECT(loop.close());
    }

    void proxyOptions()
    {
        HttpClient client;
        SC_TEST_EXPECT(client.init());

        CoreOperationMemory<64 * 1024, 8, 16, 4096, 16 * 1024> memory;
        HttpClientOperation                                    operation;
        SC_TEST_EXPECT(operation.init(client, memory.memory));

        auto expectRejected = [&](HttpClientRequest& request, HttpClientError expectedError)
        {
            HttpClientResponse response;
            SC_TEST_EXPECT(request.validate().isError(HttpClientResultCategory, expectedError));
            SC_TEST_EXPECT(operation.start(request, response).isError(HttpClientResultCategory, expectedError));
            SC_TEST_EXPECT(not operation.isRequestInFlight());
        };

        {
            HttpClientRequest request;

            request.url                               = "http://127.0.0.1:1/proxy"_a8;
            request.options.proxy.mode                = static_cast<HttpClientRequestProxyOptions::Mode>(0xFF);
            request.options.timeouts.requestTimeoutMs = 1;

            expectRejected(request, HttpClientError::ProxyModeInvalid);
        }

        {
            HttpClientRequest request;

            request.url                               = "http://127.0.0.1:1/proxy"_a8;
            request.options.proxy.url                 = "http://127.0.0.1:1"_a8;
            request.options.timeouts.requestTimeoutMs = 1;

            expectRejected(request, HttpClientError::ProxyUrlWithoutHttpMode);
        }

        {
            HttpClientRequest request;

            request.url                               = "http://127.0.0.1:1/proxy"_a8;
            request.options.proxy.authorization       = "Basic dGVzdA=="_a8;
            request.options.timeouts.requestTimeoutMs = 1;

            expectRejected(request, HttpClientError::ProxyAuthorizationWithoutHttpMode);
        }

        {
            HttpClientRequest request;

            request.url                               = "http://127.0.0.1:1/proxy"_a8;
            request.options.proxy.mode                = HttpClientRequestProxyOptions::Http;
            request.options.proxy.url                 = "http://127.0.0.1:1"_a8;
            request.options.proxy.authorization       = "Basic bad\r\n"_a8;
            request.options.timeouts.requestTimeoutMs = 1;

            expectRejected(request, HttpClientError::ProxyAuthorizationInvalid);
        }

        {
            HttpClientRequest request;

            request.url                               = "http://127.0.0.1:1/proxy"_a8;
            request.options.proxy.mode                = HttpClientRequestProxyOptions::NoProxy;
            request.options.proxy.bypassList          = "127.0.0.1"_a8;
            request.options.timeouts.requestTimeoutMs = 1;

            expectRejected(request, HttpClientError::ProxyBypassListWithoutHttpMode);
        }

        {
            HttpClientRequest request;

            request.url                               = "http://127.0.0.1:1/proxy"_a8;
            request.options.proxy.mode                = HttpClientRequestProxyOptions::Http;
            request.options.proxy.url                 = "http://127.0.0.1:1"_a8;
            request.options.proxy.bypassList          = "bad\r\nlist"_a8;
            request.options.timeouts.requestTimeoutMs = 1;

            expectRejected(request, HttpClientError::ProxyBypassListInvalid);
        }

        auto expectProxyUrlRejected = [&](StringSpan proxyUrl, HttpClientError expectedError)
        {
            HttpClientRequest request;

            request.url                               = "http://127.0.0.1:1/proxy"_a8;
            request.options.proxy.mode                = HttpClientRequestProxyOptions::Http;
            request.options.proxy.url                 = proxyUrl;
            request.options.timeouts.requestTimeoutMs = 1;

            expectRejected(request, expectedError);
        };

        {
            expectProxyUrlRejected("https://127.0.0.1:1"_a8, HttpClientError::ProxyUrlSchemeUnsupported);
        }
        {
            expectProxyUrlRejected("http://"_a8, HttpClientError::ProxyUrlEmpty);
        }
        {
            expectProxyUrlRejected("http:///missing-host"_a8, HttpClientError::ProxyUrlHostEmpty);
        }
        {
            expectProxyUrlRejected("http://127.0.0.1:1/path"_a8, HttpClientError::ProxyUrlPathUnsupported);
        }
        {
            expectProxyUrlRejected("http://bad proxy:1"_a8, HttpClientError::ProxyUrlUnsafe);
        }
        {
            static const char BadProxyUrl[] = {'h', 't', 't',  'p', ':', '/', '/', 'b',
                                               'a', 'd', '\0', 'p', 'r', 'o', 'x', 'y'};
            expectProxyUrlRejected({{BadProxyUrl, sizeof(BadProxyUrl)}, false, StringEncoding::Ascii},
                                   HttpClientError::ProxyUrlUnsafe);
        }

#if SC_PLATFORM_APPLE
        {
            HttpClientRequest  request;
            HttpClientResponse response;

            request.url                               = "http://127.0.0.1:1/proxy"_a8;
            request.options.proxy.mode                = HttpClientRequestProxyOptions::NoProxy;
            request.options.timeouts.requestTimeoutMs = 1;

            SC_TEST_EXPECT(not operation.start(request, response));
        }
#endif

        SC_TEST_EXPECT(operation.close());
        SC_TEST_EXPECT(client.close());

#if !SC_PLATFORM_APPLE
        AsyncEventLoop loop;
        SC_TEST_EXPECT(loop.create());

        TestServer server(loop);
        SC_TEST_EXPECT(server.start(report));

        size_t receivedRequests = 0;
        server.server.onRequest = [this, &receivedRequests](HttpConnection& httpConnection)
        {
            receivedRequests += 1;
            if (receivedRequests == 1)
            {
                StringView proxyAuthorization;
                SC_TEST_EXPECT(httpConnection.request.getHeader("Proxy-Authorization"_a8, proxyAuthorization));
                SC_TEST_EXPECT(proxyAuthorization == "Basic dGVzdA=="_a8);
            }
            else
            {
                StringView proxyAuthorization;
                SC_TEST_EXPECT(not httpConnection.request.getHeader("Proxy-Authorization"_a8, proxyAuthorization));
            }
            SC_TEST_EXPECT(httpConnection.response.startResponse(200));
            SC_TEST_EXPECT(httpConnection.response.addHeader("Content-Length"_a8, "2"_a8));
            SC_TEST_EXPECT(httpConnection.response.sendHeaders());
            SC_TEST_EXPECT(httpConnection.response.getWritableStream().write("OK"));
            SC_TEST_EXPECT(httpConnection.response.end());
        };

        Thread       clientThread;
        const Result clientStartResult = clientThread.start(
            [&](Thread&)
            {
                HttpClient localClient;
                SC_TEST_EXPECT(localClient.init());

                CoreOperationMemory<64 * 1024, 8, 16, 4096, 16 * 1024> localMemory;

                {
                    HttpClientRequest  request;
                    HttpClientResponse response;
                    char               body[64]   = {};
                    size_t             bodyLength = 0;

                    request.url                               = "http://example.invalid/proxy-target"_a8;
                    request.options.proxy.mode                = HttpClientRequestProxyOptions::Http;
                    request.options.proxy.url                 = server.endpoint.view();
                    request.options.proxy.authorization       = "Basic dGVzdA=="_a8;
                    request.options.timeouts.requestTimeoutMs = 500;

                    SC_TEST_EXPECT(HttpClient::executeBlocking(request, response, {body, sizeof(body)}, bodyLength,
                                                               localMemory.memory));
                    SC_TEST_EXPECT(response.statusCode == 200);
                    SC_TEST_EXPECT(StringView({body, bodyLength}, false, StringEncoding::Ascii) == "OK");
                }

                {
                    HttpClientRequest  request;
                    HttpClientResponse response;
                    char               body[64]   = {};
                    size_t             bodyLength = 0;

                    request.url                = server.endpoint.view();
                    request.options.proxy.mode = HttpClientRequestProxyOptions::NoProxy;

                    SC_TEST_EXPECT(HttpClient::executeBlocking(request, response, {body, sizeof(body)}, bodyLength,
                                                               localMemory.memory));
                    SC_TEST_EXPECT(response.statusCode == 200);
                    SC_TEST_EXPECT(StringView({body, bodyLength}, false, StringEncoding::Ascii) == "OK");
                }

                {
                    HttpClientRequest  request;
                    HttpClientResponse response;
                    char               body[64]   = {};
                    size_t             bodyLength = 0;

                    request.url                         = server.endpoint.view();
                    request.options.proxy.mode          = HttpClientRequestProxyOptions::Http;
                    request.options.proxy.url           = "http://127.0.0.1:1"_a8;
                    request.options.proxy.bypassList    = "127.0.0.1,localhost"_a8;
                    request.options.proxy.authorization = "Basic dGVzdA=="_a8;
#if SC_PLATFORM_WINDOWS
                    SC_TEST_EXPECT(not HttpClient::getCapabilities().supportsRequestOptions(request.options));
                    request.options.proxy.authorization = {};
#endif
                    request.options.timeouts.requestTimeoutMs = 500;

                    SC_TEST_EXPECT(HttpClient::executeBlocking(request, response, {body, sizeof(body)}, bodyLength,
                                                               localMemory.memory));
                    SC_TEST_EXPECT(response.statusCode == 200);
                    SC_TEST_EXPECT(StringView({body, bodyLength}, false, StringEncoding::Ascii) == "OK");
                }

                SC_TEST_EXPECT(localClient.close());
                SC_TEST_EXPECT(server.scheduleStop());
            });
        SC_TEST_EXPECT(clientStartResult);

        SC_TEST_EXPECT(loop.run());
        (void)clientThread.join();
        SC_TEST_EXPECT(receivedRequests == 3);
        SC_TEST_EXPECT(server.server.close());
        SC_TEST_EXPECT(loop.close());
#endif
    }

    void cancelRequest()
    {
        AsyncEventLoop loop;
        SC_TEST_EXPECT(loop.create());

        TestServer server(loop);
        SC_TEST_EXPECT(server.start(report));
        server.server.onRequest = [](HttpConnection&) {};

        Thread clientThread;
        SC_TEST_EXPECT(clientThread.start(
            [&](Thread&)
            {
                HttpClient client;
                SC_TEST_EXPECT(client.init());

                CoreOperationMemory<64 * 1024, 8, 16, 4096, 16 * 1024> memory;
                HttpClientOperation                                    operation;
                SC_TEST_EXPECT(operation.init(client, memory.memory));

                HttpClientRequest  request;
                HttpClientResponse response;
                char               body[64] = {};

                PollResponseCollector collector;
                collector.bodyBuffer = {body, sizeof(body)};

                request.url = server.endpoint.view();
                // Keep cancellation bounded on backends where tearing down a blocked receive is not instantaneous,
                // while still preferring the explicit cancel path over a long fallback wait.
                request.options.timeouts.requestTimeoutMs = 100;
                SC_TEST_EXPECT(operation.start(request, response, &collector));
                SC_TEST_EXPECT(operation.cancel());
                while (not collector.completed)
                {
                    SC_TEST_EXPECT(operation.poll(5));
                }

                SC_TEST_EXPECT(not collector.finalRes);
                SC_TEST_EXPECT(operation.close());
                SC_TEST_EXPECT(client.close());
                SC_TEST_EXPECT(server.scheduleStop());
            }));

        SC_TEST_EXPECT(loop.run());
        (void)clientThread.join();
        SC_TEST_EXPECT(server.server.close());
        SC_TEST_EXPECT(loop.close());
    }

    void methodCoverage()
    {
        AsyncEventLoop loop;
        SC_TEST_EXPECT(loop.create());

        TestServer server(loop);
        SC_TEST_EXPECT(server.start(report));
        server.server.onRequest = [this](HttpConnection& client)
        {
            const HttpParser::Method method = client.request.getParser().method;
            SC_TEST_EXPECT(method == HttpParser::Method::HttpPUT);
            const StringSpan responseBody = "PUT"_a8;

            char      contentLength[16] = {};
            const int written = snprintf(contentLength, sizeof(contentLength), "%zu", responseBody.sizeInBytes());
            SC_TEST_EXPECT(written > 0);
            SC_TEST_EXPECT(client.response.startResponse(200));
            SC_TEST_EXPECT(
                client.response.addHeader("Content-Length"_a8, StringSpan({contentLength, static_cast<size_t>(written)},
                                                                          false, StringEncoding::Ascii)));
            SC_TEST_EXPECT(client.response.sendHeaders());
            if (responseBody.sizeInBytes() > 0)
            {
                SC_TEST_EXPECT(client.response.getWritableStream().write(responseBody.toCharSpan()));
            }
            SC_TEST_EXPECT(client.response.end());
        };

        Thread clientThread;
        SC_TEST_EXPECT(clientThread.start(
            [&](Thread&)
            {
                HttpClient client;
                SC_TEST_EXPECT(client.init());

                CoreOperationMemory<64 * 1024, 8, 16, 4096, 16 * 1024> memory;

                HttpClientRequest  request;
                HttpClientResponse response;
                char               body[64]   = {};
                size_t             bodyLength = 0;

                request.url    = server.endpoint.view();
                request.method = HttpClientRequest::HttpPUT;

                SC_TEST_EXPECT(
                    HttpClient::executeBlocking(request, response, {body, sizeof(body)}, bodyLength, memory.memory));
                SC_TEST_EXPECT(response.statusCode == 200);
                SC_TEST_EXPECT(StringView({body, bodyLength}, false, StringEncoding::Ascii) == "PUT");

                SC_TEST_EXPECT(client.close());
                SC_TEST_EXPECT(server.scheduleStop());
            }));

        SC_TEST_EXPECT(loop.run());
        (void)clientThread.join();
        SC_TEST_EXPECT(server.server.close());
        SC_TEST_EXPECT(loop.close());
    }

    void requestBodyCallbackContract()
    {
        struct Provider final : HttpClientRequestBodyProvider
        {
            size_t bytesToReport = 0;
            bool   endReached    = false;
            Result nextResult    = Result(true);
            size_t calls         = 0;

            Result pullRequestBody(Span<char>, size_t& bytesWritten, bool& outEndReached) override
            {
                calls += 1;
                bytesWritten  = bytesToReport;
                outEndReached = endReached;
                return nextResult;
            }
        } provider;

        HttpClientOperation operation;
        operation.currentRequest.body.framing     = HttpClientRequestBody::SizedStream;
        operation.currentRequest.body.sizeInBytes = 2;
        operation.currentRequest.body.provider    = &provider;

        char   storage[4] = {};
        Result error(true);
        bool   endReached = false;
        SC_TEST_EXPECT(operation.readRequestBodyChunk({}, error, endReached) == 0);
        SC_TEST_EXPECT(error.isError(HttpClientResultCategory, HttpClientError::RequestBodyDestinationEmpty));
        SC_TEST_EXPECT(provider.calls == 0);

        operation.currentRequest.body.provider = nullptr;
        SC_TEST_EXPECT(operation.readRequestBodyChunk(storage, error, endReached) == 0);
        SC_TEST_EXPECT(error.isError(HttpClientResultCategory, HttpClientError::RequestStreamProviderMissing));
        operation.currentRequest.body.provider = &provider;

        auto expectProviderError = [&](size_t bytes, bool finished, HttpClientError expectedError)
        {
            operation.resetRequestBodyState();
            provider.bytesToReport = bytes;
            provider.endReached    = finished;
            provider.nextResult    = Result(true);
            SC_TEST_EXPECT(operation.readRequestBodyChunk(storage, error, endReached) == 0);
            SC_TEST_EXPECT(error.isError(HttpClientResultCategory, expectedError));
        };

        expectProviderError(5, false, HttpClientError::RequestBodyProviderOverflow);
        expectProviderError(0, false, HttpClientError::RequestBodyProviderStalled);
        expectProviderError(3, false, HttpClientError::RequestBodyDeclaredSizeExceeded);
        expectProviderError(1, true, HttpClientError::RequestBodyDeclaredSizeIncomplete);

        operation.resetRequestBodyState();
        provider.nextResult = Result::Error(ResultCategory(0x80000000u), 77);
        SC_TEST_EXPECT(operation.readRequestBodyChunk(storage, error, endReached) == 0);
        SC_TEST_EXPECT(error.isError(ResultCategory(0x80000000u), 77));

        operation.resetRequestBodyState();
        provider.nextResult    = Result(true);
        provider.bytesToReport = 2;
        provider.endReached    = true;
        SC_TEST_EXPECT(operation.readRequestBodyChunk(storage, error, endReached) == 2);
        SC_TEST_EXPECT(error);
        SC_TEST_EXPECT(not endReached);
        SC_TEST_EXPECT(operation.readRequestBodyChunk(storage, error, endReached) == 0);
        SC_TEST_EXPECT(error);
        SC_TEST_EXPECT(endReached);
    }

    void streamedBodySizeValidation()
    {
        AsyncEventLoop loop;
        SC_TEST_EXPECT(loop.create());

        TestServer server(loop);
        SC_TEST_EXPECT(server.start(report));
        server.server.onRequest = [](HttpConnection&) {};

        struct FixedBodyProvider final : public HttpClientRequestBodyProvider
        {
            Span<const char> payload;

            bool sent = false;

            // Keep the malformed provider invalid even if the backend limits callback capacity.
            bool reportOversized = false;

            size_t offeredCapacity = 0;

            Result pullRequestBody(Span<char> dest, size_t& bytesWritten, bool& endReached) override
            {
                offeredCapacity = dest.sizeInBytes();
                bytesWritten    = 0;
                endReached      = false;
                if (sent)
                {
                    endReached = true;
                    return Result(true);
                }

                const size_t toCopy =
                    payload.sizeInBytes() < dest.sizeInBytes() ? payload.sizeInBytes() : dest.sizeInBytes();
                memcpy(dest.data(), payload.data(), toCopy);
                bytesWritten = reportOversized ? payload.sizeInBytes() : toCopy;
                sent         = true;
                endReached   = true;
                return Result(true);
            }
        };

        Thread clientThread;
        SC_TEST_EXPECT(clientThread.start(
            [&](Thread&)
            {
                HttpClient client;
                SC_TEST_EXPECT(client.init());

                CoreOperationMemory<64 * 1024, 8, 16, 4096, 16 * 1024> memory;

                {
                    FixedBodyProvider provider;
                    provider.payload = {"abc", 3};

                    HttpClientRequest  request;
                    HttpClientResponse response;
                    char               body[64]   = {};
                    size_t             bodyLength = 0;

                    request.url              = server.endpoint.view();
                    request.method           = HttpClientRequest::HttpPOST;
                    request.body.provider    = &provider;
                    request.body.sizeInBytes = 5;
                    request.body.framing     = HttpClientRequestBody::SizedStream;

                    const Result result =
                        HttpClient::executeBlocking(request, response, {body, sizeof(body)}, bodyLength, memory.memory);
                    SC_TEST_EXPECT(provider.sent);
                    const bool expected =
                        result.isError(HttpClientResultCategory, HttpClientError::RequestBodyDeclaredSizeIncomplete);
                    if (not expected)
                    {
                        report.console.print("Upload validation received error {} with callback capacity {}\n",
                                             static_cast<size_t>(result.errorValue()), provider.offeredCapacity);
                    }
                    SC_TEST_EXPECT(expected);
                }

                {
                    FixedBodyProvider provider;
                    provider.payload         = {"abcdef", 6};
                    provider.reportOversized = true;

                    HttpClientRequest  request;
                    HttpClientResponse response;
                    char               body[64]   = {};
                    size_t             bodyLength = 0;

                    request.url              = server.endpoint.view();
                    request.method           = HttpClientRequest::HttpPOST;
                    request.body.provider    = &provider;
                    request.body.sizeInBytes = 3;
                    request.body.framing     = HttpClientRequestBody::SizedStream;

                    const Result result =
                        HttpClient::executeBlocking(request, response, {body, sizeof(body)}, bodyLength, memory.memory);
                    SC_TEST_EXPECT(provider.sent);
                    const bool expected =
                        result.isError(HttpClientResultCategory, HttpClientError::RequestBodyDeclaredSizeExceeded) or
                        result.isError(HttpClientResultCategory, HttpClientError::RequestBodyProviderOverflow);
                    if (not expected)
                    {
                        report.console.print("Upload validation received error {} with callback capacity {}\n",
                                             static_cast<size_t>(result.errorValue()), provider.offeredCapacity);
                    }
                    SC_TEST_EXPECT(expected);
                }

                SC_TEST_EXPECT(client.close());
                SC_TEST_EXPECT(server.scheduleStop());
            }));

        SC_TEST_EXPECT(loop.run());
        (void)clientThread.join();
        SC_TEST_EXPECT(server.server.close());
        SC_TEST_EXPECT(loop.close());
    }

    void requestBodyFramingValidation()
    {
        struct FixedBodyProvider final : public HttpClientRequestBodyProvider
        {
            Result pullRequestBody(Span<char>, size_t& bytesWritten, bool& endReached) override
            {
                bytesWritten = 0;
                endReached   = true;
                return Result(true);
            }
        } provider;

        HttpClient client;
        SC_TEST_EXPECT(client.init());

        CoreOperationMemory<64 * 1024, 8, 16, 4096, 16 * 1024> memory;
        HttpClientOperation                                    operation;
        SC_TEST_EXPECT(operation.init(client, memory.memory));

        {
            HttpClientRequest  request;
            HttpClientResponse response;

            request.url              = "http://127.0.0.1:1/body"_a8;
            request.method           = HttpClientRequest::HttpPOST;
            request.body.bytes       = {"abc", 3};
            request.body.provider    = &provider;
            request.body.sizeInBytes = 3;
            request.body.framing     = HttpClientRequestBody::SizedStream;

            const Result validation = request.validate();
            SC_TEST_EXPECT(validation.category() == HttpClientResultCategory);
            SC_TEST_EXPECT(validation.errorValue() ==
                           static_cast<uint32_t>(HttpClientError::RequestStreamInlineBytesUnexpected));
            SC_TEST_EXPECT(not operation.start(request, response));
        }

        {
            HttpClientRequest  request;
            HttpClientResponse response;

            request.url              = "http://127.0.0.1:1/body"_a8;
            request.method           = HttpClientRequest::HttpPOST;
            request.body.bytes       = {"abc", 3};
            request.body.sizeInBytes = 4;
            request.body.framing     = HttpClientRequestBody::FixedSize;

            const Result validation = request.validate();
            SC_TEST_EXPECT(validation.category() == HttpClientResultCategory);
            SC_TEST_EXPECT(validation.errorValue() ==
                           static_cast<uint32_t>(HttpClientError::RequestFixedBodySizeMismatch));
            SC_TEST_EXPECT(not operation.start(request, response));
        }

        {
            HttpClientRequest  request;
            HttpClientResponse response;

            request.url              = "http://127.0.0.1:1/body"_a8;
            request.method           = HttpClientRequest::HttpPOST;
            request.body.provider    = &provider;
            request.body.sizeInBytes = 3;
            request.body.framing     = HttpClientRequestBody::ChunkedStream;

            const Result validation = request.validate();
            SC_TEST_EXPECT(validation.category() == HttpClientResultCategory);
            SC_TEST_EXPECT(validation.errorValue() ==
                           static_cast<uint32_t>(HttpClientError::RequestChunkedDeclaredSizeInvalid));
            SC_TEST_EXPECT(not operation.start(request, response));
        }

        {
            HttpClientRequest  request;
            HttpClientResponse response;
            HttpClientHeader   header  = {"Content-Length"_a8, "3"_a8};
            request.url                = "http://127.0.0.1:1/body"_a8;
            request.method             = HttpClientRequest::HttpPOST;
            request.body.bytes         = {"abc", 3};
            HttpClientHeader headers[] = {header, {"content-length"_a8, "3"_a8}};
            request.headers            = headers;
            SC_TEST_EXPECT(
                request.validate().isError(HttpClientResultCategory, HttpClientError::RequestContentLengthInvalid));
            request.headers = {headers, 1};
            SC_TEST_EXPECT(request.validate());
            request.body = {};
            SC_TEST_EXPECT(
                request.validate().isError(HttpClientResultCategory, HttpClientError::RequestContentLengthInvalid));

            request.url           = "http://127.0.0.1:1/body"_a8;
            request.method        = HttpClientRequest::HttpPOST;
            request.headers       = {&header, 1};
            request.body.provider = &provider;
            request.body.framing  = HttpClientRequestBody::ChunkedStream;

            const Result validation = request.validate();
            SC_TEST_EXPECT(validation.category() == HttpClientResultCategory);
            SC_TEST_EXPECT(validation.errorValue() ==
                           static_cast<uint32_t>(HttpClientError::RequestChunkedContentLengthConflict));
            SC_TEST_EXPECT(not operation.start(request, response));
        }

        {
            HttpClientRequest  request;
            HttpClientResponse response;
            HttpClientHeader   header = {"Transfer-Encoding"_a8, "chunked"_a8};

            request.url     = "http://127.0.0.1:1/body"_a8;
            request.headers = {&header, 1};

            const Result validation = request.validate();
            SC_TEST_EXPECT(validation.category() == HttpClientResultCategory);
            SC_TEST_EXPECT(validation.errorValue() ==
                           static_cast<uint32_t>(HttpClientError::RequestTransferEncodingForbidden));
            SC_TEST_EXPECT(not operation.start(request, response));
        }

#if SC_PLATFORM_LINUX || SC_PLATFORM_NETBSD || SC_PLATFORM_FREEBSD || SC_PLATFORM_OPENBSD
        {
            HttpClientRequest  request;
            HttpClientResponse response;

            request.url              = "http://127.0.0.1:1/body"_a8;
            request.method           = HttpClientRequest::HttpPOST;
            request.body.provider    = &provider;
            request.body.sizeInBytes = static_cast<uint64_t>(LONG_MAX) + 1;
            request.body.framing     = HttpClientRequestBody::SizedStream;

            SC_TEST_EXPECT(request.validate());
            const Result start = operation.start(request, response);
            SC_TEST_EXPECT(start.isError(HttpClientResultCategory, HttpClientError::RequestBodySizeUnsupported));
        }
#endif
#if SC_PLATFORM_WINDOWS
        {
            HttpClientRequest     request;
            HttpClientResponse    response;
            PollResponseCollector collector;

            request.url              = "http://127.0.0.1:1/body"_a8;
            request.method           = HttpClientRequest::HttpPOST;
            request.body.provider    = &provider;
            request.body.sizeInBytes = 0x100000000ull;
            request.body.framing     = HttpClientRequestBody::SizedStream;

            SC_TEST_EXPECT(request.validate());
            SC_TEST_EXPECT(operation.start(request, response, &collector));
            for (size_t attempt = 0; attempt < 1000 and not collector.completed; ++attempt)
            {
                SC_TEST_EXPECT(operation.poll(5));
            }
            SC_TEST_EXPECT(collector.completed);
            SC_TEST_EXPECT(
                collector.finalRes.isError(HttpClientResultCategory, HttpClientError::RequestBodySizeUnsupported));
        }
#endif

        SC_TEST_EXPECT(operation.close());
        SC_TEST_EXPECT(client.close());
    }

    void chunkedUpload()
    {
        AsyncEventLoop loop;
        SC_TEST_EXPECT(loop.create());

        TestServer server(loop);
        SC_TEST_EXPECT(server.start(report));

        static constexpr char   UploadBody[] = "ChunkedUploadBody";
        static constexpr size_t UploadSize   = sizeof(UploadBody) - 1;

        struct UploadCollector
        {
            HttpConnection* connection = nullptr;

            char   received[UploadSize] = {};
            size_t receivedSize         = 0;
            bool   responseSent         = false;

            void onData(AsyncBufferView::ID bufferID)
            {
                AsyncReadableStream& readable = connection->request.getReadableStream();
                Span<const char>     data;
                SC_ASSERT_RELEASE(readable.getBuffersPool().getReadableData(bufferID, data));
                SC_ASSERT_RELEASE(receivedSize + data.sizeInBytes() <= UploadSize);
                memcpy(received + receivedSize, data.data(), data.sizeInBytes());
                receivedSize += data.sizeInBytes();
                SC_ASSERT_RELEASE(connection->request.consumeBodyBytes(data.sizeInBytes()));
            }

            void onEnd()
            {
                SC_ASSERT_RELEASE(connection != nullptr);
                SC_ASSERT_RELEASE(connection->request.getBodyFramingKind() == HttpBodyFramingKind::Chunked);
                SC_ASSERT_RELEASE(receivedSize == UploadSize);
                SC_ASSERT_RELEASE(memcmp(received, UploadBody, UploadSize) == 0);
                responseSent = true;
                SC_ASSERT_RELEASE(connection->response.startResponse(200));
                SC_ASSERT_RELEASE(connection->response.addHeader("Content-Length"_a8, "2"_a8));
                SC_ASSERT_RELEASE(connection->response.sendHeaders());
                SC_ASSERT_RELEASE(connection->response.getWritableStream().write("OK"));
                SC_ASSERT_RELEASE(connection->response.end());
            }
        } uploadCollector;

        server.server.onRequest = [this, &uploadCollector](HttpConnection& client)
        {
            uploadCollector.connection = &client;
            SC_TEST_EXPECT(client.request.getParser().method == HttpParser::Method::HttpPOST);
            SC_TEST_EXPECT(client.request.getBodyFramingKind() == HttpBodyFramingKind::Chunked);
            const bool dataListenerAdded =
                client.request.getReadableStream().eventData.addListener<UploadCollector, &UploadCollector::onData>(
                    uploadCollector);
            SC_TEST_EXPECT(dataListenerAdded);
            const bool endListenerAdded =
                client.request.getReadableStream().eventEnd.addListener<UploadCollector, &UploadCollector::onEnd>(
                    uploadCollector);
            SC_TEST_EXPECT(endListenerAdded);
        };

        struct ChunkedBodyProvider final : public HttpClientRequestBodyProvider
        {
            Span<const char> payload;
            size_t           offset       = 0;
            size_t           maxChunkSize = 5;

            Result pullRequestBody(Span<char> dest, size_t& bytesWritten, bool& endReached) override
            {
                bytesWritten = 0;
                endReached   = false;
                if (offset >= payload.sizeInBytes())
                {
                    endReached = true;
                    return Result(true);
                }

                size_t remaining = payload.sizeInBytes() - offset;
                if (remaining > maxChunkSize)
                {
                    remaining = maxChunkSize;
                }
                const size_t toCopy = remaining < dest.sizeInBytes() ? remaining : dest.sizeInBytes();
                memcpy(dest.data(), payload.data() + offset, toCopy);
                offset += toCopy;
                bytesWritten = toCopy;
                endReached   = (offset >= payload.sizeInBytes());
                return Result(true);
            }
        };

        Thread clientThread;
        SC_TEST_EXPECT(clientThread.start(
            [&](Thread&)
            {
                ChunkedBodyProvider provider;
                provider.payload = {UploadBody, UploadSize};

                HttpClient client;
                SC_TEST_EXPECT(client.init());

                CoreOperationMemory<64 * 1024, 8, 16, 4096, 16 * 1024> memory;

                HttpClientRequest  request;
                HttpClientResponse response;
                char               body[64]   = {};
                size_t             bodyLength = 0;

                request.url           = server.endpoint.view();
                request.method        = HttpClientRequest::HttpPOST;
                request.body.provider = &provider;
                request.body.framing  = HttpClientRequestBody::ChunkedStream;

                SC_TEST_EXPECT(
                    HttpClient::executeBlocking(request, response, {body, sizeof(body)}, bodyLength, memory.memory));
                SC_TEST_EXPECT(response.statusCode == 200);
                SC_TEST_EXPECT(StringView({body, bodyLength}, false, StringEncoding::Ascii) == "OK");
                SC_TEST_EXPECT(client.close());
                SC_TEST_EXPECT(server.scheduleStop());
            }));

        SC_TEST_EXPECT(loop.run());
        (void)clientThread.join();
        SC_TEST_EXPECT(uploadCollector.responseSent);
        SC_TEST_EXPECT(server.server.close());
        SC_TEST_EXPECT(loop.close());
    }

    void pollGet()
    {
        AsyncEventLoop loop;
        SC_TEST_EXPECT(loop.create());

        TestServer server(loop);
        SC_TEST_EXPECT(server.start(report));
        server.server.onRequest = [this](HttpConnection& client)
        {
            SC_TEST_EXPECT(client.response.startResponse(200));
            SC_TEST_EXPECT(client.response.addHeader("Content-Length"_a8, "10"_a8));
            SC_TEST_EXPECT(client.response.sendHeaders());
            SC_TEST_EXPECT(client.response.getWritableStream().write("Hello Poll"));
            SC_TEST_EXPECT(client.response.end());
        };

        Thread clientThread;
        SC_TEST_EXPECT(clientThread.start(
            [&](Thread&)
            {
                HttpClient client;
                SC_TEST_EXPECT(client.init());

                CoreOperationMemory<64 * 1024, 8, 16, 4096, 16 * 1024> memory;
                HttpClientOperation                                    operation;
                SC_TEST_EXPECT(operation.init(client, memory.memory));

                HttpClientRequest  request;
                HttpClientResponse response;
                char               body[1024] = {};

                PollResponseCollector collector;
                collector.bodyBuffer = {body, sizeof(body)};

                request.url = server.endpoint.view();
                SC_TEST_EXPECT(operation.start(request, response, &collector));
                while (not collector.completed)
                {
                    SC_TEST_EXPECT(operation.poll(50));
                }

                SC_TEST_EXPECT(collector.finalRes);
                SC_TEST_EXPECT(collector.headCount == 1);
                SC_TEST_EXPECT(response.statusCode == 200);
                SC_TEST_EXPECT(StringView({body, collector.bodyLength}, false, StringEncoding::Ascii) == "Hello Poll");

                SC_TEST_EXPECT(operation.close());
                SC_TEST_EXPECT(client.close());
                SC_TEST_EXPECT(server.scheduleStop());
            }));

        SC_TEST_EXPECT(loop.run());
        (void)clientThread.join();
        SC_TEST_EXPECT(server.server.close());
        SC_TEST_EXPECT(loop.close());
    }

    struct LocalPeer
    {
        SocketDescriptor listener;
        SocketServer     server{listener};
        String           url = StringEncoding::Ascii;

        Result start(uint16_t port)
        {
            SocketIPAddress address;
            SC_TRY(address.fromAddressPort("127.0.0.1", port));
            SC_TRY(listener.create(address.getAddressFamily()));
            SC_TRY(server.bind(address));
            SC_TRY(server.listen(2));
            SC_TRY(listener.setBlocking(false));
            return Result(StringBuilder::format(url, "http://127.0.0.1:{}/start", port));
        }

        Result accept(SocketDescriptor& peer)
        {
            for (int i = 0; i < 2000; ++i)
            {
                if (server.accept(peer))
                    return peer.setBlocking(true);
                Thread::Sleep(1);
            }
            return Result(false);
        }

        Result respond(StringView raw)
        {
            SocketDescriptor peer;
            SC_TRY(accept(peer));
            SocketClient socket(peer);
            char         bytes[4096];
            Span<char>   received;
            SC_TRY(socket.readWithTimeout(bytes, received, 2000));
            return socket.write(raw.toCharSpan());
        }
    };

    void finalResponseAndReuse()
    {
        const uint16_t port = report.mapPort(6153);
        LocalPeer      peer;
        SC_TEST_EXPECT(peer.start(port));
        String target = StringEncoding::Ascii;
        SC_TEST_EXPECT(StringBuilder::format(target, "http://127.0.0.1:{}/final", port));
        HttpClient client;
        SC_TEST_EXPECT(client.init());
        CoreOperationMemory<2, 1, 1, 1024, 4096> memory;
        HttpClientOperation                      operation;
        SC_TEST_EXPECT(operation.init(client, memory.memory));
        HttpClientRequest request;
        request.url                               = peer.url.view();
        request.options.timeouts.requestTimeoutMs = 3000;
        HttpClientResponse response;

        struct Collector final : HttpClientOperationListener
        {
            int    heads     = 0;
            int    terminals = 0;
            int    status    = 0;
            size_t bytes     = 0;
            bool   stale     = false;
            bool   success   = false;

            void onResponseHead(HttpClientResponse& head) override
            {
                ++heads;
                status = head.statusCode;
                stale  = head.hasHeader("X-Intermediate");
            }
            void onResponseBody(Span<const char> body) override { bytes += body.sizeInBytes(); }
            void onResponseComplete() override
            {
                ++terminals;
                success = true;
            }
            void onError(Result) override { ++terminals; }
        };

        for (int round = 0; round < 6; ++round)
        {
            Collector  collector;
            const bool redirect           = round % 3 == 1;
            const bool truncated          = round % 3 == 0;
            request.options.redirect.mode = redirect ? HttpClientRequestRedirectOptions::FollowGetHead
                                                     : HttpClientRequestRedirectOptions::NoRedirects;
            SC_TEST_EXPECT(operation.start(request, response, &collector));
            if (redirect)
            {
                SC_TEST_EXPECT(peer.respond(
                    "HTTP/1.1 302 Found\r\nLocation: /final\r\nX-Intermediate: yes\r\nContent-Length: 0\r\nConnection: close\r\n\r\n"_a8));
            }
            if (truncated)
            {
                SC_TEST_EXPECT(
                    peer.respond("HTTP/1.1 200 OK\r\nContent-Length: 10\r\nConnection: close\r\n\r\nabc"_a8));
            }
            else
            {
#if SC_PLATFORM_LINUX || SC_PLATFORM_NETBSD || SC_PLATFORM_FREEBSD || SC_PLATFORM_OPENBSD
                SC_TEST_EXPECT(
                    peer.respond("HTTP/1.1 103 Early Hints\r\nX-Intermediate: yes\r\n\r\n"
                                 "HTTP/1.1 404 Not Found\r\nTransfer-Encoding: chunked\r\nConnection: close\r\n\r\n"
                                 "5\r\nhello\r\n0\r\nX-Intermediate: trailer\r\n\r\n"_a8));
#else
                SC_TEST_EXPECT(
                    peer.respond("HTTP/1.1 404 Not Found\r\nContent-Length: 5\r\nConnection: close\r\n\r\nhello"_a8));
#endif
            }
            for (int i = 0; i < 400 and operation.isRequestInFlight(); ++i)
                SC_TEST_EXPECT(operation.poll(10));
            SC_TEST_EXPECT(not operation.isRequestInFlight());
            SC_TEST_EXPECT(collector.terminals == 1);
            SC_TEST_EXPECT(collector.success == not truncated);
            if (not truncated)
            {
                SC_TEST_EXPECT(collector.heads == 1);
                SC_TEST_EXPECT(collector.status == 404);
                SC_TEST_EXPECT(not collector.stale);
                SC_TEST_EXPECT(not response.hasHeader("X-Intermediate"));
                SC_TEST_EXPECT(collector.bytes == 5);
                SC_TEST_EXPECT(response.redirectCount == (redirect ? 1u : 0u));
                SC_TEST_EXPECT(StringView(response.effectiveUrl) == (redirect ? target.view() : peer.url.view()));
            }
        }
        // A disabled or zero-hop policy must expose the redirect instead of contacting /final.
        for (int round = 0; round < 2; ++round)
        {
            Collector collector;
            request.options.redirect.mode         = round == 0 ? HttpClientRequestRedirectOptions::NoRedirects
                                                               : HttpClientRequestRedirectOptions::FollowGetHead;
            request.options.redirect.maxRedirects = round == 0 ? 1 : 0;
            SC_TEST_EXPECT(operation.start(request, response, &collector));
            SC_TEST_EXPECT(peer.respond(
                "HTTP/1.1 302 Found\r\nLocation: /final\r\nContent-Length: 0\r\nConnection: close\r\n\r\n"_a8));
            for (int i = 0; i < 400 and operation.isRequestInFlight(); ++i)
                SC_TEST_EXPECT(operation.poll(10));
            SC_TEST_EXPECT(collector.success and collector.terminals == 1);
            SC_TEST_EXPECT(collector.heads == 1 and collector.status == 302);
            SC_TEST_EXPECT(response.redirectCount == 0);
        }

        // Do not drain the one-slot queue. A producer waiting for space must exit on close.
        Collector pending;
        SC_TEST_EXPECT(operation.start(request, response, &pending));
        SC_TEST_EXPECT(peer.respond("HTTP/1.1 200 OK\r\nContent-Length: 5\r\nConnection: close\r\n\r\nhello"_a8));
        for (int i = 0; i < 2000 and not operation.hasPendingEvents(); ++i)
            Thread::Sleep(1);
        SC_TEST_EXPECT(operation.hasPendingEvents());
        SC_TEST_EXPECT(operation.close());
        SC_TEST_EXPECT(pending.heads == 0 and pending.terminals == 0);
        SC_TEST_EXPECT(not operation.isRequestInFlight());
        SC_TEST_EXPECT(operation.init(client, memory.memory));
        SC_TEST_EXPECT(operation.close());
        SC_TEST_EXPECT(client.close());
        SC_TEST_EXPECT(peer.server.close());
    }

    void restartFromTerminalCallbacks()
    {
        LocalPeer peer;
        SC_TEST_EXPECT(peer.start(report.mapPort(6154)));
        HttpClient client;
        SC_TEST_EXPECT(client.init());
        CoreOperationMemory<2, 1, 1, 1024, 4096> memory;
        HttpClientOperation                      operation;
        SC_TEST_EXPECT(operation.init(client, memory.memory));
        HttpClientRequest request;
        request.url                               = peer.url.view();
        request.options.timeouts.requestTimeoutMs = 3000;

        struct Listener final : HttpClientOperationListener
        {
            HttpClientOperation* operation = nullptr;
            HttpClientRequest*   request   = nullptr;
            HttpClientResponse   response;
            Listener*            next      = nullptr;
            Result               restarted = Result(false);

            int    heads       = 0;
            int    completions = 0;
            int    errors      = 0;
            int    status      = 0;
            char   body[8]     = {};
            size_t length      = 0;

            void onResponseHead(HttpClientResponse& head) override
            {
                ++heads;
                status = head.statusCode;
            }
            void onResponseBody(Span<const char> bytes) override
            {
                if (length + bytes.sizeInBytes() <= sizeof(body))
                    memcpy(body + length, bytes.data(), bytes.sizeInBytes());
                length += bytes.sizeInBytes();
            }
            void restart()
            {
                if (next and completions + errors == 1)
                    restarted = operation->start(*request, next->response, next);
            }
            void onResponseComplete() override
            {
                ++completions;
                restart();
            }
            void onError(Result) override
            {
                ++errors;
                restart();
            }
        };
        Listener calls[3];
        for (int i = 0; i < 2; ++i)
        {
            calls[i].operation = &operation;
            calls[i].request   = &request;
            calls[i].next      = &calls[i + 1];
        }
        const StringView replies[] = {"HTTP/1.1 200 OK\r\nContent-Length: 3\r\nConnection: close\r\n\r\none"_a8,
                                      "HTTP/1.1 200 OK\r\nContent-Length: 9\r\nConnection: close\r\n\r\nbad"_a8,
                                      "HTTP/1.1 201 Created\r\nContent-Length: 3\r\nConnection: close\r\n\r\ntwo"_a8};
        SC_TEST_EXPECT(operation.start(request, calls[0].response, &calls[0]));
        for (int i = 0; i < 3; ++i)
        {
            SC_TEST_EXPECT(peer.respond(replies[i]));
            for (int j = 0; j < 400 and calls[i].completions + calls[i].errors == 0; ++j)
                SC_TEST_EXPECT(operation.poll(10));
            if (i < 2)
                SC_TEST_EXPECT(calls[i].restarted);
        }
        SC_TEST_EXPECT(not operation.isRequestInFlight());
        SC_TEST_EXPECT(operation.close());
        SC_TEST_EXPECT(calls[0].completions == 1 and calls[0].errors == 0);
        SC_TEST_EXPECT(calls[0].heads == 1 and calls[0].status == 200);
        SC_TEST_EXPECT(calls[0].length == 3 and memcmp(calls[0].body, "one", 3) == 0);
        SC_TEST_EXPECT(calls[1].completions == 0 and calls[1].errors == 1);
        // A transport may report truncation before delivering the entire prefix.
        SC_TEST_EXPECT(calls[1].length <= 3 and memcmp(calls[1].body, "bad", calls[1].length) == 0);
        SC_TEST_EXPECT(calls[2].completions == 1 and calls[2].errors == 0);
        SC_TEST_EXPECT(calls[2].heads == 1 and calls[2].status == 201);
        SC_TEST_EXPECT(calls[2].length == 3 and memcmp(calls[2].body, "two", 3) == 0);
        SC_TEST_EXPECT(client.close());
    }

    void cancelStalledNetworkUpload()
    {
        LocalPeer peer;
        SC_TEST_EXPECT(peer.start(report.mapPort(6155)));
        AsyncEventLoop loop;
        SC_TEST_EXPECT(loop.create());
        HttpClient client;
        SC_TEST_EXPECT(client.init());
        UploadBuffers<32768, 1> buffers;

        AsyncOperationMemory<1024, 2, 4, 2, 1024, 4096> memory;

        AsyncClientOperation operation;

        HttpClientResponse response;
        HttpClientRequest  request;
        request.url                               = peer.url.view();
        request.options.timeouts.requestTimeoutMs = 10000;
        request.method                            = HttpClientRequest::HttpPOST;
        request.body.framing                      = HttpClientRequestBody::SizedStream;
        request.body.sizeInBytes                  = 65536;

        char                   body[16]  = {};
        AsyncResponseCollector collector = {&operation, {body, sizeof(body)}};

        auto  now    = []() { return Time::Monotonic::now().getMonotonicMilliseconds(); };
        auto& stream = operation.getResponseBodyStream();
        SC_TEST_EXPECT(
            (stream.eventEnd.addListener<AsyncResponseCollector, &AsyncResponseCollector::onEnd>(collector)));
        SC_TEST_EXPECT(
            (stream.eventError.addListener<AsyncResponseCollector, &AsyncResponseCollector::onError>(collector)));
        SC_TEST_EXPECT(
            (stream.eventData.addListener<AsyncResponseCollector, &AsyncResponseCollector::onData>(collector)));
        Atomic<bool> consumed = false;
        for (int round = 0; round < 2; ++round)
        {
            SC_TEST_EXPECT(operation.init(client, loop, memory.coreMemory, memory.asyncMemory));
            SocketDescriptor  connection;
            HttpClientRequest get;
            if (round == 0)
            {
                AsyncBufferView::ID id;
                Span<char>          bytes;
                SC_TEST_EXPECT(buffers.pool.requestNewBuffer(1, id, bytes));
                memset(bytes.data(), 'P', bytes.sizeInBytes());
                buffers.pool.setNewBufferSize(id, bytes.sizeInBytes());
                SC_TEST_EXPECT(operation.start(request, response, &buffers.pool));
                SC_TEST_EXPECT(
                    operation.getRequestBodySink().write(id, [&](AsyncBufferView::ID) { consumed.store(true); }));
                buffers.pool.unrefBuffer(id);
                SC_TEST_EXPECT(loop.runNoWait());
                SC_TEST_EXPECT(peer.accept(connection));
                // Observe actual payload on the wire. Leave the producer and peer open without sending the rest.
                SocketClient socket(connection);
                char         data[4096];
                bool         sawPayload = false;
                for (int i = 0; i < 16 and not sawPayload; ++i)
                {
                    Span<char> received;
                    SC_TEST_EXPECT(socket.readWithTimeout(data, received, 2000));
                    sawPayload = StringView(received, false, StringEncoding::Ascii).containsString("PPPPPPPP");
                }
                SC_TEST_EXPECT(sawPayload);
                for (int i = 0; i < 2000 and not consumed.load(); ++i)
                    Thread::Sleep(1);
                SC_TEST_EXPECT(consumed.load());
                SC_TEST_EXPECT(operation.isRequestInFlight());
            }
            else
            {
                collector.completed = false;
                collector.finalRes  = Result(true);
                get.url             = peer.url.view();
                SC_TEST_EXPECT(operation.start(get, response));
                SC_TEST_EXPECT(peer.respond("HTTP/1.1 200 OK\r\nContent-Length: 2\r\nConnection: close\r\n\r\nok"_a8));
            }
            const auto start = now();
            if (round == 0)
                SC_TEST_EXPECT(operation.cancel());
            while (not collector.completed and now() - start < 3000)
            {
                SC_TEST_EXPECT(loop.runNoWait());
                Thread::Sleep(1);
            }
            SC_TEST_EXPECT(collector.completed);
            SC_TEST_EXPECT(not operation.isRequestInFlight());
            SC_TEST_EXPECT(operation.close());
            SC_TEST_EXPECT(loop.runNoWait());
            if (round == 0)
            {
                SC_TEST_EXPECT(now() - start < 3000);
                SC_TEST_EXPECT(collector.finalRes.isError(HttpClientResultCategory, HttpClientError::RequestCancelled));
                SC_TEST_EXPECT(collector.bodyLength == 0);
            }
            else
            {
                SC_TEST_EXPECT(collector.finalRes);
                SC_TEST_EXPECT(response.statusCode == 200);
                SC_TEST_EXPECT(collector.bodyLength == 2 and memcmp(body, "ok", 2) == 0);
            }
        }
        SC_TEST_EXPECT(client.close());
        SC_TEST_EXPECT(loop.close());
    }

    void cancelWaitingUpload()
    {
        AsyncEventLoop loop;
        SC_TEST_EXPECT(loop.create());
        HttpClient client;
        SC_TEST_EXPECT(client.init());
        UploadBuffers<1024, 2>                          buffers;
        AsyncOperationMemory<1024, 2, 4, 2, 1024, 4096> memory;
        AsyncClientOperation                            operation;
        SC_TEST_EXPECT(operation.init(client, loop, memory.coreMemory, memory.asyncMemory));
        operation.requestBodyBuffersPool = &buffers.pool;
        operation.uploadTimeoutMs        = 2000;
        Thread worker;
        Result result(true);
        SC_TEST_EXPECT(worker.start(
            [&](Thread&)
            {
                char   data[8];
                size_t written = 0;
                bool   end     = false;
                result         = operation.pullRequestBody(data, written, end);
            }));
        SC_TEST_EXPECT(operation.cancel());
        SC_TEST_EXPECT(worker.join());
        SC_TEST_EXPECT(result.isError(HttpClientResultCategory, HttpClientError::RequestCancelled));
        operation.resetRequestBodyState();
        operation.uploadTimeoutMs = 5;
        char   data[8];
        size_t written = 0;
        bool   end     = false;
        SC_TEST_EXPECT(operation.pullRequestBody(data, written, end)
                           .isError(HttpClientResultCategory, HttpClientError::TransportFailed));
        SC_TEST_EXPECT(operation.close());
        SC_TEST_EXPECT(client.close());
        SC_TEST_EXPECT(loop.close());
    }

    void pollConcurrentGets()
    {
        AsyncEventLoop loop;
        SC_TEST_EXPECT(loop.create());

        TestServer server(loop);
        SC_TEST_EXPECT(server.start(report));
        server.server.onRequest = [this](HttpConnection& client)
        {
            SC_TEST_EXPECT(client.response.startResponse(200));
            SC_TEST_EXPECT(client.response.addHeader("Content-Length"_a8, "6"_a8));
            SC_TEST_EXPECT(client.response.sendHeaders());
            SC_TEST_EXPECT(client.response.getWritableStream().write("ABCDEF"));
            SC_TEST_EXPECT(client.response.end());
        };

        Thread clientThread;
        SC_TEST_EXPECT(clientThread.start(
            [&](Thread&)
            {
                static constexpr int NumClients = 3;

                HttpClient client;
                SC_TEST_EXPECT(client.init());

                CoreOperationMemory<64 * 1024, 8, 16, 4096, 16 * 1024> memories[NumClients];
                HttpClientOperation                                    operations[NumClients];
                HttpClientResponse                                     responses[NumClients];
                PollResponseCollector                                  collectors[NumClients];
                char                                                   bodies[NumClients][64] = {};

                for (int idx = 0; idx < NumClients; ++idx)
                {
                    collectors[idx].bodyBuffer = {bodies[idx], sizeof(bodies[idx])};
                    SC_TEST_EXPECT(operations[idx].init(client, memories[idx].memory));

                    HttpClientRequest request;
                    request.url = server.endpoint.view();
                    SC_TEST_EXPECT(operations[idx].start(request, responses[idx], &collectors[idx]));
                }

                bool allCompleted = false;
                while (not allCompleted)
                {
                    allCompleted = true;
                    for (int idx = 0; idx < NumClients; ++idx)
                    {
                        if (not collectors[idx].completed)
                        {
                            allCompleted = false;
                            SC_TEST_EXPECT(operations[idx].poll(10));
                        }
                    }
                }

                for (int idx = 0; idx < NumClients; ++idx)
                {
                    SC_TEST_EXPECT(collectors[idx].finalRes);
                    SC_TEST_EXPECT(collectors[idx].headCount == 1);
                    SC_TEST_EXPECT(responses[idx].statusCode == 200);
                    SC_TEST_EXPECT(StringView({bodies[idx], collectors[idx].bodyLength}, false,
                                              StringEncoding::Ascii) == "ABCDEF");
                    SC_TEST_EXPECT(operations[idx].close());
                }

                SC_TEST_EXPECT(client.close());
                SC_TEST_EXPECT(server.scheduleStop());
            }));

        SC_TEST_EXPECT(loop.run());
        (void)clientThread.join();
        SC_TEST_EXPECT(server.server.close());
        SC_TEST_EXPECT(loop.close());
    }

    void operationSchedulerValidation()
    {
        HttpClient client;
        SC_TEST_EXPECT(client.init());

        CoreOperationMemory<1024, 2, 2, 64, 128> memories[2];
        HttpClientOperation                      operations[2];
        SC_TEST_EXPECT(operations[0].init(client, memories[0].memory));

        HttpClientOperation*               operationPointers[2] = {&operations[0], nullptr};
        uint8_t                            readyOperations[2]   = {7, 9};
        HttpClientOperationSchedulerMemory memory;
        memory.operations      = {operationPointers, 2};
        memory.readyOperations = {readyOperations, 2};

        HttpClientOperationScheduler scheduler;
        SC_TEST_EXPECT(
            scheduler.init({}).isError(HttpClientResultCategory, HttpClientError::SchedulerOperationsMissing));
        HttpClientOperationSchedulerMemory tooSmall = memory;
        tooSmall.readyOperations                    = {readyOperations, 1};
        SC_TEST_EXPECT(
            scheduler.init(tooSmall).isError(HttpClientResultCategory, HttpClientError::SchedulerReadyStorageTooSmall));

        SC_TEST_EXPECT(
            scheduler.init(memory).isError(HttpClientResultCategory, HttpClientError::SchedulerOperationNull));
        SC_TEST_EXPECT(operations[0].notifier == nullptr);
        SC_TEST_EXPECT(readyOperations[0] == 7 and readyOperations[1] == 9);

        operationPointers[1] = &operations[1];
        SC_TEST_EXPECT(scheduler.init(memory).isError(HttpClientResultCategory,
                                                      HttpClientError::SchedulerOperationNotInitialized));
        SC_TEST_EXPECT(operations[0].notifier == nullptr);
        SC_TEST_EXPECT(readyOperations[0] == 7 and readyOperations[1] == 9);

        SC_TEST_EXPECT(operations[1].init(client, memories[1].memory));
        SC_TEST_EXPECT(scheduler.init(memory));
        SC_TEST_EXPECT(
            scheduler.init(memory).isError(HttpClientResultCategory, HttpClientError::SchedulerAlreadyInitialized));
        HttpClientOperation unregistered;
        SC_TEST_EXPECT(scheduler.markReady(unregistered)
                           .isError(HttpClientResultCategory, HttpClientError::SchedulerOperationNotRegistered));
        SC_TEST_EXPECT(scheduler.close());
        SC_TEST_EXPECT(operations[0].notifier == nullptr and operations[1].notifier == nullptr);

        size_t numPolled = 0;
        SC_TEST_EXPECT(scheduler.markReady(operations[0])
                           .isError(HttpClientResultCategory, HttpClientError::SchedulerNotInitialized));
        SC_TEST_EXPECT(
            scheduler.pollReady(numPolled).isError(HttpClientResultCategory, HttpClientError::SchedulerNotInitialized));
        SC_TEST_EXPECT(
            scheduler.pollAll(numPolled).isError(HttpClientResultCategory, HttpClientError::SchedulerNotInitialized));

        SC_TEST_EXPECT(operations[1].close());
        SC_TEST_EXPECT(operations[0].close());
        SC_TEST_EXPECT(client.close());
    }

    void operationScheduler()
    {
        AsyncEventLoop loop;
        SC_TEST_EXPECT(loop.create());

        TestServer server(loop);
        SC_TEST_EXPECT(server.start(report));
        server.server.onRequest = [this](HttpConnection& client)
        {
            SC_TEST_EXPECT(client.response.startResponse(200));
            SC_TEST_EXPECT(client.response.addHeader("Content-Length"_a8, "5"_a8));
            SC_TEST_EXPECT(client.response.sendHeaders());
            SC_TEST_EXPECT(client.response.getWritableStream().write("READY"));
            SC_TEST_EXPECT(client.response.end());
        };

        Thread clientThread;
        SC_TEST_EXPECT(clientThread.start(
            [&](Thread&)
            {
                static constexpr int NumClients = 3;

                HttpClient client;
                SC_TEST_EXPECT(client.init());

                CoreOperationMemory<64 * 1024, 8, 16, 4096, 16 * 1024> memories[NumClients];
                HttpClientOperation                                    operations[NumClients];
                HttpClientOperation*                                   operationPointers[NumClients];
                uint8_t                                                readyOperations[NumClients] = {};
                HttpClientResponse                                     responses[NumClients];
                PollResponseCollector                                  collectors[NumClients];
                char                                                   bodies[NumClients][32] = {};

                for (int idx = 0; idx < NumClients; ++idx)
                {
                    collectors[idx].bodyBuffer = {bodies[idx], sizeof(bodies[idx])};
                    SC_TEST_EXPECT(operations[idx].init(client, memories[idx].memory));
                    operationPointers[idx] = &operations[idx];
                }

                HttpClientOperationSchedulerMemory schedulerMemory;
                schedulerMemory.operations      = {operationPointers, NumClients};
                schedulerMemory.readyOperations = {readyOperations, NumClients};

                HttpClientOperationScheduler scheduler;
                SC_TEST_EXPECT(scheduler.init(schedulerMemory));
                SC_TEST_EXPECT(scheduler.getNumOperations() == NumClients);
                SC_TEST_EXPECT(scheduler.getNumReadyOperations() == NumClients);
                SC_TEST_EXPECT(scheduler.getNumRequestsInFlight() == 0);
                SC_TEST_EXPECT(scheduler.isOperationRegistered(operations[0]));

                for (int idx = 0; idx < NumClients; ++idx)
                {
                    HttpClientRequest request;
                    request.url = server.endpoint.view();
                    SC_TEST_EXPECT(operations[idx].start(request, responses[idx], &collectors[idx]));
                }
                SC_TEST_EXPECT(scheduler.getNumRequestsInFlight() == NumClients);

                while (scheduler.hasRequestsInFlight())
                {
                    size_t numPolled = 0;
                    SC_TEST_EXPECT(scheduler.pollReady(numPolled, 50));
                }

                for (int idx = 0; idx < NumClients; ++idx)
                {
                    SC_TEST_EXPECT(collectors[idx].completed);
                    SC_TEST_EXPECT(collectors[idx].finalRes);
                    SC_TEST_EXPECT(collectors[idx].headCount == 1);
                    SC_TEST_EXPECT(responses[idx].statusCode == 200);
                    SC_TEST_EXPECT(
                        StringView({bodies[idx], collectors[idx].bodyLength}, false, StringEncoding::Ascii) == "READY");
                }

                size_t numPolled = 1;
                SC_TEST_EXPECT(scheduler.pollAll(numPolled));
                SC_TEST_EXPECT(numPolled == NumClients);
                SC_TEST_EXPECT(scheduler.close());
                SC_TEST_EXPECT(scheduler.getNumOperations() == 0);
                SC_TEST_EXPECT(scheduler.getNumRequestsInFlight() == 0);
                SC_TEST_EXPECT(not scheduler.isOperationRegistered(operations[0]));

                for (int idx = 0; idx < NumClients; ++idx)
                {
                    SC_TEST_EXPECT(operations[idx].close());
                }

                SC_TEST_EXPECT(client.close());
                SC_TEST_EXPECT(server.scheduleStop());
            }));

        SC_TEST_EXPECT(loop.run());
        (void)clientThread.join();
        SC_TEST_EXPECT(server.server.close());
        SC_TEST_EXPECT(loop.close());
    }

    void asyncGet()
    {
        AsyncEventLoop loop;
        SC_TEST_EXPECT(loop.create());

        TestServer server(loop);
        SC_TEST_EXPECT(server.start(report));
        server.server.onRequest = [this](HttpConnection& client)
        {
            SC_TEST_EXPECT(client.response.startResponse(200));
            SC_TEST_EXPECT(client.response.addHeader("Content-Length"_a8, "11"_a8));
            SC_TEST_EXPECT(client.response.sendHeaders());
            SC_TEST_EXPECT(client.response.getWritableStream().write("Hello Async"));
            SC_TEST_EXPECT(client.response.end());
        };

        HttpClient client;
        SC_TEST_EXPECT(client.init());

        AsyncOperationMemory<64 * 1024, 8, 16, 8, 4096, 16 * 1024> memory;
        AsyncClientOperation                                       operation;
        SC_TEST_EXPECT(operation.init(client, loop, memory.coreMemory, memory.asyncMemory));

        HttpClientRequest  request;
        HttpClientResponse response;
        char               body[1024] = {};

        AsyncResponseCollector collector = {&operation, {body, sizeof(body)}};
        const bool             headAdded =
            operation.eventResponseHead.addListener<AsyncResponseCollector, &AsyncResponseCollector::onHead>(collector);
        const bool dataAdded =
            operation.getResponseBodyStream()
                .eventData.addListener<AsyncResponseCollector, &AsyncResponseCollector::onData>(collector);
        const bool endAdded =
            operation.getResponseBodyStream()
                .eventEnd.addListener<AsyncResponseCollector, &AsyncResponseCollector::onEnd>(collector);
        const bool errorAdded =
            operation.getResponseBodyStream()
                .eventError.addListener<AsyncResponseCollector, &AsyncResponseCollector::onError>(collector);
        SC_TEST_EXPECT(headAdded);
        SC_TEST_EXPECT(dataAdded);
        SC_TEST_EXPECT(endAdded);
        SC_TEST_EXPECT(errorAdded);

        request.url = server.endpoint.view();
        SC_TEST_EXPECT(operation.start(request, response));
        while (not collector.completed)
        {
            SC_TEST_EXPECT(loop.runOnce());
        }

        SC_TEST_EXPECT(collector.finalRes);
        SC_TEST_EXPECT(collector.headCount == 1);
        SC_TEST_EXPECT(response.statusCode == 200);
        SC_TEST_EXPECT(StringView({body, collector.bodyLength}, false, StringEncoding::Ascii) == "Hello Async");

        SC_TEST_EXPECT(operation.close());
        SC_TEST_EXPECT(server.server.stop());
        SC_TEST_EXPECT(server.server.close());
        SC_TEST_EXPECT(client.close());
        SC_TEST_EXPECT(loop.close());
    }

    void asyncConcurrentGets()
    {
        AsyncEventLoop loop;
        SC_TEST_EXPECT(loop.create());

        TestServer server(loop);
        SC_TEST_EXPECT(server.start(report));
        server.server.onRequest = [this](HttpConnection& client)
        {
            SC_TEST_EXPECT(client.response.startResponse(200));
            SC_TEST_EXPECT(client.response.addHeader("Content-Length"_a8, "4"_a8));
            SC_TEST_EXPECT(client.response.sendHeaders());
            SC_TEST_EXPECT(client.response.getWritableStream().write("PING"));
            SC_TEST_EXPECT(client.response.end());
        };

        static constexpr int NumClients = 3;

        HttpClient client;
        SC_TEST_EXPECT(client.init());

        AsyncOperationMemory<64 * 1024, 8, 16, 8, 4096, 16 * 1024> memories[NumClients];
        AsyncClientOperation                                       operations[NumClients];
        AsyncResponseCollector                                     collectors[NumClients];
        HttpClientResponse                                         responses[NumClients];
        char                                                       bodies[NumClients][32] = {};

        for (int idx = 0; idx < NumClients; ++idx)
        {
            SC_TEST_EXPECT(operations[idx].init(client, loop, memories[idx].coreMemory, memories[idx].asyncMemory));
            collectors[idx].operation  = &operations[idx];
            collectors[idx].bodyBuffer = {bodies[idx], sizeof(bodies[idx])};
            const bool headAdded =
                operations[idx].eventResponseHead.addListener<AsyncResponseCollector, &AsyncResponseCollector::onHead>(
                    collectors[idx]);
            const bool dataAdded =
                operations[idx]
                    .getResponseBodyStream()
                    .eventData.addListener<AsyncResponseCollector, &AsyncResponseCollector::onData>(collectors[idx]);
            const bool endAdded =
                operations[idx]
                    .getResponseBodyStream()
                    .eventEnd.addListener<AsyncResponseCollector, &AsyncResponseCollector::onEnd>(collectors[idx]);
            const bool errorAdded =
                operations[idx]
                    .getResponseBodyStream()
                    .eventError.addListener<AsyncResponseCollector, &AsyncResponseCollector::onError>(collectors[idx]);
            SC_TEST_EXPECT(headAdded);
            SC_TEST_EXPECT(dataAdded);
            SC_TEST_EXPECT(endAdded);
            SC_TEST_EXPECT(errorAdded);

            HttpClientRequest request;
            request.url = server.endpoint.view();
            SC_TEST_EXPECT(operations[idx].start(request, responses[idx]));
        }

        bool allCompleted = false;
        while (not allCompleted)
        {
            allCompleted = true;
            for (int idx = 0; idx < NumClients; ++idx)
            {
                if (not collectors[idx].completed)
                {
                    allCompleted = false;
                }
            }
            if (not allCompleted)
            {
                SC_TEST_EXPECT(loop.runOnce());
            }
        }

        for (int idx = 0; idx < NumClients; ++idx)
        {
            SC_TEST_EXPECT(collectors[idx].finalRes);
            SC_TEST_EXPECT(collectors[idx].headCount == 1);
            SC_TEST_EXPECT(responses[idx].statusCode == 200);
            SC_TEST_EXPECT(StringView({bodies[idx], collectors[idx].bodyLength}, false, StringEncoding::Ascii) ==
                           "PING");
            SC_TEST_EXPECT(operations[idx].close());
        }

        SC_TEST_EXPECT(server.server.stop());
        SC_TEST_EXPECT(server.server.close());
        SC_TEST_EXPECT(client.close());
        SC_TEST_EXPECT(loop.close());
    }

    void asyncDownloadLarge()
    {
        static constexpr size_t PayloadSize = 8 * 1024 * 1024;

        struct Watchdog
        {
            Atomic<bool> finished     = false;
            Atomic<bool> waitingDrain = false;

            Atomic<int32_t> phase = 0;

            Atomic<int32_t> serverRemaining = 0;
            Atomic<int32_t> clientReceived  = 0;
            Atomic<int32_t> responseHeads   = 0;
            Atomic<int32_t> drainCallbacks  = 0;
            Atomic<int32_t> writerStop      = 0;

            Atomic<int32_t> requestStartedMs = -1;

            const Time::Monotonic started = Time::Monotonic::now();

            Thread thread;

            void print(const char* reason)
            {
                const char* phases[]      = {"setup",        "request start", "transfer",  "operation close",
                                             "server close", "client close",  "loop close"};
                const char* writerStops[] = {"not started", "buffer unavailable", "write rejected", "end requested"};
                fprintf(stderr,
                        "HttpClientTest async download large %s; last observed phase=%s serverRemaining=%d "
                        "clientReceived=%d responseHeads=%d waitingDrain=%d drainCallbacks=%d writerStop=%s\n",
                        reason, phases[phase.load()], serverRemaining.load(), clientReceived.load(),
                        responseHeads.load(), static_cast<int>(waitingDrain.load()), drainCallbacks.load(),
                        writerStops[writerStop.load()]);
                fflush(stderr);
            }

            ~Watchdog()
            {
                finished.store(true);
                if (thread.wasStarted())
                {
                    (void)thread.join();
                }
            }
        } watchdog;
        watchdog.serverRemaining.store(static_cast<int32_t>(PayloadSize));
        Watchdog*    watchdogPointer = &watchdog;
        const Result watchdogStarted = watchdog.thread.start(
            [watchdogPointer](Thread&)
            {
                bool reportedSlow = false;
                while (not watchdogPointer->finished.load())
                {
                    const auto sinceSetup = Time::Monotonic::now().getMonotonicMilliseconds() -
                                            watchdogPointer->started.getMonotonicMilliseconds();
                    const int32_t requestStartedMs = watchdogPointer->requestStartedMs.load();
                    const auto    elapsed          = requestStartedMs < 0 ? sinceSetup : sinceSetup - requestStartedMs;
                    if (requestStartedMs >= 0 and elapsed > 10000 and not reportedSlow)
                    {
                        watchdogPointer->print("exceeded 10 seconds");
                        reportedSlow = true;
                    }
                    // Allow the unchanged 30-second request timeout to report its own error first.
                    if (elapsed > 45000)
                    {
                        watchdogPointer->print("exceeded 45 seconds");
                        abort();
                    }
                    Thread::Sleep(10);
                }
            });
        SC_TEST_EXPECT(watchdogStarted);
        if (not watchdogStarted)
        {
            return;
        }

        using DownloadMemory = AsyncOperationMemory<1024 * 1024, 32, 64, 8, 8192, 16 * 1024>;
        void* memoryStorage  = malloc(sizeof(DownloadMemory));
        SC_TEST_EXPECT(memoryStorage != nullptr);
        if (memoryStorage == nullptr)
        {
            return;
        }
        DownloadMemory* memoryPointer = reinterpret_cast<DownloadMemory*>(memoryStorage);
        placementNew(*memoryPointer);
        DownloadMemory& memory = *memoryPointer;

        auto freeMemory = MakeDeferred(
            [&]
            {
                dtor(memory);
                free(memoryStorage);
            });

        AsyncEventLoop loop;
        SC_TEST_EXPECT(loop.create());

        TestServer server(loop);
        SC_TEST_EXPECT(server.start(report));

        struct LargeResponseWriter
        {
            HttpConnection* connection   = nullptr;
            Watchdog*       progress     = nullptr;
            size_t          remaining    = 0;
            bool            waitingDrain = false;

            Result lastWriteResult = Result(true);
            Result endResult       = Result(true);

            void start(HttpConnection& client, size_t total)
            {
                connection = &client;
                remaining  = total;
                writeNext();
            }

            void onDrain()
            {
                progress->drainCallbacks.fetch_add(1);
                if (waitingDrain)
                {
                    waitingDrain = false;
                    (void)connection->response.getWritableStream()
                        .eventDrain.removeListener<LargeResponseWriter, &LargeResponseWriter::onDrain>(*this);
                }
                writeNext();
            }

            void writeNext()
            {
                AsyncWritableStream& writable = connection->response.getWritableStream();
                AsyncBuffersPool&    pool     = writable.getBuffersPool();

                while (remaining > 0)
                {
                    AsyncBufferView::ID bufferID;
                    Span<char>          data;
                    if (not pool.requestNewBuffer(1, bufferID, data))
                    {
                        progress->writerStop.store(1);
                        break;
                    }

                    const size_t toWrite = remaining < data.sizeInBytes() ? remaining : data.sizeInBytes();
                    memset(data.data(), 'A', toWrite);
                    pool.setNewBufferSize(bufferID, toWrite);
                    const Result res = writable.write(bufferID);
                    pool.unrefBuffer(bufferID);
                    if (res)
                    {
                        remaining -= toWrite;
                    }
                    else
                    {
                        lastWriteResult = res;
                        progress->writerStop.store(2);
                        break;
                    }
                }

                if (remaining == 0)
                {
                    progress->writerStop.store(3);
                    endResult = connection->response.end();
                }
                else if (not waitingDrain)
                {
                    waitingDrain = true;
                    const bool added =
                        writable.eventDrain.addListener<LargeResponseWriter, &LargeResponseWriter::onDrain>(*this);
                    SC_ASSERT_RELEASE(added);
                }
                progress->serverRemaining.store(static_cast<int32_t>(remaining));
                progress->waitingDrain.store(waitingDrain);
            }
        } writer;
        writer.progress = &watchdog;

        server.server.onRequest = [&writer](HttpConnection& client)
        {
            SC_ASSERT_RELEASE(client.response.startResponse(200));
            SC_ASSERT_RELEASE(client.response.addHeader("Content-Length"_a8, "8388608"_a8));
            SC_ASSERT_RELEASE(client.response.sendHeaders());
            writer.start(client, PayloadSize);
        };

        HttpClient client;
        SC_TEST_EXPECT(client.init());

        AsyncClientOperation operation;
        SC_TEST_EXPECT(operation.init(client, loop, memory.coreMemory, memory.asyncMemory));

        HttpClientRequest request;
        request.url = server.endpoint.view();

        HttpClientResponse response;

        bool   completed = false;
        Result finalRes(true);
        size_t received  = 0;
        int    headCount = 0;

        struct DownloadContext
        {
            AsyncClientOperation* operation = nullptr;
            Watchdog*             progress  = nullptr;

            size_t* received  = nullptr;
            bool*   completed = nullptr;
            Result* finalRes  = nullptr;
            int*    headCount = nullptr;

            void onHead(HttpClientResponse&)
            {
                *headCount += 1;
                progress->responseHeads.store(*headCount);
            }

            void onData(AsyncBufferView::ID bufferID)
            {
                Span<const char> data;
                SC_ASSERT_RELEASE(operation->getResponseBodyStream().getBuffersPool().getReadableData(bufferID, data));
                *received += data.sizeInBytes();
                progress->clientReceived.store(static_cast<int32_t>(*received));
            }

            void onEnd() { *completed = true; }

            void onError(Result error)
            {
                *completed = true;
                *finalRes  = error;
            }
        } downloadCtx = {&operation, &watchdog, &received, &completed, &finalRes, &headCount};

        const bool headAdded =
            operation.eventResponseHead.addListener<DownloadContext, &DownloadContext::onHead>(downloadCtx);
        const bool dataAdded =
            operation.getResponseBodyStream().eventData.addListener<DownloadContext, &DownloadContext::onData>(
                downloadCtx);
        const bool endAdded =
            operation.getResponseBodyStream().eventEnd.addListener<DownloadContext, &DownloadContext::onEnd>(
                downloadCtx);
        const bool errorAdded =
            operation.getResponseBodyStream().eventError.addListener<DownloadContext, &DownloadContext::onError>(
                downloadCtx);
        SC_TEST_EXPECT(headAdded);
        SC_TEST_EXPECT(dataAdded);
        SC_TEST_EXPECT(endAdded);
        SC_TEST_EXPECT(errorAdded);

        watchdog.phase.store(1);
        watchdog.requestStartedMs.store(static_cast<int32_t>(Time::Monotonic::now().getMonotonicMilliseconds() -
                                                             watchdog.started.getMonotonicMilliseconds()));
        SC_TEST_EXPECT(operation.start(request, response));
        watchdog.phase.store(2);
        while (not completed)
        {
            SC_TEST_EXPECT(loop.runOnce());
        }

        if (not finalRes)
        {
            watchdog.print("terminal error");
            fprintf(stderr,
                    "HttpClientTest async download large result=%u/%u received=%llu heads=%d "
                    "writerRemaining=%llu waitingDrain=%d lastWrite=%u/%u end=%u/%u\n",
                    finalRes.category().value, finalRes.errorValue(), static_cast<unsigned long long>(received),
                    headCount, static_cast<unsigned long long>(writer.remaining), static_cast<int>(writer.waitingDrain),
                    writer.lastWriteResult.category().value, writer.lastWriteResult.errorValue(),
                    writer.endResult.category().value, writer.endResult.errorValue());
            fflush(stderr);
        }
        SC_TEST_EXPECT(finalRes);
        SC_TEST_EXPECT(headCount == 1);
        SC_TEST_EXPECT(received == PayloadSize);
        SC_TEST_EXPECT(response.statusCode == 200);

        watchdog.phase.store(3);
        SC_TEST_EXPECT(operation.close());
        watchdog.phase.store(4);
        SC_TEST_EXPECT(server.server.stop());
        SC_TEST_EXPECT(server.server.close());
        watchdog.phase.store(5);
        SC_TEST_EXPECT(client.close());
        watchdog.phase.store(6);
        SC_TEST_EXPECT(loop.close());
    }

    void asyncUploadPipeline()
    {
        AsyncEventLoop loop;
        SC_TEST_EXPECT(loop.create());

        TestServer server(loop);
        SC_TEST_EXPECT(server.start(report));

        static constexpr char   UploadBody[] = "UploadBodyData";
        static constexpr size_t UploadSize   = sizeof(UploadBody) - 1;

        struct UploadCollector
        {
            HttpConnection* connection = nullptr;

            char   received[UploadSize] = {};
            size_t receivedSize         = 0;
            bool   responseSent         = false;

            void onData(AsyncBufferView::ID bufferID)
            {
                AsyncReadableStream& readable = connection->request.getReadableStream();
                Span<const char>     data;
                SC_ASSERT_RELEASE(readable.getBuffersPool().getReadableData(bufferID, data));
                memcpy(received + receivedSize, data.data(), data.sizeInBytes());
                receivedSize += data.sizeInBytes();
                SC_ASSERT_RELEASE(connection->request.consumeBodyBytes(data.sizeInBytes()));
                if (connection->request.getBodyBytesRemaining() == 0 and not responseSent)
                {
                    responseSent = true;
                    SC_ASSERT_RELEASE(connection->response.startResponse(200));
                    SC_ASSERT_RELEASE(connection->response.addHeader("Content-Length"_a8, "2"_a8));
                    SC_ASSERT_RELEASE(connection->response.sendHeaders());
                    SC_ASSERT_RELEASE(connection->response.getWritableStream().write("OK"));
                    SC_ASSERT_RELEASE(connection->response.end());
                }
            }
        } uploadCollector;

        server.server.onRequest = [this, &uploadCollector](HttpConnection& client)
        {
            uploadCollector.connection = &client;
            SC_TEST_EXPECT(client.request.getBodyBytesRemaining() == UploadSize);
            const bool dataListenerAdded =
                client.request.getReadableStream().eventData.addListener<UploadCollector, &UploadCollector::onData>(
                    uploadCollector);
            SC_TEST_EXPECT(dataListenerAdded);
        };

        struct UploadReadableStream : public AsyncReadableStream
        {
            Span<const char> payload;

            size_t offset = 0;

            Result asyncRead() override
            {
                if (offset >= payload.sizeInBytes())
                {
                    pushEnd();
                    return Result(true);
                }

                AsyncBufferView::ID bufferID;
                Span<char>          writable;
                if (getBufferOrPause(1, bufferID, writable))
                {
                    const size_t remaining = payload.sizeInBytes() - offset;
                    const size_t toCopy    = remaining < writable.sizeInBytes() ? remaining : writable.sizeInBytes();
                    memcpy(writable.data(), payload.data() + offset, toCopy);
                    offset += toCopy;
                    SC_TRY(push(bufferID, toCopy));
                    getBuffersPool().unrefBuffer(bufferID);
                    reactivate(true);
                }
                return Result(true);
            }
        } uploadReadable;

        UploadBuffers<1024, 4> uploadBuffers;
        uploadReadable.payload = {UploadBody, UploadSize};
        uploadReadable.setReadQueue({uploadBuffers.readQueue, 4});
        SC_TEST_EXPECT(uploadReadable.init(uploadBuffers.pool));

        HttpClient client;
        SC_TEST_EXPECT(client.init());

        AsyncOperationMemory<64 * 1024, 8, 16, 8, 4096, 16 * 1024> memory;
        AsyncClientOperation                                       operation;
        SC_TEST_EXPECT(operation.init(client, loop, memory.coreMemory, memory.asyncMemory));

        HttpClientRequest request;
        request.url              = server.endpoint.view();
        request.method           = HttpClientRequest::HttpPOST;
        request.body.sizeInBytes = UploadSize;
        request.body.canReplay   = true;
        request.body.framing     = HttpClientRequestBody::SizedStream;

        HttpClientResponse response;

        bool              completed = false;
        Result            finalRes(true);
        AsyncEndCollector uploadClientCtx = {&completed, &finalRes};

        const bool endAdded =
            operation.getResponseBodyStream().eventEnd.addListener<AsyncEndCollector, &AsyncEndCollector::onEnd>(
                uploadClientCtx);
        const bool errorAdded =
            operation.getResponseBodyStream().eventError.addListener<AsyncEndCollector, &AsyncEndCollector::onError>(
                uploadClientCtx);
        SC_TEST_EXPECT(endAdded);
        SC_TEST_EXPECT(errorAdded);

        SC_TEST_EXPECT(operation.start(request, response, &uploadBuffers.pool));

        AsyncPipeline pipeline;
        pipeline.source   = &uploadReadable;
        pipeline.sinks[0] = &operation.getRequestBodySink();
        SC_TEST_EXPECT(pipeline.pipe());
        SC_TEST_EXPECT(pipeline.start());

        while (not completed)
        {
            SC_TEST_EXPECT(loop.runOnce());
        }

        SC_TEST_EXPECT(finalRes);
        SC_TEST_EXPECT(response.statusCode == 200);
        SC_TEST_EXPECT(uploadCollector.receivedSize == UploadSize);
        SC_TEST_EXPECT(memcmp(uploadCollector.received, UploadBody, UploadSize) == 0);

        SC_TEST_EXPECT(operation.close());
        SC_TEST_EXPECT(server.server.stop());
        SC_TEST_EXPECT(server.server.close());
        SC_TEST_EXPECT(client.close());
        SC_TEST_EXPECT(loop.close());
    }
};

namespace SC
{
void runHttpClientTest(SC::TestReport& report) { HttpClientTest test(report); }
} // namespace SC

struct SC::HttpClientThreadingTest : public SC::TestCase
{
    HttpClientThreadingTest(SC::TestReport& report) : TestCase(report, "HttpClientThreadingTest")
    {
        if (test_section("unsignaled timeout"))
        {
            HttpClientLocalMutex mutex;

            HttpClientLocalConditionVariable condition;

            bool timedOut = false;
            mutex.lock();
            // A condition variable may wake spuriously; require at least one actual timeout.
            for (int attempt = 0; attempt < 32 and not timedOut; ++attempt)
                timedOut = not condition.wait(mutex, 0);
            mutex.unlock();
            SC_TEST_EXPECT(timedOut);
        }
        if (test_section("signal"))
            wakeThreads(false);
        if (test_section("broadcast"))
            wakeThreads(true);
    }

    void wakeThreads(bool broadcast)
    {
        struct State
        {
            HttpClientLocalMutex mutex;

            HttpClientLocalConditionVariable condition;

            EventObject  ready[2];
            Atomic<bool> release = false;

            bool timedOut[2] = {};
        } state;
        struct Worker
        {
            State* state = nullptr;
            int    index = 0;

            void run(Thread&)
            {
                state->mutex.lock();
                state->ready[index].signal();
                while (not state->release.load())
                {
                    if (not state->condition.wait(state->mutex, 2000))
                    {
                        state->timedOut[index] = true;
                        break;
                    }
                }
                state->mutex.unlock();
            }
        } workers[2];
        Thread threads[2];

        const int count   = broadcast ? 2 : 1;
        int       started = 0;
        for (int idx = 0; idx < count; ++idx)
        {
            workers[idx].state = &state;
            workers[idx].index = idx;

            Worker* worker = &workers[idx];

            const Result result = threads[idx].start([worker](Thread& thread) { worker->run(thread); });
            SC_TEST_EXPECT(result);
            if (not result)
                break;
            ++started;
        }
        for (int idx = 0; idx < started; ++idx)
            state.ready[idx].wait();
        state.mutex.lock();
        state.release.store(true);
        if (broadcast)
            state.condition.broadcast();
        else
            state.condition.signal();
        state.mutex.unlock();
        for (int idx = 0; idx < started; ++idx)
        {
            SC_TEST_EXPECT(threads[idx].join());
            SC_TEST_EXPECT(not state.timedOut[idx]);
        }
    }
};

namespace SC
{
void runHttpClientThreadingTest(TestReport& report) { HttpClientThreadingTest test(report); }
} // namespace SC
