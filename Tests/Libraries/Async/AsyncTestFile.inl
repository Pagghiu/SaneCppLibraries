// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#include "AsyncTest.h"
#include "Libraries/Common/Deferred.h"
#include "Libraries/File/File.h"
#include "Libraries/FileSystem/FileSystem.h"
#include "Libraries/Memory/String.h"
#include "Libraries/Strings/Path.h"

#if SC_PLATFORM_NETBSD || SC_PLATFORM_FREEBSD
#include <stdlib.h>
#include <sys/event.h>
#include <time.h>
#include <unistd.h>
#endif

void SC::AsyncTest::fileReadWrite(bool useThreadPool)
{
    // 1. Create ThreadPool and tasks
    ThreadPool threadPool;
    if (useThreadPool)
    {
        SC_TEST_EXPECT(threadPool.create(4));
    }

    // 2. Create EventLoop
    AsyncEventLoop eventLoop;
    SC_TEST_EXPECT(eventLoop.create(options));

    // 3. Create some files on disk
    SmallStringNative<255> filePath = StringEncoding::Native;
    SmallStringNative<255> dirPath  = StringEncoding::Native;
    const StringView       name     = "AsyncTest";
    const StringView       fileName = "test.txt";
    SC_TEST_EXPECT(Path::join(dirPath, {report.applicationRootDirectory.view(), name}));
    SC_TEST_EXPECT(Path::join(filePath, {dirPath.view(), fileName}));

    FileSystem fs;
    SC_TEST_EXPECT(fs.init(report.applicationRootDirectory.view()));
    SC_TEST_EXPECT(fs.makeDirectoryIfNotExists(name));

    // 4. Open the destination file and associate it with the event loop
    FileDescriptor fd;
    FileOpen       openModeWrite;
    openModeWrite.mode     = FileOpen::Write;
    openModeWrite.blocking = useThreadPool;
    SC_TEST_EXPECT(fd.open(filePath.view(), openModeWrite));
    if (not useThreadPool)
    {
        SC_TEST_EXPECT(eventLoop.associateExternallyCreatedFileDescriptor(fd));
    }

    FileDescriptor::Handle handle = FileDescriptor::Invalid;
    SC_TEST_EXPECT(fd.get(handle, asyncTestFailure(AsyncTestFailure::DescriptorUnavailable)));

    // 5. Create and start the write operation
    AsyncFileWrite    asyncWriteFile;
    AsyncTaskSequence asyncWriteTask;

    asyncWriteFile.setDebugName("FileWrite");
    asyncWriteFile.callback = [&](AsyncFileWrite::Result& res)
    {
        size_t writtenBytes = 0;
        SC_TEST_EXPECT(res.get(writtenBytes));
        SC_TEST_EXPECT(writtenBytes == 4);
    };
    asyncWriteFile.handle = handle;
    asyncWriteFile.buffer = StringView("test").toCharSpan();
    if (useThreadPool)
    {
        SC_TEST_EXPECT(asyncWriteFile.executeOn(asyncWriteTask, threadPool));
    }
    SC_TEST_EXPECT(asyncWriteFile.start(eventLoop));

    // 6. Run the write operation and close the file
    SC_TEST_EXPECT(eventLoop.runOnce());
    SC_TEST_EXPECT(fd.close());

    // 7. Open the file for read now
    FileOpen openModeRead;
    openModeRead.mode     = FileOpen::Read;
    openModeRead.blocking = useThreadPool;
    SC_TEST_EXPECT(fd.open(filePath.view(), openModeRead));
    if (not useThreadPool)
    {
        SC_TEST_EXPECT(eventLoop.associateExternallyCreatedFileDescriptor(fd));
    }
    SC_TEST_EXPECT(fd.get(handle, asyncTestFailure(AsyncTestFailure::DescriptorUnavailable)));

    // 8. Create and run the read task, reading a single byte at every reactivation
    struct Params
    {
        int  readCount     = 0;
        char readBuffer[4] = {0};
    };
    Params            params;
    AsyncFileRead     asyncReadFile;
    AsyncTaskSequence asyncReadTask;
    asyncReadFile.setDebugName("FileRead");
    asyncReadFile.callback = [this, &params](AsyncFileRead::Result& res)
    {
        Span<char> readData;
        SC_TEST_EXPECT(res.get(readData));
        if (params.readCount < 4)
        {
            SC_TEST_EXPECT(readData.sizeInBytes() == 1);
            params.readBuffer[params.readCount++] = readData.data()[0];
            res.getAsync().setOffset(res.getAsync().getOffset() + readData.sizeInBytes());
            res.reactivateRequest(true);
        }
        else
        {
            SC_TEST_EXPECT(res.completionData.endOfFile);
            SC_TEST_EXPECT(readData.empty()); // EOF
        }
    };
    char buffer[1]       = {0};
    asyncReadFile.handle = handle;
    asyncReadFile.buffer = {buffer, sizeof(buffer)};
    if (useThreadPool)
    {
        SC_TEST_EXPECT(asyncReadFile.executeOn(asyncReadTask, threadPool));
    }
    SC_TEST_EXPECT(asyncReadFile.start(eventLoop));

    // 9. Run the read operation and close the file
    SC_TEST_EXPECT(eventLoop.run());
    SC_TEST_EXPECT(fd.close());

    // 10. Check Results
    StringView sv({params.readBuffer, sizeof(params.readBuffer)}, false, StringEncoding::Ascii);
    SC_TEST_EXPECT(sv.compare("test") == StringView::Comparison::Equals);

    // 11. Remove test files
    SC_TEST_EXPECT(fs.changeDirectory(dirPath.view()));
    SC_TEST_EXPECT(fs.removeFile(fileName));
    SC_TEST_EXPECT(fs.changeDirectory(report.applicationRootDirectory.view()));
    SC_TEST_EXPECT(fs.removeEmptyDirectory(name));
}

