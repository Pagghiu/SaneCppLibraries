
// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#include "Libraries/AsyncStreams/AsyncRequestStreams.h"
#include "Libraries/Async/Async.h"
#include "Libraries/AsyncStreams/AsyncStreams.h"
#include "Libraries/AsyncStreams/Internal/ZLibAPI.h"
#include "Libraries/AsyncStreams/ZLibTransformStreams.h"
#include "Libraries/Containers/Vector.h"
#include "Libraries/File/File.h"
#include "Libraries/FileSystem/FileSystem.h"
#include "Libraries/Memory/Buffer.h"
#include "Libraries/Memory/String.h"
#include "Libraries/Socket/Socket.h"
#include "Libraries/Strings/Path.h"
#include "Libraries/Strings/StringBuilder.h"
#include "Libraries/Testing/Testing.h"
#include "Libraries/Threading/Threading.h"
#include <memory.h> // memcmp

namespace SC
{
struct AsyncRequestStreamsTest;

using ReadableFileStream       = AsyncReadableFileStream<AsyncEventLoop>;
using WritableFileStream       = AsyncWritableFileStream<AsyncEventLoop>;
using ReadableSocketStream     = AsyncReadableSocketStream<AsyncEventLoop>;
using WritableSocketStream     = AsyncWritableSocketStream<AsyncEventLoop>;
using AsyncZLibTransformStream = AsyncZLibTransformStreamT<AsyncEventLoop>;
} // namespace SC

struct SC::AsyncRequestStreamsTest : public SC::TestCase
{
    AsyncEventLoop::Options options;
    AsyncRequestStreamsTest(SC::TestReport& report) : TestCase(report, "AsyncRequestStreamsTest")
    {
        if (test_section("failed read without an assigned buffer"))
        {
            failedReadWithoutAssignedBuffer();
        }
        if (test_section("adapter preconditions"))
        {
            adapterPreconditions();
        }
        if (test_section("zlib adapter preconditions"))
        {
            zlibAdapterPreconditions();
        }

        int numTestsToRun = 1;
        if (AsyncEventLoop::tryProbingIOUring())
        {
            // Run all tests on epoll backend first, and then re-run them on io_uring
            options.apiType = AsyncEventLoop::Options::ApiType::ForceUseEpoll;
            numTestsToRun   = 2;
        }

        for (int i = 0; i < numTestsToRun; ++i)
        {
            if (test_section("cancel and reuse a borrowed write"))
                cancelWrite();
            ZLibAPI zlib;
            if (not zlib.load())
            {
                continue;
            }
            zlib.unload();

            if (test_section("file to file"))
            {
                fileToFile();
            }

            if (test_section("file to socket to file"))
            {
                // Create Event Loop
                AsyncEventLoop eventLoop;
                SC_TEST_EXPECT(eventLoop.create(options));

                // Create connected sockets pair
                SocketDescriptor writable, readable;
                createAsyncConnectedSockets(eventLoop, writable, readable);

                // Use *SocketStream as readable and writable are two SocketDescriptor
                // Sockets are duplex so the choice of who is writable and who is readable is just arbitrary
                fileCompressRemote<ReadableSocketStream, WritableSocketStream, AsyncZLibTransformStream>(
                    eventLoop, writable, readable, false);
            }

            if (test_section("file to pipe to file (async)"))
            {
                constexpr bool blocking = false;
                // Create Event Loop
                AsyncEventLoop eventLoop;
                SC_TEST_EXPECT(eventLoop.create(options));

                // Create an anonymous non-blocking pipe
                FileDescriptor writable, readable;
                createAsyncConnectedPipes(eventLoop, writable, readable, blocking);

                // Use *FileStream as readPipe and writePipe are two FileDescriptor
                // In Pipes there is a defined writeside and readside so the order of arguments here is important
                fileCompressRemote<ReadableFileStream, WritableFileStream, AsyncZLibTransformStream>(
                    eventLoop, writable, readable, blocking);
            }

            if (test_section("file to pipe to file (sync)"))
            {
                constexpr bool blocking = true;
                // Create Event Loop
                AsyncEventLoop eventLoop;
                SC_TEST_EXPECT(eventLoop.create(options));

                // Create an anonymous blocking pipe
                FileDescriptor writable, readable;
                createAsyncConnectedPipes(eventLoop, writable, readable, blocking);

                // Use *FileStream as readPipe and writePipe are two FileDescriptor
                // In Pipes there is a defined writeside and readside so the order of arguments here is important
                fileCompressRemote<ReadableFileStream, WritableFileStream, SyncZLibTransformStream>(eventLoop, writable,
                                                                                                    readable, blocking);
            }

            if (test_section("file to named pipe to file (async)"))
            {
                constexpr bool blocking = false;
                AsyncEventLoop eventLoop;
                SC_TEST_EXPECT(eventLoop.create(options));

                FileDescriptor writable, readable;
                createAsyncConnectedNamedPipes(eventLoop, writable, readable, blocking);

                fileCompressRemote<ReadableFileStream, WritableFileStream, AsyncZLibTransformStream>(
                    eventLoop, writable, readable, blocking);
            }

            if (test_section("file to named pipe to file (sync)"))
            {
                constexpr bool blocking = true;
                AsyncEventLoop eventLoop;
                SC_TEST_EXPECT(eventLoop.create(options));

                FileDescriptor writable, readable;
                createAsyncConnectedNamedPipes(eventLoop, writable, readable, blocking);

                fileCompressRemote<ReadableFileStream, WritableFileStream, SyncZLibTransformStream>(eventLoop, writable,
                                                                                                    readable, blocking);
            }

            if (numTestsToRun == 2)
            {
                // If on Linux next run will test io_uring backend (if available)
                options.apiType = AsyncEventLoop::Options::ApiType::ForceUseIoUring;
            }
        }
    }

