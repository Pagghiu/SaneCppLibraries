// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
// HttpClient backend using libcurl via dlopen on POSIX systems.
#include "HttpClientLibCurlAPI.h"

#include "../../Common/PlacementNew.h"

#include <limits.h>

struct SC::HttpClient::Internal
{
    HttpClientLibCurlLoader curl;
};

struct SC::HttpClientOperation::Internal
{
    struct curl_slist* requestHeaders = nullptr;
    struct curl_slist* proxyHeaders   = nullptr;

    void clearHeaders(HttpClientLibCurlLoader& curl)
    {
        if (requestHeaders != nullptr)
            curl.curl_slist_free_all(requestHeaders);
        if (proxyHeaders != nullptr)
            curl.curl_slist_free_all(proxyHeaders);
        requestHeaders = nullptr;
        proxyHeaders   = nullptr;
    }

    pthread_t workerThread        = 0;
    CURL*     curlHandle          = nullptr;
    bool      workerThreadStarted = false;
    bool      cancelRequested     = false;
    bool      responseHeadSeen    = false;
    Result    callbackError       = Result(true);
};

namespace
{
static SC::Result appendResponseHeaderLine(SC::HttpClientResponse& response, const char* data, size_t size)
{
    const size_t remaining = response.headers.sizeInBytes() - response.headersLength;
    if (remaining < size)
        return SC::Result::Error(SC::HttpClientResultCategory, SC::HttpClientError::ResponseHeadersTooSmall);
    memcpy(const_cast<char*>(response.headers.data()) + response.headersLength, data, size);
    response.headersLength += size;
    return SC::Result(true);
}

static const char* getCustomMethod(SC::HttpClientRequest::Method method)
{
    switch (method)
    {
    case SC::HttpClientRequest::HttpGET: return "GET";
    case SC::HttpClientRequest::HttpPOST: return "POST";
    case SC::HttpClientRequest::HttpPUT: return "PUT";
    case SC::HttpClientRequest::HttpHEAD: return "HEAD";
    case SC::HttpClientRequest::HttpDELETE: return "DELETE";
    case SC::HttpClientRequest::HttpPATCH: return "PATCH";
    case SC::HttpClientRequest::HttpOPTIONS: return "OPTIONS";
    }
    return "GET";
}

static SC::Result httpClientLibCurlAppendHeader(HttpClientLibCurlLoader& curl, struct curl_slist*& headers,
                                                const char* headerLine)
{
    struct curl_slist* newHeaders = curl.curl_slist_append(headers, headerLine);
    if (newHeaders == nullptr)
        return SC::Result::Error(SC::HttpClientResultCategory, SC::HttpClientError::RequestHeaderPreparationFailed);
    headers = newHeaders;
    return SC::Result(true);
}

static SC::Result httpClientLibCurlAppendProxyAuthorization(HttpClientLibCurlLoader& curl, struct curl_slist*& headers,
                                                            SC::StringSpan authorization, SC::Span<char> scratch)
{
    static const char   ProxyAuthorizationPrefix[]    = "Proxy-Authorization: ";
    static const size_t ProxyAuthorizationPrefixBytes = sizeof(ProxyAuthorizationPrefix) - 1;

    const SC::Span<const char> authorizationBytes = authorization.toCharSpan();
    if (scratch.sizeInBytes() <= ProxyAuthorizationPrefixBytes + authorizationBytes.sizeInBytes())
        return SC::Result::Error(SC::HttpClientResultCategory, SC::HttpClientError::BackendScratchTooSmall);
    memcpy(scratch.data(), ProxyAuthorizationPrefix, ProxyAuthorizationPrefixBytes);
    memcpy(scratch.data() + ProxyAuthorizationPrefixBytes, authorizationBytes.data(), authorizationBytes.sizeInBytes());
    scratch[ProxyAuthorizationPrefixBytes + authorizationBytes.sizeInBytes()] = '\0';
    return httpClientLibCurlAppendHeader(curl, headers, scratch.data());
}

static long getCurlHttpVersionOption(SC::HttpClientRequestProtocolOptions::Preference preference)
{
    switch (preference)
    {
    case SC::HttpClientRequestProtocolOptions::Default: return CURL_HTTP_VERSION_NONE;
    case SC::HttpClientRequestProtocolOptions::Http11Only: return CURL_HTTP_VERSION_1_1;
    case SC::HttpClientRequestProtocolOptions::Http2Preferred: return CURL_HTTP_VERSION_2TLS;
    case SC::HttpClientRequestProtocolOptions::Http2Required: return CURL_HTTP_VERSION_2_PRIOR_KNOWLEDGE;
    }
    return CURL_HTTP_VERSION_NONE;
}

static SC::Result getCurlStringPointer(SC::StringSpan source, SC::Span<char> storage, const char*& destination)
{
    if (source.isNullTerminated())
    {
        destination = source.bytesIncludingTerminator();
        return SC::Result(true);
    }

    const SC::Span<const char> sourceBytes = source.toCharSpan();
    if (storage.sizeInBytes() <= sourceBytes.sizeInBytes())
        return SC::Result::Error(SC::HttpClientResultCategory, SC::HttpClientError::BackendScratchTooSmall);
    memcpy(storage.data(), sourceBytes.data(), sourceBytes.sizeInBytes());
    storage[sourceBytes.sizeInBytes()] = '\0';
    destination                        = storage.data();
    return SC::Result(true);
}

struct HttpClientLibCurlRuntimeFeatures
{
    bool tls   = false;
    bool http2 = false;
};

static const HttpClientLibCurlRuntimeFeatures& getHttpClientLibCurlRuntimeFeatures()
{
    static const HttpClientLibCurlRuntimeFeatures features = []()
    {
        HttpClientLibCurlRuntimeFeatures result;
        HttpClientLibCurlLoader          curl;
        if (not curl.init())
            return result;

        result.tls   = curl.supportsFeature(CURL_VERSION_SSL);
        result.http2 = curl.supportsFeature(CURL_VERSION_HTTP2);
        curl.close();
        return result;
    }();
    return features;
}
} // namespace

