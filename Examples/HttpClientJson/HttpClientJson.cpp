// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
// Fetch {"scores":[12,18],"active":true}. Run offline with test.py after compiling.
#include "../../Libraries/HttpClient/HttpClient.h"
#include "../../Libraries/Json/JsonReader.h"
#include "../../Libraries/Strings/CommandLine.h"
#include "../../Libraries/Strings/Console.h"
#include "../../Libraries/Strings/StringView.h"

namespace SC
{
Result saneMain(Span<StringSpan> args)
{
    Console console;
    Console::tryAttachingToParentConsole();

    if (args.sizeInElements() != 1)
    {
        console.print("Usage: HttpClientJson <url>\n");
        return Result(false);
    }

    HttpClientRequest request;
    request.url                               = args[0];
    request.options.timeouts.requestTimeoutMs = 5000;

    HttpClientResponse       response;
    HttpClientResponseBuffer responseBuffers[16];
    HttpClientOperationEvent eventQueue[32];

    size_t bodyLength = 0;

    char bodyBuf[4096];
    char responseMemory[64 * 1024];
    char headerBuf[8 * 1024];
    char metadataBuf[4 * 1024];
    char backendScratch[16 * 1024];

    HttpClientOperationMemory operationMemory;
    operationMemory.responseBuffers      = {responseBuffers, 16};
    operationMemory.responseBufferMemory = {responseMemory, sizeof(responseMemory)};
    operationMemory.eventQueue           = {eventQueue, 32};
    operationMemory.responseHeaders      = {headerBuf, sizeof(headerBuf)};
    operationMemory.responseMetadata     = {metadataBuf, sizeof(metadataBuf)};
    operationMemory.backendScratch       = {backendScratch, sizeof(backendScratch)};

    Result res =
        HttpClient::executeBlocking(request, response, {bodyBuf, sizeof(bodyBuf)}, bodyLength, operationMemory);

    if (not res)
    {
        if (res.isError(HttpClientResultCategory, HttpClientError::BlockingResponseBodyBufferTooSmall))
            console.print("Response exceeds {} bytes\n", sizeof(bodyBuf));
        else
            console.print("Request failed (error {})\n", res.errorValue());
        return res;
    }
    if (response.statusCode != 200)
    {
        console.print("Expected HTTP 200, received {}\n", response.statusCode);
        return Result(false);
    }

    // The document borrows the exact response bytes and tokens until the last lookup.
    const StringSpan source({bodyBuf, bodyLength}, false, StringEncoding::Utf8);
    JsonToken        tokens[64];
    JsonParserStack  stack[8];
    JsonDocument     document;
    const ResultJson parsed = JsonDocument::parse(source, tokens, stack, document);
    if (not parsed)
    {
        if (parsed.error == ResultJson::OutOfTokenStorage)
            console.print("Need at least {} tokens\n", parsed.requiredTokens);
        else if (parsed.error == ResultJson::OutOfNestingStorage)
            console.print("Need depth of at least {}\n", parsed.requiredDepth);
        else
            console.print("Invalid JSON at byte {}\n", parsed.offset);
        return parsed;
    }

    int64_t          score        = 0;
    bool             active       = false;
    const ResultJson scoreResult  = document.asInt64("scores[1]", score);
    const ResultJson activeResult = document.asBool("active", active);
    if (not scoreResult or not activeResult)
    {
        const ResultJson error = not scoreResult ? scoreResult : activeResult;
        const StringSpan field = not scoreResult ? StringSpan("scores[1]") : StringSpan("active");
        if (error.error == ResultJson::PathNotFound)
            console.print("Missing field {}\n", field);
        else
            console.print("Invalid value for {}\n", field);
        return error;
    }
    console.print("Second score: {}, active: {}\n", score, active ? StringSpan("yes") : StringSpan("no"));
    return Result(true);
}
} // namespace SC

int main(int argc, char** argv)
{
    using namespace SC;
    constexpr auto       NumArgsMax = 10;
    StringSpan           argumentStorage[NumArgsMax];
    CommandLineArguments arguments;
    if (not arguments.setFromMainArguments(argc, argv, argumentStorage))
    {
        return -1;
    }
    return SC::saneMain(arguments.values) ? 0 : -1;
}