    void createAsyncConnectedSockets(AsyncEventLoop& eventLoop, SocketDescriptor& writeSide,
                                     SocketDescriptor& readSide);
    void createAsyncConnectedPipes(AsyncEventLoop& eventLoop, FileDescriptor& writeSide, FileDescriptor& readSide,
                                   bool blocking);
    void createAsyncConnectedNamedPipes(AsyncEventLoop& eventLoop, FileDescriptor& writeSide, FileDescriptor& readSide,
                                        bool blocking);

    void fileToFile();
    void failedReadWithoutAssignedBuffer();
    void cancelWrite();
    void adapterPreconditions();
    void zlibAdapterPreconditions();

    template <typename READABLE_TYPE, typename WRITABLE_TYPE, typename ZLIB_STREAM_TYPE, typename DESCRIPTOR_TYPE>
    void fileCompressRemote(AsyncEventLoop& eventLoop, DESCRIPTOR_TYPE& writeSide, DESCRIPTOR_TYPE& readSide,
                            bool useStreamThreadPool);

    void setThreadPoolFor(AsyncZLibTransformStream& stream, AsyncEventLoop& eventLoop, ThreadPool& threadPool,
                          const char* name)
    {
        SC_TEST_EXPECT(stream.asyncWork.setThreadPool(threadPool));
        stream.setEventLoop(eventLoop);
        stream.asyncWork.setDebugName(name);
    }

    void setThreadPoolFor(SyncZLibTransformStream&, AsyncEventLoop&, ThreadPool&, const char*) {}
};

void SC::AsyncRequestStreamsTest::failedReadWithoutAssignedBuffer()
{
    static char storage[16];

    static AsyncBufferView buffers[] = {Span<char>(storage)};
    buffers[0].setReusable(true);

    static AsyncBuffersPool pool;
    pool.setBuffers(buffers);

    struct TestReadableSocketStream : public ReadableSocketStream
    {
        Result initForTest(AsyncBuffersPool& buffersPool) { return AsyncReadableStream::init(buffersPool); }

        void completeFailedRead(AsyncEventLoop& loop, SC::Result error)
        {
            AsyncSocketReceive::Result result(loop, request, error);
            afterRead(result);
        }
    };
    static TestReadableSocketStream readable;

    static AsyncReadableStream::Request readRequests[2];
    readable.setReadQueue(readRequests);
    SC_TEST_EXPECT(readable.initForTest(pool));

    struct ErrorContext
    {
        int  errors          = 0;
        bool identityMatches = false;
    };
    static ErrorContext context;
    SC_TEST_EXPECT(readable.eventError.addListener(
        [](Result error)
        {
            context.errors++;
            context.identityMatches = error.category() == ResultCategory(0x7ffffffdu) and error.errorValue() == 91;
        }));

    static AsyncEventLoop eventLoop;
    readable.completeFailedRead(eventLoop, Result::Error(ResultCategory(0x7ffffffdu), 91));

    SC_TEST_EXPECT(context.errors == 1);
    SC_TEST_EXPECT(context.identityMatches);
    SC_TEST_EXPECT(pool.getBuffer(AsyncBufferView::ID(0)) != nullptr);
}