namespace SC
{
struct HttpClientLibCurlCallbacks
{
    static HttpClientResponse::Protocol mapCurlHttpVersion(long version)
    {
        switch (version)
        {
        case CURL_HTTP_VERSION_1_0:
        case CURL_HTTP_VERSION_1_1: return HttpClientResponse::Protocol::Http11;
        case CURL_HTTP_VERSION_2_0:
        case CURL_HTTP_VERSION_2TLS:
        case CURL_HTTP_VERSION_2_PRIOR_KNOWLEDGE: return HttpClientResponse::Protocol::Http2;
        default: return HttpClientResponse::Protocol::Unknown;
        }
    }

    static bool isHttp2Required(HttpClientOperation& operation)
    {
        return operation.currentRequest.options.protocol.preference == HttpClientRequestProtocolOptions::Http2Required;
    }

    static void updateNegotiatedProtocol(HttpClientOperation& operation)
    {
        if (operation.currentResponse == nullptr)
        {
            return;
        }

        auto& session  = *reinterpret_cast<HttpClient::Internal*>(operation.client->storage);
        auto& internal = *reinterpret_cast<HttpClientOperation::Internal*>(operation.storage);

        long version = CURL_HTTP_VERSION_NONE;
        if (session.curl.curl_easy_getinfo(internal.curlHandle, CURLINFO_HTTP_VERSION, &version) == CURLE_OK)
        {
            const HttpClientResponse::Protocol protocol = mapCurlHttpVersion(version);
            if (protocol != HttpClientResponse::Protocol::Unknown)
            {
                operation.currentResponse->negotiatedProtocol = protocol;
            }
        }
    }

    static Result publishHead(HttpClientOperation& operation)
    {
        auto&               internal = *reinterpret_cast<HttpClientOperation::Internal*>(operation.storage);
        auto&               curl     = reinterpret_cast<HttpClient::Internal*>(operation.client->storage)->curl;
        HttpClientResponse& response = *operation.currentResponse;
        if (internal.responseHeadSeen)
            return Result(true);

        long  redirects = 0;
        char* url       = nullptr;
        if (response.statusCode < 200 or
            curl.curl_easy_getinfo(internal.curlHandle, CURLINFO_REDIRECT_COUNT, &redirects) != CURLE_OK or
            curl.curl_easy_getinfo(internal.curlHandle, CURLINFO_EFFECTIVE_URL, &url) != CURLE_OK or url == nullptr)
            return Result::Error(HttpClientResultCategory, HttpClientError::TransportFailed);

        response.redirectCount = static_cast<uint32_t>(redirects);
        SC_TRY(operation.copyResponseEffectiveUrl(
            StringSpan::fromNullTerminated(url, operation.currentRequest.url.getEncoding())));
        updateNegotiatedProtocol(operation);
        if (isHttp2Required(operation) and not response.isHttp2())
            return Result::Error(HttpClientResultCategory, HttpClientError::Http2RequiredNotNegotiated);
        internal.responseHeadSeen = true;
        operation.enqueueResponseHead();
        return Result(true);
    }