void SC::AsyncTest::fileEndOfFile(bool useThreadPool)
{
    // This tests a weird edge case where doing a single file read of the entire size of file
    // will not produce end of file flag

    // 1. Create ThreadPool and tasks
    ThreadPool threadPool;
    if (useThreadPool)
    {
        SC_TEST_EXPECT(threadPool.create(4));
    }

    // 2. Create EventLoop
    AsyncEventLoop eventLoop;
    SC_TEST_EXPECT(eventLoop.create(options));

    // 3. Create some files on disk
    SmallStringNative<255> filePath = StringEncoding::Native;
    SmallStringNative<255> dirPath  = StringEncoding::Native;
    const StringView       name     = "AsyncTest";
    const StringView       fileName = "test.txt";
    SC_TEST_EXPECT(Path::join(dirPath, {report.applicationRootDirectory.view(), name}));
    SC_TEST_EXPECT(Path::join(filePath, {dirPath.view(), fileName}));

    FileSystem fs;
    SC_TEST_EXPECT(fs.init(report.applicationRootDirectory.view()));
    SC_TEST_EXPECT(fs.makeDirectoryIfNotExists(name));
    SC_TEST_EXPECT(fs.changeDirectory(dirPath.view()));
    {
        char data[1024] = {0};
        SC_TEST_EXPECT(fs.write(fileName, {data, sizeof(data)}));
    }

    FileDescriptor::Handle handle = FileDescriptor::Invalid;
    FileDescriptor         fd;
    FileOpen               openModeRead;
    openModeRead.mode     = FileOpen::Read;
    openModeRead.blocking = useThreadPool;
    SC_TEST_EXPECT(fd.open(filePath.view(), openModeRead));
    if (not useThreadPool)
    {
        SC_TEST_EXPECT(eventLoop.associateExternallyCreatedFileDescriptor(fd));
    }
    SC_TEST_EXPECT(fd.get(handle, asyncTestFailure(AsyncTestFailure::DescriptorUnavailable)));

    struct Context
    {
        int    readCount = 0;
        size_t readSize  = 0;
    } context;
    AsyncFileRead     asyncReadFile;
    AsyncTaskSequence asyncReadTask;
    asyncReadFile.setDebugName("FileRead");
    asyncReadFile.callback = [this, &context](AsyncFileRead::Result& res)
    {
        Span<char> readData;
        SC_TEST_EXPECT(res.get(readData));
        if (context.readCount == 0)
        {
            context.readSize += readData.sizeInBytes();
            res.reactivateRequest(true);
        }
        else if (context.readCount == 1)
        {
            context.readSize += readData.sizeInBytes();
        }
        else if (context.readCount == 2)
        {
            SC_TEST_EXPECT(res.completionData.endOfFile);
            SC_TEST_EXPECT(readData.empty()); // EOF
        }
        else
        {
            SC_TEST_EXPECT(context.readCount <= 3);
        }
        context.readCount++;
    };
    char buffer[512]     = {0};
    asyncReadFile.handle = handle;
    asyncReadFile.buffer = {buffer, sizeof(buffer)};
    if (useThreadPool)
    {
        SC_TEST_EXPECT(asyncReadFile.executeOn(asyncReadTask, threadPool));
    }
    SC_TEST_EXPECT(asyncReadFile.start(eventLoop));

    SC_TEST_EXPECT(eventLoop.run());
    SC_TEST_EXPECT(context.readCount == 2);
    if (useThreadPool)
    {
        SC_TEST_EXPECT(asyncReadFile.executeOn(asyncReadTask, threadPool));
    }
    SC_TEST_EXPECT(asyncReadFile.start(eventLoop));
    SC_TEST_EXPECT(eventLoop.run());
    SC_TEST_EXPECT(context.readCount == 3);
    SC_TEST_EXPECT(fd.close());

    SC_TEST_EXPECT(fs.removeFile(fileName));
    SC_TEST_EXPECT(fs.changeDirectory(report.applicationRootDirectory.view()));
    SC_TEST_EXPECT(fs.removeEmptyDirectory(name));
}

