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
#include "Protocol.h"
#include <math.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>

#include "Expression.h"
#include "Request.h"
#include "SharedFrames.inl"

static double elapsed(SC::Time::HighResolutionCounter start)
{
    return SC::Time::HighResolutionCounter().snap().subtractApproximate(start).getSeconds() * 1000;
}

static SC::StringView hostHeader, originHeader;

struct Worker
{
    SC::Process        process;
    SC::PipeDescriptor input, output;
    bool               running = false;
    SharedFrames       shared;

    bool start(SC::StringSpan path, SC::TemporaryFile& backing)
    {
        if (not backing.descriptor().truncate(SharedFrames::length) or not shared.map(backing.descriptor()) or
            not input.createPipe() or not output.createPipe())
            return false;
        running = static_cast<bool>(process.launch({path, backing.path()}, output, input));
        return running;
    }
    bool waitReady()
    {
        char ready;
        return running and output.readPipe.readExact({&ready, 1}) and ready == 'R';
    }
    void stop()
    {
        (void)input.close();
        if (running)
            (void)process.waitForExitSync();
        running = false;
        shared.reset();
        (void)output.close();
    }
    SC::Result submit(const Command& cmd)
    {
        return input.writePipe.write(SC::Span<const char>::reinterpret_object(cmd));
    }
    bool step(Command cmd, Frame& dest)
    {
        if (not submit(cmd))
            return false;
        return output.readPipe.readExact(pipeReply(dest, cmd)) and dest.header.count == cmd.count;
    }
};
static Worker         workers[2];
static int            active     = -1;
static unsigned       generation = 0;
static double         compileMs, swapMs, pauseMs;
static float          clockTime = 0;
static Frame          frames[2];
static SC::StringView compiler, root;
static SC::StringView current = "r\ns + t * 0.22 + 0.4 * sin(t + 3 * r)";
static SC::StringView sourceTemplate;

static bool readFile(SC::StringSpan name, SC::Span<char> storage, SC::StringView& text)
{
    SC::StringPath     path;
    SC::FileDescriptor descriptor;
    SC::Span<char>     read;
    if (not SC::Path::join(path, {root, name}) or not descriptor.open(path.view(), SC::FileOpen::Read) or
        not descriptor.readUntilFullOrEOF(storage, read) or read.sizeInBytes() == storage.sizeInBytes())
        return false;
    text = SC::StringView(read, false, SC::StringEncoding::Utf8);
    return true;
}

struct Replacement
{
    SC::Time::HighResolutionCounter begin;
    double                          built     = 0;
    unsigned                        seedCount = 0;
    int                             next      = 0;
    char                            saved[512];

    SC::StringView prepare(SC::StringView body)
    {
        SC::StringView r, a;
        if (body.sizeInBytes() >= sizeof(saved) or not body.splitOnce("\n", r, a))
            return "Expected radius and angle";
        Expression radius{r}, angle{a};
        if (not radius.valid() or not angle.valid())
            return "Use r, a, s, t, numbers, + - * / and sin, cos, abs or sqrt";
        char               source[8192];
        SC::StringView     generated;
        SC::StringPath     path;
        SC::FileDescriptor rule;
        if (not SC::StringBuilder::formatTo(source, generated, sourceTemplate, radius.output(), angle.output()) or
            not SC::Path::join(path, {root, "Rule.h"}) or not rule.open(path.view(), SC::FileOpen::Write) or
            not rule.write(generated.toCharSpan()) or not rule.close())
            return "Cannot write Rule.h";
        begin.snap();
        SC::Process buildProcess;
        next                  = active == 0 ? 1 : 0;
        SC::StringView binary = next ? SC::StringView("./worker1") : SC::StringView("./worker0");
        if (not buildProcess.exec(
                {compiler, "-std=c++23", "-O3", "-I.", "../../Extra/Experimental/Live/Worker.cpp", "-o", binary}) or
            buildProcess.getExitStatus() != 0)
            return "FTLC build failed. See terminal.";
        built                    = elapsed(begin);
        Worker&           worker = workers[next];
        SC::TemporaryFile backing;
        if (not backing.create(root) or not worker.start(binary, backing))
        {
            worker.stop();
            return "Worker did not start";
        }
        // Existing batches are immutable. Later frames can only append new ones.
        if ((active >= 0 and not worker.shared.state().copySeeds(workers[active].shared.state(), seedCount)) or
            not worker.waitReady() or not backing.close())
        {
            worker.stop();
            return "Worker did not become ready";
        }
        return {};
    }