void SC::AsyncRequestStreamsTest::cancelWrite()
{
    AsyncEventLoop loop;
    SC_TEST_EXPECT(loop.create(options));
    PipeDescriptor pipe;
    PipeOptions    config;
    config.blocking = false;
    SC_TEST_EXPECT(pipe.createPipe(config));
    SC_TEST_EXPECT(loop.associateExternallyCreatedFileDescriptor(pipe.writePipe));
    AsyncBufferView  storage[1];
    AsyncBuffersPool pool;
    pool.setBuffers(storage);
    AsyncWritableStream::Request requests[2];
    WritableFileStream           stream;
    stream.setWriteQueue(requests);
    unsigned completions = 0;
    for (unsigned attempt = 0; attempt < 2; ++attempt)
    {
        SC_TEST_EXPECT(stream.init(pool, loop, pipe.writePipe));
        SC_TEST_EXPECT(stream.write(AsyncBufferView("payload"), [&](AsyncBufferView::ID) { ++completions; }));
        if (attempt == 0)
            stream.destroy();
        else
            stream.end();
        SC_TEST_EXPECT(loop.run());
        SC_TEST_EXPECT(completions == attempt);
        SC_TEST_EXPECT(storage[0].getType() == AsyncBufferView::Type::Empty);
    }
    SC_TEST_EXPECT(loop.close());
}

void SC::AsyncRequestStreamsTest::adapterPreconditions()
{
    char            bytes[16] = {};
    AsyncBufferView storage[1];
    storage[0] = Span<char>(bytes);
    storage[0].setReusable(true);
    AsyncBuffersPool pool;
    pool.setBuffers(storage);

    AsyncEventLoop     loop;
    FileDescriptor     invalidDescriptor;
    ReadableFileStream readable;
    Result             missingReadDescriptor = readable.init(pool, loop, invalidDescriptor);
    SC_TEST_EXPECT(not missingReadDescriptor);
    SC_TEST_EXPECT(missingReadDescriptor.category() == AsyncStreamsResultCategory);
    SC_TEST_EXPECT(missingReadDescriptor.errorValue() ==
                   static_cast<uint32_t>(AsyncStreamsError::AsyncDescriptorMissing));

    WritableFileStream writable;
    Result             missingWriteDescriptor = writable.init(pool, loop, invalidDescriptor);
    SC_TEST_EXPECT(not missingWriteDescriptor);
    SC_TEST_EXPECT(missingWriteDescriptor.category() == AsyncStreamsResultCategory);
    SC_TEST_EXPECT(missingWriteDescriptor.errorValue() ==
                   static_cast<uint32_t>(AsyncStreamsError::AsyncDescriptorMissing));

    struct ReadableWithoutLoop : ReadableFileStream
    {
        Result initForTest(AsyncBuffersPool& buffersPool) { return AsyncReadableStream::init(buffersPool); }
    } noLoopReadable;
    AsyncReadableStream::Request readRequests[2];
    noLoopReadable.setReadQueue(readRequests);
    SC_TEST_EXPECT(noLoopReadable.initForTest(pool));
    Result readError(true);
    SC_TEST_EXPECT(noLoopReadable.eventError.addListener([&readError](Result error) { readError = error; }));
    SC_TEST_EXPECT(noLoopReadable.start());
    SC_TEST_EXPECT(readError.category() == AsyncStreamsResultCategory);
    SC_TEST_EXPECT(readError.errorValue() == static_cast<uint32_t>(AsyncStreamsError::AsyncEventLoopMissing));
    AsyncBufferView::ID recoveredID;
    Span<char>          recoveredData;
    SC_TEST_EXPECT(pool.requestNewBuffer(1, recoveredID, recoveredData));
    pool.unrefBuffer(recoveredID);

    struct WritableWithoutLoop : WritableFileStream
    {
        Result initForTest(AsyncBuffersPool& buffersPool) { return AsyncWritableStream::init(buffersPool); }
    } noLoopWritable;
    AsyncWritableStream::Request writeRequests[2];
    noLoopWritable.setWriteQueue(writeRequests);
    SC_TEST_EXPECT(noLoopWritable.initForTest(pool));
    Result writeError(true);
    SC_TEST_EXPECT(noLoopWritable.eventError.addListener([&writeError](Result error) { writeError = error; }));
    SC_TEST_EXPECT(pool.requestNewBuffer(1, recoveredID, recoveredData));
    SC_TEST_EXPECT(noLoopWritable.write(recoveredID));
    SC_TEST_EXPECT(writeError.category() == AsyncStreamsResultCategory);
    SC_TEST_EXPECT(writeError.errorValue() == static_cast<uint32_t>(AsyncStreamsError::AsyncEventLoopMissing));
    pool.unrefBuffer(recoveredID);
    SC_TEST_EXPECT(pool.requestNewBuffer(1, recoveredID, recoveredData));
    pool.unrefBuffer(recoveredID);
}

