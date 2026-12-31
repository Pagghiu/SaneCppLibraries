// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#include "../../../Libraries/Async/Async.cpp"
#include "../../../Libraries/AsyncStreams/AsyncStreams.cpp"
#include "../../../Libraries/File/File.cpp"
#include "../../../Libraries/FileSystem/FileSystem.cpp"
#include "../../../Libraries/Foundation/Foundation.cpp"
#include "../../../Libraries/Http/Http.cpp"
#include "../../../Libraries/Http/HttpAsyncServer.cpp"
#include "../../../Libraries/Http/HttpConnection.cpp"
#include "../../../Libraries/Http/HttpHeaders.cpp"
#include "../../../Libraries/Http/HttpParser.cpp"
#include "../../../Libraries/Http/HttpWebSocket.cpp"
#include "../../../Libraries/Memory/Memory.cpp"
#include "../../../Libraries/Process/Process.cpp"
#include "../../../Libraries/Socket/Socket.cpp"
#include "../../../Libraries/Strings/Strings.cpp"
#include "../../../Libraries/Threading/Atomic.cpp"
#include "../../../Libraries/Threading/ThreadPool.cpp"
#include "../../../Libraries/Threading/Threading.cpp"
#include "../../../Libraries/Time/Time.cpp"
#include <signal.h>
#include <stdio.h>
using namespace SC;

struct Document
{
    Buffer json, binary, schema, defaults;
};
static Document      current;
static FileSystem    fs;
static Buffer        page, observed, snapshot;
static StringView    compiler, source;
static String        diagnostics;
static ThreadPool    pool;
static AsyncLoopWork build;
static bool          compiling = false, ready = false;
static StringView    observedStatus;
static StringView    status   = "Watching Panel.h";
static unsigned      revision = 1;
static char          versionStorage[32];
static StringView    version;

static bool same(const Buffer& a, const Buffer& b)
{
    return a.size() == b.size() and
           (a.size() == 0 or memcmp(a.toSpanConst().data(), b.toSpanConst().data(), a.size()) == 0);
}
static Result execute(StringSpan worker, StringSpan action, StringSpan file)
{
    Process child;
    SC_TRY(child.exec({worker, action, file}));
    return Result(child.getExitStatus() == 0);
}

// Serialized on the event loop. Only the compiler runs concurrently, with its own immutable input.
static Result stage(StringSpan worker, StringSpan action, StringSpan path, Document& next)
{
    SC_TRY(execute(worker, action, path));
    SC_TRY(fs.read("pending.json", next.json));
    SC_TRY(fs.read("pending.bin", next.binary));
    SC_TRY(fs.read("schema.json", next.schema));
    SC_TRY(fs.read("defaults.json", next.defaults));
    return Result(true);
}

static Result save(Span<const char> input)
{
    SC_TRY(fs.write("edit.json", input));
    Document next;
    {
        SC_TRY(stage("./active", "edit", "edit.json", next));
    }
    SC_TRY(fs.rename("pending.bin", "panel.bin"));
    current = move(next);
    return Result(true);
}

static Result compile()
{
    Process child;
    diagnostics = String();
    SC_TRY(child.exec({compiler, "-std=c++23", "-O3", "-I../../..", "-I.",
                       "../../../Extra/Experimental/Wire/Worker.cpp", "-o", "candidate"},
                      Process::StdOut::Inherit(), Process::StdIn::Inherit(), diagnostics));
    return Result(child.getExitStatus() == 0);
}

static Result activate()
{
    Document next;
    {
        SC_TRY(stage("./candidate", "load", "panel.bin", next));
    }
    // Reject destructive migrations by projecting the new binary back through the active schema.
    SC_TRY(execute("./active", "verify", "pending.bin"));
    Buffer verified;
    SC_TRY(fs.read("verified.json", verified));
    SC_TRY(same(verified, current.json));
    SC_TRY(fs.write("previous.bin", current.binary.toSpanConst()));
    SC_TRY(fs.rename("active", "previous"));
    if (not fs.rename("candidate", "active") or not fs.rename("pending.bin", "panel.bin"))
    {
        SC_TRY(fs.rename("previous", "active"));
        return Result(false);
    }
    current = move(next);
    ++revision;
    return Result(StringBuilder::formatTo(versionStorage, version, "{}", revision));
}