    SC::StringView activate(SC::StringView body)
    {
        double  ready  = elapsed(begin);
        Worker& worker = workers[next];
        bool    initialized;
        if (active >= 0)
        {
            auto& state = worker.shared.state();
            initialized = state.restore(workers[active].shared.state()) and
                          worker.step({state.simulation.header.count, Restore, clockTime, 0.f}, frames[0]);
        }
        else
        {
            initialized = worker.step({65536, Advance, clockTime, 1.f}, frames[0]);
        }
        if (not initialized)
        {
            worker.stop();
            return "Worker did not start";
        }
        if (active >= 0)
            workers[active].stop();
        active = next;
        generation++;
        compileMs             = built;
        const double finished = elapsed(begin);
        swapMs                = finished - built;
        pauseMs               = finished - ready;
        if (not SC::StringBuilder::formatTo(saved, current, "{}", body))
            return "Cannot save rule";
        return {};
    }
};
static Replacement replacement;

static SC::Result headers(SC::HttpConnection& client, int status, SC::StringSpan type, size_t length, float ms = 0)
{
    char           time[48];
    SC::StringView text;
    SC_TRY(SC::StringBuilder::formatTo(time, text, "{:.3}", ms));
    auto& response = client.response;
    SC_TRY(response.startBody(status, length, type));
    SC_TRY(response.addHeader("Cache-Control", "no-store"));
    SC_TRY(response.addHeader("X-Frame-Options", "DENY"));
    SC_TRY(response.addHeader("Cross-Origin-Resource-Policy", "same-origin"));
    SC_TRY(response.addHeader("X-Live-Shared", "1"));
    SC_TRY(response.addHeader("X-Live-Stream", "websocket"));
    SC_TRY(response.addHeader("X-Worker-Ms", text));
    return response.sendHeaders();
}

static bool enqueueFrame(SC::HttpConnection&, SC::StringView);
#include "WebSocket.inl"

static SC::StringView page;
static char           infoStorage[1024];
static SC::StringView info;

static bool refreshInfo()
{
    return SC::StringBuilder::formatTo(infoStorage, info, "{}\n{:.2}\n{:.2}\n{}\n{:.2}", generation, compileMs, swapMs,
                                       current, pauseMs);
}

struct Client : SC::HttpAsyncConnection<4, 8, 12288, 32768>
{
    Stream stream;

    SC::Function<void(SC::Result)> disconnect;

    unsigned idleTicks   = 0;
    bool     failed      = false;
    bool     readingRule = false;
    size_t   used        = 0;

    char body[512];
    char text[1024];

    SC::Result reply(int status, SC::StringView message)
    {
        SC::StringView copy;
        SC_TRY(SC::StringBuilder::formatTo(text, copy, "{}", message));
        SC_TRY(headers(*this, status, SC::HttpContentTypeTextPlainUtf8(), copy.sizeInBytes()));
        SC_TRY(response.getWritableStream().write(SC::AsyncBufferView(copy.toCharSpan())));
        return response.end();
    }

    SC::Result route();
    void       onBody(SC::AsyncBufferView::ID id);
    void       onEnd();
    void       closed();
};

struct Job
{
    Client*  client     = nullptr;
    unsigned count      = 0;
    float    dt         = 0;
    int      operation  = 0;
    size_t   ruleLength = 0;
    char     rule[512];
};

// Only one command at a time mutates the simulation. The other slot may still be on the wire.
struct Simulation
{
    SC::ThreadPool    pool;
    SC::AsyncLoopWork compile;

    SC::AsyncFileRead               read;
    SC::Time::HighResolutionCounter begin;

