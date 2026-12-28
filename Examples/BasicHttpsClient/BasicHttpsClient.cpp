// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#if defined(SC_EXAMPLE_STANDALONE)
#define SANE_CPP_IMPLEMENTATION
#include "SaneCppHttpsStandalone.h"
#else
#include "../../Libraries/File/File.h"
#include "../../Libraries/Http/HttpErrorFormatter.h"
#include "../../Libraries/Https/HttpsClient.h"
#include "../../Libraries/Https/HttpsErrorFormatter.h"
#include "../../Libraries/Tls/TlsErrorFormatter.h"
#endif
#include <stdio.h>

namespace
{
using namespace SC;

struct Download
{
    AsyncEventLoop                              loop;
    HttpAsyncClientConnection<4, 6, 8192, 8192> storage;
    HttpsClient                                 client;
    AsyncLoopTimeout                            deadline;

    char   roots[16384];
    int    status   = 0;
    bool   complete = false;
    bool   finished = false;
    Result outcome  = Result(true);

    void record(Result result)
    {
        if (not result)
        {
            char reason[256];
            if (formatTlsError(result, reason) or formatHttpsError(result, reason) or formatHttpError(result, reason))
                fprintf(stderr, "%s\n", reason);
            else
                fprintf(stderr, "Request failure: category %u code %u\n", unsigned(result.category().value),
                        unsigned(result.errorValue()));
            if (outcome)
                outcome = result;
        }
    }

    void finish(Result result)
    {
        if (finished)
            return;
        finished = true;
        record(result);
        record(deadline.unschedule(loop));
        record(client.stop());
    }

    void onData(AsyncBufferView::ID id)
    {
        Span<const char> bytes;
        const Result     read = client.getResponse().getReadableStream().getBuffersPool().getReadableData(id, bytes);
        if (not read)
            return finish(read);
        if (fwrite(bytes.data(), 1, bytes.sizeInBytes(), stdout) != bytes.sizeInBytes())
            finish(Result(false));
    }

    void onEnd()
    {
        complete = true;
        finish(Result::Explicit(fflush(stdout) == 0));
    }

    void onResponse(HttpAsyncClientResponse& response)
    {
        status = response.getParser().statusCode;
        fprintf(stderr, "HTTP status: %d\n", status);
        auto& body = response.getReadableStream();
        if (not body.eventData.addListener<Download, &Download::onData>(*this) or
            not body.eventEnd.addListener<Download, &Download::onEnd>(*this))
            finish(Result(false));
    }

    Result start(StringSpan url, StringSpan rootPath)
    {
        auto options = HttpsClient::forVersion(TlsVersion::TLS13);
        if (not rootPath.isEmpty())
        {
            FileDescriptor file;
            SC_TRY(file.open(rootPath, FileOpen::Read));
            Span<char> data;
            SC_TRY(file.readUntilFullOrEOF(roots, data));
            SC_TRY(file.close());
            if (data.empty() or data.sizeInBytes() == sizeof(roots))
            {
                fprintf(stderr, "Expected a PEM root of 1..16383 bytes.\n");
                return Result(false);
            }
            options.tls.caCertificates = data;
        }

        SC_TRY(client.init(loop, storage, options));
        client.onResponse.bind<Download, &Download::onResponse>(*this);
        client.onError.bind<Download, &Download::finish>(*this);
        deadline.callback = [this](AsyncLoopTimeout::Result&)
        {
            fprintf(stderr, "Request timed out.\n");
            finish(Result(false));
        };
        SC_TRY(deadline.start(loop, TimeMs{15000}));
        return client.get(url);
    }

    Result run(StringSpan url, StringSpan rootPath)
    {
        SC_TRY(loop.create());
        const Result started = start(url, rootPath);
        if (started)
            record(loop.run());
        if (not finished)
            finish(started ? Result(false) : started);
        // Cancellation can still have outstanding callbacks.
        record(loop.run());
        record(client.close());
        record(loop.close());
        SC_TRY(outcome);
        return Result::Explicit(complete and status >= 200 and status < 300);
    }
};
} // namespace

int main(int argc, char** argv)
{
    using namespace SC;
    if (argc < 2 or argc > 3 or (argc == 3 and argv[2][0] == 0))
    {
        fprintf(stderr, "Usage: BasicHttpsClient https://hostname/path [root.pem]\n");
        return 2;
    }
    const auto url  = StringSpan::fromNullTerminated(argv[1], StringEncoding::Utf8);
    const auto path = argc == 3 ? StringSpan::fromNullTerminated(argv[2], StringEncoding::Utf8) : StringSpan();
    SocketNetworking::initNetworking();
    static Download download;
    const Result    result = download.run(url, path);
    SocketNetworking::shutdownNetworking();
    return result ? 0 : 1;
}