    static size_t curlHeaderCallback(char* buffer, size_t size, size_t nitems, void* userdata)
    {
        HttpClientOperation* operation = reinterpret_cast<HttpClientOperation*>(userdata);

        const size_t totalSize = size * nitems;
        if (operation == nullptr or operation->currentResponse == nullptr)
        {
            return 0;
        }

        auto& internal = *reinterpret_cast<HttpClientOperation::Internal*>(operation->storage);
        if (internal.responseHeadSeen)
            return totalSize; // Trailers cannot mutate published headers.

        HttpClientResponse& response = *operation->currentResponse;
        if (totalSize >= 5 and memcmp(buffer, "HTTP/", 5) == 0)
        {
            // Each informational response and redirect starts a separate header block.
            response.headersLength = 0;
            long  code             = 0;
            auto& curl             = reinterpret_cast<HttpClient::Internal*>(operation->client->storage)->curl;
            if (curl.curl_easy_getinfo(internal.curlHandle, CURLINFO_RESPONSE_CODE, &code) != CURLE_OK)
            {
                internal.callbackError = Result::Error(HttpClientResultCategory, HttpClientError::TransportFailed);
                return 0;
            }
            response.statusCode = static_cast<int>(code);
        }
        if (response.isInformationalStatus())
            return totalSize;
        internal.callbackError = appendResponseHeaderLine(response, buffer, totalSize);
        if (not internal.callbackError)
            return 0;
        if (totalSize == 2 and buffer[0] == '\r' and buffer[1] == '\n' and
            not(response.isRedirectStatus() and operation->isAutomaticRedirectEnabled()))
        {
            internal.callbackError = publishHead(*operation);
            if (not internal.callbackError)
                return 0;
        }
        return totalSize;
    }

    static size_t curlWriteCallback(char* ptr, size_t size, size_t nmemb, void* userdata)
    {
        HttpClientOperation* operation = reinterpret_cast<HttpClientOperation*>(userdata);
        const size_t         totalSize = size * nmemb;
        if (operation == nullptr or totalSize == 0)
        {
            return 0;
        }

        // libcurl only delivers the body of the last hop.
        Result enqueueRes = publishHead(*operation);
        if (enqueueRes)
            enqueueRes = operation->enqueueResponseDataCopy({ptr, totalSize});
        if (not enqueueRes)
        {
            HttpClientOperation::Internal& internal =
                *reinterpret_cast<HttpClientOperation::Internal*>(operation->storage);
            internal.callbackError = enqueueRes;
            return 0;
        }
        return totalSize;
    }

    static size_t curlReadCallback(char* buffer, size_t size, size_t nitems, void* userdata)
    {
        HttpClientOperation* operation = reinterpret_cast<HttpClientOperation*>(userdata);
        if (operation == nullptr)
        {
            return CURL_READFUNC_ABORT;
        }

        Result error(true);
        bool   endReached = false;

        const size_t readBytes = operation->readRequestBodyChunk({buffer, size * nitems}, error, endReached);
        if (not error)
        {
            HttpClientOperation::Internal& internal =
                *reinterpret_cast<HttpClientOperation::Internal*>(operation->storage);
            internal.callbackError = error;
            return CURL_READFUNC_ABORT;
        }
        if (endReached)
        {
            return 0;
        }
        return readBytes;
    }

    static int curlProgressCallback(void* clientp, curl_off_t, curl_off_t, curl_off_t, curl_off_t)
    {
        HttpClientOperation* operation = reinterpret_cast<HttpClientOperation*>(clientp);
        if (operation == nullptr)
        {
            return 1;
        }
        HttpClientOperation::Internal& internal = *reinterpret_cast<HttpClientOperation::Internal*>(operation->storage);
        return __atomic_load_n(&internal.cancelRequested, __ATOMIC_RELAXED) ? 1 : 0;
    }
};
} // namespace SC