void SC::AsyncRequestStreamsTest::zlibAdapterPreconditions()
{
    char            bytes[16] = {};
    AsyncBufferView storage[1];
    storage[0] = Span<char>(bytes);
    storage[0].setReusable(true);
    AsyncBuffersPool pool;
    pool.setBuffers(storage);

    SyncZLibTransformStream      sync;
    AsyncReadableStream::Request syncReadRequests[2];
    AsyncWritableStream::Request syncWriteRequests[2];
    SC_TEST_EXPECT(sync.init(pool, syncReadRequests, syncWriteRequests));
    sync.AsyncWritableStream::setAutoDestroy(false);
    Result syncError(true);
    SC_TEST_EXPECT(sync.AsyncWritableStream::eventError.addListener([&syncError](Result error) { syncError = error; }));
    sync.AsyncWritableStream::end();
    SC_TEST_EXPECT(syncError.category() == AsyncStreamsResultCategory);
    SC_TEST_EXPECT(syncError.errorValue() == static_cast<uint32_t>(AsyncStreamsError::CompressionNotInitialized));

    AsyncZLibTransformStream     async;
    AsyncReadableStream::Request asyncReadRequests[2];
    AsyncWritableStream::Request asyncWriteRequests[2];
    SC_TEST_EXPECT(async.init(pool, asyncReadRequests, asyncWriteRequests));
    async.AsyncWritableStream::setAutoDestroy(false);
    Result asyncError(true);
    SC_TEST_EXPECT(
        async.AsyncWritableStream::eventError.addListener([&asyncError](Result error) { asyncError = error; }));
    async.AsyncWritableStream::end();
    SC_TEST_EXPECT(asyncError.category() == AsyncStreamsResultCategory);
    SC_TEST_EXPECT(asyncError.errorValue() == static_cast<uint32_t>(AsyncStreamsError::AsyncEventLoopMissing));

    AsyncBufferView::ID recoveredID;
    Span<char>          recoveredData;
    SC_TEST_EXPECT(pool.requestNewBuffer(1, recoveredID, recoveredData));
    pool.unrefBuffer(recoveredID);
}

void SC::AsyncRequestStreamsTest::createAsyncConnectedSockets(AsyncEventLoop& eventLoop, SocketDescriptor& writeSide,
                                                              SocketDescriptor& readSide)
{
    SocketDescriptor serverSocket;
    uint16_t         tcpPort        = report.mapPort(5050);
    StringView       connectAddress = "::1";
    SocketIPAddress  nativeAddress;
    SC_TEST_EXPECT(nativeAddress.fromAddressPort(connectAddress, tcpPort));
    SC_TEST_EXPECT(serverSocket.create(nativeAddress.getAddressFamily()));

    {
        SocketServer server(serverSocket);
        SC_TEST_EXPECT(server.bind(nativeAddress));
        SC_TEST_EXPECT(server.listen(0));
    }

    SC_TEST_EXPECT(writeSide.create(nativeAddress.getAddressFamily()));
    SC_TEST_EXPECT(SocketClient(writeSide).connect(connectAddress, tcpPort));
    SC_TEST_EXPECT(SocketServer(serverSocket).accept(nativeAddress.getAddressFamily(), readSide));
    SC_TEST_EXPECT(writeSide.setBlocking(false));
    SC_TEST_EXPECT(readSide.setBlocking(false));

    SC_TEST_EXPECT(eventLoop.associateExternallyCreatedSocket(writeSide));
    SC_TEST_EXPECT(eventLoop.associateExternallyCreatedSocket(readSide));
}
void SC::AsyncRequestStreamsTest::createAsyncConnectedPipes(AsyncEventLoop& eventLoop, FileDescriptor& writeSide,
                                                            FileDescriptor& readSide, bool blocking)
{
    PipeDescriptor pipe;
    PipeOptions    pipeOptions;
    pipeOptions.blocking = blocking;
    SC_TEST_EXPECT(pipe.createPipe(pipeOptions));
    if (not pipeOptions.blocking)
    {
        SC_TEST_EXPECT(eventLoop.associateExternallyCreatedFileDescriptor(pipe.writePipe));
        SC_TEST_EXPECT(eventLoop.associateExternallyCreatedFileDescriptor(pipe.readPipe));
    }
    writeSide = move(pipe.writePipe);
    readSide  = move(pipe.readPipe);
}