    Command command = {};

    FrameSlot  slots[2];
    FrameSlot* slot = nullptr;

    static constexpr unsigned capacity = 16;

    Job      queue[capacity];
    unsigned first = 0, pending = 0;
    bool     busy = false;

    enum class Phase
    {
        Idle,
        Preparing,
        Ready,
        Activating
    };
    Phase          phase = Phase::Idle;
    Job            edit;
    SC::StringView error;

    Job* reserve(Client& client)
    {
        if (pending == capacity)
            return nullptr;
        client.idleTicks = 0;
        Job& job         = queue[(first + pending++) % capacity];
        job.client       = &client;
        job.ruleLength   = 0;
        return &job;
    }

    SC::Result compileRule()
    {
        SC::StringView rule({edit.rule, edit.ruleLength}, false, SC::StringEncoding::Ascii);
        error = phase == Phase::Preparing ? replacement.prepare(rule) : replacement.activate(rule);
        return SC::Result(true);
    }

    SC::Result startFrame(SC::AsyncEventLoop& eventLoop, const Job& job)
    {
        const bool second  = slot == &slots[1];
        const Mode modes[] = {Advance,
                              Advance,
                              Sample,
                              SamplePacked,
                              LivePacked,
                              Serial,
                              SampleSerial,
                              second ? SharedB : SharedA,
                              second ? DensityB : DensityA};

        const bool reset = job.operation == 1;
        command          = {job.count, modes[job.operation], reset ? 0.f : clockTime + job.dt,
                   reset ? 1.f : 1.f - expf(-job.dt * 7.f)};
        if (isSample())
            command.time = clockTime;

        Worker& worker = workers[active];
        begin.snap();
        SC_TRY(worker.submit(command));
        return read.start(eventLoop, worker.output.readPipe, pipeReply(frames[second], command));
    }

    bool isSample() const
    {
        return command.mode == Sample or command.mode == SamplePacked or command.mode == SampleSerial;
    }

    void received(SC::AsyncFileRead::Result& result)
    {
        SC::Span<char> part;
        if (not result.get(part) or part.empty())
            return complete(false);
        if (part.sizeInBytes() < read.buffer.sizeInBytes())
        {
            (void)read.buffer.sliceStart(part.sizeInBytes(), read.buffer);
            result.reactivateRequest(true);
            return;
        }
        if (frames[slot == &slots[1]].header.count != command.count)
            return complete(false);
        if (not isSample())
        {
            clockTime = command.time;
        }
        complete(true);
    }

    SC::Result sendFrame(Client& client)
    {
        const bool second  = slot == &slots[1];
        auto       payload = isShared(command.mode)
                                 ? wireFrame(workers[active].shared.slots()[second], command.count, command.mode)
                                 : pipeReply(frames[second], command);
        return slot->send(client, payload, float(elapsed(begin)));
    }

    void complete(bool ok)
    {
        Client* client = queue[first].client;
        if (client and not client->failed and
            not(client->isWebSocketUpgraded() and client->stream.pump.getEndpoint().hasCloseBeenReceived()))
            client->failed = not ok or not sendFrame(*client);
        pop();
        busy = false;
    }

    void compiled(bool ok)
    {
        if (ok and error.isEmpty() and phase == Phase::Preparing)
        {
            phase = Phase::Ready;
            return;
        }
        if (ok and error.isEmpty())
            ok = refreshInfo();
        Client* client = edit.client;
        if (client and not client->failed)
            client->failed = not ok or not(error.isEmpty() ? client->reply(200, info) : client->reply(400, error));
        edit.client = nullptr;
        phase       = Phase::Idle;
    }

    void pop()
    {
        first = (first + 1) % capacity;
        --pending;
    }