void SC::AsyncTest::fileWriteMultiple(bool useThreadPool)
{
    // 1. Create ThreadPool and tasks
    ThreadPool threadPool;
    if (useThreadPool)
    {
        SC_TEST_EXPECT(threadPool.create(4));
    }

    // 2. Create EventLoop
    AsyncEventLoop eventLoop;
    SC_TEST_EXPECT(eventLoop.create(options));

    // 2. Create Some file paths
    SmallStringNative<255> filePath = StringEncoding::Native;
    SmallStringNative<255> dirPath  = StringEncoding::Native;
    const StringView       name     = "AsyncTest";
    const StringView       fileName = "test.txt";
    SC_TEST_EXPECT(Path::join(dirPath, {report.applicationRootDirectory.view(), name}));
    SC_TEST_EXPECT(Path::join(filePath, {dirPath.view(), fileName}));

    FileSystem fs;
    SC_TEST_EXPECT(fs.init(report.applicationRootDirectory.view()));
    SC_TEST_EXPECT(fs.makeDirectoryIfNotExists(name));

    // 4. Open the destination file and associate it with the event loop
    FileOpen openModeWrite;
    openModeWrite.mode     = FileOpen::Write;
    openModeWrite.blocking = useThreadPool;

    FileDescriptor fd;
    SC_TEST_EXPECT(fd.open(filePath.view(), openModeWrite));
    if (not useThreadPool)
    {
        SC_TEST_EXPECT(eventLoop.associateExternallyCreatedFileDescriptor(fd));
    }

    FileDescriptor::Handle handle = FileDescriptor::Invalid;
    SC_TEST_EXPECT(fd.get(handle, asyncTestFailure(AsyncTestFailure::DescriptorUnavailable)));

    // 5. Write the file using two requests on the same sequence (that ensures ordering)
    AsyncFileWrite    fileWrite[2];
    AsyncTaskSequence fileWriteTask;
    if (useThreadPool)
    {
        SC_TEST_EXPECT(fileWrite[0].executeOn(fileWriteTask, threadPool)); // executed first
        SC_TEST_EXPECT(fileWrite[1].executeOn(fileWriteTask, threadPool)); // executed second
    }
    else
    {
        fileWrite[0].executeOn(fileWriteTask); // executed first
        fileWrite[1].executeOn(fileWriteTask); // executed second
    }

    int completionCount[2] = {};
    fileWrite[0].callback  = [&](AsyncFileWrite::Result& res)
    {
        size_t writtenBytes = 0;
        SC_TEST_EXPECT(res.get(writtenBytes));
        SC_TEST_EXPECT(writtenBytes == 8);
        completionCount[0]++;
    };
    fileWrite[1].callback = [&](AsyncFileWrite::Result& res)
    {
        size_t writtenBytes = 0;
        SC_TEST_EXPECT(res.get(writtenBytes));
        SC_TEST_EXPECT(writtenBytes == 8);
        completionCount[1]++;
    };
    fileWrite[0].handle = handle;
    fileWrite[1].handle = handle;

    // TODO: Find a way to reliably test partial gather writes
    Span<const char> buffers1[] = {{"PING", 4}, {}, {"PONG", 4}, {}};
    SC_TEST_EXPECT(fileWrite[0].start(eventLoop, Span<Span<const char>>(buffers1)));
    Span<const char> buffers2[] = {{"PENG", 4}, {}, {"PANG", 4}, {}};
    SC_TEST_EXPECT(fileWrite[1].start(eventLoop, Span<Span<const char>>(buffers2)));

    SC_TEST_EXPECT(eventLoop.run());

    SC_TEST_EXPECT(completionCount[0] == 1 and completionCount[1] == 1);
    FileDescriptor reader;
    SC_TEST_EXPECT(reader.open(filePath.view(), FileOpen::Read));
    char       appendedBytes[16] = {};
    Span<char> appendedContents;
    SC_TEST_EXPECT(reader.read(appendedBytes, appendedContents));
    SC_TEST_EXPECT(StringView(appendedContents, false, StringEncoding::Ascii) == "PINGPONGPENGPANG");
    SC_TEST_EXPECT(reader.close());

    // Reuse both requests at explicit offsets. Each vector segment must advance the range,
    // skip empty entries, and deliver exactly one terminal callback per request.
    fileWrite[0].setOffset(0);
    fileWrite[1].setOffset(8);
    SC_TEST_EXPECT(fileWrite[0].start(eventLoop, Span<Span<const char>>(buffers1)));
    SC_TEST_EXPECT(fileWrite[1].start(eventLoop, Span<Span<const char>>(buffers2)));
    SC_TEST_EXPECT(eventLoop.run());
    SC_TEST_EXPECT(eventLoop.runNoWait());
    SC_TEST_EXPECT(completionCount[0] == 2 and completionCount[1] == 2);

    SC_TEST_EXPECT(fd.close());

    // 6. Verify file contents
    String contents = StringEncoding::Ascii;
    SC_TEST_EXPECT(fs.read(filePath.view(), contents));
    StringView sv = contents.view();
    SC_TEST_EXPECT(sv == "PINGPONGPENGPANG");

    // 7. Cleanup
    SC_TEST_EXPECT(fs.changeDirectory(dirPath.view()));
    SC_TEST_EXPECT(fs.removeFile(fileName));
    SC_TEST_EXPECT(fs.changeDirectory(report.applicationRootDirectory.view()));
    SC_TEST_EXPECT(fs.removeEmptyDirectory(name));
}