static Result load()
{
    SC_TRY(fs.init("."));
    SC_TRY(fs.read("index.html", page));
    SC_TRY(fs.read(source, observed));
    SC_TRY(fs.write("Snapshot.h", observed.toSpanConst()));
    if (not fs.exists("active"))
    {
        SC_TRY(compile());
        SC_TRY(fs.rename("candidate", "active"));
    }
    else
        observed = Buffer(); // Recheck the IDE file against the last working executable after restart.

    if (fs.exists("panel.bin"))
    {
        SC_TRY(stage("./active", "load", "panel.bin", current));
    }
    else
    {
        SC_TRY(stage("./active", "edit", "preset.json", current));
    }
    SC_TRY(fs.rename("pending.bin", "panel.bin"));
    return Result(StringBuilder::formatTo(versionStorage, version, "{}", revision));
}

static AsyncEventLoop loop;
static void           watch()
{
    if (compiling)
        return;
    Buffer latest;
    if (not fs.read(source, latest))
        return;
    if (same(latest, observed))
    {
        if (status == "Waiting for save")
            status = observedStatus;
        return;
    }
    if (not same(latest, snapshot))
    {
        if (status != "Waiting for save")
            observedStatus = status;
        snapshot = move(latest);
        status   = "Waiting for save";
        return;
    }
    if (not fs.write("Snapshot.h", latest.toSpanConst()))
        return;
    observed  = move(latest);
    ready     = false;
    compiling = true;
    status    = "Compiling Panel.h";
    if (not build.start(loop))
    {
        compiling = false;
        status    = "Cannot start compiler";
    }
}
#define WIRE_TEXT_(x) #x
#define WIRE_TEXT(x)  WIRE_TEXT_(x)
#define WIRE_ADDRESS  "127.0.0.1:" WIRE_TEXT(WIRE_PORT)

struct Client : HttpAsyncConnection<4, 8, 12288, 32768>
{
    Function<void(Result)> disconnect;
    bool                   failed = false;

    size_t used = 0;
    char   body[16384];
    char   output[32768];

    Result send(int status, StringSpan type, Span<const char> bytes)
    {
        SC_TRY(response.startBody(status, bytes.sizeInBytes(), type));
        SC_TRY(response.addHeader("Cache-Control", "no-store"));
        SC_TRY(response.addHeader("Cross-Origin-Resource-Policy", "same-origin"));
        SC_TRY(response.addHeader("X-Frame-Options", "DENY"));
        SC_TRY(response.addHeader("X-Wire-Version", version));
        SC_TRY(response.sendHeaders());
        SC_TRY(response.getWritableStream().write(AsyncBufferView(bytes)));
        return response.end();
    }
    Result message(int status, StringView text)
    {
        return send(status, HttpContentTypeTextPlainUtf8(), text.toCharSpan());
    }
    Result copy(Span<const char> data, StringSpan type = "application/json"_a8)
    {

        SC_TRY(data.sizeInBytes() <= sizeof(output));
        memcpy(output, data.data(), data.sizeInBytes());

        return send(200, type, {output, data.sizeInBytes()});
    }
    void onBody(AsyncBufferView::ID id)
    {
        Span<const char> part;
        if (not buffersPool.getReadableData(id, part) or part.sizeInBytes() > sizeof(body) - used)
        {
            failed = true;
            return;
        }
        memcpy(body + used, part.data(), part.sizeInBytes());
        used += part.sizeInBytes();
    }
    void onEnd()
    {
        if (failed)
            return;
        StringSpan token;
        if (not request.getHeader("X-Wire-Version", token) or token != version or not save({body, used}))
            failed = not message(400, "Cannot save panel");
        else
            failed = not copy(current.json.toSpanConst());
    }
    Result route()
    {
        StringSpan       value;
        const StringView path = request.getRequestTarget();
        if (not request.getHeader("Host", value) or value != WIRE_ADDRESS or
            request.getHeader("Transfer-Encoding", value))
            return message(403, "Invalid request");
        const auto length = request.getBodyBytesRemaining();
        const auto method = request.getParser().method;
        if (method == HttpParser::Method::HttpGET and not length)
        {
            if (path == "/")
                return send(200, HttpContentTypeTextHtmlUtf8(), page.toSpanConst());
            if (path == "/defaults")
                return copy(current.defaults.toSpanConst());
            if (path == "/schema")
                return copy(current.schema.toSpanConst());
            if (path == "/status")
            {
                if (not compiling and status == "Build failed" and not diagnostics.isEmpty())
                    return copy({diagnostics.view().toCharSpan().data(),
                                 diagnostics.view().sizeInBytes() > 3000 ? 3000 : diagnostics.view().sizeInBytes()},
                                HttpContentTypeTextPlainUtf8());
                return message(200, status);
            }
            if (path == "/panel.json")
                return copy(current.json.toSpanConst());
            if (path == "/panel.bin")
                return copy(current.binary.toSpanConst(), "application/octet-stream");
            return message(404, "Missing");
        }
        if (method != HttpParser::Method::HttpPOST or not request.getHeader("Origin", value) or
            value != "http://" WIRE_ADDRESS or not request.getHeader("X-Wire-Version", value) or value != version)
            return message(403, "Reload the panel");
        if (path == "/activate" and not length and ready and status == "Ready")
        {
            Buffer latest;
            if (not fs.read(source, latest) or not same(latest, observed))
                return message(409, "Superseded");
            ready = false;
            if (not activate())
            {
                status = "Migration rejected";
                return message(409, status);
            }
            status = "Watching Panel.h";
            return message(200, status);
        }
        if (path != "/panel.json" or not length or length > sizeof(body))
            return message(400, "Invalid panel");
        used        = 0;
        auto& input = request.getReadableStream();
        SC_TRY((input.eventData.addListener<Client, &Client::onBody>(*this)));
        SC_TRY((input.eventEnd.addListener<Client, &Client::onEnd>(*this)));
        return Result(true);
    }
};
static Client clients[8];