    SC::Result dispatch(SC::AsyncEventLoop& loop)
    {
        while (not busy and phase != Phase::Activating)
        {
            // Once ready, drain the previous worker's borrowed frames before unmapping.
            if (phase == Phase::Ready)
            {
                if (slots[0].owner or slots[1].owner)
                    break;
                phase = Phase::Activating;
                return compile.start(loop);
            }
            if (not pending)
                break;
            Job& job = queue[first];
            if (not job.client)
            {
                pop();
                continue;
            }
            if (job.ruleLength)
            {
                if (phase != Phase::Idle)
                    break;
                // Keep the edit stable while frames continue through the queue.
                replacement.seedCount = workers[active].shared.state().prepared;
                edit                  = job;
                pop();
                phase = Phase::Preparing;
                SC_TRY(compile.start(loop));
                continue;
            }
            slot = slots[0].owner ? &slots[1] : &slots[0];
            if (slot->owner)
                break;
            SC_TRY(startFrame(loop, job));
            busy = true;
        }
        return SC::Result(true);
    }
};
static Simulation simulation;

static bool enqueueFrame(SC::HttpConnection& connection, SC::StringView params)
{
    unsigned count;
    float    dt;
    int      mode;
    if (not frameRequest(params, count, dt, mode))
        return false;
    Job* job = simulation.reserve(static_cast<Client&>(connection));
    if (not job)
        return false;
    job->count     = count;
    job->dt        = dt;
    job->operation = mode;
    return true;
}

void Client::onBody(SC::AsyncBufferView::ID id)
{
    if (not readingRule)
        return;
    SC::Span<const char> part;
    if (not buffersPool.getReadableData(id, part) or part.sizeInBytes() >= sizeof(body) - used)
    {
        failed = true;
        return;
    }
    memcpy(body + used, part.data(), part.sizeInBytes());
    used += part.sizeInBytes();
}

void Client::onEnd()
{
    if (not readingRule or failed or used == 0)
        return;
    readingRule = false;
    Job* job    = simulation.reserve(*this);
    if (not job)
    {
        failed = not reply(400, "Queue full");
        return;
    }
    memcpy(job->rule, body, used);
    job->ruleLength = used;
}

void Client::closed()
{
    stream.pump.detach();
    readingRule = false;
    failed      = false;
    disconnect  = {};
    if (simulation.edit.client == this)
        simulation.edit.client = nullptr;
    for (auto& job : simulation.queue)
        if (job.client == this)
            job.client = nullptr;
}

SC::Result Client::route()
{
    SC::StringSpan       value;
    const SC::StringView path = request.getRequestTarget();
    idleTicks                 = 0;
    if (not request.getHeader("Host", value) or value != hostHeader)
        return reply(403, "Invalid host");
    if (path.sizeInBytes() >= 256 or request.getHeader("Transfer-Encoding", value))
        return reply(400, "Invalid request");
    const auto length = request.getBodyBytesRemaining();
    if (length >= sizeof(body))
        return reply(413, "Request too large");
    const bool origin = request.getHeader("Origin", value) and value == originHeader;
    const auto method = request.getParser().method;
    const bool get    = method == SC::HttpParser::Method::HttpGET;
    if (get and length)
        return reply(400, "Unexpected body");
    if (get and path == "/")
    {
        SC_TRY(headers(*this, 200, SC::HttpContentTypeTextHtmlUtf8(), page.sizeInBytes()));
        SC_TRY(response.getWritableStream().write(SC::AsyncBufferView(page.toCharSpan())));
        return response.end();
    }
    if (get and origin and path == "/stream")
        return stream.open(*this);
    if (not request.getHeader("X-SC-Live", value) or value != "1")
        return reply(403, "No");
    if (get and path.startsWith("/frame?"))
        return enqueueFrame(*this, path.sliceStart(7)) ? SC::Result(true) : reply(400, "Invalid frame");
    if (method == SC::HttpParser::Method::HttpPOST and path == "/build" and origin)
    {
        if (not length)
            return reply(400, "Empty rule");
        auto& input = request.getReadableStream();
        SC_TRY((input.eventData.addListener<Client, &Client::onBody>(*this)));
        SC_TRY((input.eventEnd.addListener<Client, &Client::onEnd>(*this)));
        readingRule = true;
        used        = 0;
        return SC::Result(true);
    }
    if (get and path == "/info")
        return reply(200, info);
    return reply(404, "Missing");
}