void SC::AsyncTest::fileReadiness()
{
    PipeDescriptor pipe;
    SC_TEST_EXPECT(pipe.createPipe());

    AsyncEventLoop eventLoop;
    SC_TEST_EXPECT(eventLoop.create(options));

    FileDescriptor::Handle readHandle = FileDescriptor::Invalid;
    SC_TEST_EXPECT(pipe.readPipe.get(readHandle, asyncTestFailure(AsyncTestFailure::ReadPipeUnavailable)));

    int                pollCount = 0;
    AsyncFileReadiness poll;
    poll.setDebugName("FileReadiness");
    poll.callback = [this, &pollCount](AsyncFileReadiness::Result& res)
    {
        SC_TEST_EXPECT(res.isValid());
        pollCount++;
    };

#if SC_PLATFORM_WINDOWS
    SC_TEST_EXPECT(not poll.start(eventLoop, readHandle));
    SC_TEST_EXPECT(pollCount == 0);
#else
    SC_TEST_EXPECT(poll.start(eventLoop, readHandle));
    SC_TEST_EXPECT(eventLoop.runNoWait());
    SC_TEST_EXPECT(pollCount == 0);

    SC_TEST_EXPECT(pipe.writePipe.writeString("x"));
    SC_TEST_EXPECT(eventLoop.runOnce());
    SC_TEST_EXPECT(pollCount == 1);

    char       buffer[1] = {};
    Span<char> readData;
    SC_TEST_EXPECT(pipe.readPipe.read({buffer, sizeof(buffer)}, readData));
    SC_TEST_EXPECT(readData.sizeInBytes() == 1);
    SC_TEST_EXPECT(readData.data()[0] == 'x');
#endif

    SC_TEST_EXPECT(pipe.close());
    SC_TEST_EXPECT(eventLoop.close());
}

