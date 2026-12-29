// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#define SANE_CPP_IMPLEMENTATION
#include "SaneCppHttpStandalone.h"
#include <stdio.h>

namespace
{
using namespace SC;

struct Download
{
    HttpAsyncClientConnection<4, 6, 8192, 8192> storage;

    AsyncEventLoop   loop;
    HttpAsyncClient  client;
    AsyncLoopTimeout timeout;

    size_t received = 0;
    bool   complete = false;
    bool   valid    = true;

    void data(AsyncBufferView::ID id)
    {
        Span<const char> bytes;
        if (not client.getResponse().getReadableStream().getBuffersPool().getReadableData(id, bytes))
        {
            valid = false;
            return;
        }
        constexpr char pattern[] = "single-file-client";
        for (char byte : bytes)
        {
            if (byte != pattern[received % (sizeof(pattern) - 1)])
                valid = false;
            ++received;
        }
    }

    void end()
    {
        valid    = valid and not complete;
        complete = true;
        (void)timeout.unschedule(loop);
    }

    Result run(StringSpan url)
    {
        SC_TRY(loop.create());
        SC_TRY(client.init(storage));
        client.onResponse = [this](HttpAsyncClientResponse& response)
        {
            auto& stream = response.getReadableStream();
            valid        = response.getParser().statusCode == 200 and
                    stream.eventData.addListener<Download, &Download::data>(*this) and
                    stream.eventEnd.addListener<Download, &Download::end>(*this);
        };
        client.onError = [this](Result error)
        {
            fprintf(stderr, "Http error: category %u, code %u\n", unsigned(error.category().value),
                    unsigned(error.errorValue()));
            valid = false;
            (void)timeout.unschedule(loop);
        };
        timeout.callback = [this](AsyncLoopTimeout::Result&)
        {
            valid = false;
            (void)client.close();
        };
        SC_TRY(timeout.start(loop, TimeMs{10000}));
        const Result started = client.get(loop, url);
        if (started)
            SC_TRY(loop.run());
        SC_TRY(client.close());
        SC_TRY(loop.close());
        SC_TRY(started);
        if (not valid or not complete or received != 100 * (sizeof("single-file-client") - 1))
        {
            fprintf(stderr, "Http: valid=%d complete=%d bytes=%zu\n", valid, complete, received);
            return Result(false);
        }
        return Result(true);
    }
};
} // namespace

int main(int argc, char** argv)
{
    if (argc != 2)
        return 2;
    SC::SocketNetworking::initNetworking();
    static Download download;
    const auto      result = download.run(SC::StringSpan::fromNullTerminated(argv[1], SC::StringEncoding::Utf8));
    SC::SocketNetworking::shutdownNetworking();
    return result ? 0 : 1;
}