static Client              clients[8];
static SC::AsyncEventLoop  loop;
static SC::HttpAsyncServer server;

static SC::Result run(unsigned port)
{
    SC_TRY(loop.create());
    SC_TRY(simulation.pool.create(1));
    SC_TRY(simulation.compile.setThreadPool(simulation.pool));
    simulation.compile.work     = [] { return simulation.compileRule(); };
    simulation.compile.callback = [](SC::AsyncLoopWork::Result& result)
    { simulation.compiled(bool(result.isValid())); };
    simulation.read.callback = [](SC::AsyncFileRead::Result& result) { simulation.received(result); };
    SC_TRY(server.init(SC::Span<Client>(clients)));
    server.setDefaultKeepAlive(false);
    SC_TRY(server.setTransportSetup(
        [](SC::HttpAsyncServerTransportSetup& setup)
        {
            Client& client    = static_cast<Client&>(*setup.connection);
            client.disconnect = setup.fail;
            client.idleTicks  = 0;
            client.failed     = false;
            setup.complete(SC::Result(true));
            return SC::Result(true);
        }));
    SC_TRY(server.setTransportClose([](SC::HttpConnection& connection) { static_cast<Client&>(connection).closed(); }));
    server.onRequest = [](SC::HttpConnection& connection)
    {
        Client& client = static_cast<Client&>(connection);
        client.failed  = not client.route();
    };
    for (auto& client : clients)
    {
        auto release = [&client]
        {
            for (auto& slot : simulation.slots)
                if (slot.owner == &client)
                    slot.owner = nullptr;
        };
        SC_TRY(client.writableSocketStream.eventClose.addListener(release));
        SC_TRY(client.writableSocketStream.eventError.addListener([&client](SC::Result) { client.failed = true; }));
        SC_TRY(client.readableSocketStream.eventError.addListener([&client](SC::Result) { client.failed = true; }));
    }
    static SC::AsyncLoopTimeout idle;
    idle.callback = [](SC::AsyncLoopTimeout::Result& result)
    {
        for (auto& client : clients)
            if (client.disconnect.isValid() and ++client.idleTicks > 5)
                client.failed = true;
        result.reactivateRequest(true);
    };
    SC_TRY(idle.start(loop, SC::TimeMs(1000)));
    SC_TRY(server.start(loop, "127.0.0.1", static_cast<SC::uint16_t>(port)));
    for (;;)
    {
        SC_TRY(loop.runOnce());
        for (auto& client : clients)
            if (client.failed and client.disconnect.isValid())
            {
                auto disconnect = client.disconnect;
                disconnect(SC::Result(false));
            }
        SC_TRY(simulation.dispatch(loop));
    }
}
int main(int argc, char** argv)
{
    SC::Console    console;
    SC::StringPath directory;
    root = SC::FileSystem::Operations::getCurrentWorkingDirectory(directory);
    char     host[64], origin[96];
    unsigned port;
    if (argc != 2 or root.isEmpty() or not livePort(port) or
        not SC::StringBuilder::formatTo(host, hostHeader, "127.0.0.1:{}", port) or
        not SC::StringBuilder::formatTo(origin, originHeader, "http://{}", hostHeader))
        return 1;
    compiler = SC::StringView::fromNullTerminated(argv[1], SC::StringEncoding::Utf8);
    signal(SIGPIPE, SIG_IGN);
    static char html[131072];
    char        source[4096];
    if (not readFile("../../Extra/Experimental/Live/index.html", html, page) or
        not readFile("../../Extra/Experimental/Live/Rule.h.in", source, sourceTemplate))
        return 5;
    auto error = replacement.prepare(current);
    if (error.isEmpty())
        error = replacement.activate(current);
    if (not error.isEmpty() or not refreshInfo())
    {
        console.printErrorLine(error);
        return 6;
    }
    console.print("Sane C++ Live  http://127.0.0.1:{}  FTLC {:.1} ms\n", port, compileMs);
    console.flush();
    if (not run(port))
        console.printErrorLine("Live event loop failed");
    return 4;
}