void SC::AsyncRequestStreamsTest::createAsyncConnectedNamedPipes(AsyncEventLoop& eventLoop, FileDescriptor& writeSide,
                                                                 FileDescriptor& readSide, bool blocking)
{
    SmallString<128> logicalName;
    SC_TEST_EXPECT(StringBuilder::format(logicalName, "sc-stream-test-{}-{}", report.mapPort(5410), blocking ? 1 : 0));
    StringPath pipePath;
    SC_TEST_EXPECT(NamedPipeName::build(logicalName.view(), pipePath));

    NamedPipeServer        server;
    NamedPipeServerOptions serverOptions;
    serverOptions.connectionOptions.blocking       = blocking;
    serverOptions.posix.removeEndpointBeforeCreate = true;
    SC_TEST_EXPECT(server.create(pipePath.view(), serverOptions));

    PipeDescriptor acceptedConnection;
    EventObject    acceptedEvent;
    Result         acceptResult = Result(false);

    struct AcceptContext
    {
        NamedPipeServer* server;
        PipeDescriptor*  connection;
        Result*          result;
        EventObject*     event;
    } acceptContext = {&server, &acceptedConnection, &acceptResult, &acceptedEvent};

    Thread acceptThread;
    SC_TEST_EXPECT(acceptThread.start(
        [&acceptContext](Thread&)
        {
            *acceptContext.result = acceptContext.server->accept(*acceptContext.connection);
            acceptContext.event->signal();
        }));

    PipeDescriptor         clientConnection;
    NamedPipeClientOptions clientOptions;
    clientOptions.connectionOptions.blocking = blocking;
    SC_TEST_EXPECT(NamedPipeClient::connect(pipePath.view(), clientConnection, clientOptions));

    acceptedEvent.wait();
    SC_TEST_EXPECT(acceptThread.join());
    SC_TEST_EXPECT(acceptResult);
    SC_TEST_EXPECT(server.close());

    SC_TEST_EXPECT(clientConnection.readPipe.close());
    SC_TEST_EXPECT(acceptedConnection.writePipe.close());

    if (not blocking)
    {
        SC_TEST_EXPECT(eventLoop.associateExternallyCreatedFileDescriptor(clientConnection.writePipe));
        SC_TEST_EXPECT(eventLoop.associateExternallyCreatedFileDescriptor(acceptedConnection.readPipe));
    }

    writeSide = move(clientConnection.writePipe);
    readSide  = move(acceptedConnection.readPipe);
}

void SC::AsyncRequestStreamsTest::fileToFile()
{
    // This test:
    // 1. Creates a "readable.txt" file with some data
    // 2. Opens "readable.txt" as a readable stream
    // 3. Opens "writable.txt" as a writable stream
    // 4. Pipes the readable stream into the writable stream
    // 5. Checks that the content of the writable stream is correct

    FileSystem fs;
    SC_TEST_EXPECT(fs.init(report.applicationRootDirectory.view()));
    SC_TEST_EXPECT(fs.removeFileIfExists("readable.txt"));
    SC_TEST_EXPECT(fs.removeFileIfExists("writable.txt"));
    String readablePath;
    (void)Path::join(readablePath, {report.applicationRootDirectory.view(), "readable.txt"});

    // Generate test data
    Vector<uint64_t> referenceData;
    (void)referenceData.resizeWithoutInitializing(1024 / sizeof(uint64_t));

    for (uint64_t idx = 0; idx < 1024 / sizeof(uint64_t); ++idx)
    {
        referenceData[size_t(idx)] = idx;
    }
    const auto spanOfChars = referenceData.toSpanConst().reinterpret_as_span_of<const char>();
    SC_TEST_EXPECT(fs.write(readablePath.view(), spanOfChars));

    // Setup Async Event Loop
    AsyncEventLoop eventLoop;
    SC_TEST_EXPECT(eventLoop.create());

    //! [AsyncStreamsBufferPoolSnippet]
    constexpr size_t numberOfBuffers = 2;
    constexpr size_t bufferBytesSize = 16;
    AsyncBufferView  buffers[numberOfBuffers];
    Buffer           buffer;
    SC_TEST_EXPECT(buffer.resizeWithoutInitializing(bufferBytesSize * numberOfBuffers));
    for (size_t idx = 0; idx < numberOfBuffers; ++idx)
    {
        Span<char> writableData;
        SC_TEST_EXPECT(buffer.toSpan().sliceStartLength(idx * bufferBytesSize, bufferBytesSize, writableData));
        buffers[idx] = writableData;
        buffers[idx].setReusable(true);
    }
    AsyncBuffersPool pool;
    pool.setBuffers(buffers);
    //! [AsyncStreamsBufferPoolSnippet]

    ReadableFileStream           readable;
    AsyncReadableStream::Request readableRequests[numberOfBuffers + 1]; // A queue with N + 1 slots can hold N requests
    WritableFileStream           writable;
    AsyncWritableStream::Request writableRequests[numberOfBuffers + 1]; // A queue with N + 1 slots can hold N requests

    FileOpen openModeRead;
    openModeRead.mode     = FileOpen::Read;
    openModeRead.blocking = false; // Windows needs non-blocking flags set

    FileDescriptor readDescriptor;
    SC_TEST_EXPECT(readDescriptor.open(readablePath.view(), openModeRead));
    SC_TEST_EXPECT(eventLoop.associateExternallyCreatedFileDescriptor(readDescriptor));

    FileDescriptor writeDescriptor;
    String         writeablePath;
    (void)Path::join(writeablePath, {report.applicationRootDirectory.view(), "writeable.txt"});
    FileOpen openModeWrite;
    openModeWrite.mode     = FileOpen::Write;
    openModeWrite.blocking = false; // Windows needs non-blocking flags set
    SC_TEST_EXPECT(writeDescriptor.open(writeablePath.view(), openModeWrite));
    SC_TEST_EXPECT(eventLoop.associateExternallyCreatedFileDescriptor(writeDescriptor));

    //! [AsyncStreamsFilePipelineSnippet]
    readable.setReadQueue(readableRequests);
    writable.setWriteQueue(writableRequests);
    SC_TEST_EXPECT(readable.init(pool, eventLoop, readDescriptor));
    SC_TEST_EXPECT(writable.init(pool, eventLoop, writeDescriptor));

    // Create Pipeline

    AsyncPipeline pipeline;
    pipeline.source   = &readable;
    pipeline.sinks[0] = &writable;
    SC_TEST_EXPECT(pipeline.pipe());
    SC_TEST_EXPECT(pipeline.start());
    //! [AsyncStreamsFilePipelineSnippet]

    // Safety timout against hangs
    AsyncLoopTimeout timeout;
    timeout.callback = [this](AsyncLoopTimeout::Result&)
    { SC_TEST_EXPECT("Test never finished. Event Loop is stuck. Timeout expired." && false); };
    SC_TEST_EXPECT(timeout.start(eventLoop, TimeMs{2000}));
    eventLoop.excludeFromActiveCount(timeout);

    SC_TEST_EXPECT(eventLoop.run());

    SC_TEST_EXPECT(writeDescriptor.close());
    SC_TEST_EXPECT(readDescriptor.close());

    // Final Check
    Buffer writableData;
    SC_TEST_EXPECT(fs.read(writeablePath.view(), writableData));

    Span<const uint64_t> writtenData = writableData.toSpanConst().reinterpret_as_span_of<const uint64_t>();

    SC_TEST_EXPECT(writtenData.sizeInBytes() == referenceData.toSpanConst().sizeInBytes());

    bool valuesOk = true;
    for (size_t idx = 0; idx < writtenData.sizeInElements(); ++idx)
    {
        valuesOk = valuesOk && (writtenData[idx] == referenceData.toSpanConst()[idx]);
    }
    SC_TEST_EXPECT(valuesOk);
    SC_TEST_EXPECT(fs.removeFiles({"readable.txt", "writeable.txt"}));
}