SC::HttpClient::HttpClient()
{
    static_assert(sizeof(Internal) <= sizeof(storage), "libcurl HttpClient storage too small");
    static_assert(alignof(Internal) <= alignof(uint64_t), "libcurl HttpClient alignment mismatch");
    SC::placementNew(*reinterpret_cast<Internal*>(storage));
}

SC::HttpClient::~HttpClient()
{
    if (initialized)
    {
        (void)close();
    }
    reinterpret_cast<Internal*>(storage)->~Internal();
}

SC::Result SC::HttpClient::platformInit()
{
    Internal& internal = *reinterpret_cast<Internal*>(storage);
    if (not internal.curl.init())
        return Result::Error(HttpClientResultCategory, HttpClientError::RequiredBackendUnavailable);
    return Result(true);
}

SC::Result SC::HttpClient::platformClose()
{
    reinterpret_cast<Internal*>(storage)->curl.close();
    return Result(true);
}

SC::HttpClientOperation::HttpClientOperation()
{
    static_assert(sizeof(Internal) <= sizeof(storage), "libcurl HttpClientOperation storage too small");
    static_assert(alignof(Internal) <= alignof(uint64_t), "libcurl HttpClientOperation alignment mismatch");
    SC::placementNew(*reinterpret_cast<Internal*>(storage));
}

SC::HttpClientOperation::~HttpClientOperation()
{
    if (initialized)
    {
        (void)close();
    }
    reinterpret_cast<Internal*>(storage)->~Internal();
}

SC::Result SC::HttpClientOperation::platformInit()
{
    (void)getHttpClientLibCurlRuntimeFeatures();
    auto& session       = *reinterpret_cast<HttpClient::Internal*>(client->storage);
    auto& internal      = *reinterpret_cast<Internal*>(storage);
    internal.curlHandle = session.curl.curl_easy_init();
    if (internal.curlHandle == nullptr)
        return Result::Error(HttpClientResultCategory, HttpClientError::RequestTaskUnavailable);
    return Result(true);
}

void SC::HttpClientOperation::platformFinish()
{
    auto& internal = *reinterpret_cast<Internal*>(storage);
    if (internal.workerThreadStarted)
    {
        (void)pthread_join(internal.workerThread, nullptr);
        internal.workerThreadStarted = false;
    }
}

SC::Result SC::HttpClientOperation::platformClose()
{
    auto& session  = *reinterpret_cast<HttpClient::Internal*>(client->storage);
    auto& internal = *reinterpret_cast<Internal*>(storage);
    platformFinish();
    internal.clearHeaders(session.curl);
    if (internal.curlHandle != nullptr)
    {
        session.curl.curl_easy_cleanup(internal.curlHandle);
        internal.curlHandle = nullptr;
    }
    internal.cancelRequested  = false;
    internal.responseHeadSeen = false;
    internal.callbackError    = Result(true);
    return Result(true);
}

SC::Result SC::HttpClientOperation::platformCancel()
{
    __atomic_store_n(&reinterpret_cast<Internal*>(storage)->cancelRequested, true, __ATOMIC_RELAXED);
    return Result(true);
}