void SC::AsyncTest::fileReadinessCancel()
{
    PipeDescriptor pipe;
    SC_TEST_EXPECT(pipe.createPipe());

    AsyncEventLoop eventLoop;
    SC_TEST_EXPECT(eventLoop.create(options));

    FileDescriptor::Handle readHandle = FileDescriptor::Invalid;
    SC_TEST_EXPECT(pipe.readPipe.get(readHandle, asyncTestFailure(AsyncTestFailure::ReadPipeUnavailable)));

    int                pollCount       = 0;
    int                afterStopCalled = 0;
    AsyncFileReadiness poll;
    poll.setDebugName("FileReadinessCancel");
    poll.callback = [&pollCount](AsyncFileReadiness::Result&) { pollCount++; };

#if SC_PLATFORM_WINDOWS
    SC_TEST_EXPECT(not poll.start(eventLoop, readHandle));
    SC_TEST_EXPECT(pollCount == 0);
    SC_TEST_EXPECT(afterStopCalled == 0);
#else
    SC_TEST_EXPECT(poll.start(eventLoop, readHandle));
    SC_TEST_EXPECT(eventLoop.runNoWait());
    SC_TEST_EXPECT(pollCount == 0);

    Function<void(AsyncResult&)> afterStopped = [&](AsyncResult&) { afterStopCalled++; };
    SC_TEST_EXPECT(poll.stop(eventLoop, &afterStopped));
    SC_TEST_EXPECT(afterStopCalled == 0);
    SC_TEST_EXPECT(eventLoop.runOnce());
    SC_TEST_EXPECT(afterStopCalled == 1);
    SC_TEST_EXPECT(pollCount == 0);
#endif

    SC_TEST_EXPECT(pipe.close());
    SC_TEST_EXPECT(eventLoop.close());
}

#if SC_PLATFORM_NETBSD || SC_PLATFORM_FREEBSD
void SC::AsyncTest::bsdNestedKqueueReadiness()
{
    char      fixture[] = "/tmp/sc-bsd-async-nested.XXXXXXXX";
    const int file      = ::mkstemp(fixture);
    SC_TEST_EXPECT(file != -1);
    if (file == -1)
        return;
    const int queue = ::kqueue();
    SC_TEST_EXPECT(queue != -1);
    auto closeNative = MakeDeferred(
        [&]
        {
            if (queue != -1)
                (void)::close(queue);
            (void)::close(file);
            (void)::unlink(fixture);
        });
    if (queue == -1)
        return;
    struct kevent change;
    EV_SET(&change, file, EVFILT_VNODE, EV_ADD | EV_CLEAR, NOTE_WRITE, 0, nullptr);
    const bool registered = ::kevent(queue, &change, 1, nullptr, 0, nullptr) == 0;
    SC_TEST_EXPECT(registered);
    if (not registered)
        return;

    AsyncEventLoop eventLoop;
    const Result   loopReady = eventLoop.create(options);
    SC_TEST_EXPECT(loopReady);
    if (not loopReady)
        return;
    struct State
    {
        AsyncEventLoop* loop = nullptr;

        int queue     = -1;
        int file      = -1;
        int callbacks = 0;

        bool valid    = true;
        bool stopped  = false;
        bool timedOut = false;
    } state;
    state.loop  = &eventLoop;
    state.queue = queue;
    state.file  = file;
    AsyncFileReadiness readiness;
    readiness.callback = [&state](AsyncFileReadiness::Result& result)
    {
        struct kevent         event;
        const struct timespec noWait = {0, 0};
        const int             count  = ::kevent(state.queue, nullptr, 0, &event, 1, &noWait);

        state.valid = state.valid and static_cast<bool>(result.isValid()) and count == 1 and
                      event.ident == static_cast<uintptr_t>(state.file) and (event.fflags & NOTE_WRITE) != 0;
        ++state.callbacks;
        result.reactivateRequest(true);
        if (state.callbacks == 2)
            state.stopped = static_cast<bool>(result.getAsync().stop(*state.loop));
    };
    AsyncLoopTimeout timeout;
    timeout.callback = [&state](AsyncLoopTimeout::Result&) { state.timedOut = true; };
    auto closeLoop   = MakeDeferred([&] { (void)eventLoop.close(); });

    const bool ready = eventLoop.associateExternallyCreatedFileDescriptorHandle(queue) and
                       readiness.start(eventLoop, queue) and timeout.start(eventLoop, TimeMs{5000}) and
                       eventLoop.runNoWait();
    SC_TEST_EXPECT(ready);
    if (not ready)
        return;
    const bool firstWrite = ::write(file, "a", 1) == 1;
    SC_TEST_EXPECT(firstWrite);
    if (not firstWrite)
        return;
    while (state.callbacks < 1 and not state.timedOut)
    {
        const Result step = eventLoop.runOnce();
        SC_TEST_EXPECT(step);
        if (not step)
            return;
    }
    if (state.timedOut)
    {
        SC_TEST_EXPECT(not state.timedOut);
        return;
    }
    const bool secondWrite = ::write(file, "b", 1) == 1;
    SC_TEST_EXPECT(secondWrite);
    if (not secondWrite)
        return;
    while (state.callbacks < 2 and not state.timedOut)
    {
        const Result step = eventLoop.runOnce();
        SC_TEST_EXPECT(step);
        if (not step)
            return;
    }
    SC_TEST_EXPECT(not state.timedOut and state.callbacks == 2 and state.valid and state.stopped);
    if (state.timedOut)
        return;
    SC_TEST_EXPECT(timeout.stop(eventLoop));
    SC_TEST_EXPECT(eventLoop.runNoWait());
    SC_TEST_EXPECT(readiness.isFree() and timeout.isFree());
    SC_TEST_EXPECT(::write(file, "c", 1) == 1);
    SC_TEST_EXPECT(eventLoop.runNoWait());
    SC_TEST_EXPECT(state.callbacks == 2);
    const Result closed = eventLoop.close();
    SC_TEST_EXPECT(closed);
    if (closed)
        closeLoop.disarm();
}
#endif

