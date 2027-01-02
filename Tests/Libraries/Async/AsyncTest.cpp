// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#include "AsyncTest.h"

#include "AsyncTestFile.inl"
#include "AsyncTestFileSend.inl"
#include "AsyncTestFileSystemOperation.inl"
#include "AsyncTestFileWindows.inl"
#include "AsyncTestLoop.inl"
#include "AsyncTestLoopTimeout.inl"
#include "AsyncTestLoopWakeUp.inl"
#include "AsyncTestLoopWork.inl"
#include "AsyncTestProcess.inl"
#include "AsyncTestSerialPort.inl"
#include "AsyncTestSignal.inl"
#include "AsyncTestSocketTCP.inl"
#include "AsyncTestSocketUDP.inl"

#include "Libraries/Process/Process.h"
#include "Libraries/Socket/Socket.h"
#include "Libraries/Strings/Console.h"
#include "Libraries/Time/Time.h"
#include <signal.h>

SC::AsyncTest::AsyncTest(SC::TestReport& report) : TestCase(report, "AsyncTest")
{
    if (test_section("process input output child", TestCase::Execute::OnlyExplicit))
    {
        processInputOutputChild();
    }

#if SC_PLATFORM_LINUX
    if (test_section("file send epoll reactivation"))
        fileSendEpollReactivation();
#endif

    int numTestsToRun = 1;
    if (AsyncEventLoop::tryProbingIOUring())
    {
        // Run all tests on epoll backend first, and then re-run them on io_uring
        options.apiType = AsyncEventLoop::Options::ApiType::ForceUseEpoll;
        numTestsToRun   = 2;
    }
    if (test_section("loop io_uring probe"))
    {
#if SC_PLATFORM_LINUX
        if (AsyncEventLoop::tryProbingIOUring())
        {
            AsyncEventLoop          eventLoop;
            AsyncEventLoop::Options probeOptions;
            probeOptions.apiType = AsyncEventLoop::Options::ApiType::ForceUseIoUring;
            SC_TEST_EXPECT(eventLoop.create(probeOptions));
            SC_TEST_EXPECT(eventLoop.close());
        }
        else if (not report.quietMode)
        {
            report.console.printLine("AsyncTest - Skipping direct io_uring probe: io_uring unavailable");
        }
#endif
    }
    for (int i = 0; i < numTestsToRun; ++i)
    {
        if (test_section("loop free submitting on close"))
        {
            loopFreeSubmittingOnClose();
        }
        if (test_section("loop free active on close"))
        {
            loopFreeActiveOnClose();
        }
        if (test_section("loop interrupt collected completion"))
            loopInterruptCollectedCompletion();
        if (test_section("loop interrupt"))
        {
            loopInterrupt();
        }
        if (test_section("loop work"))
        {
            loopWork();
        }
        if (test_section("loop work error callback lifetime"))
            loopWorkErrorCallbackLifetime();
        if (test_section("loop timeout"))
        {
            loopTimeout();
        }
        if (test_section("loop timeout callback lifetime"))
        {
            loopTimeoutCallbackLifetime();
        }
        if (test_section("loop interrupt before blocking poll"))
            loopInterruptBeforeBlockingPoll();
        if (test_section("loop wakeUpFromExternalThread"))
        {
            loopWakeUpFromExternalThread();
        }
        if (test_section("loop wakeUp"))
        {
            loopWakeUp();
        }
        if (test_section("loop dispatchCompletions clears events"))
        {
            loopDispatchCompletionsClearsEvents();
        }
        if (test_section("loop wakeUp coalescing"))
        {
            loopWakeUpCoalescing();
        }
        if (test_section("loop wakeUp callback lifetime"))
        {
            loopWakeUpCallbackLifetime();
        }
        if (test_section("loop wakeUp eventObject"))
        {
            loopWakeUpEventObject();
        }
        if (test_section("process exit"))
        {
            processExit();
        }
        if (test_section("process exit stop before completion"))
        {
            processExitStopBeforeCompletion();
        }
        if (test_section("process exit tracked and untracked"))
        {
            processExitTrackedAndUntracked();
        }
        if (test_section("signal"))
        {
            signal();
        }
#if SC_XCTEST
#else
        if (test_section("process input output"))
        {
            processInputOutput(false);
        }
        if (test_section("process input output threadpool"))
        {
            processInputOutput(true);
        }
        if (test_section("named pipe input output"))
        {
            namedPipeInputOutput(false);
        }
        if (test_section("named pipe input output threadpool"))
        {
            namedPipeInputOutput(true);
        }
#endif
        if (test_section("socket TCP accept"))
        {
            socketTCPAccept();
        }
        if (test_section("socket TCP connect"))
        {
            socketTCPConnect();
        }
        if (test_section("socket TCP cancel collected error"))
        {
            socketTCPConnectCancelCollectedError();
        }
        if (test_section("socket TCP connect cancellation removes watcher"))
        {
            socketTCPConnectCancelWatcher();
        }
        if (test_section("socket TCP cancel pending completion"))
        {
            socketTCPCancelPendingCompletion();
        }
        if (test_section("socket Unix connect accept"))
        {
            socketUnixConnectAccept();
        }
        if (test_section("socket TCP send/receive"))
        {
            socketTCPSendReceive();
        }
        if (test_section("socket TCP send multiple"))
        {
            socketTCPSendMultiple();
        }
        if (test_section("error TCP send/receive"))
        {
            socketTCPSendReceiveError();
        }
        if (test_section("UDP datagram truncation and boundaries"))
        {
            socketUDPDatagramTruncation(false);
            socketUDPDatagramTruncation(true);
        }
        if (test_section("socket UDP send/receive"))
        {
            socketUDPSendReceive();
        }
        if (test_section("socket Unix datagram send/receive"))
        {
            socketUnixDatagramSendReceive();
        }
        if (test_section("file read/write"))
        {
            fileReadWrite(false); // do not use thread-pool
            fileReadWrite(true);  // use thread-pool
        }
        if (test_section("file endOfFile"))
        {
            fileEndOfFile(false); // do not use thread-pool
            fileEndOfFile(true);  // use thread-pool
        }
        if (test_section("file write multiple"))
        {
            fileWriteMultiple(false); // do not use thread-pool
            fileWriteMultiple(true);  // use thread-pool
        }
        if (test_section("file send"))
        {
            fileSend(false); // do not use thread-pool
            fileSend(true);  // use thread-pool
        }
        if (test_section("file send larger than one buffer"))
        {
            fileSend(false, false, false, true);
            fileSend(true, false, false, true);
        }
        if (test_section("file send EOF worker"))
            fileSend(true, true);
        if (test_section("file send EOF native"))
            fileSend(false, true);
#if SC_PLATFORM_LINUX
        if (test_section("file send cancel and reuse splice pipe"))
            fileSend(false, false, true);
#endif
#if SC_PLATFORM_WINDOWS
        if (test_section("forced worker associated file completes once"))
            fileWorkerAssociatedCompletion();
        if (test_section("native file cancellation is quiescent"))
            fileReadCancelQuiescence();
        if (test_section("native completion drained before cancellation submission"))
            fileReadCancelQuiescence(true);
        if (test_section("external completion before loop submission"))
            externalCompletionBeforeSubmission();
#endif
        if (test_section("file readiness"))
        {
            fileReadiness();
        }
        if (test_section("file readiness cancel"))
        {
            fileReadinessCancel();
        }
#if SC_PLATFORM_NETBSD || SC_PLATFORM_FREEBSD
        if (test_section("nested kqueue readiness"))
            bsdNestedKqueueReadiness();
#endif
        if (test_section("external completion manual"))
        {
            externalCompletionManual();
        }
        if (test_section("serial read/write"))
        {
            serialReadWrite();
        }
        if (test_section("serial stop"))
        {
            serialStop();
        }
        if (test_section("serial sequence ordering"))
        {
            serialSequenceOrdering();
        }
#if SC_PLATFORM_WINDOWS
        if (test_section("serial com0com read/write"))
        {
            serialCom0ComReadWrite();
        }
#endif
        fileSystemOperations();
        if (numTestsToRun == 2)
        {
            // If on Linux next run will test io_uring backend (if available)
            options.apiType = AsyncEventLoop::Options::ApiType::ForceUseIoUring;
        }
    }
}

