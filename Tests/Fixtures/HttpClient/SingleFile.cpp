// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#define SANE_CPP_IMPLEMENTATION
#if defined(SC_EXAMPLE_STANDALONE)
#include "SaneCppHttpClientStandalone.h"
#else
#include "SaneCppHttpClient.h"
#endif
#include <stdio.h>
#include <string.h>

// Usage: URL [reject]. The success case also repeats the transfer with an undersized buffer.
int main(int argc, char** argv)
{
    using namespace SC;
    if (argc != 2 and argc != 3)
        return 1;

    HttpClientResponseBuffer  buffers[2];
    HttpClientOperationEvent  events[2];
    char                      chunks[512], headers[8192], metadata[2048], scratch[16384];
    HttpClientOperationMemory memory{buffers, events, chunks, headers, metadata, scratch};
    HttpClientRequest         request;
    request.url                               = StringSpan::fromNullTerminated(argv[1], StringEncoding::Utf8);
    request.options.timeouts.requestTimeoutMs = 10000;
    HttpClientResponse response;
    char               body[32768];
    size_t             length = 0;
    const Result       result = HttpClient::executeBlocking(request, response, body, length, memory);
    printf("GET result=%u status=%d headers=%zu body=%zu\n", static_cast<unsigned>(result.errorValue()),
           response.statusCode, response.headersLength, length);
    if (argc == 3)
    {
        if (strcmp(argv[2], "reject") != 0)
            return 2;
#if SC_PLATFORM_WINDOWS
        const bool rejected = result.isError(HttpClientResultCategory, HttpClientError::RequestSendFailed) or
                              result.isError(HttpClientResultCategory, HttpClientError::ResponseReceiveFailed);
#else
        const bool rejected = result.isError(HttpClientResultCategory, HttpClientError::TransportFailed);
#endif
        return rejected and response.statusCode == 0 and response.headersLength == 0 and length == 0 ? 0 : 3;
    }
    if (not result or response.statusCode != 200 or length < 2)
        return 4;
    const char   first    = body[0];
    const Result overflow = HttpClient::executeBlocking(request, response, {body, 1}, length, memory);
    printf("Overflow result=%u status=%d body=%zu\n", static_cast<unsigned>(overflow.errorValue()), response.statusCode,
           length);
    if (not overflow.isError(HttpClientResultCategory, HttpClientError::BlockingResponseBodyBufferTooSmall) or
        length != 1 or body[0] != first)
        return 5;
    return 0;
}