void SC::AsyncTest::externalCompletionManual()
{
    AsyncEventLoop eventLoop;
    SC_TEST_EXPECT(eventLoop.create(options));

    struct ExternalCompletionManualState
    {
        AsyncTest*               test            = nullptr;
        AsyncExternalCompletion* completion      = nullptr;
        int                      completionCount = 0;
        size_t                   bytes           = 0;
    };

    AsyncExternalCompletion       completion;
    ExternalCompletionManualState state;
    state.test       = this;
    state.completion = &completion;
    completion.setDebugName("ExternalCompletionManual");
    completion.callback = [&state](AsyncExternalCompletion::Result& result)
    {
        state.test->recordExpectation(StringSpan("result.isValid()"), result.isValid());
        state.completionCount++;
        state.bytes = result.completionData.bytesTransferred;
        if (state.completionCount <= 2)
        {
            state.test->recordExpectation(StringSpan("result.getAsync().markSubmissionPending()"),
                                          result.getAsync().markSubmissionPending());
            result.reactivateRequest(true);
        }
    };

    SC_TEST_EXPECT(completion.start(eventLoop));
    SC_TEST_EXPECT(eventLoop.runNoWait());

    SC_TEST_EXPECT(completion.markSubmissionPending());
    SC_TEST_EXPECT(eventLoop.postExternalCompletion(completion, 17));
    SC_TEST_EXPECT(eventLoop.runOnce());
    SC_TEST_EXPECT(state.completionCount == 1);
    SC_TEST_EXPECT(state.bytes == 17);
    SC_TEST_EXPECT(eventLoop.runNoWait());

    SC_TEST_EXPECT(eventLoop.postExternalCompletion(completion, 23));
    SC_TEST_EXPECT(eventLoop.runOnce());
    SC_TEST_EXPECT(state.completionCount == 2);
    SC_TEST_EXPECT(state.bytes == 23);
    SC_TEST_EXPECT(eventLoop.runNoWait());

    SC_TEST_EXPECT(eventLoop.postExternalCompletion(completion, 42));
    int                          afterStopCalled = 0;
    Function<void(AsyncResult&)> afterStopped    = [&](AsyncResult&) { afterStopCalled++; };
    SC_TEST_EXPECT(completion.stop(eventLoop, &afterStopped));
    SC_TEST_EXPECT(eventLoop.runOnce());
    SC_TEST_EXPECT(afterStopCalled == 1);
    SC_TEST_EXPECT(state.completionCount == 2);

    SC_TEST_EXPECT(eventLoop.close());
}