template <typename READABLE_TYPE, typename WRITABLE_TYPE, typename ZLIB_STREAM_TYPE, typename DESCRIPTOR_TYPE>
void SC::AsyncRequestStreamsTest::fileCompressRemote(AsyncEventLoop& eventLoop, DESCRIPTOR_TYPE& writeSide,
                                                     DESCRIPTOR_TYPE& readSide, bool useStreamThreadPool)
{
    // This test:
    // 1. Accepts a connected pair of sockets or the two sides of a pipe (flowing data from writeSide to readSide)
    // 2. Creates a "source.txt" file on disk filling it with some test data pattern
    // 3. Creates a readable file stream for "source.txt" and a writable file stream for "destination.txt"
    // 4. Pipes the readable file into the writeSide, through a compression transform stream
    // 5. Pipes the readSide (receiving from writeSide) to a decompression transform stream piped to a writable file
    // 6. Once the entire file is read, the first pipeline is forcefully ended by closing the two sides
    // 7. This action triggers also ending the second pipeline (as we listen to the disconnected event)
    // 8. Once both pipelines are finished, the event loop has no more active handles ::run() will return
    // 9. Finally the test checks that the written file matches the original one.

    // First pipeline is: FileStream --> Compression --> WRITABLE_TYPE
    // Second pipeline is: READABLE_TYPE --> Decompression --> WriteFileStream
    // Anything written to WRITABLE_TYPE will be available reading from READABLE_TYPE

    // Generate test data and write it to source.txt
    Vector<uint64_t> source;
    constexpr auto   numElements = 1 * 1024 / sizeof(uint64_t);
    SC_TEST_EXPECT(source.resizeWithoutInitializing(numElements));

    for (size_t idx = 0; idx < numElements; ++idx)
    {
        source[idx] = idx;
    }
    FileSystem fs;
    SC_TEST_EXPECT(fs.init(report.applicationRootDirectory.view()));
    SC_TEST_EXPECT(fs.removeFileIfExists("source.txt"));
    SC_TEST_EXPECT(fs.removeFileIfExists("destination.txt"));
    SC_TEST_EXPECT(fs.write("source.txt", source.toSpanConst().reinterpret_as_span_of<const char>()));

    // Allocate transient buffers
    AsyncBuffersPool buffersPool1;
    constexpr size_t numberOfBuffers1 = 3; // Need at least 3
    constexpr size_t buffers1Size     = 512;
    AsyncBufferView  buffers1[numberOfBuffers1];
    buffersPool1.setBuffers(buffers1);
    Buffer buffer1;
    SC_TEST_EXPECT(buffer1.resizeWithoutInitializing(buffers1Size * numberOfBuffers1));
    for (size_t idx = 0; idx < numberOfBuffers1; ++idx)
    {
        Span<char> writableData;
        SC_TEST_EXPECT(buffer1.toSpan().sliceStartLength(idx * buffers1Size, buffers1Size, writableData));
        buffers1[idx] = writableData;
        buffers1[idx].setReusable(true);
    }

    ThreadPool fileThreadPool;
    if (eventLoop.needsThreadPoolForFileOperations())
    {
        SC_TEST_EXPECT(fileThreadPool.create(2));
    }

    ThreadPool compressionThreadPool;
    SC_TEST_EXPECT(compressionThreadPool.create(2));

    // Create Readable File Stream
    ReadableFileStream readFileStream;
    FileDescriptor     readFd;
    String             fileName;
    SC_TEST_EXPECT(Path::join(fileName, {report.applicationRootDirectory.view(), "source.txt"}));
    FileOpen openModeRead;
    openModeRead.mode     = FileOpen::Read;
    openModeRead.blocking = true;
    SC_TEST_EXPECT(readFd.open(fileName.view(), openModeRead));
    AsyncTaskSequence readFileTask;
    readFileStream.request.setDebugName("File Source");
    SC_TEST_EXPECT(readFileStream.request.executeOn(readFileTask, fileThreadPool));
    AsyncReadableStream::Request readFileRequests[numberOfBuffers1 + 1];
    readFileStream.setReadQueue(readFileRequests);
    SC_TEST_EXPECT(readFileStream.init(buffersPool1, eventLoop, readFd));

    // Create Writable File Stream
    WritableFileStream writeFileStream;
    FileDescriptor     writeFd;
    SC_TEST_EXPECT(Path::join(fileName, {report.applicationRootDirectory.view(), "destination.txt"}));
    FileOpen openModeWrite;
    openModeWrite.mode     = FileOpen::Write;
    openModeWrite.blocking = true;
    SC_TEST_EXPECT(writeFd.open(fileName.view(), openModeWrite));
    AsyncTaskSequence writeFileTask;
    writeFileStream.request.setDebugName("File Sink");
    SC_TEST_EXPECT(writeFileStream.request.executeOn(writeFileTask, fileThreadPool));

    // Allocate transient buffers
    AsyncBuffersPool buffersPool2;
    constexpr size_t numberOfBuffers2 = 3; // Need at least 3
    constexpr size_t buffers2Size     = 512;
    AsyncBufferView  buffers2[numberOfBuffers2 + 1];
    buffersPool2.setBuffers(buffers2);
    Buffer buffer2;
    SC_TEST_EXPECT(buffer2.resizeWithoutInitializing(buffers2Size * numberOfBuffers2));
    for (size_t idx = 0; idx < numberOfBuffers2; ++idx)
    {
        Span<char> writableData;
        SC_TEST_EXPECT(buffer2.toSpan().sliceStartLength(idx * buffers2Size, buffers2Size, writableData));
        buffers2[idx] = writableData;
        buffers2[idx].setReusable(true);
    }
    ThreadPool streamPool;
    if (useStreamThreadPool)
    {
        SC_TEST_EXPECT(streamPool.create(2));
    }

    // Create Writable Socket Stream
    WRITABLE_TYPE                writeSideStream;
    AsyncWritableStream::Request writeSideRequests[numberOfBuffers1 + 1];
    writeSideStream.setWriteQueue(writeSideRequests);
    SC_TEST_EXPECT(writeSideStream.init(buffersPool1, eventLoop, writeSide));
    // Autoclose socket after write stream receives an ::end()
    writeSideStream.request.setDebugName("Writable Side");
    AsyncTaskSequence writeStreamTask;
    if (useStreamThreadPool)
    {
        SC_TEST_EXPECT(writeSideStream.request.executeOn(writeStreamTask, streamPool));
    }
    writeSideStream.setAutoCloseDescriptor(true);
    writeSide.detach(); // Taken care by setAutoCloseDescriptor(true)

    // Create Readable Socket Stream
    READABLE_TYPE                readSideStream;
    AsyncReadableStream::Request readSideRequests[numberOfBuffers2 + 1];
    readSideStream.setReadQueue(readSideRequests);
    SC_TEST_EXPECT(readSideStream.init(buffersPool2, eventLoop, readSide));
    // Autoclose socket when socket stream receives an end event signaling socket disconnected
    readSideStream.request.setDebugName("Readable Side");
    AsyncTaskSequence readStreamTask;
    if (useStreamThreadPool)
    {
        SC_TEST_EXPECT(readSideStream.request.executeOn(readStreamTask, streamPool));
    }
    readSideStream.setAutoCloseDescriptor(true);
    readSide.detach(); // Taken care by setAutoCloseDescriptor(true)
    (void)readSideStream.eventError.addListener([this](Result res) { SC_TEST_EXPECT(res); });

    AsyncWritableStream::Request writeFileRequests[numberOfBuffers2 + 1];
    writeFileStream.setWriteQueue(writeFileRequests);
    SC_TEST_EXPECT(writeFileStream.init(buffersPool2, eventLoop, writeFd));

    // Create first transform stream (compression)
    ZLIB_STREAM_TYPE             compressStream;
    AsyncWritableStream::Request compressWriteRequests[numberOfBuffers1 + 1];
    AsyncReadableStream::Request compressReadRequests[numberOfBuffers1 + 1];
    SC_TEST_EXPECT(compressStream.init(buffersPool1, compressReadRequests, compressWriteRequests));
    SC_TEST_EXPECT(compressStream.stream.init(ZLibStream::CompressZLib));
    setThreadPoolFor(compressStream, eventLoop, compressionThreadPool, "CompressStream");

    // Create first Async Pipeline (file to socket)
    AsyncPipeline pipeline0;
    pipeline0.source        = &readFileStream;
    pipeline0.transforms[0] = &compressStream;
    pipeline0.sinks[0]      = &writeSideStream;
    (void)pipeline0.eventError.addListener([this](Result res) { SC_TEST_EXPECT(res); });
    SC_TEST_EXPECT(pipeline0.pipe());

    // Create second transform stream (decompression)
    ZLIB_STREAM_TYPE             decompressStream;
    AsyncWritableStream::Request decompressWriteRequests[numberOfBuffers2 + 1];
    AsyncReadableStream::Request decompressReadRequests[numberOfBuffers2 + 1];
    SC_TEST_EXPECT(decompressStream.init(buffersPool2, decompressReadRequests, decompressWriteRequests));
    SC_TEST_EXPECT(decompressStream.stream.init(ZLibStream::DecompressZLib));
    setThreadPoolFor(decompressStream, eventLoop, compressionThreadPool, "DecompressStream");

    // Create second Async Pipeline (socket to file)
    AsyncPipeline pipeline1;
    pipeline1.source        = &readSideStream;
    pipeline1.transforms[0] = &decompressStream;
    pipeline1.sinks[0]      = &writeFileStream;
    (void)pipeline1.eventError.addListener([this](Result res) { SC_TEST_EXPECT(res); });
    SC_TEST_EXPECT(pipeline1.pipe());

    // Start both pipelines
    SC_TEST_EXPECT(pipeline0.start());
    SC_TEST_EXPECT(pipeline1.start());

    // Safety timout against hangs
    AsyncLoopTimeout timeout;
    timeout.callback = [this](AsyncLoopTimeout::Result&)
    { SC_TEST_EXPECT("Test never finished. Event Loop is stuck. Timeout expired." && false); };
    SC_TEST_EXPECT(timeout.start(eventLoop, TimeMs{2000}));
    eventLoop.excludeFromActiveCount(timeout);

    // Run Event Loop
    SC_TEST_EXPECT(eventLoop.run());

    // Cleanup
    SC_TEST_EXPECT(readFd.close());
    SC_TEST_EXPECT(writeFd.close());
    SC_TEST_EXPECT(not writeSide.isValid());
    SC_TEST_EXPECT(not readSide.isValid());

    // Check written file content against source file
    Buffer destination;
    SC_TEST_EXPECT(destination.reserve(source.size() * sizeof(uint64_t)));
    SC_TEST_EXPECT(fs.read("destination.txt", destination));
    SC_TEST_EXPECT(destination.size() == source.size() * sizeof(uint64_t));

    SC_TEST_EXPECT(::memcmp(destination.data(), source.data(), destination.size()) == 0);

    SC_TEST_EXPECT(fs.removeFiles({"source.txt", "destination.txt"}));
}

namespace SC
{
void runAsyncRequestStreamTest(SC::TestReport& report) { AsyncRequestStreamsTest test(report); }
} // namespace SC