SC::Result SC::HttpClientOperation::platformStart()
{
    auto& session  = *reinterpret_cast<HttpClient::Internal*>(client->storage);
    auto& internal = *reinterpret_cast<Internal*>(storage);

    internal.cancelRequested  = false;
    internal.responseHeadSeen = false;
    internal.callbackError    = Result(true);

    CURL* curlHandle = internal.curlHandle;
    if (curlHandle == nullptr)
        return Result::Error(HttpClientResultCategory, HttpClientError::RequestTaskUnavailable);

    session.curl.curl_easy_reset(curlHandle);
    auto setOption = [&](CURLoption option, auto value) -> Result
    {
        if (session.curl.curl_easy_setopt(curlHandle, option, value) != CURLE_OK)
            return Result::Error(HttpClientResultCategory, HttpClientError::TransportConfigurationFailed);
        return Result(true);
    };

    // libcurl recommends disabling signal handlers for Unix multi-threaded callers.
    if (session.curl.curl_easy_setopt(curlHandle, CURLOPT_NOSIGNAL, 1L) != CURLE_OK)
        return Result::Error(HttpClientResultCategory, HttpClientError::TransportConfigurationFailed);

    Span<const char> urlSpan = currentRequest.url.toCharSpan();
    if (currentRequest.url.isNullTerminated())
    {
        SC_TRY(setOption(CURLOPT_URL, currentRequest.url.bytesIncludingTerminator()));
    }
    else
    {
        if (backendScratch.sizeInBytes() <= urlSpan.sizeInBytes())
            return Result::Error(HttpClientResultCategory, HttpClientError::BackendScratchTooSmall);
        memcpy(backendScratch.data(), urlSpan.data(), urlSpan.sizeInBytes());
        backendScratch[urlSpan.sizeInBytes()] = '\0';
        SC_TRY(setOption(CURLOPT_URL, backendScratch.data()));
    }

    if (currentRequest.method == HttpClientRequest::HttpPOST)
    {
        SC_TRY(setOption(CURLOPT_POST, 1L));
    }
    else if (currentRequest.method == HttpClientRequest::HttpHEAD)
    {
        SC_TRY(setOption(CURLOPT_NOBODY, 1L));
        SC_TRY(setOption(CURLOPT_CUSTOMREQUEST, getCustomMethod(currentRequest.method)));
    }
    else if (currentRequest.method != HttpClientRequest::HttpGET)
    {
        SC_TRY(setOption(CURLOPT_CUSTOMREQUEST, getCustomMethod(currentRequest.method)));
    }

    SC_TRY(setOption(CURLOPT_SUPPRESS_CONNECT_HEADERS, 1L));
    SC_TRY(setOption(CURLOPT_FOLLOWLOCATION, isAutomaticRedirectEnabled() ? 1L : 0L));
    SC_TRY(setOption(CURLOPT_MAXREDIRS, static_cast<long>(currentRequest.options.redirect.maxRedirects)));
    if (currentRequest.options.timeouts.requestTimeoutMs > 0)
    {
        SC_TRY(setOption(CURLOPT_TIMEOUT_MS, static_cast<long>(currentRequest.options.timeouts.requestTimeoutMs)));
    }

    const long httpVersion = getCurlHttpVersionOption(currentRequest.options.protocol.preference);
    if (httpVersion != CURL_HTTP_VERSION_NONE)
    {
        if (session.curl.curl_easy_setopt(curlHandle, CURLOPT_HTTP_VERSION, httpVersion) != CURLE_OK)
        {
            switch (currentRequest.options.protocol.preference)
            {
            case HttpClientRequestProtocolOptions::Http11Only:
                return Result::Error(HttpClientResultCategory, HttpClientError::Http11OnlyUnsupported);
            case HttpClientRequestProtocolOptions::Http2Preferred:
                return Result::Error(HttpClientResultCategory, HttpClientError::Http2PreferredUnsupported);
            case HttpClientRequestProtocolOptions::Http2Required:
                return Result::Error(HttpClientResultCategory, HttpClientError::Http2RequiredUnsupported);
            case HttpClientRequestProtocolOptions::Default: break;
            }
            return Result::Error(HttpClientResultCategory, HttpClientError::TransportConfigurationFailed);
        }
    }

    if (currentRequest.options.proxy.mode == HttpClientRequestProxyOptions::NoProxy)
    {
        if (session.curl.curl_easy_setopt(curlHandle, CURLOPT_PROXY, "") != CURLE_OK)
            return Result::Error(HttpClientResultCategory, HttpClientError::NoProxyPolicyUnsupported);
    }
    else if (currentRequest.options.proxy.mode == HttpClientRequestProxyOptions::Http)
    {
        const char* proxyUrl = nullptr;
        SC_TRY(getCurlStringPointer(currentRequest.options.proxy.url, backendScratch, proxyUrl));
        if (session.curl.curl_easy_setopt(curlHandle, CURLOPT_PROXY, proxyUrl) != CURLE_OK)
            return Result::Error(HttpClientResultCategory, HttpClientError::HttpProxyPolicyUnsupported);
        if (currentRequest.options.proxy.bypassList.sizeInBytes() == 0)
        {
            // An explicit proxy must not be bypassed by the process NO_PROXY environment.
            SC_TRY(setOption(CURLOPT_NOPROXY, ""));
        }
        else
        {
            const char* noProxy = nullptr;
            SC_TRY(getCurlStringPointer(currentRequest.options.proxy.bypassList, backendScratch, noProxy));
            if (session.curl.curl_easy_setopt(curlHandle, CURLOPT_NOPROXY, noProxy) != CURLE_OK)
                return Result::Error(HttpClientResultCategory, HttpClientError::ProxyBypassListUnsupported);
        }
    }

    if (not currentRequest.options.tls.verifyPeer)
    {
        SC_TRY(setOption(CURLOPT_SSL_VERIFYPEER, 0L));
        SC_TRY(setOption(CURLOPT_SSL_VERIFYHOST, 0L));
    }
    if (currentRequest.options.tls.caCertificatesPath.sizeInBytes() > 0)
    {
        if (currentRequest.options.tls.caCertificatesPath.isNullTerminated())
        {
            SC_TRY(setOption(CURLOPT_CAINFO, currentRequest.options.tls.caCertificatesPath.bytesIncludingTerminator()));
        }
        else
        {
            const Span<const char> caInfo = currentRequest.options.tls.caCertificatesPath.toCharSpan();
            if (backendScratch.sizeInBytes() <= caInfo.sizeInBytes())
                return Result::Error(HttpClientResultCategory, HttpClientError::BackendScratchTooSmall);
            memcpy(backendScratch.data(), caInfo.data(), caInfo.sizeInBytes());
            backendScratch[caInfo.sizeInBytes()] = '\0';
            SC_TRY(setOption(CURLOPT_CAINFO, backendScratch.data()));
        }
    }

    SC_TRY(setOption(CURLOPT_NOPROGRESS, 0L));
    SC_TRY(setOption(CURLOPT_XFERINFOFUNCTION, &HttpClientLibCurlCallbacks::curlProgressCallback));
    SC_TRY(setOption(CURLOPT_XFERINFODATA, this));

    SC_TRY(setOption(CURLOPT_HEADERFUNCTION, &HttpClientLibCurlCallbacks::curlHeaderCallback));
    SC_TRY(setOption(CURLOPT_HEADERDATA, this));

    SC_TRY(setOption(CURLOPT_WRITEFUNCTION, &HttpClientLibCurlCallbacks::curlWriteCallback));
    SC_TRY(setOption(CURLOPT_WRITEDATA, this));

    internal.clearHeaders(session.curl);
    if (currentRequest.options.proxy.authorization.sizeInBytes() > 0)
    {
        SC_TRY(httpClientLibCurlAppendProxyAuthorization(session.curl, internal.proxyHeaders,
                                                         currentRequest.options.proxy.authorization, backendScratch));
        SC_TRY(setOption(CURLOPT_HEADEROPT, static_cast<long>(CURLHEADER_SEPARATE)));
        SC_TRY(setOption(CURLOPT_PROXYHEADER, internal.proxyHeaders));
    }
    for (size_t idx = 0; idx < currentRequest.headers.sizeInElements(); ++idx)
    {
        const size_t nameLen = currentRequest.headers[idx].name.sizeInBytes();
        const size_t valLen  = currentRequest.headers[idx].value.sizeInBytes();
        if (valLen == 0)
        {
            if (nameLen + 2 > backendScratch.sizeInBytes())
                return Result::Error(HttpClientResultCategory, HttpClientError::BackendScratchTooSmall);
            memcpy(backendScratch.data(), currentRequest.headers[idx].name.toCharSpan().data(), nameLen);
            backendScratch[nameLen]     = ';';
            backendScratch[nameLen + 1] = '\0';
            SC_TRY(httpClientLibCurlAppendHeader(session.curl, internal.requestHeaders, backendScratch.data()));
            continue;
        }
        if (nameLen + valLen + 3 >= backendScratch.sizeInBytes())
            return Result::Error(HttpClientResultCategory, HttpClientError::BackendScratchTooSmall);
        memcpy(backendScratch.data(), currentRequest.headers[idx].name.toCharSpan().data(), nameLen);
        backendScratch[nameLen]     = ':';
        backendScratch[nameLen + 1] = ' ';
        memcpy(backendScratch.data() + nameLen + 2, currentRequest.headers[idx].value.toCharSpan().data(), valLen);
        backendScratch[nameLen + 2 + valLen] = '\0';
        SC_TRY(httpClientLibCurlAppendHeader(session.curl, internal.requestHeaders, backendScratch.data()));
    }
    if (currentRequest.body.isChunkedStream())
    {
        SC_TRY(httpClientLibCurlAppendHeader(session.curl, internal.requestHeaders, "Transfer-Encoding: chunked"));
    }
    if (internal.requestHeaders != nullptr)
    {
        SC_TRY(setOption(CURLOPT_HTTPHEADER, internal.requestHeaders));
    }

    if (currentRequest.body.isStreamed())
    {
        SC_TRY(setOption(CURLOPT_READFUNCTION, &HttpClientLibCurlCallbacks::curlReadCallback));
        SC_TRY(setOption(CURLOPT_READDATA, this));
        if (currentRequest.method == HttpClientRequest::HttpPOST)
        {
            SC_TRY(setOption(CURLOPT_POST, 1L));
            if (currentRequest.body.framing == HttpClientRequestBody::SizedStream)
            {
                if (currentRequest.body.sizeInBytes > static_cast<uint64_t>(LONG_MAX))
                    return Result::Error(HttpClientResultCategory, HttpClientError::RequestBodySizeUnsupported);
                SC_TRY(setOption(CURLOPT_POSTFIELDSIZE, static_cast<long>(currentRequest.body.sizeInBytes)));
            }
        }
        else
        {
            SC_TRY(setOption(CURLOPT_UPLOAD, 1L));
            if (currentRequest.body.framing == HttpClientRequestBody::SizedStream)
            {
                if (currentRequest.body.sizeInBytes > static_cast<uint64_t>(LONG_MAX))
                    return Result::Error(HttpClientResultCategory, HttpClientError::RequestBodySizeUnsupported);
                SC_TRY(setOption(CURLOPT_INFILESIZE, static_cast<long>(currentRequest.body.sizeInBytes)));
            }
        }
    }
    else if (currentRequest.body.bytes.sizeInBytes() > 0 or currentRequest.method == HttpClientRequest::HttpPOST)
    {
        if (currentRequest.body.bytes.sizeInBytes() > static_cast<size_t>(LONG_MAX))
            return Result::Error(HttpClientResultCategory, HttpClientError::RequestBodySizeUnsupported);
        SC_TRY(
            setOption(CURLOPT_POSTFIELDS, currentRequest.body.bytes.empty() ? "" : currentRequest.body.bytes.data()));
        SC_TRY(setOption(CURLOPT_POSTFIELDSIZE, static_cast<long>(currentRequest.body.bytes.sizeInBytes())));
        if (currentRequest.method == HttpClientRequest::HttpPOST)
        {
            SC_TRY(setOption(CURLOPT_POST, 1L));
        }
    }

    const int workerStartRes = pthread_create(
        &internal.workerThread, nullptr,
        [](void* parameter) -> void*
        {
            HttpClientOperation* operation = reinterpret_cast<HttpClientOperation*>(parameter);

            auto& sessionRef  = *reinterpret_cast<HttpClient::Internal*>(operation->client->storage);
            auto& internalRef = *reinterpret_cast<Internal*>(operation->storage);

            const int res = sessionRef.curl.curl_easy_perform(internalRef.curlHandle);

            if (res == CURLE_OK and not internalRef.responseHeadSeen)
                internalRef.callbackError = HttpClientLibCurlCallbacks::publishHead(*operation);

            if (res != CURLE_OK or not internalRef.callbackError)
            {
                if (not internalRef.callbackError)
                {
                    operation->enqueueError(internalRef.callbackError);
                }
                else if (__atomic_load_n(&internalRef.cancelRequested, __ATOMIC_RELAXED))
                {
                    operation->enqueueError(Result::Error(HttpClientResultCategory, HttpClientError::RequestCancelled));
                }
                else
                {
                    operation->enqueueError(Result::Error(HttpClientResultCategory, HttpClientError::TransportFailed));
                }
            }
            else
            {
                operation->enqueueResponseComplete();
            }
            return nullptr;
        },
        this);
    if (workerStartRes != 0)
        return Result::Error(HttpClientResultCategory, HttpClientError::RequestTaskUnavailable);
    internal.workerThreadStarted = true;

    return Result(true);
}