static HttpAsyncServer server;

static Result run()
{
    SC_TRY(loop.create());
    SC_TRY(server.init(Span<Client>(clients)));
    server.setDefaultKeepAlive(false);
    SC_TRY(server.setTransportSetup(
        [](HttpAsyncServerTransportSetup& setup)
        {
            Client& client    = static_cast<Client&>(*setup.connection);
            client.disconnect = setup.fail;
            client.failed     = false;
            setup.complete(Result(true));
            return Result(true);
        }));
    SC_TRY(server.setTransportClose(
        [](HttpConnection& connection)
        {
            auto& client      = static_cast<Client&>(connection);
            client.disconnect = {};
        }));
    server.onRequest = [](HttpConnection& connection)
    {
        auto& client  = static_cast<Client&>(connection);
        client.failed = not client.route();
    };
    SC_TRY(server.start(loop, "127.0.0.1", WIRE_PORT));
    SC_TRY(pool.create(1));
    SC_TRY(build.setThreadPool(pool));
    build.work     = [] { return compile(); };
    build.callback = [](AsyncLoopWork::Result& result)
    {
        compiling = false;
        ready     = bool(result.isValid());
        status    = ready ? StringView("Ready") : StringView("Build failed");
    };
    static AsyncLoopTimeout timer;
    timer.callback = [](AsyncLoopTimeout::Result& result)
    {
        watch();
        result.reactivateRequest(true);
    };
    SC_TRY(timer.start(loop, TimeMs(200)));
    for (;;)
    {
        SC_TRY(loop.runOnce());
        for (auto& client : clients)
            if (client.failed and client.disconnect.isValid())
            {
                auto disconnect = client.disconnect;
                disconnect(Result(false));
            }
    }
    return Result(true);
}
int main(int argc, char** argv)
{
    Globals::init(Globals::Global);
    signal(SIGPIPE, SIG_IGN);
    if (argc != 3)
        return 1;
    compiler = StringView::fromNullTerminated(argv[1], StringEncoding::Utf8);
    source   = StringView::fromNullTerminated(argv[2], StringEncoding::Utf8);
    if (not load() or not run())
    {
        fprintf(stderr, "Cannot start Wire on " WIRE_ADDRESS " or load the panel.\n");
        if (not diagnostics.isEmpty())
            fprintf(stderr, "%s\n", diagnostics.view().getNullTerminatedNative());
        return 1;
    }
    return 0;
}