namespace SC
{
void runAsyncTest(SC::TestReport& report) { AsyncTest test(report); }
} // namespace SC

namespace SC
{
// clang-format off
Result snippetForEventLoop()
{
//! [AsyncEventLoopSnippet]
AsyncEventLoop eventLoop;
SC_TRY(eventLoop.create()); // Create OS specific queue handles
// ...
// Add all needed AsyncRequest
// ...
SC_TRY(eventLoop.run());
// ...
// Here all AsyncRequest have either finished or have been stopped
// ...
SC_TRY(eventLoop.close()); // Free OS specific queue handles
//! [AsyncEventLoopSnippet]
return Result(true);
}

SC::Result snippetForTimeout(AsyncEventLoop& eventLoop, Console& console)
{
    bool someCondition = false;
//! [AsyncLoopTimeoutSnippet]
// Create a timeout that will be called after 200 milliseconds
// AsyncLoopTimeout must be valid until callback is called
AsyncLoopTimeout timeout;
timeout.callback = [&](AsyncLoopTimeout::Result& res)
{
    console.print("My timeout has been called!");
    if (someCondition) // Optionally re-activate the timeout if needed
    {
        // Schedule the timeout callback to fire again 100 ms from now
        res.getAsync().relativeTimeout = Time::Milliseconds(100);
        res.reactivateRequest(true);
    }
};
// Start the timeout, that will be called 200 ms from now
SC_TRY(timeout.start(eventLoop, 200_ms));
//! [AsyncLoopTimeoutSnippet]
SC_TRY(eventLoop.run());
return Result(true);
}

SC::Result snippetForWakeUp1(AsyncEventLoop& eventLoop, Console& console)
{
//! [AsyncLoopWakeUpSnippet1]
// Assuming an already created (and running) AsyncEventLoop named eventLoop
// ...
// This code runs on some different thread from the one calling SC::AsyncEventLoop::run.
// The callback is invoked from the thread calling SC::AsyncEventLoop::run
AsyncLoopWakeUp wakeUp; // Memory lifetime must be valid until callback is called
wakeUp.callback = [&](AsyncLoopWakeUp::Result& result)
{
    console.print("My wakeUp has been called!");
    result.reactivateRequest(true); // To allow waking-up again later
};
SC_TRY(wakeUp.start(eventLoop));
//! [AsyncLoopWakeUpSnippet1]
return Result(true);
}

SC::Result snippetForWakeUp2(AsyncEventLoop& eventLoop, Console& console)
{
//! [AsyncLoopWakeUpSnippet2]
// Assuming an already created (and running) AsyncEventLoop named eventLoop
// ...
// This code runs on some different thread from the one calling SC::AsyncEventLoop::run.
// The callback is invoked from the thread calling SC::AsyncEventLoop::run
AsyncLoopWakeUp wakeUpWaiting; // Memory lifetime must be valid until callback is called
wakeUpWaiting.callback = [&](AsyncLoopWakeUp::Result& result)
{
    console.print("My wakeUp has been called!");
    result.reactivateRequest(true); // To allow waking-up it again later
};
EventObject eventObject;
SC_TRY(wakeUpWaiting.start(eventLoop, eventObject));
eventObject.wait(); // Wait until callback has been fully run inside event loop thread
// From here on we know for sure that callback has been called
//! [AsyncLoopWakeUpSnippet2]
return Result(true);
}

SC::Result snippetForProcess(AsyncEventLoop& eventLoop, Console& console)
{
//! [AsyncProcessSnippet]
// Assuming an already created (and running) AsyncEventLoop named eventLoop
// ...
Process process;
SC_TRY(process.launch({"executable", "--parameter"}));
AsyncProcessExit processExit; //  Memory lifetime must be valid until callback is called
processExit.callback = [&](AsyncProcessExit::Result& res)
{
    int exitStatus = -1;
    if(res.get(exitStatus))
    {
        console.print("Process Exit status = {}", exitStatus);
    }
};
SC_TRY(processExit.start(eventLoop, process.handle));
//! [AsyncProcessSnippet]
SC_TRY(eventLoop.run());
return Result(true);
}

SC::Result snippetForSignal(AsyncEventLoop& eventLoop, Console& console)
{
//! [AsyncSignalSnippet]
// Assuming an already created (and running) AsyncEventLoop named eventLoop
// ...
AsyncSignal asyncSignal;
asyncSignal.callback = [&](AsyncSignal::Result& res)
{
    console.print("Signal {} received {} times", res.completionData.signalNumber, res.completionData.deliveryCount);
};
// On Windows, SIGINT (2) -> CTRL_C_EVENT, 21 -> CTRL_BREAK_EVENT, SIGTERM (15) -> CTRL_CLOSE_EVENT
SC_TRY(asyncSignal.start(eventLoop, SIGINT));
//! [AsyncSignalSnippet]
return Result(true);
}

SC::Result snippetForSocketAccept(AsyncEventLoop& eventLoop, Console& console)
{
//! [AsyncSocketAcceptSnippet]
// Assuming an already created (and running) AsyncEventLoop named eventLoop
// ...
// Create a listening socket
constexpr uint32_t numWaitingConnections = 2;
SocketDescriptor   serverSocket;
uint16_t           tcpPort = 5050;
SocketIPAddress    nativeAddress;
SC_TRY(nativeAddress.fromAddressPort("127.0.0.1", tcpPort));
SC_TRY(eventLoop.createAsyncTCPSocket(nativeAddress.getAddressFamily(), serverSocket));
SocketServer server(serverSocket);
SC_TRY(server.bind(nativeAddress));
SC_TRY(server.listen(numWaitingConnections));
// Accept connect for new clients
AsyncSocketAccept accept;
accept.callback = [&](AsyncSocketAccept::Result& res)
{
    SocketDescriptor client;
    if(res.moveTo(client))
    {
        // ...do something with new client
        console.printLine("New client connected!");
        res.reactivateRequest(true); // We want to receive more clients
    }
};
SC_TRY(accept.start(eventLoop, serverSocket));
// ... at some later point
// Stop accepting new clients
SC_TRY(accept.stop(eventLoop));
//! [AsyncSocketAcceptSnippet]
SC_TRY(eventLoop.run());
return Result(true);
}

SC::Result snippetForSocketConnect(AsyncEventLoop& eventLoop, Console& console)
{
//! [AsyncSocketConnectSnippet]
// Assuming an already created (and running) AsyncEventLoop named eventLoop
// ...
SocketIPAddress localHost;
SC_TRY(localHost.fromAddressPort("127.0.0.1", 5050)); // Connect to some host and port
AsyncSocketConnect connect;
SocketDescriptor   client;
SC_TRY(eventLoop.createAsyncTCPSocket(localHost.getAddressFamily(), client));
connect.callback = [&](AsyncSocketConnect::Result& res)
{
    if (res.isValid())
    {
        // Do something with client that is now connected
        console.printLine("Client connected");
    }
};
SC_TRY(connect.start(eventLoop, client, localHost));
//! [AsyncSocketConnectSnippet]
SC_TRY(eventLoop.run());
return Result(true);
}

SC::Result snippetForSocketSend(AsyncEventLoop& eventLoop, Console& console)
{
SocketDescriptor client;
//! [AsyncSocketSendSnippet]
// Assuming an already created (and running) AsyncEventLoop named `eventLoop`
// and a connected or accepted socket named `client`
// ...
const char sendBuffer[] = {123, 111};

// The memory pointed by the span must be valid until callback is called
Span<const char> sendData = {sendBuffer, sizeof(sendBuffer)};

AsyncSocketSend sendAsync;
sendAsync.callback = [&](AsyncSocketSend::Result& res)
{
    if(res.isValid())
    {
        // Now we could free the data pointed by span and queue new data
        console.printLine("Ready to send more data");
    }
};

SC_TRY(sendAsync.start(eventLoop, client, sendData));
// Vectorized writes: use proper start overload or set
// AsyncSocketSend::buffers and AsyncSocketSend::singleBuffer = false

//! [AsyncSocketSendSnippet]
SC_TRY(eventLoop.run());
return Result(true);
}


SC::Result snippetForSocketSendTo(AsyncEventLoop& eventLoop, Console& console)
{
SocketDescriptor client;
//! [AsyncSocketSendToSnippet]
// Assuming an already created (and running) AsyncEventLoop named `eventLoop`
// and a connected or accepted socket named `client`
// ...
SocketIPAddress destinationAddress;
SC_TRY(destinationAddress.fromAddressPort("127.0.0.1", 5051)); // Connect to localhost on port
const char sendBuffer[] = {123, 111};

// The memory pointed by the span must be valid until callback is called
Span<const char> sendData = {sendBuffer, sizeof(sendBuffer)};

AsyncSocketSendTo sendAsync;
sendAsync.callback = [&](AsyncSocketSendTo::Result& res)
{
    if(res.isValid())
    {
        // Now we could free the data pointed by span and queue new data
        console.printLine("Ready to send more data");
    }
};
// Assuming client is an unconnected UDP Socket
SC_TRY(sendAsync.start(eventLoop, client, destinationAddress, sendData));
// Vectorized writes: use proper start overload or set
// AsyncSocketSend::buffers and AsyncSocketSend::singleBuffer = false

//! [AsyncSocketSendToSnippet]
SC_TRY(eventLoop.run());
return Result(true);
}

SC::Result snippetForSocketReceive(AsyncEventLoop& eventLoop, Console& console)
{
SocketDescriptor client;
//! [AsyncSocketReceiveSnippet]
// Assuming an already created (and running) AsyncEventLoop named `eventLoop`
// and an unconnected socket named `client`
// ...
char receivedData[100] = {0}; // A buffer to hold data read from the socket
AsyncSocketReceive receiveAsync;
receiveAsync.callback = [&](AsyncSocketReceive::Result& res)
{
    Span<char> readData;
    if(res.get(readData))
    {
        if(res.completionData.disconnected)
        {
            // Last callback invocation is done when the other side of the socket
            // has disconnected:
            // - completionData.disconnected is == true
            // - readData.sizeInBytes() is == 0
            console.print("Client disconnected");
        }
        else
        {
            // readData is a slice of receivedData with the received bytes
            console.print("{} bytes have been read", readData.sizeInBytes());
            
            // IMPORTANT: Reactivate the request to receive more data
            res.reactivateRequest(true);
        }
    }
    else
    {
        // Some error occurred, check res.returnCode
    }
};
SC_TRY(receiveAsync.start(eventLoop, client, {receivedData, sizeof(receivedData)}));
//! [AsyncSocketReceiveSnippet]
SC_TRY(eventLoop.run());
return Result(true);
}

SC::Result snippetForSocketReceiveFrom(AsyncEventLoop& eventLoop, Console& console)
{
SocketDescriptor client;
//! [AsyncSocketReceiveFromSnippet]
// Assuming an already created (and running) AsyncEventLoop named `eventLoop`
// ...
char receivedData[100] = {0}; // A buffer to hold data read from the socket
AsyncSocketReceiveFrom receiveAsync;
receiveAsync.callback = [&](AsyncSocketReceive::Result& res)
{
    Span<char> readData;
    if(res.get(readData))
    {
        if(res.completionData.disconnected)
        {
            // Last callback invocation done when other side of the socket has disconnected.
            // - completionData.disconnected is == true
            // - readData.sizeInBytes() is == 0
            console.print("Client disconnected");
        }
        else
        {
            // readData is a slice of receivedData with the received bytes
            console.print("{} bytes have been read", readData.sizeInBytes());
            
            // Get the source address / port of the received data
            SocketIPAddress sourceAddress = res.getSourceAddress();
            SocketIPAddress::AsciiBuffer buffer;
            StringView formattedAddress;
            (void)sourceAddress.toString(buffer, formattedAddress);
            console.print("Source address: {}:{}", formattedAddress, sourceAddress.getPort());
            
            // IMPORTANT: Reactivate the request to receive more data
            res.reactivateRequest(true);
        }
    }
    else
    {
        // Some error occurred, check res.returnCode
    }
};
// Assuming client is an unconnected UDP Socket
SC_TRY(receiveAsync.start(eventLoop, client, {receivedData, sizeof(receivedData)}));
//! [AsyncSocketReceiveFromSnippet]
SC_TRY(eventLoop.run());
return Result(true);
}

SC::Result snippetForFileRead(AsyncEventLoop& eventLoop, Console& console)
{
ThreadPool threadPool;
SC_TRY(threadPool.create(4));
//! [AsyncFileReadSnippet]
// Assuming an already created (and running) AsyncEventLoop named `eventLoop`
// ...

// Assuming an already created threadPool named `threadPool`
// ...

// Open the file
FileDescriptor fd;
FileOpen openMode;
openMode.mode = FileOpen::Read;
openMode.blocking = true; // AsyncFileRead::Task enables using regular blocking file descriptors
SC_TRY(fd.open("MyFile.txt", openMode));

// Create the async file read request and async task
AsyncFileRead asyncReadFile;
asyncReadFile.callback = [&](AsyncFileRead::Result& res)
{
    Span<char> readData;
    if(res.get(readData))
    {
        if(res.completionData.endOfFile)
        {
            // Last callback invocation done when end of file has been reached
            // - completionData.endOfFile is == true
            // - readData.sizeInBytes() is == 0
            console.print("End of file reached");
        }
        else
        {
            // readData is a slice of receivedData with the received bytes
            console.print("Read {} bytes from file", readData.sizeInBytes());
            
            // OPTIONAL: Update file offset to receive a different range of bytes
            res.getAsync().setOffset(res.getAsync().getOffset()  + readData.sizeInBytes());
            
            // IMPORTANT: Reactivate the request to receive more data
            res.reactivateRequest(true);
        }
    }
    else
    {
        // Some error occurred, check res.returnCode
    }
};
char buffer[100] = {0};
asyncReadFile.buffer = {buffer, sizeof(buffer)};
// Obtain file descriptor handle and associate it with event loop
SC_TRY(fd.get(asyncReadFile.handle, Result(false)));

// Start the operation on a thread pool
AsyncTaskSequence asyncFileTask;
SC_TRY(asyncReadFile.executeOn(asyncFileTask, threadPool));
SC_TRY(asyncReadFile.start(eventLoop));

// Alternatively if the file is opened with blocking == false, AsyncFileRead can be omitted
// but the operation will not be fully async on regular (buffered) files, except on io_uring.
//
// SC_TRY(asyncReadFile.start(eventLoop));
//! [AsyncFileReadSnippet]
SC_TRY(eventLoop.run());
return Result(true);
}


SC::Result snippetForFileWrite(AsyncEventLoop& eventLoop, Console& console)
{
ThreadPool threadPool;
SC_TRY(threadPool.create(4));
//! [AsyncFileWriteSnippet]
// Assuming an already created (and running) AsyncEventLoop named `eventLoop`
// ...

// Assuming an already created threadPool named `threadPool`
// ...

// Open the file (for write)
FileOpen openMode;
openMode.mode = FileOpen::Write;
openMode.blocking = true; // AsyncFileWrite::Task enables using regular blocking file descriptors
FileDescriptor fd;
SC_TRY(fd.open("MyFile.txt", openMode));

// Create the async file write request
AsyncFileWrite asyncWriteFile;
asyncWriteFile.callback = [&](AsyncFileWrite::Result& res)
{
    size_t writtenBytes = 0;
    if(res.get(writtenBytes))
    {
        console.print("{} bytes have been written", writtenBytes);
    }
};
// Obtain file descriptor handle
SC_TRY(fd.get(asyncWriteFile.handle, Result(false)));
asyncWriteFile.buffer = StringView("test").toCharSpan();
// Vectorized writes: use proper start overload or set
// AsyncFileWrite::buffers and AsyncFileWrite::singleBuffer = false
    
// Start the operation in a thread pool
AsyncTaskSequence asyncFileTask;
SC_TRY(asyncWriteFile.executeOn(asyncFileTask, threadPool));
SC_TRY(asyncWriteFile.start(eventLoop));

// Execute another file write AFTER the previous one is finished on the same threadPool
AsyncFileWrite asyncWriteFileLater;
asyncWriteFileLater.buffer = StringView("AFTER").toCharSpan();
SC_TRY(asyncWriteFileLater.executeOn(asyncFileTask, threadPool));
SC_TRY(asyncWriteFile.start(eventLoop));

// Alternatively if the file is opened with blocking == false, AsyncFileRead can be omitted
// but the operation will not be fully async on regular (buffered) files, except on io_uring.
//
// SC_TRY(asyncWriteFile.start(eventLoop));
//! [AsyncFileWriteSnippet]
SC_TRY(eventLoop.run());
return Result(true);
}

// clang-format on
} // namespace SC
