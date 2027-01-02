// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#pragma once
#include "Libraries/Async/Async.h"
#include "Libraries/Testing/Testing.h"

namespace SC
{
struct AsyncTest;

// Test-owned identities for fixture failures; these are not Async library errors.
static constexpr ResultCategory AsyncTestResultCategory = ResultCategory(0x80000002u);
enum class AsyncTestFailure : uint32_t
{
    DescriptorUnavailable = 1,
    ReadPipeUnavailable,
    ProcessOutputUnavailable,
    PeerAcceptNotCompleted,
    ServerReadPipeUnavailable,
    ClientWritePipeUnavailable,
    UnexpectedEndOfFile,

    VirtualEndpointNameInvalid,
    VirtualEndpointCreateFailed,
    VirtualEndpointPeerOpenFailed,
    VirtualEndpointConnectFailed,
    VirtualEndpointPrepareFailed,
    VirtualEndpointNameUnavailable,
};

static constexpr Result asyncTestFailure(AsyncTestFailure failure)
{
    return Result::Error(AsyncTestResultCategory, failure);
}
} // namespace SC

struct SC::AsyncTest : public SC::TestCase
{
    AsyncEventLoop::Options options;

    AsyncTest(SC::TestReport& report);

    void createTCPSocketPair(AsyncEventLoop& eventLoop, SocketDescriptor& client, SocketDescriptor& serverSideClient);

    // Loop
    void loopFreeSubmittingOnClose();
    void loopFreeActiveOnClose();
    void loopInterrupt();
    void loopInterruptCollectedCompletion();

    // Loop Work
    void loopWork();
    void loopWorkErrorCallbackLifetime();

    // Timeouts
    void loopTimeout();
    void loopTimeoutCallbackLifetime();

    // Loop WakeUp
    void loopInterruptBeforeBlockingPoll();
    void loopWakeUpFromExternalThread();
    void loopWakeUp();
    void loopDispatchCompletionsClearsEvents();
    void loopWakeUpCoalescing();
    void loopWakeUpEventObject();
    void loopWakeUpCallbackLifetime();

    // Processes
    void processExit();
    void processExitStopBeforeCompletion();
    void processExitTrackedAndUntracked();
    void processInputOutput(bool useThreadPool);
    void processInputOutputChild();
    void namedPipeInputOutput(bool useThreadPool);

    // Signals
    void signal();

    // Files
    void fileReadWrite(bool useThreadPool);
    void fileEndOfFile(bool useThreadPool);
    void fileWriteMultiple(bool useThreadPool);
#if SC_PLATFORM_LINUX
    void fileSendEpollReactivation();
#endif
    void fileSend(bool useThreadPool, bool pastEOF = false, bool cancelFirst = false, bool large = false);
    void fileReadiness();
    void fileReadinessCancel();
#if SC_PLATFORM_NETBSD || SC_PLATFORM_FREEBSD
    void bsdNestedKqueueReadiness();
#endif
    void fileWorkerAssociatedCompletion();
    void fileReadCancelQuiescence(bool drainBeforeCancel = false);
    void externalCompletionManual();
    void externalCompletionBeforeSubmission();
    void fileClose();
    void serialReadWrite();
    void serialStop();
    void serialSequenceOrdering();
    void serialCom0ComReadWrite();

    struct FileSendContext;

    // TCP Sockets
    void socketTCPAccept();
    void socketTCPConnect();
    void socketTCPConnectCancelCollectedError();
    void socketTCPConnectCancelWatcher();
    void socketTCPCancelPendingCompletion();
    void socketTCPSendReceive();
    void socketTCPSendMultiple();
    void socketTCPSendReceiveError();
    void socketUnixConnectAccept();

    // UDP Sockets
    void socketUDPSendReceive();
    void socketUDPDatagramTruncation(bool queued);
    void socketUnixDatagramSendReceive();

    // File System Operations
    void fileSystemOperations();
    void fileSystemOperationOpen();
    void fileSystemOperationClose();
    void fileSystemOperationRead();
    void fileSystemOperationWrite();
    void fileSystemOperationCopy();
    void fileSystemOperationCopyDirectory();
    void fileSystemOperationRename();
    void fileSystemOperationRemoveEmptyDirectory();
    void fileSystemOperationRemoveFile();
};
