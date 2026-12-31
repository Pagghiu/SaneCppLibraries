// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#include "Libraries/Fibers/Fibers.h"
#include "Libraries/Common/PlacementNew.h"
#include "Libraries/Fibers/FibersErrorFormatter.h"
#include "Libraries/Fibers/Internal/FiberContext.h"
#include "Libraries/Process/Process.h"
#include "Libraries/Testing/Testing.h"
#include "Libraries/Threading/Atomic.h"
#include "Libraries/Threading/Threading.h"
#include "Libraries/Time/Time.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if !SC_PLATFORM_WINDOWS
#include <errno.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#if defined(__has_feature)
#if __has_feature(address_sanitizer)
#define SC_FIBERS_TEST_ASAN 1
#endif
#endif
#if defined(__SANITIZE_ADDRESS__)
#define SC_FIBERS_TEST_ASAN 1
#endif
#ifndef SC_FIBERS_TEST_ASAN
#define SC_FIBERS_TEST_ASAN 0
#endif

#if !SC_PLATFORM_WINDOWS
#include <sys/mman.h>
#endif

#if SC_PLATFORM_WINDOWS
#define SC_FIBERS_TEST_NO_INLINE __declspec(noinline)
#else
#define SC_FIBERS_TEST_NO_INLINE __attribute__((noinline))
#endif

namespace SC
{
struct FibersTest;

static constexpr ResultCategory FibersTestResultCategory = ResultCategory(0x80000004u);
enum class FibersTestFailure : uint32_t
{
    ExpectedJobFailure = 1,
    ExistingResultReplaced,
    GroupRequiresReset,
    ChildDidNotCompleteBeforeParent,
    ExpectedTaskFailure,
    CurrentTaskUnavailable,
    TaskUserDataUnavailable,
    BatchWaitResumedEarly,
    ExpectedTaskGroupFailure,
    ExpectedRetainedError,
    PoolInitiallyUnavailable,
    PoolExpectedFull,
    PoolSlotCountMismatch,
    PoolWaitNotCancelled,

    WorkerWaitersNotEntered,
    ActiveFibersRemain,
    TaskSlotsNotRecycled,
    CancelledTasksCompleted,
    WaitersNotCancelled,
    TasksNotCompleted,
    TasksUnexpectedlyCancelled,
    ExternalAnchorNotCompleted,
    ImmediateParkingIgnored,
    ExternalTaskResultMismatch,

    ConcurrentProducerFailed,
    ConcurrentTasksNotWaiting,
    ConcurrentCancellationNotObserved,
    ConcurrentTaskExecutionIncomplete,
    ConcurrentTaskResultMismatch,

    MixedTasksNotWaiting,
    OwnerBacklogNotReady,
    CompletedCountMismatch,
    CancellationCountMismatch,
    ContinuationStepMismatch,
    WorkNotStolen,
    MixedTaskResultMismatch,
    CounterNotDrained,
    PeerDidNotStealAll,

    ExpectedCancellation,
    NestedFaultAccountingResetFailed,
    MutexOwnerCountMismatch,
};

static constexpr Result fibersTestFailure(FibersTestFailure failure)
{
    return Result::Error(FibersTestResultCategory, failure);
}

static constexpr Result fibersTestCheck(bool condition, FibersTestFailure failure)
{
    return condition ? Result(true) : fibersTestFailure(failure);
}
} // namespace SC

struct SC::FibersTest : public SC::TestCase
{
    bool useRuntimeStacks = SC_COMPILER_FILC != 0;

    // Keep independent fixtures out of one large optimizer graph during MSVC whole-program code generation.
    // Each procedure runs immediately, retaining the original fixture destruction order.
    template <typename Procedure>
    static SC_FIBERS_TEST_NO_INLINE void runIndependentScenario(Procedure&& procedure)
    {
        procedure();
    }

    inline void structuredErrorsAndFormatter();

    struct ContextState
    {
        FiberContext* main  = nullptr;
        FiberContext* fiber = nullptr;
        int           step  = 0;
    };

    FibersTest(SC::TestReport& report) : TestCase(report, "FibersTest")
    {
#if SC_FIBERS_TEST_ASAN && !SC_PLATFORM_WINDOWS && !SC_COMPILER_FILC
        if (test_section("sanitizer detects overflow after resume"))
        {
            sanitizerDetectsOverflowAfterResume();
        }
#endif
        bool runRuntimeStackSections = true;
        if (useRuntimeStacks and not FiberScheduler::supportsRuntimeOwnedStacks())
        {
            runRuntimeStackSections = false;
            if (not report.quietMode)
            {
                report.console.printLine(
                    "FibersTest - Skipping single-thread scheduler sections: runtime-owned stacks unavailable");
            }
        }
#if SC_COMPILER_FILC
        if (not report.quietMode)
        {
            report.console.printLine("FibersTest - Skipping caller-stack and migration sections under Fil-C");
        }
#endif
        if (test_section("structured errors and formatter"))
        {
            structuredErrorsAndFormatter();
        }
        if (test_section("runtime-owned context"))
        {
            runtimeOwnedContext();
        }
        if (test_section("runtime-owned scheduler"))
        {
            runtimeOwnedScheduler();
        }
#if !SC_COMPILER_FILC
        if (test_section("context switch"))
        {
            contextSwitch();
        }
#endif
        if (runRuntimeStackSections and test_section("scheduler yield"))
        {
            schedulerYield();
        }
#if !SC_COMPILER_FILC
        if (test_section("completed stack storage reuse"))
        {
            static char stackMemory[64 * 1024];
            for (size_t iteration = 0; iteration < 2; ++iteration)
            {
                FiberScheduler scheduler;
                FiberTask      task;
                FiberStack     stack({stackMemory, sizeof(stackMemory)});
                SC_TEST_EXPECT(scheduler.spawn(
                    task, stack,
                    FiberTask::Procedure(
                        [](FiberScheduler& owner) -> Result
                        {
                            volatile char local[32] = {};
                            local[0]                = 42;
                            SC_TRY(owner.yield());
                            return local[0] == 42 ? Result(true)
                                                  : fibersTestFailure(FibersTestFailure::ContinuationStepMismatch);
                        })));
                SC_TEST_EXPECT(scheduler.run());
                SC_TEST_EXPECT(task.isCompleted());
                SC_TEST_EXPECT(task.result());
                // Returned caller storage must be writable, including the completed fiber's former redzones.
                ::memset(stackMemory, 0x5a, sizeof(stackMemory));
                SC_TEST_EXPECT(stackMemory[sizeof(stackMemory) - 1] == 0x5a);
            }
        }
#endif
        if (test_section("fiber jobs"))
        {
            fiberJobs();
        }
        if (test_section("fiber job pool"))
        {
            fiberJobPool();
        }
        if (test_section("fiber job class"))
        {
            fiberJobClass();
        }
        if (test_section("fiber job group"))
        {
            fiberJobGroup();
        }
        if (test_section("fiber job recursive fanout"))
        {
            fiberJobRecursiveFanout();
        }
        if (test_section("fiber job worker storage"))
        {
            fiberJobWorkerStorage();
        }
        if (test_section("fiber job worker stealing"))
        {
            fiberJobWorkerStealing();
        }
        if (test_section("fiber job concurrent stealing"))
        {
            fiberJobConcurrentStealing();
        }
        if (test_section("fiber job worker pool"))
        {
            fiberJobWorkerPool();
        }
        if (test_section("fiber job persistent stop"))
        {
            fiberJobPersistentStop();
        }
        if (test_section("fiber job idle observer wake"))
        {
            fiberJobIdleObserverWake();
        }
        if (test_section("fiber job quiescence"))
        {
            fiberJobQuiescence();
        }
#if !SC_COMPILER_FILC
        if (test_section("explicit worker"))
        {
            explicitWorker();
        }
        if (test_section("cross thread resume"))
        {
            crossThreadResume();
        }
        if (test_section("run ready fibers"))
        {
            runReadyFibers();
        }
        if (test_section("concurrent scheduler run"))
        {
            concurrentSchedulerRun();
        }
        if (test_section("multi worker fairness"))
        {
            multiWorkerFairness();
        }
        if (test_section("cross thread wake and cancel"))
        {
            crossThreadWakeAndCancel();
        }
        if (test_section("cancellation resume race"))
        {
            cancellationResumeRace();
        }
        if (test_section("suspension publication races"))
        {
            suspensionPublicationRaces();
        }
#endif
        if (runRuntimeStackSections and test_section("task state transition matrix"))
        {
            taskStateTransitionMatrix();
        }
        if (runRuntimeStackSections and test_section("counter wait"))
        {
            counterWait();
        }
        if (runRuntimeStackSections and test_section("task result"))
        {
            taskResult();
        }
#if !SC_COMPILER_FILC
        if (test_section("task user data"))
        {
            taskUserData();
        }
        if (test_section("fiber allocator"))
        {
            fiberAllocator();
        }
        if (test_section("task class"))
        {
            taskClass();
        }
        if (test_section("class availability wait"))
        {
            classAvailabilityWait();
        }
        if (test_section("class-backed task pool"))
        {
            classBackedTaskPool();
        }
        if (test_section("class-backed task pool cancellation"))
        {
            classBackedTaskPoolCancellation();
        }
        if (test_section("class-backed task pool workers"))
        {
            classBackedTaskPoolWorkers();
        }
#endif
        if (runRuntimeStackSections and test_section("deadlock detection"))
        {
            deadlockDetection();
        }
        if (runRuntimeStackSections and test_section("cooperative cancellation"))
        {
            cooperativeCancellation();
        }
        if (runRuntimeStackSections and test_section("cancellation token"))
        {
            cancellationToken();
        }
        if (runRuntimeStackSections and test_section("scheduler shutdown"))
        {
            schedulerShutdown();
        }
        if (runRuntimeStackSections and test_section("cancel waiting task"))
        {
            cancelWaitingTask();
        }
        if (runRuntimeStackSections and test_section("uninterruptible wait cancellation"))
        {
            uninterruptibleWaitCancellation();
        }
#if !SC_COMPILER_FILC
        if (test_section("task group"))
        {
            taskGroup();
        }
        if (test_section("task group errors"))
        {
            taskGroupErrors();
        }
        if (test_section("task pool"))
        {
            taskPool();
        }
        if (test_section("task pool availability wait"))
        {
            taskPoolAvailabilityWait();
        }
        if (test_section("task pool availability cancellation"))
        {
            taskPoolAvailabilityCancellation();
        }
        if (test_section("task pool availability worker pool"))
        {
            taskPoolAvailabilityWorkerPool();
        }
        if (test_section("task pool worker reuse pressure"))
        {
            taskPoolWorkerReusePressure();
        }
        if (test_section("task pool sustained stealing stress"))
        {
            taskPoolSustainedStealingStress();
        }
        if (test_section("task pool availability external producer"))
        {
            taskPoolAvailabilityExternalProducer();
        }
        if (test_section("worker pool"))
        {
            workerPool();
        }
        if (test_section("worker pool task waves"))
        {
            workerPoolTaskWaves();
        }
        if (test_section("worker pool primitives"))
        {
            workerPoolPrimitives();
        }
        if (test_section("worker pool auto-reset event coalescing"))
        {
            workerPoolAutoResetEventCoalescing();
        }
        if (test_section("worker pool counter cancellation stress"))
        {
            workerPoolCounterCancellationStress();
        }
        if (test_section("worker pool external spawn stress"))
        {
            workerPoolExternalSpawnStress();
        }
        if (test_section("worker pool concurrent external stress"))
        {
            workerPoolConcurrentExternalStress();
        }
        if (test_section("worker pool duplicate external spawn"))
        {
            workerPoolDuplicateExternalSpawn();
        }
        if (test_section("worker pool mixed transition stress"))
        {
            workerPoolMixedTransitionStress();
        }
        if (test_section("worker stealing"))
        {
            workerStealing();
        }
        if (test_section("worker deque"))
        {
            workerDeque();
        }
        if (test_section("worker deque external wake routing"))
        {
            workerDequeExternalWakeRouting();
        }
        if (test_section("worker pool deque"))
        {
            workerPoolDeque();
        }
        if (test_section("worker owner yield fast path"))
        {
            workerOwnerYieldFastPath();
        }
        if (test_section("worker completion fast path"))
        {
            workerCompletionFastPath();
        }
        if (test_section("counter completion fast path"))
        {
            counterCompletionFastPath();
        }
        if (test_section("worker counter completion fast path"))
        {
            workerCounterCompletionFastPath();
        }
        if (test_section("worker claim batch fast path"))
        {
            workerClaimBatchFastPath();
        }
        if (test_section("worker owner spawn fast path"))
        {
            workerOwnerSpawnFastPath();
        }
        if (test_section("worker pool injection queue"))
        {
            workerPoolInjectionQueue();
        }
        if (test_section("scheduler diagnostics"))
        {
            schedulerDiagnostics();
        }
        if (test_section("trace hooks"))
        {
            traceHooks();
        }
        if (test_section("stack diagnostics"))
        {
            stackDiagnostics();
        }
        if (test_section("virtual stack"))
        {
            virtualStack();
        }
        if (test_section("stack growth lifecycle"))
        {
            stackGrowthLifecycle();
        }
        if (test_section("incremental stack growth"))
        {
            incrementalStackGrowth();
        }
        if (test_section("incremental stack faults"))
        {
            incrementalStackFaults();
        }
        if (test_section("incremental stack terminal child", Execute::OnlyExplicit))
        {
            incrementalStackTerminalChild();
        }
        if (test_section("incremental stack foreign child", Execute::OnlyExplicit))
        {
            incrementalStackForeignChild();
        }
        if (test_section("incremental stack restoration child", Execute::OnlyExplicit))
        {
            incrementalStackRestorationChild();
        }
#if !SC_PLATFORM_WINDOWS
        if (test_section("incremental stack nested child", Execute::OnlyExplicit))
        {
            incrementalStackNestedChild();
        }
#endif
        if (test_section("stack class"))
        {
            stackClass();
        }
#endif
        if (runRuntimeStackSections and test_section("fiber event"))
        {
            fiberEvent();
        }
        if (runRuntimeStackSections and test_section("fiber auto-reset event"))
        {
            fiberAutoResetEvent();
        }
        if (runRuntimeStackSections and test_section("fiber semaphore"))
        {
            fiberSemaphore();
        }
        if (runRuntimeStackSections and test_section("fiber mutex"))
        {
            fiberMutex();
        }
#if !SC_COMPILER_FILC
        if (test_section("multi-worker primitives"))
        {
            multiWorkerPrimitives();
        }
#endif
        if (runRuntimeStackSections and test_section("primitive cancellation"))
        {
            primitiveCancellation();
        }
#if !SC_COMPILER_FILC
        if (test_section("worker pool benchmark", TestCase::Execute::OnlyExplicit))
        {
            workerPoolBenchmark();
        }
#endif
    }

    void configureScheduler(FiberScheduler& scheduler)
    {
        if (useRuntimeStacks)
        {
            SC_TEST_EXPECT(scheduler.enableRuntimeOwnedStacks());
        }
    }

    FiberStack stackForTest(Span<char> storage)
    {
        return useRuntimeStacks ? FiberStack::runtimeOwned(storage.sizeInBytes()) : FiberStack(storage);
    }

    static void contextEntry(void* userData)
    {
        ContextState& state = *static_cast<ContextState*>(userData);
        state.step          = 1;
        FiberContextOperations::switchTo(*state.fiber, *state.main);

        state.step = 3;
        FiberContextOperations::switchTo(*state.fiber, *state.main);
    }

#if SC_FIBERS_TEST_ASAN && !SC_PLATFORM_WINDOWS && !SC_COMPILER_FILC
    static SC_FIBERS_TEST_NO_INLINE void sanitizerWritePastEnd(volatile char* memory, size_t size)
    {
        memory[size] = 42;
    }

    void sanitizerDetectsOverflowAfterResume()
    {
        int outputPipe[2];
        SC_TEST_EXPECT(::pipe(outputPipe) == 0);
        const pid_t child = ::fork();
        SC_TEST_EXPECT(child >= 0);
        if (child == 0)
        {
            ::close(outputPipe[0]);
            if (::dup2(outputPipe[1], STDERR_FILENO) < 0)
                ::_exit(2);
            ::close(outputPipe[1]);
            ::alarm(10);

            char                 stackMemory[64 * 1024];
            FiberStack           stack({stackMemory, sizeof(stackMemory)});
            FiberScheduler       scheduler;
            FiberTask            task;
            FiberTask::Procedure procedure(
                [](FiberScheduler& owner) -> Result
                {
                    volatile char local[32] = {};
                    SC_TRY(owner.yield());
                    local[0] = 1;

                    const char checkpoint[] = "Fibers ASan probe resumed\n";
                    if (::write(STDERR_FILENO, checkpoint, sizeof(checkpoint) - 1) < 0)
                        ::_exit(2);
                    sanitizerWritePastEnd(local, sizeof(local));
                    return Result(true);
                });
            Result spawned = scheduler.spawn(task, stack, procedure);
            if (not spawned or not scheduler.run())
                ::_exit(2);
            ::_exit(0);
        }

        ::close(outputPipe[1]);
        char   output[8192] = {};
        size_t used         = 0;
        char   chunk[512];
        for (;;)
        {
            const ssize_t count = ::read(outputPipe[0], chunk, sizeof(chunk));
            if (count < 0 and errno == EINTR)
                continue;
            SC_TEST_EXPECT(count >= 0);
            if (count <= 0)
                break;
            const size_t remaining = sizeof(output) - 1 - used;
            const size_t copied    = static_cast<size_t>(count) < remaining ? static_cast<size_t>(count) : remaining;
            ::memcpy(output + used, chunk, copied);
            used += copied;
        }
        ::close(outputPipe[0]);
        int   status = 0;
        pid_t waited;
        do
        {
            waited = ::waitpid(child, &status, 0);
        } while (waited < 0 and errno == EINTR);
        SC_TEST_EXPECT(waited == child);
        const int terminationSignal   = WIFSIGNALED(status) ? WTERMSIG(status) : 0;
        bool      sanitizerTerminated = terminationSignal == SIGABRT;
#if SC_PLATFORM_APPLE
        // Under LLDB, the probe can terminate with SIGTRAP after ASan emits its report.
        sanitizerTerminated = sanitizerTerminated or terminationSignal == SIGTRAP;
#endif
        SC_TEST_EXPECT((WIFEXITED(status) and WEXITSTATUS(status) != 0) or sanitizerTerminated);
        SC_TEST_EXPECT(::strstr(output, "Fibers ASan probe resumed") != nullptr);
        SC_TEST_EXPECT(::strstr(output, "ERROR: AddressSanitizer: stack-buffer-overflow") != nullptr);
    }
#endif

    void contextSwitch()
    {
        FiberContext mainContext;
        FiberContext fiberContext;

        char         stackMemory[64 * 1024] = {};
        FiberStack   stack({stackMemory, sizeof(stackMemory)});
        ContextState state;
        state.main  = &mainContext;
        state.fiber = &fiberContext;

        SC_TEST_EXPECT(FiberContextOperations::create(fiberContext, stack.memory(), nullptr, &state)
                           .isError(FibersResultCategory, FibersError::InvalidProcedure));
        SC_TEST_EXPECT(FiberContextOperations::create(fiberContext, {}, contextEntry, &state)
                           .isError(FibersResultCategory, FibersError::StorageTooSmall));
        SC_TEST_EXPECT(FiberContextOperations::captureCurrent(mainContext));
        SC_TEST_EXPECT(FiberContextOperations::create(fiberContext, stack.memory(), contextEntry, &state));

        FiberContextOperations::switchTo(mainContext, fiberContext);
        SC_TEST_EXPECT(state.step == 1);

        state.step = 2;
        FiberContextOperations::switchTo(mainContext, fiberContext);
        SC_TEST_EXPECT(state.step == 3);
    }

    void runtimeOwnedContext()
    {
        FiberContext mainContext;
        FiberContext fiberContext;
        ContextState state;
        state.main  = &mainContext;
        state.fiber = &fiberContext;

        SC_TEST_EXPECT(FiberContextOperations::createRuntimeOwned(fiberContext, 65536, nullptr, &state)
                           .isError(FibersResultCategory, FibersError::InvalidProcedure));
        SC_TEST_EXPECT(FiberContextOperations::createRuntimeOwned(fiberContext, 0, contextEntry, &state)
                           .isError(FibersResultCategory, FibersError::StorageTooSmall));
        SC_TEST_EXPECT(FiberContextOperations::switchToChecked(mainContext, fiberContext)
                           .isError(FibersResultCategory, FibersError::InvalidState));
        if (not FiberContextOperations::supportsRuntimeOwnedStacks())
        {
            SC_TEST_EXPECT(FiberContextOperations::createRuntimeOwned(fiberContext, 65536, contextEntry, &state)
                               .isError(FibersResultCategory, FibersError::OperationUnsupported));
            return;
        }

        SC_TEST_EXPECT(FiberContextOperations::captureCurrent(mainContext));
        SC_TEST_EXPECT(FiberContextOperations::createRuntimeOwned(fiberContext, 65536, contextEntry, &state));
        SC_TEST_EXPECT(FiberContextOperations::switchToChecked(mainContext, fiberContext));
        SC_TEST_EXPECT(state.step == 1);
        state.step = 2;
        SC_TEST_EXPECT(FiberContextOperations::switchToChecked(mainContext, fiberContext));
        SC_TEST_EXPECT(state.step == 3);

#if SC_COMPILER_FILC
        Thread thread;
        struct SwitchAttempt
        {
            FiberContext* from;
            FiberContext* to;
            Result        result = Result(true);
        } attempt{&mainContext, &fiberContext};
        SwitchAttempt* attemptPointer = &attempt;
        SC_TEST_EXPECT(thread.start(
            [attemptPointer](Thread&)
            {
                attemptPointer->result =
                    FiberContextOperations::switchToChecked(*attemptPointer->from, *attemptPointer->to);
            }));
        SC_TEST_EXPECT(thread.join());
        SC_TEST_EXPECT(attempt.result.isError(FibersResultCategory, FibersError::WrongExecutionContext));
#endif
    }

    void runtimeOwnedScheduler()
    {
#if SC_PLATFORM_LINUX
        const char* requireRuntimeStacks = ::getenv("SC_FIBERS_TEST_REQUIRE_RUNTIME_STACKS");
        if (requireRuntimeStacks != nullptr and requireRuntimeStacks[0] == '1' and requireRuntimeStacks[1] == '\0')
        {
            SC_TEST_EXPECT(FiberScheduler::supportsRuntimeOwnedStacks());
        }
#endif
        FiberScheduler scheduler;
        FiberTask      task;
        FiberStack     stack = FiberStack::runtimeOwned(65536);
        SC_TEST_EXPECT(stack.isRuntimeOwned());
        SC_TEST_EXPECT(stack.memory().empty());
        SC_TEST_EXPECT(stack.sizeInBytes() == 65536);
        SC_TEST_EXPECT(stack.isUsable());
        stack.fillHighWaterMark();
        SC_TEST_EXPECT(stack.highWaterUsedBytes() == 0);
        SC_TEST_EXPECT(stack.highWaterUnusedBytes() == 0);

        FiberTask::Procedure procedure([](FiberScheduler& scheduler) { return scheduler.yield(); });
        SC_TEST_EXPECT(
            scheduler.spawn(task, stack, procedure).isError(FibersResultCategory, FibersError::OperationUnsupported));
        if (not FiberScheduler::supportsRuntimeOwnedStacks())
        {
            SC_TEST_EXPECT(
                scheduler.enableRuntimeOwnedStacks().isError(FibersResultCategory, FibersError::OperationUnsupported));
            return;
        }
        SC_TEST_EXPECT(scheduler.enableRuntimeOwnedStacks());
        SC_TEST_EXPECT(scheduler.usesRuntimeOwnedStacks());
        FiberStack tooSmall = FiberStack::runtimeOwned(0);
        SC_TEST_EXPECT(
            scheduler.spawn(task, tooSmall, procedure).isError(FibersResultCategory, FibersError::StorageTooSmall));
        SC_TEST_EXPECT(not task.isValid());
        SC_TEST_EXPECT(not scheduler.hasActiveFibers());
        SC_TEST_EXPECT(scheduler.spawn(task, stack, procedure));
        SC_TEST_EXPECT(scheduler.runOnce());
        SC_TEST_EXPECT(task.status() == FiberTaskStatus::Ready);
        SC_TEST_EXPECT(scheduler.readyFiberCount() == 1);
        SC_TEST_EXPECT(scheduler.enableRuntimeOwnedStacks().isError(FibersResultCategory, FibersError::InvalidState));
        FiberWorker worker;
        SC_TEST_EXPECT(
            scheduler.runOnce(worker, {&worker, 1}).isError(FibersResultCategory, FibersError::OperationUnsupported));
        FiberWorkerThread workerThread;
        FiberWorkerPool   pool;
        SC_TEST_EXPECT(pool.start(scheduler, {&worker, 1}, {&workerThread, 1})
                           .isError(FibersResultCategory, FibersError::OperationUnsupported));
        SC_TEST_EXPECT(scheduler.readyFiberCount() == 1);

        struct Attempt
        {
            FiberScheduler* scheduler;
            FiberStack*     stack;
            bool            rejected     = false;
            bool            threadExited = false;
        } attempt{&scheduler, &stack};
        Attempt* pointer = &attempt;
        Thread   thread;
        SC_TEST_EXPECT(thread.start(
            [pointer](Thread&)
            {
                struct ThreadExitProbe
                {
                    bool* marker;
                    ~ThreadExitProbe() { *marker = true; }
                };
                thread_local ThreadExitProbe cleanup{&pointer->threadExited};
                FiberTask                    other;
                FiberTask::Procedure         procedure([](FiberScheduler&) { return Result(true); });
                pointer->rejected =
                    pointer->scheduler->runNoWait().isError(FibersResultCategory,
                                                            FibersError::WrongExecutionContext) and
                    pointer->scheduler->shutdown().isError(FibersResultCategory, FibersError::WrongExecutionContext) and
                    pointer->scheduler->spawn(other, *pointer->stack, procedure)
                        .isError(FibersResultCategory, FibersError::WrongExecutionContext) and
                    not other.isValid();
            }));
        SC_TEST_EXPECT(thread.join());
        SC_TEST_EXPECT(attempt.rejected);
        SC_TEST_EXPECT(attempt.threadExited);
        SC_TEST_EXPECT(scheduler.readyFiberCount() == 1);
        SC_TEST_EXPECT(not task.isCancellationRequested());
        SC_TEST_EXPECT(scheduler.run());
        SC_TEST_EXPECT(task.isCompleted());
        SC_TEST_EXPECT(task.result());

        SC_TEST_EXPECT(scheduler.spawn(task, stack, procedure));
        SC_TEST_EXPECT(scheduler.runOnce());
        SC_TEST_EXPECT(scheduler.requestCancel(task));
        SC_TEST_EXPECT(scheduler.run());
        SC_TEST_EXPECT(task.result().isError(FibersResultCategory, FibersError::Cancelled));
        SC_TEST_EXPECT(not scheduler.hasActiveFibers());
    }

    void schedulerYield()
    {
        struct State
        {
            int steps[3] = {};
            int index    = 0;
        };

        FiberScheduler scheduler;
        FiberTask      task;
        configureScheduler(scheduler);

        char       stackMemory[64 * 1024] = {};
        FiberStack stack                  = stackForTest({stackMemory, sizeof(stackMemory)});

        State state;
        SC_TEST_EXPECT(scheduler.yield().isError(FibersResultCategory, FibersError::WrongExecutionContext));
        SC_TEST_EXPECT(scheduler.spawn(task, stack,
                                       FiberTask::Procedure(
                                           [&state](FiberScheduler& scheduler)
                                           {
                                               state.steps[state.index++] = 1;
                                               SC_TRY(scheduler.yield());
                                               state.steps[state.index++] = 2;
                                               return Result(true);
                                           })));

        SC_TEST_EXPECT(scheduler.hasReadyFibers());
        SC_TEST_EXPECT(scheduler.readyFiberCount() == 1);
        SC_TEST_EXPECT(scheduler.hasActiveFibers());
        SC_TEST_EXPECT(scheduler.runOnce());
        SC_TEST_EXPECT(task.isActive());
        SC_TEST_EXPECT(not task.isCompleted());
        SC_TEST_EXPECT(state.index == 1);
        SC_TEST_EXPECT(state.steps[0] == 1);
        SC_TEST_EXPECT(scheduler.readyFiberCount() == 1);

        SC_TEST_EXPECT(scheduler.runOnce());
        SC_TEST_EXPECT(not scheduler.hasActiveFibers());
        SC_TEST_EXPECT(scheduler.readyFiberCount() == 0);
        SC_TEST_EXPECT(task.isCompleted());
        SC_TEST_EXPECT(task.result());
        SC_TEST_EXPECT(state.index == 2);
        SC_TEST_EXPECT(state.steps[1] == 2);
    }

    void fiberJobs()
    {
        struct State
        {
            FiberJobScheduler* scheduler      = nullptr;
            FiberJob*          child          = nullptr;
            int                order[3]       = {};
            size_t             orderSize      = 0;
            bool               sawCurrentJob  = false;
            bool               canceledJobRan = false;
            bool               nestedRanJob   = false;

            Result nestedRunResult = Result(true);
        };

        FiberJobScheduler scheduler;
        FiberJob*         readyStorage[2] = {};
        FiberJob          first;
        FiberJob          second;
        FiberJob          child;
        State             state;
        state.scheduler = &scheduler;
        state.child     = &child;

        SC_TEST_EXPECT(
            scheduler.create({readyStorage, 0}).isError(FibersResultCategory, FibersError::InvalidConfiguration));
        SC_TEST_EXPECT(scheduler.create(readyStorage));
        SC_TEST_EXPECT(scheduler.create(readyStorage).isError(FibersResultCategory, FibersError::InvalidState));
        SC_TEST_EXPECT(scheduler.isOpen());
        SC_TEST_EXPECT(scheduler.capacity() == 2);

        SC_TEST_EXPECT(scheduler.spawn(
            first, FiberJob::Procedure(
                       [&state](FiberJobContext& context)
                       {
                           state.sawCurrentJob = state.scheduler->currentJob() == &context.job() and
                                                 &context.scheduler() == state.scheduler;
                           state.order[state.orderSize++] = 1;
                           SC_TRY(state.scheduler->spawn(*state.child, FiberJob::Procedure(
                                                                           [&state](FiberJobContext&)
                                                                           {
                                                                               state.order[state.orderSize++] = 3;
                                                                               return Result(true);
                                                                           })));
                           state.nestedRunResult = state.scheduler->runOne(state.nestedRanJob);
                           return Result(true);
                       })));
        SC_TEST_EXPECT(scheduler.spawn(second, FiberJob::Procedure(
                                                   [&state](FiberJobContext&)
                                                   {
                                                       state.order[state.orderSize++] = 2;
                                                       return fibersTestFailure(FibersTestFailure::ExpectedJobFailure);
                                                   })));
        SC_TEST_EXPECT(scheduler.spawn(child, FiberJob::Procedure([](FiberJobContext&) { return Result(true); }))
                           .isError(FibersResultCategory, FibersError::QueueUnavailable));
        SC_TEST_EXPECT(scheduler.close().isError(FibersResultCategory, FibersError::InvalidState));
        SC_TEST_EXPECT(scheduler.readyJobCount() == 2);
        SC_TEST_EXPECT(scheduler.activeJobCount() == 2);

        bool ranJob = false;
        SC_TEST_EXPECT(scheduler.runOne(ranJob));
        SC_TEST_EXPECT(ranJob);
        SC_TEST_EXPECT(first.isCompleted());
        SC_TEST_EXPECT(first.result());
        SC_TEST_EXPECT(state.sawCurrentJob);
        SC_TEST_EXPECT(state.nestedRunResult.isError(FibersResultCategory, FibersError::InvalidState));
        SC_TEST_EXPECT(not state.nestedRanJob);
        SC_TEST_EXPECT(scheduler.readyJobCount() == 2);
        SC_TEST_EXPECT(scheduler.run());
        SC_TEST_EXPECT(state.orderSize == 3);
        SC_TEST_EXPECT(state.order[0] == 1);
        SC_TEST_EXPECT(state.order[1] == 2);
        SC_TEST_EXPECT(state.order[2] == 3);
        SC_TEST_EXPECT(not second.result());
        SC_TEST_EXPECT(child.result());
        SC_TEST_EXPECT(not scheduler.hasActiveJobs());

        ranJob = true;
        SC_TEST_EXPECT(scheduler.runOne(ranJob));
        SC_TEST_EXPECT(not ranJob);

        FiberCancellationTokenSource cancellation;
        SC_TEST_EXPECT(scheduler.spawn(first,
                                       FiberJob::Procedure(
                                           [&state](FiberJobContext&)
                                           {
                                               state.canceledJobRan = true;
                                               return Result(true);
                                           }),
                                       cancellation.token()));
        SC_TEST_EXPECT(scheduler.requestCancel(cancellation));
        SC_TEST_EXPECT(scheduler.run());
        SC_TEST_EXPECT(not state.canceledJobRan);
        SC_TEST_EXPECT(first.isCompleted());
        SC_TEST_EXPECT(first.result().isError(FibersResultCategory, FibersError::Cancelled));

        SC_TEST_EXPECT(scheduler.spawn(first, FiberJob::Procedure(
                                                  [](FiberJobContext& context)
                                                  {
                                                      SC_TRY(context.scheduler().requestCancel(context.job()));
                                                      return context.checkCancellation();
                                                  })));
        SC_TEST_EXPECT(scheduler.run());
        SC_TEST_EXPECT(first.result().isError(FibersResultCategory, FibersError::Cancelled));

        SC_TEST_EXPECT(scheduler.spawn(first, FiberJob::Procedure([](FiberJobContext&) { return Result(true); })));
        SC_TEST_EXPECT(scheduler.shutdown());
        SC_TEST_EXPECT(first.isCompleted());
        SC_TEST_EXPECT(first.result().isError(FibersResultCategory, FibersError::Cancelled));
        SC_TEST_EXPECT(scheduler.close());
        SC_TEST_EXPECT(not scheduler.isOpen());
        SC_TEST_EXPECT(scheduler.spawn(first, FiberJob::Procedure([](FiberJobContext&) { return Result(true); }))
                           .isError(FibersResultCategory, FibersError::InvalidState));

        {
            FiberJob          batchJobs[4];
            FiberJob*         batchStorage[4] = {};
            FiberJobScheduler batchScheduler;
            int32_t           completed = 0;

            SC_TEST_EXPECT(batchScheduler.create(batchStorage));
            SC_TEST_EXPECT(
                batchScheduler
                    .spawn(Span<FiberJob>(), FiberJob::Procedure([](FiberJobContext&) { return Result(true); }))
                    .isError(FibersResultCategory, FibersError::InvalidConfiguration));
            SC_TEST_EXPECT(
                batchScheduler.spawn(batchJobs[1], FiberJob::Procedure([](FiberJobContext&) { return Result(true); })));
            SC_TEST_EXPECT(not batchScheduler.spawn(batchJobs, FiberJob::Procedure(
                                                                   [&completed](FiberJobContext&)
                                                                   {
                                                                       completed += 1;
                                                                       return Result(true);
                                                                   })));
            SC_TEST_EXPECT(not batchScheduler.spawn({batchJobs, 3}, FiberJob::Procedure(
                                                                        [&completed](FiberJobContext&)
                                                                        {
                                                                            completed += 1;
                                                                            return Result(true);
                                                                        })));
            SC_TEST_EXPECT(not batchJobs[0].isActive());
            SC_TEST_EXPECT(not batchJobs[2].isActive());
            SC_TEST_EXPECT(batchScheduler.run());

            SC_TEST_EXPECT(batchScheduler.spawn(batchJobs, FiberJob::Procedure(
                                                               [&completed](FiberJobContext&)
                                                               {
                                                                   completed += 1;
                                                                   return Result(true);
                                                               })));
            SC_TEST_EXPECT(batchScheduler.readyJobCount() == 4);
            SC_TEST_EXPECT(batchScheduler.activeJobCount() == 4);
            SC_TEST_EXPECT(batchScheduler.run());
            SC_TEST_EXPECT(completed == 4);
            for (FiberJob& job : batchJobs)
            {
                SC_TEST_EXPECT(job.result());
            }

            FiberCancellationTokenSource batchCancellation;
            SC_TEST_EXPECT(batchScheduler.spawn(batchJobs,
                                                FiberJob::Procedure(
                                                    [&completed](FiberJobContext&)
                                                    {
                                                        completed += 1;
                                                        return Result(true);
                                                    }),
                                                batchCancellation.token()));
            SC_TEST_EXPECT(batchScheduler.requestCancel(batchCancellation));
            SC_TEST_EXPECT(batchScheduler.run());
            SC_TEST_EXPECT(completed == 4);
            for (FiberJob& job : batchJobs)
            {
                SC_TEST_EXPECT(not job.result());
            }
            SC_TEST_EXPECT(batchScheduler.close());
        }
    }

    void fiberJobPool()
    {
        FiberJob          jobs[2];
        FiberJobPool      pool;
        FiberJobScheduler scheduler;
        FiberJob*         readyStorage[1] = {};
        FiberJob*         first           = nullptr;
        FiberJob*         second          = nullptr;
        size_t            completed       = 0;

        SC_TEST_EXPECT(pool.create({jobs, 0}).isError(FibersResultCategory, FibersError::InvalidConfiguration));
        SC_TEST_EXPECT(pool.create(jobs));
        SC_TEST_EXPECT(pool.create(jobs).isError(FibersResultCategory, FibersError::InvalidState));
        SC_TEST_EXPECT(scheduler.create(readyStorage));
        SC_TEST_EXPECT(pool.capacity() == 2);
        SC_TEST_EXPECT(pool.availableCount() == 2);
        SC_TEST_EXPECT(pool.retainedCount() == 0);
        SC_TEST_EXPECT(pool.owns(jobs[0]));
        SC_TEST_EXPECT(
            not scheduler.spawn(jobs[0], FiberJob::Procedure([](FiberJobContext&) { return Result(true); })));

        SC_TEST_EXPECT(pool.spawn(scheduler,
                                  FiberJob::Procedure(
                                      [&completed](FiberJobContext&)
                                      {
                                          completed += 1;
                                          return Result(true);
                                      }),
                                  first));
        SC_TEST_EXPECT(first != nullptr);
        SC_TEST_EXPECT(pool.retainedCount() == 1);
        SC_TEST_EXPECT(not pool.release(*first));
        SC_TEST_EXPECT(not pool.close());

        SC_TEST_EXPECT(
            not pool.spawn(scheduler, FiberJob::Procedure([](FiberJobContext&) { return Result(true); }), second));
        SC_TEST_EXPECT(second == nullptr);
        SC_TEST_EXPECT(pool.retainedCount() == 1);
        SC_TEST_EXPECT(pool.availableCount() == 1);

        SC_TEST_EXPECT(scheduler.run());
        SC_TEST_EXPECT(completed == 1);
        SC_TEST_EXPECT(first->result());
        SC_TEST_EXPECT(pool.release(*first));
        SC_TEST_EXPECT(pool.availableCount() == 2);

        FiberCancellationTokenSource cancellation;
        SC_TEST_EXPECT(pool.spawn(scheduler,
                                  FiberJob::Procedure(
                                      [&completed](FiberJobContext&)
                                      {
                                          completed += 1;
                                          return Result(true);
                                      }),
                                  cancellation.token(), first));
        cancellation.requestCancel();
        SC_TEST_EXPECT(scheduler.run());
        SC_TEST_EXPECT(completed == 1);
        SC_TEST_EXPECT(not first->result());
        SC_TEST_EXPECT(pool.release(*first));

        FiberJobPoolDiagnostics diagnostics;
        pool.diagnostics(diagnostics);
        SC_TEST_EXPECT(diagnostics.capacity == 2);
        SC_TEST_EXPECT(diagnostics.retainedJobs == 0);
        SC_TEST_EXPECT(diagnostics.availableJobs == 2);
        SC_TEST_EXPECT(diagnostics.peakRetainedJobs == 1);

        SC_TEST_EXPECT(pool.close());
        SC_TEST_EXPECT(not pool.isOpen());
        SC_TEST_EXPECT(not pool.owns(jobs[0]));
        SC_TEST_EXPECT(scheduler.close());
    }

    void fiberJobClass()
    {
        char                 allocatorStorage[4096];
        FiberAllocator       allocator;
        FiberAllocator       closedAllocator;
        FiberJobClass        jobClass;
        FiberJobClassOptions options;
        FiberJobPool         pool;
        FiberJobPool         secondPool;
        FiberJobScheduler    scheduler;
        FiberJob*            readyStorage[1] = {};
        FiberJob*            job             = nullptr;
        size_t               completed       = 0;

        options.maxJobs = 2;
        SC_TEST_EXPECT(
            jobClass.create(closedAllocator, options).isError(FibersResultCategory, FibersError::InvalidState));
        SC_TEST_EXPECT(allocator.createFixed(allocatorStorage));
        options.maxJobs = 0;
        SC_TEST_EXPECT(
            jobClass.create(allocator, options).isError(FibersResultCategory, FibersError::InvalidConfiguration));
        options.maxJobs = 2;
        SC_TEST_EXPECT(jobClass.create(allocator, options));
        SC_TEST_EXPECT(not jobClass.create(allocator, options));
        SC_TEST_EXPECT(jobClass.capacity() == 2);
        SC_TEST_EXPECT(scheduler.create(readyStorage));
        SC_TEST_EXPECT(pool.create(jobClass));
        SC_TEST_EXPECT(not secondPool.create(jobClass));
        SC_TEST_EXPECT(not jobClass.validateClose());
        SC_TEST_EXPECT(not jobClass.close());

        SC_TEST_EXPECT(pool.spawn(scheduler,
                                  FiberJob::Procedure(
                                      [&completed](FiberJobContext&)
                                      {
                                          completed += 1;
                                          return Result(true);
                                      }),
                                  job));
        SC_TEST_EXPECT(job != nullptr);
        SC_TEST_EXPECT(jobClass.owns(*job));
        SC_TEST_EXPECT(not pool.close());
        SC_TEST_EXPECT(scheduler.run());
        SC_TEST_EXPECT(completed == 1);
        SC_TEST_EXPECT(pool.release(*job));

        FiberJobClassDiagnostics diagnostics;
        jobClass.diagnostics(diagnostics);
        SC_TEST_EXPECT(diagnostics.capacity == 2);
        SC_TEST_EXPECT(diagnostics.bound);

        SC_TEST_EXPECT(pool.close());
        jobClass.diagnostics(diagnostics);
        SC_TEST_EXPECT(not diagnostics.bound);
        SC_TEST_EXPECT(jobClass.validateClose());
        SC_TEST_EXPECT(jobClass.close());
        SC_TEST_EXPECT(not jobClass.isOpen());
        SC_TEST_EXPECT(scheduler.close());
        SC_TEST_EXPECT(allocator.close());
    }

    void fiberJobGroup()
    {
        FiberJob          jobs[3];
        FiberJobPool      pool;
        FiberJobScheduler scheduler;
        FiberJobGroup     group(scheduler);
        FiberJob*         readyStorage[3] = {};
        FiberJob*         first           = nullptr;
        size_t            completed       = 0;

        SC_TEST_EXPECT(pool.create(jobs));
        SC_TEST_EXPECT(scheduler.create(readyStorage));
        SC_TEST_EXPECT(group.spawn(pool,
                                   FiberJob::Procedure(
                                       [&completed](FiberJobContext&)
                                       {
                                           completed += 1;
                                           return Result(true);
                                       }),
                                   &first));
        SC_TEST_EXPECT(group.spawn(
            pool,
            FiberJob::Procedure([](FiberJobContext&) { return Result::Error(ResultCategory(0x80000000u), 201u); })));
        SC_TEST_EXPECT(group.pendingCount() == 2);
        SC_TEST_EXPECT(group.jobCount() == 2);
        SC_TEST_EXPECT(group.reset().isError(FibersResultCategory, FibersError::InvalidState));
        SC_TEST_EXPECT(not pool.release(*first));
        SC_TEST_EXPECT(not scheduler.spawn(
            *first, FiberJob::Procedure([](FiberJobContext&)
                                        { return fibersTestFailure(FibersTestFailure::ExistingResultReplaced); })));

        SC_TEST_EXPECT(group.run());
        SC_TEST_EXPECT(completed == 1);
        SC_TEST_EXPECT(group.pendingCount() == 0);
        SC_TEST_EXPECT(group.countErrors() == 1);
        SC_TEST_EXPECT(
            group
                .spawn(pool, FiberJob::Procedure([](FiberJobContext&)
                                                 { return fibersTestFailure(FibersTestFailure::GroupRequiresReset); }))
                .isError(FibersResultCategory, FibersError::GroupNotReset));

        FiberJobGroupError errors[1];
        size_t             numErrors = 0;
        SC_TEST_EXPECT(
            group.collectErrors({}, numErrors).isError(FibersResultCategory, FibersError::GroupStorageTooSmall));
        SC_TEST_EXPECT(group.collectErrors(errors, numErrors));
        SC_TEST_EXPECT(numErrors == 1);
        SC_TEST_EXPECT(errors[0].job != nullptr);
        SC_TEST_EXPECT(errors[0].job->result().isError(ResultCategory(0x80000000u), 201u));
        SC_TEST_EXPECT(errors[0].result.isError(ResultCategory(0x80000000u), 201u));

        SC_TEST_EXPECT(group.reset());
        SC_TEST_EXPECT(group.jobCount() == 0);
        SC_TEST_EXPECT(pool.availableCount() == 3);

        FiberCancellationTokenSource cancellation;
        SC_TEST_EXPECT(group.spawn(pool,
                                   FiberJob::Procedure(
                                       [&completed](FiberJobContext&)
                                       {
                                           completed += 1;
                                           return Result(true);
                                       }),
                                   cancellation.token()));
        SC_TEST_EXPECT(group.requestCancel());
        SC_TEST_EXPECT(group.run());
        SC_TEST_EXPECT(completed == 1);
        SC_TEST_EXPECT(group.countErrors() == 1);
        SC_TEST_EXPECT(group.reset());

        SC_TEST_EXPECT(pool.close());
        SC_TEST_EXPECT(scheduler.close());

        {
            FiberJob          constrainedJobs[2];
            FiberJob*         constrainedReadyStorage[1] = {};
            FiberJobPool      constrainedPool;
            FiberJobScheduler constrainedScheduler;
            FiberJobGroup     constrainedGroup(constrainedScheduler);

            SC_TEST_EXPECT(constrainedPool.create(constrainedJobs));
            SC_TEST_EXPECT(constrainedScheduler.create(constrainedReadyStorage));
            SC_TEST_EXPECT(constrainedGroup.spawn(constrainedPool,
                                                  FiberJob::Procedure([](FiberJobContext&) { return Result(true); })));
            SC_TEST_EXPECT(not constrainedGroup.spawn(
                constrainedPool, FiberJob::Procedure([](FiberJobContext&) { return Result(true); })));
            SC_TEST_EXPECT(constrainedGroup.pendingCount() == 1);
            SC_TEST_EXPECT(constrainedGroup.jobCount() == 1);
            SC_TEST_EXPECT(constrainedPool.retainedCount() == 1);
            SC_TEST_EXPECT(constrainedPool.availableCount() == 1);
            SC_TEST_EXPECT(constrainedGroup.run());
            SC_TEST_EXPECT(constrainedGroup.reset());
            SC_TEST_EXPECT(constrainedPool.availableCount() == 2);
            SC_TEST_EXPECT(constrainedPool.close());
            SC_TEST_EXPECT(constrainedScheduler.close());
        }
    }

    void fiberJobRecursiveFanout()
    {
        struct State
        {
            FiberJobGroup* group    = nullptr;
            FiberJobPool*  pool     = nullptr;
            size_t         maxDepth = 0;
            size_t         nodes    = 0;
            size_t         leaves   = 0;

            Result spawn(size_t depth)
            {
                return group->spawn(*pool,
                                    FiberJob::Procedure([this, depth](FiberJobContext&) { return execute(depth); }));
            }

            Result execute(size_t depth)
            {
                nodes += 1;
                if (depth == maxDepth)
                {
                    leaves += 1;
                    return Result(true);
                }
                for (size_t child = 0; child < 3; ++child)
                {
                    SC_TRY(spawn(depth + 1));
                }
                return Result(true);
            }
        };

        {
            FiberJob          jobs[40];
            FiberJob*         readyStorage[40] = {};
            FiberJobPool      pool;
            FiberJobScheduler scheduler;
            FiberJobGroup     group(scheduler);
            State             state;
            state.group    = &group;
            state.pool     = &pool;
            state.maxDepth = 3;

            SC_TEST_EXPECT(pool.create(jobs));
            SC_TEST_EXPECT(scheduler.create(readyStorage));
            SC_TEST_EXPECT(state.spawn(0));
            SC_TEST_EXPECT(group.run());
            SC_TEST_EXPECT(state.nodes == 40);
            SC_TEST_EXPECT(state.leaves == 27);
            SC_TEST_EXPECT(group.jobCount() == 40);
            SC_TEST_EXPECT(group.countErrors() == 0);
            SC_TEST_EXPECT(group.reset());
            SC_TEST_EXPECT(pool.availableCount() == 40);
            SC_TEST_EXPECT(pool.close());
            SC_TEST_EXPECT(scheduler.close());
        }

        {
            FiberJob          jobs[2];
            FiberJob*         readyStorage[2] = {};
            FiberJobPool      pool;
            FiberJobScheduler scheduler;
            FiberJobGroup     group(scheduler);
            State             state;
            state.group    = &group;
            state.pool     = &pool;
            state.maxDepth = 1;

            SC_TEST_EXPECT(pool.create(jobs));
            SC_TEST_EXPECT(scheduler.create(readyStorage));
            SC_TEST_EXPECT(state.spawn(0));
            SC_TEST_EXPECT(group.run());
            SC_TEST_EXPECT(state.nodes == 2);
            SC_TEST_EXPECT(state.leaves == 1);
            SC_TEST_EXPECT(group.countErrors() == 1);
            SC_TEST_EXPECT(group.reset());
            SC_TEST_EXPECT(pool.availableCount() == 2);
            SC_TEST_EXPECT(pool.close());
            SC_TEST_EXPECT(scheduler.close());
        }
    }

    void fiberJobWorkerStorage()
    {
        FiberJobScheduler scheduler;
        FiberJobWorker    workers[3];
        FiberAllocator    closedAllocator;

        SC_TEST_EXPECT(not scheduler.createWorkerDeques(closedAllocator, workers, 4));

        char           allocatorStorage[1024]        = {};
        char           existingAllocatorStorage[256] = {};
        FiberAllocator allocator;
        FiberAllocator existingAllocator;
        SC_TEST_EXPECT(allocator.createFixed(allocatorStorage));
        SC_TEST_EXPECT(existingAllocator.createFixed(existingAllocatorStorage));
        SC_TEST_EXPECT(not scheduler.createWorkerDeques(allocator, {}, 4));
        SC_TEST_EXPECT(not scheduler.createWorkerDeques(allocator, workers, 0));

        SC_TEST_EXPECT(scheduler.createWorkerDeques(existingAllocator, {workers + 1, 1}, 4));
        SC_TEST_EXPECT(existingAllocator.used() != 0);
        SC_TEST_EXPECT(not scheduler.createWorkerDeques(allocator, workers, 4));
        SC_TEST_EXPECT(allocator.used() == 0);

        FiberJobWorkerDiagnostics diagnostics;
        scheduler.workerDiagnostics(workers[0], diagnostics);
        SC_TEST_EXPECT(diagnostics.dequeCapacity == 0);
        SC_TEST_EXPECT(diagnostics.readyJobs == 0);
        scheduler.workerDiagnostics(workers[1], diagnostics);
        SC_TEST_EXPECT(diagnostics.dequeCapacity == 4);
        SC_TEST_EXPECT(diagnostics.readyJobs == 0);
        scheduler.workerDiagnostics(workers[2], diagnostics);
        SC_TEST_EXPECT(diagnostics.dequeCapacity == 0);
        SC_TEST_EXPECT(diagnostics.readyJobs == 0);

        scheduler.releaseWorkerDeques({workers + 1, 1});
        SC_TEST_EXPECT(existingAllocator.used() == 0);
        SC_TEST_EXPECT(scheduler.createWorkerDeques(allocator, workers, 4));
        SC_TEST_EXPECT(allocator.used() != 0);
        for (FiberJobWorker& worker : workers)
        {
            SC_TEST_EXPECT(not worker.isActive());
            SC_TEST_EXPECT(worker.scheduler() == nullptr);
            SC_TEST_EXPECT(worker.runningJob() == nullptr);
            scheduler.workerDiagnostics(worker, diagnostics);
            SC_TEST_EXPECT(diagnostics.dequeCapacity == 4);
            SC_TEST_EXPECT(diagnostics.readyJobs == 0);
            SC_TEST_EXPECT(diagnostics.readyPeakJobs == 0);
        }
        scheduler.releaseWorkerDeques(workers);
        SC_TEST_EXPECT(allocator.used() == 0);
        SC_TEST_EXPECT(allocator.close());
        SC_TEST_EXPECT(existingAllocator.close());

        alignas(64) char misalignedStorage[257] = {};
        SC_TEST_EXPECT(allocator.createFixed({misalignedStorage + 1, 256}));
        void* alignedAllocation = allocator.allocate(nullptr, 32, 64);
        SC_TEST_EXPECT(alignedAllocation != nullptr);
        if (alignedAllocation != nullptr)
        {
            SC_TEST_EXPECT((reinterpret_cast<size_t>(alignedAllocation) & 63) == 0);
            char* bytes = static_cast<char*>(alignedAllocation);
            bytes[0]    = 11;
            bytes[31]   = 22;
            SC_TEST_EXPECT(bytes[0] == 11 and bytes[31] == 22);
            allocator.release(alignedAllocation);
        }
        SC_TEST_EXPECT(allocator.used() == 0);
        SC_TEST_EXPECT(allocator.close());
    }

    void fiberJobWorkerStealing()
    {
        struct State
        {
            FiberJobScheduler* scheduler = nullptr;
            FiberJobWorker*    owner     = nullptr;
            FiberJob*          parent    = nullptr;
            FiberJob*          children  = nullptr;
            size_t             completed = 0;
            bool               sawOwner  = false;

            Result spawnChildren()
            {
                sawOwner = scheduler->currentJob() == parent and owner->runningJob() == parent and owner->isActive();
                State* state = this;
                return scheduler->spawn({children, 3}, FiberJob::Procedure(
                                                           [state](FiberJobContext&)
                                                           {
                                                               state->completed += 1;
                                                               return Result(true);
                                                           }));
            }
        };

        FiberJob          jobs[4];
        FiberJob*         readyStorage[1] = {};
        FiberJobScheduler scheduler;
        FiberJobWorker    workers[2];
        char              allocatorStorage[1024] = {};
        FiberAllocator    allocator;
        State             state;
        state.scheduler = &scheduler;
        state.owner     = &workers[0];
        state.parent    = &jobs[0];
        state.children  = &jobs[1];

        SC_TEST_EXPECT(allocator.createFixed(allocatorStorage));
        SC_TEST_EXPECT(scheduler.create(readyStorage));
        SC_TEST_EXPECT(scheduler.createWorkerDeques(allocator, workers, 4));
        State* statePointer = &state;
        SC_TEST_EXPECT(scheduler.spawn(
            jobs[0], FiberJob::Procedure([statePointer](FiberJobContext&) { return statePointer->spawnChildren(); })));

        bool ranJob = false;
        SC_TEST_EXPECT(scheduler.runOne(workers[0], workers, ranJob));
        SC_TEST_EXPECT(ranJob);
        SC_TEST_EXPECT(state.sawOwner);
        SC_TEST_EXPECT(state.completed == 0);
        SC_TEST_EXPECT(scheduler.readyJobCount() == 3);
        SC_TEST_EXPECT(not scheduler.run());
        SC_TEST_EXPECT(scheduler.readyJobCount() == 3);

        FiberJobWorkerDiagnostics ownerDiagnostics;
        scheduler.workerDiagnostics(workers[0], ownerDiagnostics);
        SC_TEST_EXPECT(ownerDiagnostics.readyJobs == 3);
        SC_TEST_EXPECT(ownerDiagnostics.readyPeakJobs == 3);

        ranJob = false;
        SC_TEST_EXPECT(scheduler.runOne(workers[1], workers, ranJob));
        SC_TEST_EXPECT(ranJob);
        SC_TEST_EXPECT(state.completed == 1);

        FiberJobWorkerDiagnostics thiefDiagnostics;
        scheduler.workerDiagnostics(workers[1], thiefDiagnostics);
        SC_TEST_EXPECT(thiefDiagnostics.stealAttempts == 1);
        SC_TEST_EXPECT(thiefDiagnostics.stolenJobs == 1);
        SC_TEST_EXPECT(thiefDiagnostics.failedSteals == 0);

        SC_TEST_EXPECT(scheduler.run(workers[0], workers));
        SC_TEST_EXPECT(state.completed == 3);
        SC_TEST_EXPECT(not scheduler.hasReadyJobs());
        SC_TEST_EXPECT(not scheduler.hasActiveJobs());
        scheduler.releaseWorkerDeques(workers);
        SC_TEST_EXPECT(allocator.used() == 0);
        SC_TEST_EXPECT(scheduler.close());
        SC_TEST_EXPECT(allocator.close());
    }

    void fiberJobConcurrentStealing()
    {
        static constexpr size_t NumWorkers  = 4;
        static constexpr size_t NumChildren = 64;

        struct State
        {
            FiberJobScheduler* scheduler       = nullptr;
            FiberJobWorker*    workers         = nullptr;
            FiberJob*          children        = nullptr;
            Atomic<int32_t>*   runCounts       = nullptr;
            bool*              workerSucceeded = nullptr;
            Atomic<int32_t>    started;
            Atomic<int32_t>    completed;
            Atomic<int32_t>    barrierWaiters;
            Atomic<int32_t>    workersLaunched;
            Atomic<int32_t>    workersExited;
            Atomic<int32_t>    workersFailed;
            Atomic<int32_t>    phase;
            Atomic<int32_t>    joiningWorker{-1};

            Result spawnChildren()
            {
                for (size_t index = 0; index < NumChildren; ++index)
                {
                    State* state = this;
                    SC_TRY(scheduler->spawn(children[index], FiberJob::Procedure(
                                                                 [state, index](FiberJobContext&)
                                                                 {
                                                                     const int32_t ticket = state->started.fetch_add(1);
                                                                     if (ticket < static_cast<int32_t>(NumWorkers))
                                                                     {
                                                                         state->barrierWaiters.fetch_add(1);
                                                                         while (state->started.load() <
                                                                                static_cast<int32_t>(NumWorkers))
                                                                         {}
                                                                         state->barrierWaiters.fetch_sub(1);
                                                                     }
                                                                     state->runCounts[index].fetch_add(1);
                                                                     state->completed.fetch_add(1);
                                                                     return Result(true);
                                                                 })));
                }
                return Result(true);
            }
        };

        FiberJob          jobs[NumChildren + 1];
        FiberJob*         readyStorage[1] = {};
        FiberJobScheduler scheduler;
        FiberJobWorker    workers[NumWorkers];
        Thread            threads[NumWorkers];
        char              allocatorStorage[NumWorkers * NumChildren * sizeof(FiberJob*) + 4096] = {};
        FiberAllocator    allocator;
        Atomic<int32_t>   runCounts[NumChildren];
        bool              workerSucceeded[NumWorkers] = {true, true, true, true};
        State             state;
        state.scheduler       = &scheduler;
        state.workers         = workers;
        state.children        = &jobs[1];
        state.runCounts       = runCounts;
        state.workerSucceeded = workerSucceeded;

        struct Watchdog
        {
            Atomic<bool> finished;
            Thread       thread;

            ~Watchdog()
            {
                finished.store(true);
                if (thread.wasStarted())
                {
                    (void)thread.join();
                }
            }
        } watchdog;
        State*    statePointer    = &state;
        Watchdog* watchdogPointer = &watchdog;
        SC_TEST_EXPECT(watchdog.thread.start(
            [statePointer, watchdogPointer](Thread&)
            {
                const Time::Monotonic started = Time::Monotonic::now();
                while (not watchdogPointer->finished.load())
                {
                    if (Time::Monotonic::now().getMonotonicMilliseconds() - started.getMonotonicMilliseconds() > 30000)
                    {
                        const char* phases[] = {"setup", "worker launch", "worker join", "verification", "cleanup"};
                        fprintf(stderr,
                                "FibersTest concurrent stealing exceeded 30 seconds; last observed phase=%s "
                                "joiningWorker=%d workersLaunched=%d workersExited=%d workersFailed=%d "
                                "jobsStarted=%d jobsCompleted=%d barrierWaiters=%d\n",
                                phases[statePointer->phase.load()], statePointer->joiningWorker.load(),
                                statePointer->workersLaunched.load(), statePointer->workersExited.load(),
                                statePointer->workersFailed.load(), statePointer->started.load(),
                                statePointer->completed.load(), statePointer->barrierWaiters.load());
                        fflush(stderr);
                        abort();
                    }
                    Thread::Sleep(10);
                }
            }));
        if (not watchdog.thread.wasStarted())
        {
            return;
        }

        for (Atomic<int32_t>& runCount : runCounts)
        {
            runCount.store(0);
        }
        SC_TEST_EXPECT(allocator.createFixed(allocatorStorage));
        SC_TEST_EXPECT(scheduler.create(readyStorage));
        SC_TEST_EXPECT(scheduler.createWorkerDeques(allocator, workers, NumChildren));
        SC_TEST_EXPECT(scheduler.spawn(
            jobs[0], FiberJob::Procedure([statePointer](FiberJobContext&) { return statePointer->spawnChildren(); })));

        state.phase.store(1);
        for (size_t index = 0; index < NumWorkers; ++index)
        {
            State* threadState = &state;
            SC_TEST_EXPECT(threads[index].start(
                [threadState, index](Thread&)
                {
                    while (threadState->scheduler->hasActiveJobs())
                    {
                        bool   ranJob = false;
                        Result result = threadState->scheduler->runOne(threadState->workers[index],
                                                                       {threadState->workers, NumWorkers}, ranJob);
                        if (not result)
                        {
                            threadState->workerSucceeded[index] = false;
                            threadState->workersFailed.fetch_add(1);
                            threadState->workersExited.fetch_add(1);
                            return;
                        }
                    }
                    threadState->workersExited.fetch_add(1);
                }));
            if (threads[index].wasStarted())
            {
                state.workersLaunched.fetch_add(1);
            }
        }
        state.phase.store(2);
        for (size_t index = 0; index < NumWorkers; ++index)
        {
            state.joiningWorker.store(static_cast<int32_t>(index));
            SC_TEST_EXPECT(threads[index].join());
            SC_TEST_EXPECT(workerSucceeded[index]);
        }

        state.joiningWorker.store(-1);
        state.phase.store(3);
        SC_TEST_EXPECT(state.started.load() == static_cast<int32_t>(NumChildren));
        SC_TEST_EXPECT(state.completed.load() == static_cast<int32_t>(NumChildren));
        for (Atomic<int32_t>& runCount : runCounts)
        {
            SC_TEST_EXPECT(runCount.load() == 1);
        }
        size_t stolenJobs = 0;
        for (FiberJobWorker& worker : workers)
        {
            FiberJobWorkerDiagnostics diagnostics;
            scheduler.workerDiagnostics(worker, diagnostics);
            stolenJobs += diagnostics.stolenJobs;
        }
        SC_TEST_EXPECT(stolenJobs > 0);
        SC_TEST_EXPECT(not scheduler.hasReadyJobs());
        SC_TEST_EXPECT(not scheduler.hasActiveJobs());
        state.phase.store(4);
        scheduler.releaseWorkerDeques(workers);
        SC_TEST_EXPECT(scheduler.close());
        SC_TEST_EXPECT(allocator.close());
    }

    void fiberJobWorkerPool()
    {
        struct Watchdog
        {
            Atomic<bool>    finished;
            Atomic<int32_t> phase;
            Thread          thread;

            ~Watchdog()
            {
                finished.store(true);
                if (thread.wasStarted())
                {
                    (void)thread.join();
                }
            }
        } watchdog;
        Watchdog*    watchdogPointer = &watchdog;
        const Result watchdogStarted = watchdog.thread.start(
            [watchdogPointer](Thread&)
            {
                const Time::Monotonic started = Time::Monotonic::now();
                while (not watchdogPointer->finished.load())
                {
                    if (Time::Monotonic::now().getMonotonicMilliseconds() - started.getMonotonicMilliseconds() > 30000)
                    {
                        const char* phases[] = {"scalar fanout",         "batch publication",
                                                "scalar publication",    "cancellation",
                                                "request stop",          "parked worker completion",
                                                "persistent pool waves", "batch publication race"};
                        fprintf(stderr, "FibersTest worker pool exceeded 30 seconds; active subcase: %s\n",
                                phases[watchdogPointer->phase.load()]);
                        fflush(stderr);
                        abort();
                    }
                    Thread::Sleep(10);
                }
            });
        SC_TEST_EXPECT(watchdogStarted);
        if (not watchdogStarted)
        {
            return;
        }

        static constexpr size_t NumWorkers  = 4;
        static constexpr size_t NumChildren = 64;

        struct State
        {
            FiberJobScheduler* scheduler = nullptr;
            FiberJob*          children  = nullptr;
            Atomic<int32_t>    started;
            Atomic<int32_t>    completed;

            Result spawnChildren()
            {
                for (size_t index = 0; index < NumChildren; ++index)
                {
                    State* state = this;
                    SC_TRY(scheduler->spawn(children[index], FiberJob::Procedure(
                                                                 [state](FiberJobContext&)
                                                                 {
                                                                     const int32_t ticket = state->started.fetch_add(1);
                                                                     if (ticket < static_cast<int32_t>(NumWorkers))
                                                                     {
                                                                         while (state->started.load() <
                                                                                static_cast<int32_t>(NumWorkers))
                                                                         {}
                                                                     }
                                                                     state->completed.fetch_add(1);
                                                                     return Result(true);
                                                                 })));
                }
                return Result(true);
            }
        };

        runIndependentScenario(
            [&]
            {
                FiberJob                  jobs[NumChildren + 1];
                FiberJob*                 readyStorage[1] = {};
                FiberJobScheduler         scheduler;
                FiberJobWorker            workers[NumWorkers];
                FiberJobWorkerThread      threads[NumWorkers];
                FiberJobWorkerPool        workerPool;
                FiberJobWorkerPoolOptions options;
                char                      allocatorStorage[NumWorkers * NumChildren * sizeof(FiberJob*) + 4096] = {};
                FiberAllocator            allocator;
                State                     state;
                state.scheduler                = &scheduler;
                state.children                 = &jobs[1];
                options.dequeAllocator         = &allocator;
                options.dequeCapacityPerWorker = NumChildren;

                SC_TEST_EXPECT(allocator.createFixed(allocatorStorage));
                SC_TEST_EXPECT(scheduler.create(readyStorage));
                SC_TEST_EXPECT(workerPool.start(scheduler, {}, threads, options)
                                   .isError(FibersResultCategory, FibersError::InvalidConfiguration));
                State* statePointer = &state;
                SC_TEST_EXPECT(scheduler.spawn(
                    jobs[0],
                    FiberJob::Procedure([statePointer](FiberJobContext&) { return statePointer->spawnChildren(); })));
                SC_TEST_EXPECT(workerPool.start(scheduler, workers, threads, options));
                SC_TEST_EXPECT(workerPool.isRunning());
                SC_TEST_EXPECT(workerPool.workerCount() == NumWorkers);
                SC_TEST_EXPECT(workerPool.join());
                SC_TEST_EXPECT(not workerPool.isRunning());
                SC_TEST_EXPECT(state.started.load() == static_cast<int32_t>(NumChildren));
                SC_TEST_EXPECT(state.completed.load() == static_cast<int32_t>(NumChildren));
                SC_TEST_EXPECT(not scheduler.hasActiveJobs());
                size_t executedJobs = 0;
                size_t claimedJobs  = 0;
                for (FiberJobWorker& worker : workers)
                {
                    FiberJobWorkerDiagnostics diagnostics;
                    scheduler.workerDiagnostics(worker, diagnostics);
                    executedJobs += diagnostics.executedJobs;
                    claimedJobs += diagnostics.claimedJobs;
                    SC_TEST_EXPECT(diagnostics.dequeCapacity == NumChildren);
                }
                SC_TEST_EXPECT(executedJobs == NumChildren + 1);
                SC_TEST_EXPECT(claimedJobs > 0);
                SC_TEST_EXPECT(allocator.used() == 0);
                SC_TEST_EXPECT(scheduler.close());
                SC_TEST_EXPECT(allocator.close());
            });

        runIndependentScenario(
            [&]
            {
                watchdog.phase.store(1);
                static constexpr size_t BatchWorkers  = 2;
                static constexpr size_t BatchChildren = 8;

                struct BatchState
                {
                    FiberJobScheduler* scheduler = nullptr;
                    FiberJob*          children  = nullptr;
                    Atomic<int32_t>    started;
                    Atomic<int32_t>    completed;
                    Atomic<bool>       parentEntered;
                    Atomic<bool>       publishBatch;

                    Result spawnChildren()
                    {
                        parentEntered.store(true);
                        while (not publishBatch.load()) {}
                        BatchState* state = this;
                        return scheduler->spawn({children, BatchChildren},
                                                FiberJob::Procedure(
                                                    [state](FiberJobContext&)
                                                    {
                                                        const int32_t ticket = state->started.fetch_add(1);
                                                        if (ticket == 0)
                                                        {
                                                            while (state->started.load() <
                                                                   static_cast<int32_t>(BatchWorkers))
                                                            {}
                                                        }
                                                        state->completed.fetch_add(1);
                                                        return Result(true);
                                                    }));
                    }
                };

                FiberJob                  jobs[BatchChildren + 1];
                FiberJob*                 readyStorage[1] = {};
                FiberJobScheduler         scheduler;
                FiberJobWorker            workers[BatchWorkers];
                FiberJobWorkerThread      threads[BatchWorkers];
                FiberJobWorkerPool        workerPool;
                FiberJobWorkerPoolOptions options;
                char                      allocatorStorage[2048] = {};
                FiberAllocator            allocator;
                BatchState                state;
                state.scheduler                = &scheduler;
                state.children                 = &jobs[1];
                options.dequeAllocator         = &allocator;
                options.dequeCapacityPerWorker = BatchChildren;
                options.idleSpinAttempts       = 0;

                SC_TEST_EXPECT(allocator.createFixed(allocatorStorage));
                SC_TEST_EXPECT(scheduler.create(readyStorage));
                BatchState* statePointer = &state;
                SC_TEST_EXPECT(scheduler.spawn(
                    jobs[0],
                    FiberJob::Procedure([statePointer](FiberJobContext&) { return statePointer->spawnChildren(); })));
                SC_TEST_EXPECT(workerPool.start(scheduler, workers, threads, options));
                while (not state.parentEntered.load()) {}
                while (workerPool.parkedWorkerCount() != 1) {}
                state.publishBatch.store(true);
                SC_TEST_EXPECT(workerPool.join());
                SC_TEST_EXPECT(state.started.load() == static_cast<int32_t>(BatchChildren));
                SC_TEST_EXPECT(state.completed.load() == static_cast<int32_t>(BatchChildren));
                SC_TEST_EXPECT(not scheduler.hasActiveJobs());
                SC_TEST_EXPECT(allocator.used() == 0);
                SC_TEST_EXPECT(scheduler.close());
                SC_TEST_EXPECT(allocator.close());
            });

        runIndependentScenario(
            [&]
            {
                watchdog.phase.store(2);
                static constexpr size_t SingleWorkers  = 2;
                static constexpr size_t SingleChildren = 8;

                struct SingleState
                {
                    FiberJobScheduler* scheduler = nullptr;
                    FiberJob*          children  = nullptr;
                    Atomic<int32_t>    started;
                    Atomic<int32_t>    completed;
                    Atomic<bool>       parentEntered;
                    Atomic<bool>       publishChildren;
                    Atomic<bool>       childrenPublished;

                    Result spawnChildren()
                    {
                        parentEntered.store(true);
                        while (not publishChildren.load()) {}
                        SingleState* state = this;
                        for (size_t index = 0; index < SingleChildren; ++index)
                        {
                            SC_TRY(scheduler->spawn(children[index],
                                                    FiberJob::Procedure(
                                                        [state](FiberJobContext&)
                                                        {
                                                            const int32_t ticket = state->started.fetch_add(1);
                                                            if (ticket == 0)
                                                            {
                                                                while (not state->childrenPublished.load()) {}
                                                            }
                                                            state->completed.fetch_add(1);
                                                            return Result(true);
                                                        })));
                        }
                        childrenPublished.store(true);
                        return Result(true);
                    }
                };

                FiberJob                  jobs[SingleChildren + 1];
                FiberJob*                 readyStorage[1] = {};
                FiberJobScheduler         scheduler;
                FiberJobWorker            workers[SingleWorkers];
                FiberJobWorkerThread      threads[SingleWorkers];
                FiberJobWorkerPool        workerPool;
                FiberJobWorkerPoolOptions options;
                char                      allocatorStorage[2048] = {};
                FiberAllocator            allocator;
                SingleState               state;
                state.scheduler                = &scheduler;
                state.children                 = &jobs[1];
                options.dequeAllocator         = &allocator;
                options.dequeCapacityPerWorker = SingleChildren;
                options.idleSpinAttempts       = 0;

                SC_TEST_EXPECT(allocator.createFixed(allocatorStorage));
                SC_TEST_EXPECT(scheduler.create(readyStorage));
                SingleState* statePointer = &state;
                SC_TEST_EXPECT(scheduler.spawn(
                    jobs[0],
                    FiberJob::Procedure([statePointer](FiberJobContext&) { return statePointer->spawnChildren(); })));
                SC_TEST_EXPECT(workerPool.start(scheduler, workers, threads, options));
                while (not state.parentEntered.load()) {}
                while (workerPool.parkedWorkerCount() != 1) {}
                state.publishChildren.store(true);
                SC_TEST_EXPECT(workerPool.join());
                SC_TEST_EXPECT(state.started.load() == static_cast<int32_t>(SingleChildren));
                SC_TEST_EXPECT(state.completed.load() == static_cast<int32_t>(SingleChildren));
                SC_TEST_EXPECT(not scheduler.hasActiveJobs());
                SC_TEST_EXPECT(allocator.used() == 0);
                SC_TEST_EXPECT(scheduler.close());
                SC_TEST_EXPECT(allocator.close());
            });

        runIndependentScenario(
            [&]
            {
                watchdog.phase.store(3);
                static constexpr size_t CancelWorkers = 2;
                static constexpr size_t CancelJobs    = 64;

                struct CancelState
                {
                    Atomic<int32_t> invoked;
                    Atomic<int32_t> entered;
                    Atomic<bool>    release;
                };

                FiberJob                  jobs[CancelJobs];
                FiberJob*                 readyStorage[CancelJobs] = {};
                FiberJobScheduler         scheduler;
                FiberJobWorker            workers[CancelWorkers];
                FiberJobWorkerThread      threads[CancelWorkers];
                FiberJobWorkerPool        workerPool;
                FiberJobWorkerPoolOptions options;
                char                      allocatorStorage[CancelWorkers * CancelJobs * sizeof(FiberJob*) + 4096] = {};
                FiberAllocator            allocator;
                CancelState               state;
                options.dequeAllocator         = &allocator;
                options.dequeCapacityPerWorker = CancelJobs;

                SC_TEST_EXPECT(allocator.createFixed(allocatorStorage));
                SC_TEST_EXPECT(scheduler.create(readyStorage));
                for (FiberJob& job : jobs)
                {
                    SC_TEST_EXPECT(scheduler.spawn(job, FiberJob::Procedure(
                                                            [&state](FiberJobContext& context)
                                                            {
                                                                const int32_t ticket = state.invoked.fetch_add(1);
                                                                if (ticket < static_cast<int32_t>(CancelWorkers))
                                                                {
                                                                    state.entered.fetch_add(1);
                                                                    while (not state.release.load()) {}
                                                                }
                                                                return context.checkCancellation();
                                                            })));
                }
                SC_TEST_EXPECT(workerPool.start(scheduler, workers, threads, options));
                while (state.entered.load() != static_cast<int32_t>(CancelWorkers)) {}
                SC_TEST_EXPECT(scheduler.readyJobCount() == CancelJobs - CancelWorkers);
                SC_TEST_EXPECT(scheduler.activeJobCount() == CancelJobs);
                SC_TEST_EXPECT(scheduler.requestCancelAll());
                state.release.store(true);
                SC_TEST_EXPECT(workerPool.join());
                SC_TEST_EXPECT(state.invoked.load() == static_cast<int32_t>(CancelWorkers));
                SC_TEST_EXPECT(not scheduler.hasReadyJobs());
                SC_TEST_EXPECT(not scheduler.hasActiveJobs());
                size_t claimBatchPeak = 0;
                for (FiberJobWorker& worker : workers)
                {
                    FiberJobWorkerDiagnostics diagnostics;
                    scheduler.workerDiagnostics(worker, diagnostics);
                    if (diagnostics.claimBatchPeak > claimBatchPeak)
                    {
                        claimBatchPeak = diagnostics.claimBatchPeak;
                    }
                }
                SC_TEST_EXPECT(claimBatchPeak > 1);
                for (FiberJob& job : jobs)
                {
                    SC_TEST_EXPECT(job.isCompleted());
                    SC_TEST_EXPECT(not job.result());
                }
                SC_TEST_EXPECT(allocator.used() == 0);
                SC_TEST_EXPECT(scheduler.close());
                SC_TEST_EXPECT(allocator.close());
            });

        runIndependentScenario(
            [&]
            {
                struct StopState
                {
                    Atomic<int32_t> invoked;
                };
                watchdog.phase.store(4);

                static constexpr size_t StopJobs = 4;

                FiberJob                  jobs[StopJobs];
                FiberJob*                 readyStorage[StopJobs] = {};
                FiberJobScheduler         scheduler;
                FiberJobWorker            worker;
                FiberJobWorkerThread      thread;
                FiberJobWorkerPool        workerPool;
                FiberJobWorkerPoolOptions options;
                char                      allocatorStorage[1024] = {};
                FiberAllocator            allocator;
                StopState                 stopState;
                options.dequeAllocator         = &allocator;
                options.dequeCapacityPerWorker = StopJobs;

                SC_TEST_EXPECT(allocator.createFixed(allocatorStorage));
                SC_TEST_EXPECT(scheduler.create(readyStorage));
                SC_TEST_EXPECT(scheduler.spawn(jobs, FiberJob::Procedure(
                                                         [&stopState](FiberJobContext& context)
                                                         {
                                                             stopState.invoked.fetch_add(1);
                                                             while (not context.isCancellationRequested()) {}
                                                             return context.checkCancellation();
                                                         })));
                SC_TEST_EXPECT(workerPool.start(scheduler, {worker}, {thread}, options));
                while (stopState.invoked.load() == 0) {}
                SC_TEST_EXPECT(workerPool.requestStop());
                SC_TEST_EXPECT(workerPool.join());
                SC_TEST_EXPECT(stopState.invoked.load() == 1);
                for (FiberJob& job : jobs)
                {
                    SC_TEST_EXPECT(job.isCompleted());
                    SC_TEST_EXPECT(not job.result());
                }
                SC_TEST_EXPECT(allocator.used() == 0);
                SC_TEST_EXPECT(scheduler.close());
                SC_TEST_EXPECT(allocator.close());
            });

        runIndependentScenario(
            [&]
            {
                struct ParkState
                {
                    Atomic<bool> entered;
                    Atomic<bool> release;
                };
                watchdog.phase.store(5);

                FiberJob                  job;
                FiberJob*                 readyStorage[1] = {};
                FiberJobScheduler         scheduler;
                FiberJobWorker            workers[2];
                FiberJobWorkerThread      threads[2];
                FiberJobWorkerPool        workerPool;
                FiberJobWorkerPoolOptions options;
                char                      allocatorStorage[1024] = {};
                FiberAllocator            allocator;
                ParkState                 parkState;
                options.dequeAllocator         = &allocator;
                options.dequeCapacityPerWorker = 1;
                options.idleSpinAttempts       = 0;

                SC_TEST_EXPECT(allocator.createFixed(allocatorStorage));
                SC_TEST_EXPECT(scheduler.create(readyStorage));
                SC_TEST_EXPECT(scheduler.spawn(job, FiberJob::Procedure(
                                                        [&parkState](FiberJobContext&)
                                                        {
                                                            parkState.entered.store(true);
                                                            while (not parkState.release.load()) {}
                                                            return Result(true);
                                                        })));
                SC_TEST_EXPECT(workerPool.start(scheduler, workers, threads, options));
                while (not parkState.entered.load()) {}
                while (workerPool.parkedWorkerCount() == 0) {}
                parkState.release.store(true);
                SC_TEST_EXPECT(workerPool.join());
                SC_TEST_EXPECT(job.result());
                SC_TEST_EXPECT(allocator.used() == 0);
                SC_TEST_EXPECT(scheduler.close());
                SC_TEST_EXPECT(allocator.close());
            });

        runIndependentScenario(
            [&]
            {
                watchdog.phase.store(6);
                static constexpr size_t PersistentWorkers = 2;
                static constexpr size_t PersistentJobs    = 8;

                struct PersistentState
                {
                    Atomic<int32_t> completed;
                };

                FiberJob                  jobs[PersistentJobs];
                FiberJob*                 readyStorage[PersistentJobs] = {};
                FiberJobScheduler         scheduler;
                FiberJobWorker            workers[PersistentWorkers];
                FiberJobWorkerThread      threads[PersistentWorkers];
                FiberJobWorkerPool        workerPool;
                FiberJobWorkerPoolOptions options;
                char                      allocatorStorage[4096] = {};
                FiberAllocator            allocator;
                PersistentState           state;
                options.dequeAllocator         = &allocator;
                options.dequeCapacityPerWorker = PersistentJobs;
                options.idleSpinAttempts       = 0;
                options.keepAliveWhenIdle      = true;

                SC_TEST_EXPECT(allocator.createFixed(allocatorStorage));
                SC_TEST_EXPECT(scheduler.create(readyStorage));
                SC_TEST_EXPECT(workerPool.start(scheduler, workers, threads, options));
                while (workerPool.parkedWorkerCount() != PersistentWorkers) {}

                for (size_t wave = 0; wave < 2; ++wave)
                {
                    SC_TEST_EXPECT(scheduler.spawn(jobs, FiberJob::Procedure(
                                                             [&state](FiberJobContext&)
                                                             {
                                                                 state.completed.fetch_add(1);
                                                                 return Result(true);
                                                             })));
                    SC_TEST_EXPECT(workerPool.waitIdle());
                    SC_TEST_EXPECT(state.completed.load() == static_cast<int32_t>((wave + 1) * PersistentJobs));
                    SC_TEST_EXPECT(workerPool.isRunning());
                }

                SC_TEST_EXPECT(workerPool.join().isError(FibersResultCategory, FibersError::InvalidState));
                SC_TEST_EXPECT(workerPool.isRunning());
                SC_TEST_EXPECT(workerPool.requestStop());
                SC_TEST_EXPECT(workerPool.join());
                SC_TEST_EXPECT(not workerPool.isRunning());
                SC_TEST_EXPECT(workerPool.waitIdle().isError(FibersResultCategory, FibersError::InvalidState));
                SC_TEST_EXPECT(allocator.used() == 0);
                SC_TEST_EXPECT(scheduler.close());
                SC_TEST_EXPECT(allocator.close());
            });

        runIndependentScenario(
            [&]
            {
                watchdog.phase.store(7);
                static constexpr size_t RaceWorkers  = 4;
                static constexpr size_t RaceChildren = 16;
                static constexpr size_t RaceWaves    = 128;

                struct RaceState
                {
                    FiberJobScheduler* scheduler = nullptr;
                    FiberJob*          children  = nullptr;
                    Atomic<int32_t>    completed;
                    Atomic<bool>       batchesPublished;

                    Result spawnBatches()
                    {
                        RaceState* state = this;
                        SC_TRY(scheduler->spawn({children, RaceChildren / 2},
                                                FiberJob::Procedure(
                                                    [state](FiberJobContext&)
                                                    {
                                                        while (not state->batchesPublished.load()) {}
                                                        state->completed.fetch_add(1);
                                                        return Result(true);
                                                    })));
                        SC_TRY(scheduler->spawn({children + RaceChildren / 2, RaceChildren / 2},
                                                FiberJob::Procedure(
                                                    [state](FiberJobContext&)
                                                    {
                                                        while (not state->batchesPublished.load()) {}
                                                        state->completed.fetch_add(1);
                                                        return Result(true);
                                                    })));
                        batchesPublished.store(true);
                        return Result(true);
                    }
                };

                FiberJob                  root;
                FiberJob                  children[RaceChildren];
                FiberJob*                 readyStorage[1] = {};
                FiberJobScheduler         scheduler;
                FiberJobWorker            workers[RaceWorkers];
                FiberJobWorkerThread      threads[RaceWorkers];
                FiberJobWorkerPool        workerPool;
                FiberJobWorkerPoolOptions options;
                char                      allocatorStorage[RaceWorkers * RaceChildren * sizeof(FiberJob*) + 4096] = {};
                FiberAllocator            allocator;
                RaceState                 state;
                state.scheduler                = &scheduler;
                state.children                 = children;
                options.dequeAllocator         = &allocator;
                options.dequeCapacityPerWorker = RaceChildren;
                options.idleSpinAttempts       = 0;
                options.keepAliveWhenIdle      = true;

                SC_TEST_EXPECT(allocator.createFixed(allocatorStorage));
                SC_TEST_EXPECT(scheduler.create(readyStorage));
                SC_TEST_EXPECT(workerPool.start(scheduler, workers, threads, options));
                for (size_t wave = 0; wave < RaceWaves; ++wave)
                {
                    state.batchesPublished.store(false);
                    RaceState* statePointer = &state;
                    SC_TEST_EXPECT(
                        scheduler.spawn(root, FiberJob::Procedure([statePointer](FiberJobContext&)
                                                                  { return statePointer->spawnBatches(); })));
                    SC_TEST_EXPECT(workerPool.waitIdle());
                    SC_TEST_EXPECT(state.completed.load() == static_cast<int32_t>((wave + 1) * RaceChildren));
                    SC_TEST_EXPECT(root.result());
                    for (FiberJob& child : children)
                    {
                        SC_TEST_EXPECT(child.result());
                    }
                }

                SC_TEST_EXPECT(workerPool.requestStop());
                SC_TEST_EXPECT(workerPool.join());
                SC_TEST_EXPECT(not scheduler.hasActiveJobs());
                SC_TEST_EXPECT(allocator.used() == 0);
                SC_TEST_EXPECT(scheduler.close());
                SC_TEST_EXPECT(allocator.close());
            });
    }

    void fiberJobIdleObserverWake()
    {
        struct State
        {
            FiberJobScheduler* scheduler = nullptr;
            FiberJob*          children  = nullptr;
            Atomic<int32_t>    entered;
            Atomic<int32_t>    phase;
            Atomic<bool>       releaseWorker;
            Atomic<bool>       publish;
            Atomic<bool>       childStarted;
            Atomic<bool>       idleDone;
            Atomic<bool>       finished;
        } state;
        State* statePointer = &state;
        Thread watchdog;
        SC_TEST_EXPECT(watchdog.start(
            [statePointer](Thread&)
            {
                const Time::Monotonic started = Time::Monotonic::now();
                while (not statePointer->finished.load())
                {
                    if (Time::Monotonic::now().getMonotonicMilliseconds() - started.getMonotonicMilliseconds() > 10000)
                    {
                        const char* phases[] = {"startup", "observer enrollment", "worker parking",
                                                "publication/completion", "shutdown"};
                        fprintf(stderr, "FibersTest idle observer wake exceeded 10 seconds; phase: %s\n",
                                phases[statePointer->phase.load()]);
                        fflush(stderr);
                        abort();
                    }
                    Thread::Sleep(10);
                }
            }));
        if (not watchdog.wasStarted())
        {
            return;
        }

        FiberJob                  parent;
        FiberJob                  blocker;
        FiberJob                  children[2];
        FiberJob*                 readyStorage[4] = {};
        FiberJobScheduler         scheduler;
        FiberJobWorker            workers[2];
        FiberJobWorkerThread      threads[2];
        FiberJobWorkerPool        pool;
        FiberJobWorkerPoolOptions options;
        alignas(64) char          allocatorStorage[4096] = {};
        FiberAllocator            allocator;
        Thread                    observer;
        state.scheduler                = &scheduler;
        state.children                 = children;
        options.dequeAllocator         = &allocator;
        options.dequeCapacityPerWorker = 8;
        options.idleSpinAttempts       = 0;
        options.keepAliveWhenIdle      = true;
        SC_TEST_EXPECT(allocator.createFixed(allocatorStorage));
        SC_TEST_EXPECT(scheduler.create(readyStorage));
        SC_TEST_EXPECT(scheduler.spawn(parent, FiberJob::Procedure(
                                                   [statePointer](FiberJobContext&)
                                                   {
                                                       statePointer->entered.fetch_add(1);
                                                       while (not statePointer->publish.load())
                                                       {
                                                           Thread::Sleep(1);
                                                       }
                                                       SC_TRY(statePointer->scheduler->spawn(
                                                           {statePointer->children, 2},
                                                           FiberJob::Procedure(
                                                               [statePointer](FiberJobContext&)
                                                               {
                                                                   statePointer->childStarted.store(true);
                                                                   return Result(true);
                                                               })));
                                                       while (not statePointer->childStarted.load())
                                                       {
                                                           Thread::Sleep(1);
                                                       }
                                                       return Result(true);
                                                   })));
        SC_TEST_EXPECT(scheduler.spawn(blocker, FiberJob::Procedure(
                                                    [statePointer](FiberJobContext&)
                                                    {
                                                        statePointer->entered.fetch_add(1);
                                                        while (not statePointer->releaseWorker.load())
                                                        {
                                                            Thread::Sleep(1);
                                                        }
                                                        return Result(true);
                                                    })));
        SC_TEST_EXPECT(pool.start(scheduler, workers, threads, options));
        while (state.entered.load() != 2)
        {
            Thread::Sleep(1);
        }
        state.phase.store(1);
        SC_TEST_EXPECT(observer.start(
            [&pool, statePointer](Thread&)
            {
                if (not pool.waitIdle())
                {
                    abort();
                }
                statePointer->idleDone.store(true);
            }));
        SC_TEST_EXPECT(observer.wasStarted());
        // Enroll the observer first, then park the worker. Waiter order does not guarantee signal selection.
        while (pool.parkedWorkerCount() != 1)
        {
            Thread::Sleep(1);
        }
        state.phase.store(2);
        state.releaseWorker.store(true);
        while (pool.parkedWorkerCount() != 2)
        {
            Thread::Sleep(1);
        }
        state.phase.store(3);
        state.publish.store(true);
        SC_TEST_EXPECT(observer.join());
        SC_TEST_EXPECT(state.idleDone.load());
        SC_TEST_EXPECT(state.childStarted.load());
        SC_TEST_EXPECT(parent.result());
        SC_TEST_EXPECT(blocker.result());
        for (FiberJob& child : children)
        {
            SC_TEST_EXPECT(child.result());
        }
        SC_TEST_EXPECT(not scheduler.hasActiveJobs());
        state.phase.store(4);
        SC_TEST_EXPECT(pool.requestStop());
        SC_TEST_EXPECT(pool.join());
        SC_TEST_EXPECT(allocator.used() == 0);
        SC_TEST_EXPECT(scheduler.close());
        SC_TEST_EXPECT(allocator.close());
        state.finished.store(true);
        SC_TEST_EXPECT(watchdog.join());
    }

    void fiberJobQuiescence()
    {
        struct Watchdog
        {
            Atomic<bool> finished;
            enum Operation
            {
                Setup,
                JobEntry,
                SamplerJoin,
                ObserverJoin,
                IdleWait,
                PoolJoin,
                Cleanup,
                ObserverPark
            };
            Atomic<int32_t> progress;
            Atomic<int32_t> workerCount;
            Atomic<int32_t> item;
            Atomic<int32_t> operation;

            void begin(size_t workers, size_t index, Operation next)
            {
                workerCount.store(static_cast<int32_t>(workers));
                item.store(static_cast<int32_t>(index));
                operation.store(next);
            }
            void advanced() { progress.fetch_add(1); }

            Thread thread;

            ~Watchdog()
            {
                finished.store(true);
                if (thread.wasStarted())
                {
                    (void)thread.join();
                }
            }
        } watchdog;
        Watchdog* watchdogPointer = &watchdog;
        SC_TEST_EXPECT(watchdog.thread.start(
            [watchdogPointer](Thread&)
            {
                int64_t lastProgress = Time::Monotonic::now().getMonotonicMilliseconds();
                int32_t observed     = watchdogPointer->progress.load();
                while (not watchdogPointer->finished.load())
                {
                    const int64_t now      = Time::Monotonic::now().getMonotonicMilliseconds();
                    const int32_t progress = watchdogPointer->progress.load();
                    if (progress != observed)
                    {
                        observed     = progress;
                        lastProgress = now;
                    }
                    else if (now - lastProgress > 15000)
                    {
                        const char* operations[] = {"setup",     "job entry", "sampler join", "observer join",
                                                    "idle wait", "pool join", "cleanup",      "observer park"};
                        fprintf(stderr,
                                "FibersTest job quiescence made no progress for 15 seconds; "
                                "workers=%d job-ordinal/wave=%d operation=%s progress=%d\n",
                                watchdogPointer->workerCount.load(), watchdogPointer->item.load(),
                                operations[watchdogPointer->operation.load()], observed);
                        fflush(stderr);
                        abort();
                    }
                    Thread::Sleep(10);
                }
            }));
        if (not watchdog.thread.wasStarted())
        {
            return;
        }

        const size_t workerCounts[] = {1, 2, 4};
        for (size_t numWorkers : workerCounts)
        {
            watchdog.begin(numWorkers, 0, Watchdog::Setup);
            static constexpr size_t NumJobs = 128;
            struct State
            {
                FiberJob* jobs = nullptr;

                Atomic<int32_t> entered;
                Atomic<int32_t> releaseThrough{-1};
                Atomic<bool>    continuouslyActive;
                Atomic<bool>    falseZero;
                Atomic<bool>    prematureIdle;
            } state;
            State*   statePointer = &state;
            FiberJob jobs[NumJobs];
            state.jobs = jobs;

            FiberJob*                 readyStorage[NumJobs] = {};
            FiberJobScheduler         scheduler;
            FiberJobWorker            workers[4];
            FiberJobWorkerThread      threads[4];
            FiberJobWorkerPool        pool;
            FiberJobWorkerPoolOptions options;
            alignas(64) char          allocatorStorage[4096] = {};
            FiberAllocator            allocator;
            Thread                    observer;
            Thread                    sampler;
            options.dequeAllocator         = &allocator;
            options.dequeCapacityPerWorker = 4;
            options.idleSpinAttempts       = 0;
            options.keepAliveWhenIdle      = true;
            SC_TEST_EXPECT(allocator.createFixed(allocatorStorage));
            SC_TEST_EXPECT(scheduler.create(readyStorage));
            SC_TEST_EXPECT(pool.start(scheduler, {workers, numWorkers}, {threads, numWorkers}, options));
            auto submit = [&scheduler, statePointer](FiberJob& job)
            {
                return scheduler.spawn(job, FiberJob::Procedure(
                                                [statePointer](FiberJobContext& context)
                                                {
                                                    const int32_t index =
                                                        static_cast<int32_t>(&context.job() - statePointer->jobs);
                                                    statePointer->entered.fetch_add(1);
                                                    while (statePointer->releaseThrough.load() < index)
                                                    {
                                                        Thread::Sleep(1);
                                                    }
                                                    return Result(true);
                                                }));
            };
            watchdog.begin(numWorkers, 0, Watchdog::JobEntry);
            SC_TEST_EXPECT(submit(jobs[0]));
            while (state.entered.load() != 1)
            {
                Thread::Sleep(1);
            }
            watchdog.advanced();
            state.continuouslyActive.store(true);
            SC_TEST_EXPECT(observer.start(
                [&pool, statePointer](Thread&)
                {
                    if (not pool.waitIdle())
                    {
                        abort();
                    }
                    if (statePointer->continuouslyActive.load())
                    {
                        statePointer->prematureIdle.store(true);
                    }
                }));
            SC_TEST_EXPECT(sampler.start(
                [&scheduler, statePointer](Thread&)
                {
                    while (statePointer->continuouslyActive.load())
                    {
                        if ((scheduler.activeJobCount() == 0 or not scheduler.hasActiveJobs()) and
                            statePointer->continuouslyActive.load())
                        {
                            statePointer->falseZero.store(true);
                        }
                    }
                }));
            for (size_t index = 1; index < NumJobs; ++index)
            {
                // Accept the successor before allowing its predecessor to finish: there is no idle instant.
                watchdog.begin(numWorkers, index, Watchdog::JobEntry);
                SC_TEST_EXPECT(submit(jobs[index]));
                state.releaseThrough.store(static_cast<int32_t>(index - 1));
                while (state.entered.load() != static_cast<int32_t>(index + 1))
                {
                    Thread::Sleep(1);
                }
                watchdog.advanced();
            }
            watchdog.begin(numWorkers, NumJobs - 1, Watchdog::SamplerJoin);
            state.continuouslyActive.store(false);
            SC_TEST_EXPECT(sampler.join());
            watchdog.advanced();
            watchdog.begin(numWorkers, NumJobs - 1, Watchdog::ObserverJoin);
            state.releaseThrough.store(static_cast<int32_t>(NumJobs - 1));
            SC_TEST_EXPECT(observer.join());
            watchdog.advanced();
            SC_TEST_EXPECT(not state.falseZero.load());
            SC_TEST_EXPECT(not state.prematureIdle.load());
            watchdog.begin(numWorkers, NumJobs - 1, Watchdog::IdleWait);
            SC_TEST_EXPECT(pool.waitIdle());
            watchdog.advanced();
            for (FiberJob& job : jobs)
            {
                SC_TEST_EXPECT(job.result());
            }
            SC_TEST_EXPECT(scheduler.activeJobCount() == 0);
            SC_TEST_EXPECT(scheduler.readyJobCount() == 0);
            watchdog.begin(numWorkers, NumJobs - 1, Watchdog::PoolJoin);
            SC_TEST_EXPECT(pool.requestStop());
            SC_TEST_EXPECT(pool.join());
            watchdog.advanced();
            watchdog.begin(numWorkers, NumJobs - 1, Watchdog::Cleanup);
            SC_TEST_EXPECT(allocator.used() == 0);
            SC_TEST_EXPECT(scheduler.close());
            SC_TEST_EXPECT(allocator.close());
            watchdog.advanced();
        }

        watchdog.begin(4, 0, Watchdog::Setup);
        {
            struct State
            {
                Atomic<int32_t> entered;
                Atomic<bool>    release;
            } state;
            State*                    statePointer = &state;
            FiberJob                  jobs[4];
            FiberJob*                 readyStorage[4] = {};
            FiberJobScheduler         scheduler;
            FiberJobWorker            workers[4];
            FiberJobWorkerThread      threads[4];
            FiberJobWorkerPool        pool;
            FiberJobWorkerPoolOptions options;
            alignas(64) char          allocatorStorage[4096] = {};
            FiberAllocator            allocator;
            options.dequeAllocator         = &allocator;
            options.dequeCapacityPerWorker = 1;
            options.idleSpinAttempts       = 0;
            options.keepAliveWhenIdle      = true;
            SC_TEST_EXPECT(allocator.createFixed(allocatorStorage));
            SC_TEST_EXPECT(scheduler.create(readyStorage));
            SC_TEST_EXPECT(pool.start(scheduler, workers, threads, options));
            for (size_t wave = 0; wave < 32; ++wave)
            {
                state.entered.store(0);
                state.release.store(false);
                for (size_t index = 0; index < 4; ++index)
                {
                    watchdog.begin(4, wave * 4 + index, Watchdog::JobEntry);
                    SC_TEST_EXPECT(scheduler.spawn(jobs[index], FiberJob::Procedure(
                                                                    [statePointer](FiberJobContext&)
                                                                    {
                                                                        statePointer->entered.fetch_add(1);
                                                                        while (not statePointer->release.load())
                                                                        {
                                                                            Thread::Sleep(1);
                                                                        }
                                                                        return Result(true);
                                                                    })));
                    // Claim one job per domain before publishing the next, with no transferred ready backlog.
                    while (state.entered.load() != static_cast<int32_t>(index + 1))
                    {
                        Thread::Sleep(1);
                    }
                    watchdog.advanced();
                }
                SC_TEST_EXPECT(scheduler.activeJobCount() == 4);
                SC_TEST_EXPECT(scheduler.readyJobCount() == 0);
                Thread observer;
                watchdog.begin(4, wave, Watchdog::ObserverPark);
                SC_TEST_EXPECT(observer.start(
                    [&pool](Thread&)
                    {
                        if (not pool.waitIdle())
                        {
                            abort();
                        }
                    }));
                while (pool.parkedWorkerCount() != 1)
                {
                    Thread::Sleep(1);
                }
                watchdog.advanced();
                state.release.store(true);
                watchdog.begin(4, wave, Watchdog::ObserverJoin);
                SC_TEST_EXPECT(observer.join());
                watchdog.advanced();
                SC_TEST_EXPECT(scheduler.activeJobCount() == 0);
                for (FiberJob& job : jobs)
                {
                    SC_TEST_EXPECT(job.result());
                }
            }
            watchdog.begin(4, 31, Watchdog::PoolJoin);
            SC_TEST_EXPECT(pool.requestStop());
            SC_TEST_EXPECT(pool.join());
            watchdog.advanced();
            watchdog.begin(4, 31, Watchdog::Cleanup);
            SC_TEST_EXPECT(allocator.used() == 0);
            SC_TEST_EXPECT(scheduler.close());
            SC_TEST_EXPECT(allocator.close());
            watchdog.advanced();
        }
    }

    void fiberJobPersistentStop()
    {
        struct Watchdog
        {
            Atomic<bool>    finished;
            Atomic<int32_t> cycle;
            Thread          thread;

            ~Watchdog()
            {
                finished.store(true);
                if (thread.wasStarted())
                {
                    (void)thread.join();
                }
            }
        } watchdog;
        Watchdog* watchdogPointer = &watchdog;
        SC_TEST_EXPECT(watchdog.thread.start(
            [watchdogPointer](Thread&)
            {
                const Time::Monotonic started = Time::Monotonic::now();
                while (not watchdogPointer->finished.load())
                {
                    if (Time::Monotonic::now().getMonotonicMilliseconds() - started.getMonotonicMilliseconds() > 15000)
                    {
                        fprintf(stderr, "FibersTest persistent stop exceeded 15 seconds; cycle: %d\n",
                                watchdogPointer->cycle.load());
                        fflush(stderr);
                        abort();
                    }
                    Thread::Sleep(10);
                }
            }));
        if (not watchdog.thread.wasStarted())
        {
            return;
        }

        for (int32_t cycle = 0; cycle < 72; ++cycle)
        {
            watchdog.cycle.store(cycle);
            const int32_t lifecycleCycle = cycle / 2;
            const bool    activeDrain    = lifecycleCycle >= 34;
            const bool    waitParked     = lifecycleCycle >= 32;

            struct State
            {
                Atomic<bool> started;
                Atomic<bool> release;
            } state;
            State* statePointer = &state;

            FiberJob                  job;
            FiberJob*                 readyStorage[1] = {};
            FiberJobScheduler         scheduler;
            FiberJobWorker            workers[2];
            FiberJobWorkerThread      threads[2];
            FiberJobWorkerPool        pool;
            FiberJobWorkerPoolOptions options;
            alignas(64) char          allocatorStorage[4096] = {};
            FiberAllocator            allocator;

            options.dequeAllocator         = &allocator;
            options.dequeCapacityPerWorker = 8;
            options.idleSpinAttempts       = cycle % 2 == 0 ? 0 : 32;
            options.keepAliveWhenIdle      = true;
            SC_TEST_EXPECT(allocator.createFixed(allocatorStorage));
            SC_TEST_EXPECT(scheduler.create(readyStorage));
            if (activeDrain)
            {
                SC_TEST_EXPECT(scheduler.spawn(job, FiberJob::Procedure(
                                                        [statePointer](FiberJobContext& context)
                                                        {
                                                            statePointer->started.store(true);
                                                            while (not statePointer->release.load())
                                                            {
                                                                Thread::Sleep(1);
                                                            }
                                                            return context.isCancellationRequested()
                                                                       ? Result::Error(FibersResultCategory,
                                                                                       FibersError::Cancelled)
                                                                       : Result(true);
                                                        })));
            }
            SC_TEST_EXPECT(pool.start(scheduler, workers, threads, options));
            if (waitParked)
            {
                const size_t          expectedParked = activeDrain ? 1 : 2;
                const Time::Monotonic started        = Time::Monotonic::now();
                while ((activeDrain and not state.started.load()) or pool.parkedWorkerCount() < expectedParked)
                {
                    if (Time::Monotonic::now().getMonotonicMilliseconds() - started.getMonotonicMilliseconds() > 2000)
                    {
                        break;
                    }
                    Thread::Sleep(1);
                }
                SC_TEST_EXPECT(pool.parkedWorkerCount() == expectedParked);
                if (activeDrain)
                {
                    SC_TEST_EXPECT(state.started.load());
                }
            }
            SC_TEST_EXPECT(pool.requestStop());
            if (activeDrain)
            {
                SC_TEST_EXPECT(scheduler.hasActiveJobs());
                SC_TEST_EXPECT(job.isCancellationRequested());
                state.release.store(true);
            }
            SC_TEST_EXPECT(pool.join());
            SC_TEST_EXPECT(not pool.isRunning());
            SC_TEST_EXPECT(not scheduler.hasActiveJobs());
            SC_TEST_EXPECT(not scheduler.hasReadyJobs());
            if (activeDrain)
            {
                SC_TEST_EXPECT(job.result().isError(FibersResultCategory, FibersError::Cancelled));
            }
            SC_TEST_EXPECT(scheduler.close());
            SC_TEST_EXPECT(allocator.used() == 0);
            SC_TEST_EXPECT(allocator.close());
        }
    }

    void explicitWorker()
    {
        struct State
        {
            FiberTask*   task           = nullptr;
            FiberWorker* worker         = nullptr;
            bool         sawTaskRunning = false;
        };

        FiberScheduler scheduler;
        FiberWorker    worker;
        FiberTask      task;

        char       stackMemory[64 * 1024] = {};
        FiberStack stack({stackMemory, sizeof(stackMemory)});

        State state;
        state.task   = &task;
        state.worker = &worker;

        SC_TEST_EXPECT(not worker.isActive());
        SC_TEST_EXPECT(worker.scheduler() == nullptr);
        SC_TEST_EXPECT(worker.runningTask() == nullptr);

        SC_TEST_EXPECT(scheduler.spawn(task, stack,
                                       FiberTask::Procedure(
                                           [&state](FiberScheduler& scheduler)
                                           {
                                               state.sawTaskRunning = scheduler.currentTask() == state.task and
                                                                      state.worker->runningTask() == state.task and
                                                                      state.worker->scheduler() == &scheduler;
                                               return Result(true);
                                           })));

        SC_TEST_EXPECT(scheduler.run(worker));
        SC_TEST_EXPECT(state.sawTaskRunning);
        SC_TEST_EXPECT(task.isCompleted());
        SC_TEST_EXPECT(not worker.isActive());
        SC_TEST_EXPECT(worker.scheduler() == nullptr);
        SC_TEST_EXPECT(worker.runningTask() == nullptr);
    }

    void crossThreadResume()
    {
        struct State
        {
            FiberScheduler* scheduler      = nullptr;
            uint64_t        firstThreadID  = 0;
            uint64_t        secondThreadID = 0;
            Result          runResult      = Result(true);

            FiberTask* beforeYield = nullptr;
            FiberTask* afterYield  = nullptr;
        };

        FiberScheduler scheduler;
        FiberTask      task;
        static char    stackMemory[64 * 1024] = {};
        FiberStack     stack({stackMemory, sizeof(stackMemory)});

        State state;
        state.scheduler = &scheduler;
        SC_TEST_EXPECT(scheduler.spawn(task, stack,
                                       FiberTask::Procedure(
                                           [&state](FiberScheduler& scheduler)
                                           {
                                               state.firstThreadID = Thread::CurrentThreadID();
                                               state.beforeYield   = scheduler.currentTask();
                                               SC_TRY(scheduler.yield());
                                               state.afterYield     = scheduler.currentTask();
                                               state.secondThreadID = Thread::CurrentThreadID();
                                               return Result(true);
                                           })));

        SC_TEST_EXPECT(scheduler.runOnce());
        SC_TEST_EXPECT(task.status() == FiberTaskStatus::Ready);

        Thread workerThread;
        auto   worker = [&state](Thread&) { state.runResult = state.scheduler->run(); };
        SC_TEST_EXPECT(workerThread.start(worker));
        SC_TEST_EXPECT(workerThread.join());

        SC_TEST_EXPECT(state.runResult);
        SC_TEST_EXPECT(task.isCompleted());
        SC_TEST_EXPECT(task.result());
        SC_TEST_EXPECT(state.firstThreadID != 0);
        SC_TEST_EXPECT(state.secondThreadID != 0);
        SC_TEST_EXPECT(state.firstThreadID != state.secondThreadID);
        SC_TEST_EXPECT(state.beforeYield == &task);
        SC_TEST_EXPECT(state.afterYield == &task);
    }

    void runReadyFibers()
    {
        struct State
        {
            FiberCounter* counter = nullptr;
            int           step    = 0;
        };

        FiberScheduler scheduler;
        FiberCounter   counter;
        FiberTask      waitingTask;
        FiberTask      completingTask;

        char       waitingStackMemory[64 * 1024]    = {};
        char       completingStackMemory[64 * 1024] = {};
        FiberStack waitingStack({waitingStackMemory, sizeof(waitingStackMemory)});
        FiberStack completingStack({completingStackMemory, sizeof(completingStackMemory)});

        State state;
        state.counter = &counter;
        scheduler.add(counter);

        SC_TEST_EXPECT(scheduler.spawn(waitingTask, waitingStack,
                                       FiberTask::Procedure(
                                           [&state](FiberScheduler& scheduler)
                                           {
                                               state.step = 1;
                                               SC_TRY(scheduler.wait(*state.counter));
                                               state.step = 3;
                                               return Result(true);
                                           })));
        SC_TEST_EXPECT(scheduler.spawn(completingTask, completingStack,
                                       FiberTask::Procedure(
                                           [&state](FiberScheduler&)
                                           {
                                               state.step = 2;
                                               return Result(true);
                                           })));

        SC_TEST_EXPECT(scheduler.runReadyFibers());
        SC_TEST_EXPECT(state.step == 2);
        SC_TEST_EXPECT(waitingTask.status() == FiberTaskStatus::Waiting);
        SC_TEST_EXPECT(completingTask.isCompleted());
        SC_TEST_EXPECT(not scheduler.hasReadyFibers());
        SC_TEST_EXPECT(scheduler.readyFiberCount() == 0);
        SC_TEST_EXPECT(scheduler.hasActiveFibers());

        SC_TEST_EXPECT(scheduler.done(counter));
        SC_TEST_EXPECT(scheduler.readyFiberCount() == 1);
        SC_TEST_EXPECT(scheduler.runReadyFibers());
        SC_TEST_EXPECT(state.step == 3);
        SC_TEST_EXPECT(waitingTask.isCompleted());
        SC_TEST_EXPECT(waitingTask.result());
        SC_TEST_EXPECT(scheduler.readyFiberCount() == 0);
        SC_TEST_EXPECT(not scheduler.hasActiveFibers());
    }

    void concurrentSchedulerRun()
    {
        static constexpr size_t NumTasks   = 8;
        static constexpr size_t NumWorkers = 4;
        static constexpr int    NumYields  = 16;

        struct State
        {
            FiberScheduler* scheduler = nullptr;
            int             steps[NumTasks];
            bool            workerSucceeded[NumWorkers];
        };

        FiberScheduler scheduler;
        FiberTask      tasks[NumTasks];
        static char    stackMemory[NumTasks][64 * 1024] = {};

        FiberStack stacks[NumTasks] = {
            FiberStack({stackMemory[0], sizeof(stackMemory[0])}), FiberStack({stackMemory[1], sizeof(stackMemory[1])}),
            FiberStack({stackMemory[2], sizeof(stackMemory[2])}), FiberStack({stackMemory[3], sizeof(stackMemory[3])}),
            FiberStack({stackMemory[4], sizeof(stackMemory[4])}), FiberStack({stackMemory[5], sizeof(stackMemory[5])}),
            FiberStack({stackMemory[6], sizeof(stackMemory[6])}), FiberStack({stackMemory[7], sizeof(stackMemory[7])}),
        };

        State state;
        state.scheduler = &scheduler;
        for (size_t idx = 0; idx < NumTasks; ++idx)
        {
            state.steps[idx] = 0;
        }
        for (size_t idx = 0; idx < NumWorkers; ++idx)
        {
            state.workerSucceeded[idx] = true;
        }

        for (size_t idx = 0; idx < NumTasks; ++idx)
        {
            SC_TEST_EXPECT(scheduler.spawn(tasks[idx], stacks[idx],
                                           FiberTask::Procedure(
                                               [&state, idx](FiberScheduler& scheduler)
                                               {
                                                   for (int step = 0; step < NumYields; ++step)
                                                   {
                                                       state.steps[idx] += 1;
                                                       SC_TRY(scheduler.yield());
                                                   }
                                                   state.steps[idx] += 1;
                                                   return Result(true);
                                               })));
        }

        Thread workers[NumWorkers];
        for (size_t idx = 0; idx < NumWorkers; ++idx)
        {
            SC_TEST_EXPECT(workers[idx].start(
                [&state, idx](Thread&)
                {
                    while (state.scheduler->hasActiveFibers())
                    {
                        Result result = state.scheduler->runNoWait();
                        if (not result)
                        {
                            state.workerSucceeded[idx] = false;
                            return;
                        }
                    }
                }));
        }
        for (size_t idx = 0; idx < NumWorkers; ++idx)
        {
            SC_TEST_EXPECT(workers[idx].join());
            SC_TEST_EXPECT(state.workerSucceeded[idx]);
        }

        for (size_t idx = 0; idx < NumTasks; ++idx)
        {
            SC_TEST_EXPECT(tasks[idx].isCompleted());
            SC_TEST_EXPECT(tasks[idx].result());
            SC_TEST_EXPECT(state.steps[idx] == NumYields + 1);
        }
        SC_TEST_EXPECT(not scheduler.hasActiveFibers());
    }

    void multiWorkerFairness()
    {
        static constexpr size_t NumTasks   = 8;
        static constexpr size_t NumWorkers = 3;
        static constexpr int    NumYields  = 16;

        struct State
        {
            FiberScheduler* scheduler = nullptr;
            Atomic<int32_t> steps[NumTasks];
            Atomic<bool>    workerSucceeded[NumWorkers];
        };

        FiberScheduler scheduler;
        FiberTask      tasks[NumTasks];
        static char    stackMemory[NumTasks][64 * 1024] = {};

        FiberStack stacks[NumTasks] = {
            FiberStack({stackMemory[0], sizeof(stackMemory[0])}), FiberStack({stackMemory[1], sizeof(stackMemory[1])}),
            FiberStack({stackMemory[2], sizeof(stackMemory[2])}), FiberStack({stackMemory[3], sizeof(stackMemory[3])}),
            FiberStack({stackMemory[4], sizeof(stackMemory[4])}), FiberStack({stackMemory[5], sizeof(stackMemory[5])}),
            FiberStack({stackMemory[6], sizeof(stackMemory[6])}), FiberStack({stackMemory[7], sizeof(stackMemory[7])}),
        };

        State state;
        state.scheduler = &scheduler;
        for (size_t idx = 0; idx < NumTasks; ++idx)
        {
            state.steps[idx].store(0);
        }
        for (size_t idx = 0; idx < NumWorkers; ++idx)
        {
            state.workerSucceeded[idx].store(true);
        }

        for (size_t idx = 0; idx < NumTasks; ++idx)
        {
            SC_TEST_EXPECT(scheduler.spawn(tasks[idx], stacks[idx],
                                           FiberTask::Procedure(
                                               [&state, idx](FiberScheduler& scheduler)
                                               {
                                                   for (int step = 0; step < NumYields; ++step)
                                                   {
                                                       state.steps[idx].fetch_add(1);
                                                       SC_TRY(scheduler.yield());
                                                   }
                                                   state.steps[idx].fetch_add(1);
                                                   return Result(true);
                                               })));
        }

        Thread workers[NumWorkers];
        for (size_t idx = 0; idx < NumWorkers; ++idx)
        {
            SC_TEST_EXPECT(workers[idx].start(
                [&state, idx](Thread&)
                {
                    while (state.scheduler->hasActiveFibers())
                    {
                        Result result = state.scheduler->runNoWait();
                        if (not result)
                        {
                            state.workerSucceeded[idx].store(false);
                            return;
                        }
                    }
                }));
        }
        for (size_t idx = 0; idx < NumWorkers; ++idx)
        {
            SC_TEST_EXPECT(workers[idx].join());
            SC_TEST_EXPECT(state.workerSucceeded[idx].load());
        }

        for (size_t idx = 0; idx < NumTasks; ++idx)
        {
            SC_TEST_EXPECT(tasks[idx].isCompleted());
            SC_TEST_EXPECT(tasks[idx].result());
            SC_TEST_EXPECT(state.steps[idx].load() == NumYields + 1);
        }
        SC_TEST_EXPECT(not scheduler.hasActiveFibers());
    }

    void crossThreadWakeAndCancel()
    {
        struct State
        {
            FiberScheduler* scheduler       = nullptr;
            FiberTask*      task            = nullptr;
            FiberCounter*   counter         = nullptr;
            bool            readyCanceled   = false;
            bool            waitingCanceled = false;
            bool            counterWoke     = false;
            bool            threadSucceeded = true;
        };

        {
            FiberScheduler scheduler;
            FiberTask      task;
            char           stackMemory[64 * 1024] = {};
            FiberStack     stack({stackMemory, sizeof(stackMemory)});

            State state;
            state.scheduler = &scheduler;
            state.task      = &task;

            SC_TEST_EXPECT(scheduler.spawn(task, stack,
                                           FiberTask::Procedure(
                                               [&state](FiberScheduler& scheduler)
                                               {
                                                   Result yieldResult  = scheduler.yield();
                                                   state.readyCanceled = not yieldResult;
                                                   return yieldResult;
                                               })));

            SC_TEST_EXPECT(scheduler.runOnce());
            SC_TEST_EXPECT(task.status() == FiberTaskStatus::Ready);

            Thread cancelThread;
            SC_TEST_EXPECT(cancelThread.start(
                [&state](Thread&)
                {
                    Result result = state.scheduler->requestCancel(*state.task);
                    if (not result)
                    {
                        state.threadSucceeded = false;
                    }
                }));
            SC_TEST_EXPECT(cancelThread.join());

            SC_TEST_EXPECT(state.threadSucceeded);
            SC_TEST_EXPECT(scheduler.run());
            SC_TEST_EXPECT(task.isCompleted());
            SC_TEST_EXPECT(not task.result());
            SC_TEST_EXPECT(state.readyCanceled);
        }

        {
            FiberScheduler scheduler;
            FiberCounter   counter;
            FiberTask      task;
            char           stackMemory[64 * 1024] = {};
            FiberStack     stack({stackMemory, sizeof(stackMemory)});

            State state;
            state.scheduler = &scheduler;
            state.task      = &task;
            state.counter   = &counter;

            scheduler.add(counter);
            SC_TEST_EXPECT(scheduler.spawn(task, stack,
                                           FiberTask::Procedure(
                                               [&state](FiberScheduler& scheduler)
                                               {
                                                   Result waitResult     = scheduler.wait(*state.counter);
                                                   state.waitingCanceled = not waitResult;
                                                   return waitResult;
                                               })));

            SC_TEST_EXPECT(scheduler.runOnce());
            SC_TEST_EXPECT(task.status() == FiberTaskStatus::Waiting);

            Thread cancelThread;
            SC_TEST_EXPECT(cancelThread.start(
                [&state](Thread&)
                {
                    Result result = state.scheduler->requestCancel(*state.task);
                    if (not result)
                    {
                        state.threadSucceeded = false;
                    }
                }));
            SC_TEST_EXPECT(cancelThread.join());

            SC_TEST_EXPECT(state.threadSucceeded);
            SC_TEST_EXPECT(scheduler.run());
            SC_TEST_EXPECT(task.isCompleted());
            SC_TEST_EXPECT(not task.result());
            SC_TEST_EXPECT(state.waitingCanceled);
        }

        {
            FiberScheduler scheduler;
            FiberCounter   counter;
            FiberTask      task;
            char           stackMemory[64 * 1024] = {};
            FiberStack     stack({stackMemory, sizeof(stackMemory)});

            State state;
            state.scheduler = &scheduler;
            state.counter   = &counter;

            scheduler.add(counter);
            SC_TEST_EXPECT(scheduler.spawn(task, stack,
                                           FiberTask::Procedure(
                                               [&state](FiberScheduler& scheduler)
                                               {
                                                   SC_TRY(scheduler.wait(*state.counter));
                                                   state.counterWoke = true;
                                                   return Result(true);
                                               })));

            SC_TEST_EXPECT(scheduler.runOnce());
            SC_TEST_EXPECT(task.status() == FiberTaskStatus::Waiting);

            Thread doneThread;
            SC_TEST_EXPECT(doneThread.start(
                [&state](Thread&)
                {
                    Result result = state.scheduler->done(*state.counter);
                    if (not result)
                    {
                        state.threadSucceeded = false;
                    }
                }));
            SC_TEST_EXPECT(doneThread.join());

            SC_TEST_EXPECT(state.threadSucceeded);
            SC_TEST_EXPECT(scheduler.run());
            SC_TEST_EXPECT(task.isCompleted());
            SC_TEST_EXPECT(task.result());
            SC_TEST_EXPECT(state.counterWoke);
        }
    }

    void cancellationResumeRace()
    {
        static constexpr size_t NumTasks   = 32;
        static constexpr size_t NumWaiters = NumTasks / 2;
        static constexpr size_t NumWorkers = 4;

        struct State
        {
            Atomic<int32_t> entered;
            Atomic<int32_t> cancelled;
            Atomic<bool>    startRace;
            Atomic<bool>    allowExit;
        };
        struct Context
        {
            State*        state        = nullptr;
            FiberCounter* counter      = nullptr;
            FiberCounter* startCounter = nullptr;
        };

        FiberScheduler    scheduler;
        static FiberTask  tasks[NumTasks];
        static char       stackMemory[NumTasks * 64 * 1024] = {};
        FiberTaskPool     taskPool({tasks, NumTasks}, {stackMemory, sizeof(stackMemory)}, 64 * 1024);
        FiberCounter      counters[NumWaiters];
        FiberCounter      startCounter;
        Context           contexts[NumTasks];
        FiberWorker       workers[NumWorkers];
        FiberWorkerThread workerThreads[NumWorkers];
        FiberWorkerPool   workerPool;
        State             state;

        for (FiberCounter& counter : counters)
        {
            scheduler.add(counter);
        }
        scheduler.add(startCounter);
        for (size_t taskIndex = 0; taskIndex < NumTasks; ++taskIndex)
        {
            contexts[taskIndex].state = &state;
            if (taskIndex < NumWaiters)
            {
                contexts[taskIndex].counter = &counters[taskIndex];
            }
            else
            {
                contexts[taskIndex].startCounter = &startCounter;
            }
            Context* context = &contexts[taskIndex];
            SC_TEST_EXPECT(taskPool.spawn(scheduler, FiberTask::Procedure(
                                                         [context](FiberScheduler& scheduler)
                                                         {
                                                             context->state->entered.fetch_add(1);
                                                             if (context->counter != nullptr)
                                                             {
                                                                 Result waitResult = scheduler.wait(*context->counter);
                                                                 if (not waitResult)
                                                                 {
                                                                     context->state->cancelled.fetch_add(1);
                                                                     return waitResult;
                                                                 }
                                                             }
                                                             else
                                                             {
                                                                 Result waitResult =
                                                                     scheduler.wait(*context->startCounter);
                                                                 if (not waitResult)
                                                                 {
                                                                     context->state->cancelled.fetch_add(1);
                                                                     return waitResult;
                                                                 }
                                                             }
                                                             while (not context->state->allowExit.load())
                                                             {
                                                                 Result yieldResult = scheduler.yield();
                                                                 if (not yieldResult)
                                                                 {
                                                                     context->state->cancelled.fetch_add(1);
                                                                     return yieldResult;
                                                                 }
                                                             }
                                                             Result yieldResult = scheduler.yield();
                                                             if (not yieldResult)
                                                             {
                                                                 context->state->cancelled.fetch_add(1);
                                                             }
                                                             return yieldResult;
                                                         })));
        }

        SC_TEST_EXPECT(workerPool.start(scheduler, {workers, NumWorkers}, {workerThreads, NumWorkers}));
        bool allTasksWaiting = false;
        // Task status has no blocking notification; bounded polling observes the fully suspended race setup.
        for (size_t attempt = 0; attempt < 5000; ++attempt)
        {
            allTasksWaiting = state.entered.load() == static_cast<int32_t>(NumTasks);
            for (FiberTask& task : tasks)
            {
                allTasksWaiting = allTasksWaiting and task.status() == FiberTaskStatus::Waiting;
            }
            if (allTasksWaiting)
            {
                break;
            }
            Thread::Sleep(1);
        }
        SC_TEST_EXPECT(allTasksWaiting);
        if (not allTasksWaiting)
        {
            for (FiberTask& task : tasks)
            {
                SC_TEST_EXPECT(scheduler.requestCancel(task));
            }
            for (FiberCounter& counter : counters)
            {
                SC_TEST_EXPECT(scheduler.done(counter));
            }
            SC_TEST_EXPECT(scheduler.done(startCounter));
            state.allowExit.store(true);
            SC_TEST_EXPECT(workerPool.join());
            return;
        }

        struct RaceThreadState
        {
            FiberScheduler* scheduler = nullptr;
            FiberTask*      tasks     = nullptr;
            FiberCounter*   counters  = nullptr;
            State*          state     = nullptr;
            Barrier*        start     = nullptr;
            Atomic<bool>    succeeded = true;
        } raceState;
        Barrier raceStart(3);
        raceState.scheduler = &scheduler;
        raceState.tasks     = tasks;
        raceState.counters  = counters;
        raceState.state     = &state;
        raceState.start     = &raceStart;

        Thread wakeThread;
        Thread cancelThread;
        SC_TEST_EXPECT(wakeThread.start(
            [&raceState](Thread&)
            {
                raceState.start->wait();
                for (size_t counterIndex = 0; counterIndex < NumWaiters; ++counterIndex)
                {
                    if (not raceState.scheduler->done(raceState.counters[counterIndex]))
                    {
                        raceState.succeeded.store(false);
                    }
                }
            }));
        SC_TEST_EXPECT(cancelThread.start(
            [&raceState](Thread&)
            {
                raceState.start->wait();
                for (size_t taskIndex = 0; taskIndex < NumTasks; ++taskIndex)
                {
                    if (not raceState.scheduler->requestCancel(raceState.tasks[taskIndex]))
                    {
                        raceState.succeeded.store(false);
                    }
                }
                raceState.state->allowExit.store(true);
            }));
        SC_TEST_EXPECT(scheduler.done(startCounter));
        state.startRace.store(true);
        raceStart.wait();
        SC_TEST_EXPECT(wakeThread.join());
        SC_TEST_EXPECT(cancelThread.join());
        SC_TEST_EXPECT(workerPool.join());
        SC_TEST_EXPECT(raceState.succeeded.load());
        SC_TEST_EXPECT(state.cancelled.load() == static_cast<int32_t>(NumTasks));
        SC_TEST_EXPECT(taskPool.availableCount() == NumTasks);
        SC_TEST_EXPECT(not scheduler.hasActiveFibers());
        for (FiberTask& task : tasks)
        {
            SC_TEST_EXPECT(not task.result());
        }
    }

    void suspensionPublicationRaces()
    {
        struct State
        {
            FiberScheduler* scheduler       = nullptr;
            FiberCounter*   counter         = nullptr;
            FiberTask*      task            = nullptr;
            Result          callbackResult  = Result(true);
            bool            cancel          = false;
            bool            callbackInvoked = false;
            bool            observedRunning = false;
            bool            resumed         = false;
        };

        for (size_t raceIndex = 0; raceIndex < 2; ++raceIndex)
        {
            const bool     cancel = raceIndex != 0;
            FiberScheduler scheduler;
            FiberCounter   counter;
            FiberTask      task;
            char           stackMemory[64 * 1024] = {};
            FiberStack     stack({stackMemory, sizeof(stackMemory)});
            State          state;

            state.scheduler = &scheduler;
            state.counter   = &counter;
            state.task      = &task;
            state.cancel    = cancel;

            FiberTraceHooks hooks;
            hooks.userData = &state;
            hooks.callback = [](void* userData, const FiberTraceEvent& event)
            {
                State& state = *static_cast<State*>(userData);
                if (event.type != FiberTraceEventType::TaskWaiting)
                {
                    return;
                }
                state.callbackInvoked = true;
                state.observedRunning = state.task->status() == FiberTaskStatus::Running;
                state.callbackResult =
                    state.cancel ? state.scheduler->requestCancel(*state.task) : state.scheduler->done(*state.counter);
            };
            scheduler.setTraceHooks(hooks);
            scheduler.add(counter);
            SC_TEST_EXPECT(scheduler.spawn(task, stack,
                                           FiberTask::Procedure(
                                               [&state, &counter](FiberScheduler& scheduler)
                                               {
                                                   Result waitResult = scheduler.wait(counter);
                                                   state.resumed     = true;
                                                   return waitResult;
                                               })));
            SC_TEST_EXPECT(scheduler.run());
            SC_TEST_EXPECT(state.callbackInvoked);
            SC_TEST_EXPECT(state.observedRunning);
            SC_TEST_EXPECT(state.callbackResult);
            SC_TEST_EXPECT(state.resumed);
            SC_TEST_EXPECT(cancel ? not task.result() : task.result());
            SC_TEST_EXPECT(task.status() == FiberTaskStatus::Completed);
            SC_TEST_EXPECT(not scheduler.hasActiveFibers());
            if (cancel)
            {
                SC_TEST_EXPECT(scheduler.done(counter));
            }
        }
    }

    void taskStateTransitionMatrix()
    {
        struct State
        {
            FiberTask* task = nullptr;

            size_t started    = 0;
            size_t yielded    = 0;
            size_t waiting    = 0;
            size_t completed  = 0;
            bool   validState = true;
        };

        FiberScheduler scheduler;
        FiberCounter   counter;
        FiberTask      task;
        configureScheduler(scheduler);
        char       stackMemory[FiberStackSize::SixtyFourKiB] = {};
        FiberStack stack                                     = stackForTest({stackMemory, sizeof(stackMemory)});
        State      state;
        state.task = &task;

        FiberTraceHooks hooks;
        hooks.userData = &state;
        hooks.callback = [](void* userData, const FiberTraceEvent& event)
        {
            State& state = *static_cast<State*>(userData);
            switch (event.type)
            {
            case FiberTraceEventType::TaskStarted:
                state.started += 1;
                state.validState = state.validState and state.task->status() == FiberTaskStatus::Running;
                break;
            case FiberTraceEventType::TaskYielded:
                state.yielded += 1;
                state.validState = state.validState and state.task->status() == FiberTaskStatus::Running;
                break;
            case FiberTraceEventType::TaskWaiting:
                state.waiting += 1;
                state.validState = state.validState and state.task->status() == FiberTaskStatus::Running;
                break;
            case FiberTraceEventType::TaskCompleted:
                state.completed += 1;
                state.validState = state.validState and state.task->status() == FiberTaskStatus::Completing;
                break;
            }
        };
        scheduler.setTraceHooks(hooks);
        scheduler.add(counter);

        SC_TEST_EXPECT(scheduler.spawn(task, stack,
                                       FiberTask::Procedure(
                                           [&counter](FiberScheduler& currentScheduler)
                                           {
                                               SC_TRY(currentScheduler.yield());
                                               SC_TRY(currentScheduler.wait(counter));
                                               return Result(true);
                                           })));
        SC_TEST_EXPECT(task.status() == FiberTaskStatus::Ready);

        SC_TEST_EXPECT(scheduler.runOnce());
        SC_TEST_EXPECT(task.status() == FiberTaskStatus::Ready);

        SC_TEST_EXPECT(scheduler.runOnce());
        SC_TEST_EXPECT(task.status() == FiberTaskStatus::Waiting);

        SC_TEST_EXPECT(scheduler.done(counter));
        SC_TEST_EXPECT(task.status() == FiberTaskStatus::Ready);

        SC_TEST_EXPECT(scheduler.runOnce());
        SC_TEST_EXPECT(task.status() == FiberTaskStatus::Completed);
        SC_TEST_EXPECT(task.result());
        SC_TEST_EXPECT(not scheduler.hasActiveFibers());
        SC_TEST_EXPECT(state.validState);
        SC_TEST_EXPECT(state.started == 3);
        SC_TEST_EXPECT(state.yielded == 1);
        SC_TEST_EXPECT(state.waiting == 1);
        SC_TEST_EXPECT(state.completed == 1);
    }

    void counterWait()
    {
        struct State
        {
            FiberTask*  childTask  = nullptr;
            FiberStack* childStack = nullptr;
            int         step       = 0;
        };

        FiberScheduler scheduler;
        FiberCounter   rootCounter;
        FiberTask      parentTask;
        FiberTask      childTask;
        configureScheduler(scheduler);

        char       parentStackMemory[64 * 1024] = {};
        char       childStackMemory[64 * 1024]  = {};
        FiberStack parentStack                  = stackForTest({parentStackMemory, sizeof(parentStackMemory)});
        FiberStack childStack                   = stackForTest({childStackMemory, sizeof(childStackMemory)});

        State state;
        state.childTask  = &childTask;
        state.childStack = &childStack;

        SC_TEST_EXPECT(scheduler.spawn(
            parentTask, parentStack,
            FiberTask::Procedure(
                [&state](FiberScheduler& scheduler)
                {
                    FiberCounter childCounter;
                    SC_TRY(scheduler.spawn(*state.childTask, *state.childStack,
                                           FiberTask::Procedure(
                                               [&state](FiberScheduler&)
                                               {
                                                   state.step = 2;
                                                   return Result(true);
                                               }),
                                           &childCounter));
                    state.step = 1;
                    SC_TRY(scheduler.wait(childCounter));
                    SC_TRY(fibersTestCheck(state.step == 2, FibersTestFailure::ChildDidNotCompleteBeforeParent));
                    state.step = 3;
                    return Result(true);
                }),
            &rootCounter));

        SC_TEST_EXPECT(rootCounter.value() == 1);
        SC_TEST_EXPECT(scheduler.wait(rootCounter));
        SC_TEST_EXPECT(rootCounter.value() == 0);
        SC_TEST_EXPECT(state.step == 3);
        SC_TEST_EXPECT(parentTask.isCompleted());
        SC_TEST_EXPECT(childTask.isCompleted());
        SC_TEST_EXPECT(parentTask.result());
        SC_TEST_EXPECT(childTask.result());
    }

    void taskResult()
    {
        FiberScheduler scheduler;
        FiberTask      task;
        configureScheduler(scheduler);

        char       stackMemory[64 * 1024] = {};
        FiberStack stack                  = stackForTest({stackMemory, sizeof(stackMemory)});

        SC_TEST_EXPECT(scheduler.spawn(
            task, stack,
            FiberTask::Procedure([](FiberScheduler&)
                                 { return fibersTestFailure(FibersTestFailure::ExpectedTaskFailure); })));
        SC_TEST_EXPECT(scheduler.run());
        SC_TEST_EXPECT(task.isCompleted());
        SC_TEST_EXPECT(not task.result());
    }

    void taskUserData()
    {
        struct State
        {
            FiberTask* task       = nullptr;
            bool       sawCurrent = false;
            bool       sawPooled  = false;
            int        value      = 0;
        };

        FiberScheduler scheduler;
        FiberTask      task;

        char       stackMemory[64 * 1024] = {};
        FiberStack stack({stackMemory, sizeof(stackMemory)});

        State state;
        state.task = &task;
        task.setUserData(&state);
        SC_TEST_EXPECT(task.userData() == &state);

        SC_TEST_EXPECT(scheduler.spawn(task, stack,
                                       FiberTask::Procedure(
                                           [](FiberScheduler& scheduler)
                                           {
                                               FiberTask* current = scheduler.currentTask();
                                               if (current == nullptr)
                                               {
                                                   return fibersTestFailure(FibersTestFailure::CurrentTaskUnavailable);
                                               }
                                               State* state = static_cast<State*>(current->userData());
                                               if (state == nullptr)
                                               {
                                                   return fibersTestFailure(FibersTestFailure::TaskUserDataUnavailable);
                                               }
                                               state->sawCurrent = current == state->task;
                                               state->value += 1;
                                               SC_TRY(scheduler.yield());
                                               state->value += 1;
                                               return Result(true);
                                           })));

        SC_TEST_EXPECT(scheduler.run());
        SC_TEST_EXPECT(task.isCompleted());
        SC_TEST_EXPECT(task.result());
        SC_TEST_EXPECT(state.sawCurrent);
        SC_TEST_EXPECT(state.value == 2);
        SC_TEST_EXPECT(task.userData() == &state);

        task.setUserData(nullptr);
        SC_TEST_EXPECT(task.userData() == nullptr);

        FiberTask     poolTasks[1];
        char          poolStackMemory[64 * 1024] = {};
        FiberTaskPool pool({poolTasks, 1}, {poolStackMemory, sizeof(poolStackMemory)}, 64 * 1024);
        FiberTask*    spawnedTask = nullptr;

        FiberTaskSpawnOptions options;
        options.userData    = &state;
        options.setUserData = true;
        SC_TEST_EXPECT(pool.spawn(scheduler,
                                  FiberTask::Procedure(
                                      [](FiberScheduler& scheduler)
                                      {
                                          FiberTask* current = scheduler.currentTask();
                                          if (current == nullptr)
                                          {
                                              return fibersTestFailure(FibersTestFailure::CurrentTaskUnavailable);
                                          }
                                          State* state = static_cast<State*>(current->userData());
                                          if (state == nullptr)
                                          {
                                              return fibersTestFailure(FibersTestFailure::TaskUserDataUnavailable);
                                          }
                                          state->sawPooled = current == state->task;
                                          state->value += 1;
                                          return Result(true);
                                      }),
                                  options, &spawnedTask));
        state.task = spawnedTask;
        SC_TEST_EXPECT(spawnedTask != nullptr);
        if (spawnedTask != nullptr)
        {
            SC_TEST_EXPECT(spawnedTask->userData() == &state);
            SC_TEST_EXPECT(scheduler.run());
            SC_TEST_EXPECT(spawnedTask->isCompleted());
            SC_TEST_EXPECT(spawnedTask->result());
        }
        SC_TEST_EXPECT(state.sawPooled);
        SC_TEST_EXPECT(state.value == 3);
    }

    struct TrackingFiberAllocatorInterface : public FiberAllocatorInterface
    {
        void*  lastOwner      = nullptr;
        size_t lastNumBytes   = 0;
        size_t lastAlignment  = 0;
        size_t numAllocations = 0;
        size_t numReleases    = 0;
        size_t used           = 0;
        char   storage[1024]  = {};

        virtual void* allocateImpl(const void* owner, size_t numBytes, size_t alignment) override
        {
            const size_t address        = reinterpret_cast<size_t>(storage + used);
            const size_t alignedAddress = (address + alignment - 1) & ~(alignment - 1);
            const size_t offset         = alignedAddress - reinterpret_cast<size_t>(storage);
            if (offset + numBytes > sizeof(storage))
            {
                return nullptr;
            }

            lastOwner     = const_cast<void*>(owner);
            lastNumBytes  = numBytes;
            lastAlignment = alignment;
            numAllocations++;
            used = offset + numBytes;
            return storage + offset;
        }

        virtual void releaseImpl(void*) override { numReleases++; }
    };

    void fiberAllocator()
    {
        char fixedMemory[2048] = {};

        FiberAllocator fixed;
        SC_TEST_EXPECT(fixed.createFixed({}).isError(FibersResultCategory, FibersError::InvalidConfiguration));
        SC_TEST_EXPECT(fixed.createFixed(fixedMemory));
        SC_TEST_EXPECT(fixed.createFixed(fixedMemory).isError(FibersResultCategory, FibersError::InvalidState));
        SC_TEST_EXPECT(fixed.mode() == FiberAllocatorMode::Fixed);
        SC_TEST_EXPECT(fixed.capacity() == sizeof(fixedMemory));
        void* fixedA = fixed.allocate(nullptr, 64, alignof(void*));
        void* fixedB = fixed.allocate(nullptr, 32, alignof(void*));
        SC_TEST_EXPECT(fixedA != nullptr);
        SC_TEST_EXPECT(fixedB != nullptr);
        SC_TEST_EXPECT(fixed.used() > 0);
        SC_TEST_EXPECT(fixed.peakUsed() >= fixed.used());
        FiberAllocator::releaseFromAnyAllocator(fixedA);
        fixed.release(fixedB);
        SC_TEST_EXPECT(fixed.used() == 0);
        SC_TEST_EXPECT(fixed.statistics().numAllocations == 2);
        SC_TEST_EXPECT(fixed.statistics().numReleases == 2);
        SC_TEST_EXPECT(fixed.statistics().requestedBytesAllocated == 96);
        SC_TEST_EXPECT(fixed.statistics().requestedBytesReleased == 96);
        SC_TEST_EXPECT(fixed.close());

        char           smallMemory[1] = {};
        FiberAllocator small;
        SC_TEST_EXPECT(small.createFixed(smallMemory));
        SC_TEST_EXPECT(small.allocate(nullptr, 16, alignof(void*)) == nullptr);
        SC_TEST_EXPECT(small.statistics().numAllocationFailures == 1);
        SC_TEST_EXPECT(small.failedAllocationSize() == 16);
        SC_TEST_EXPECT(small.close());

        FiberAllocator mallocAllocator;
        SC_TEST_EXPECT(mallocAllocator.createMalloc());
        void* mallocMemory = mallocAllocator.allocate(nullptr, 128, alignof(void*));
        SC_TEST_EXPECT(mallocMemory != nullptr);
        SC_TEST_EXPECT(mallocAllocator.statistics().requestedBytesAllocated == 128);
        mallocAllocator.release(mallocMemory);
        SC_TEST_EXPECT(mallocAllocator.statistics().requestedBytesReleased == 128);
        SC_TEST_EXPECT(mallocAllocator.used() == 0);
        SC_TEST_EXPECT(mallocAllocator.close());

        TrackingFiberAllocatorInterface tracking;
        FiberAllocator                  polymorphic;
        int                             owner = 0;
        SC_TEST_EXPECT(polymorphic.createPolymorphic(tracking));
        void* polymorphicMemory = polymorphic.allocate(&owner, 24, alignof(void*));
        SC_TEST_EXPECT(polymorphicMemory != nullptr);
        SC_TEST_EXPECT(tracking.lastOwner == &owner);
        SC_TEST_EXPECT(tracking.lastNumBytes >= 24);
        SC_TEST_EXPECT(tracking.lastAlignment >= alignof(void*));
        polymorphic.release(polymorphicMemory);
        SC_TEST_EXPECT(tracking.numAllocations == 1);
        SC_TEST_EXPECT(tracking.numReleases == 1);
        SC_TEST_EXPECT(polymorphic.close());

        FiberAllocator virtualAllocator;
        SC_TEST_EXPECT(
            virtualAllocator.createVirtual({}).isError(FibersResultCategory, FibersError::InvalidConfiguration));
        SC_TEST_EXPECT(virtualAllocator.createVirtual({64 * 1024, 0}));
        SC_TEST_EXPECT(virtualAllocator.mode() == FiberAllocatorMode::Virtual);
        SC_TEST_EXPECT(virtualAllocator.reservedBytes() >= 64 * 1024);
        SC_TEST_EXPECT(virtualAllocator.committedBytes() == 0);
        void* virtualMemory = virtualAllocator.allocate(nullptr, 1024, alignof(void*));
        SC_TEST_EXPECT(virtualMemory != nullptr);
        SC_TEST_EXPECT(virtualAllocator.committedBytes() > 0);
        virtualAllocator.release(virtualMemory);
        SC_TEST_EXPECT(virtualAllocator.used() == 0);
        SC_TEST_EXPECT(virtualAllocator.close());

        char           liveMemoryStorage[1024] = {};
        FiberAllocator liveAllocator;
        SC_TEST_EXPECT(liveAllocator.createFixed(liveMemoryStorage));
        void* liveMemory = liveAllocator.allocate(nullptr, 64, alignof(void*));
        SC_TEST_EXPECT(liveMemory != nullptr);
        SC_TEST_EXPECT(liveAllocator.validateClose().isError(FibersResultCategory, FibersError::InvalidState));
        liveAllocator.release(liveMemory);
        SC_TEST_EXPECT(liveAllocator.validateClose());
        SC_TEST_EXPECT(liveAllocator.close());
    }

    void taskClass()
    {
        FiberTaskClass taskClass;
        FiberTask*     task = nullptr;

        FiberAllocator closedAllocator;
        SC_TEST_EXPECT(taskClass.create(closedAllocator, {3}).isError(FibersResultCategory, FibersError::InvalidState));

        char           memory[64 * 1024] = {};
        FiberAllocator allocator;
        SC_TEST_EXPECT(allocator.createFixed(memory));
        SC_TEST_EXPECT(
            taskClass.create(allocator, {}).isError(FibersResultCategory, FibersError::InvalidConfiguration));
        SC_TEST_EXPECT(taskClass.create(allocator, {3}));
        SC_TEST_EXPECT(taskClass.isOpen());
        SC_TEST_EXPECT(taskClass.capacity() == 3);
        SC_TEST_EXPECT(taskClass.activeCount() == 0);
        SC_TEST_EXPECT(taskClass.availableCount() == 3);

        FiberTask* tasks[3] = {};
        SC_TEST_EXPECT(taskClass.acquire(tasks[0]));
        SC_TEST_EXPECT(taskClass.acquire(tasks[1]));
        SC_TEST_EXPECT(taskClass.acquire(tasks[2]));
        SC_TEST_EXPECT(tasks[0] != tasks[1]);
        SC_TEST_EXPECT(tasks[1] != tasks[2]);
        SC_TEST_EXPECT(taskClass.owns(*tasks[0]));
        SC_TEST_EXPECT(taskClass.acquire(task).isError(FibersResultCategory, FibersError::SlotUnavailable));
        SC_TEST_EXPECT(task == nullptr);
        SC_TEST_EXPECT(taskClass.validateClose().isError(FibersResultCategory, FibersError::InvalidState));
        SC_TEST_EXPECT(not taskClass.close());

        FiberTaskClassDiagnostics diagnostics;
        taskClass.diagnostics(diagnostics);
        SC_TEST_EXPECT(diagnostics.capacity == 3);
        SC_TEST_EXPECT(diagnostics.activeTasks == 3);
        SC_TEST_EXPECT(diagnostics.availableTasks == 0);
        SC_TEST_EXPECT(diagnostics.peakActiveTasks == 3);

        SC_TEST_EXPECT(taskClass.release(*tasks[1]));
        SC_TEST_EXPECT(not taskClass.release(*tasks[1]));
        SC_TEST_EXPECT(taskClass.acquire(task));
        SC_TEST_EXPECT(task == tasks[1]);

        FiberTask foreignTask;
        SC_TEST_EXPECT(not taskClass.release(foreignTask));

        FiberScheduler scheduler;
        char           stackMemory[64 * 1024] = {};
        FiberStack     stack({stackMemory, sizeof(stackMemory)});
        bool           ran = false;
        SC_TEST_EXPECT(scheduler.spawn(*tasks[0], stack,
                                       FiberTask::Procedure(
                                           [&ran](FiberScheduler&)
                                           {
                                               ran = true;
                                               return Result(true);
                                           })));
        SC_TEST_EXPECT(not taskClass.release(*tasks[0]));
        SC_TEST_EXPECT(scheduler.run());
        SC_TEST_EXPECT(ran);
        SC_TEST_EXPECT(taskClass.release(*tasks[0]));
        SC_TEST_EXPECT(taskClass.release(*tasks[2]));
        SC_TEST_EXPECT(taskClass.release(*task));
        SC_TEST_EXPECT(taskClass.validateClose());
        SC_TEST_EXPECT(taskClass.close());
        SC_TEST_EXPECT(not taskClass.isOpen());
        SC_TEST_EXPECT(allocator.used() == 0);
        SC_TEST_EXPECT(allocator.close());
    }

    void classAvailabilityWait()
    {
        char           taskMemory[64 * 1024] = {};
        FiberAllocator allocator;
        FiberTaskClass taskClass;
        SC_TEST_EXPECT(allocator.createFixed(taskMemory));
        SC_TEST_EXPECT(taskClass.create(allocator, {1}));

        FiberTask* heldTask = nullptr;
        SC_TEST_EXPECT(taskClass.acquire(heldTask));

        FiberScheduler scheduler;
        FiberTask      waiter;
        char           waiterStackMemory[64 * 1024] = {};
        FiberStack     waiterStack({waiterStackMemory, sizeof(waiterStackMemory)});
        bool           taskWaitResumed = false;
        SC_TEST_EXPECT(scheduler.spawn(waiter, waiterStack,
                                       FiberTask::Procedure(
                                           [&taskClass, &taskWaitResumed](FiberScheduler& currentScheduler)
                                           {
                                               SC_TRY(taskClass.waitForAvailableSlot(currentScheduler));
                                               taskWaitResumed = true;
                                               return Result(true);
                                           })));
        SC_TEST_EXPECT(scheduler.runOnce());
        SC_TEST_EXPECT(waiter.status() == FiberTaskStatus::Waiting);
        SC_TEST_EXPECT(taskClass.release(*heldTask));
        SC_TEST_EXPECT(scheduler.run());
        SC_TEST_EXPECT(taskWaitResumed);

        SC_TEST_EXPECT(taskClass.acquire(heldTask));
        bool taskWaitCancelled = false;
        SC_TEST_EXPECT(scheduler.spawn(waiter, waiterStack,
                                       FiberTask::Procedure(
                                           [&taskClass, &taskWaitCancelled](FiberScheduler& currentScheduler)
                                           {
                                               taskWaitCancelled = not taskClass.waitForAvailableSlot(currentScheduler);
                                               return Result(true);
                                           })));
        SC_TEST_EXPECT(scheduler.runOnce());
        SC_TEST_EXPECT(scheduler.requestCancel(waiter));
        SC_TEST_EXPECT(scheduler.run());
        SC_TEST_EXPECT(taskWaitCancelled);
        SC_TEST_EXPECT(taskClass.release(*heldTask));
        SC_TEST_EXPECT(taskClass.close());
        SC_TEST_EXPECT(allocator.close());

        FiberStackClass stackClass;
        FiberStack      heldStack({});
        SC_TEST_EXPECT(stackClass.reserve({64 * 1024, 1, false}));
        SC_TEST_EXPECT(stackClass.acquire(heldStack));

        bool stackWaitResumed = false;
        SC_TEST_EXPECT(scheduler.spawn(waiter, waiterStack,
                                       FiberTask::Procedure(
                                           [&stackClass, &stackWaitResumed](FiberScheduler& currentScheduler)
                                           {
                                               SC_TRY(stackClass.waitForAvailableSlot(currentScheduler));
                                               stackWaitResumed = true;
                                               return Result(true);
                                           })));
        SC_TEST_EXPECT(scheduler.runOnce());
        SC_TEST_EXPECT(waiter.status() == FiberTaskStatus::Waiting);
        SC_TEST_EXPECT(stackClass.release(heldStack));
        SC_TEST_EXPECT(scheduler.run());
        SC_TEST_EXPECT(stackWaitResumed);

        SC_TEST_EXPECT(stackClass.acquire(heldStack));
        bool stackWaitCancelled = false;
        SC_TEST_EXPECT(scheduler.spawn(waiter, waiterStack,
                                       FiberTask::Procedure(
                                           [&stackClass, &stackWaitCancelled](FiberScheduler& currentScheduler)
                                           {
                                               stackWaitCancelled =
                                                   not stackClass.waitForAvailableSlot(currentScheduler);
                                               return Result(true);
                                           })));
        SC_TEST_EXPECT(scheduler.runOnce());
        SC_TEST_EXPECT(scheduler.requestCancel(waiter));
        SC_TEST_EXPECT(scheduler.run());
        SC_TEST_EXPECT(stackWaitCancelled);
        SC_TEST_EXPECT(stackClass.release(heldStack));
        stackClass.release();
    }

    void classBackedTaskPool()
    {
        struct State
        {
            FiberTaskPool* pool           = nullptr;
            int            completed      = 0;
            bool           producerWaited = false;
        };

        char            taskMemory[128 * 1024] = {};
        FiberAllocator  allocator;
        FiberTaskClass  taskClass;
        FiberStackClass stackClass;
        FiberTaskPool   pool;
        SC_TEST_EXPECT(allocator.createFixed(taskMemory));
        SC_TEST_EXPECT(taskClass.create(allocator, {2}));
        SC_TEST_EXPECT(stackClass.reserve({64 * 1024, 2, false}));
        SC_TEST_EXPECT(pool.create(taskClass, stackClass));
        SC_TEST_EXPECT(pool.capacity() == 2);
        SC_TEST_EXPECT(pool.availableCount() == 2);
        SC_TEST_EXPECT(pool.stackSizeInBytes() >= 64 * 1024);

        FiberTaskPoolDiagnostics diagnostics;
        pool.diagnostics(diagnostics);
        SC_TEST_EXPECT(diagnostics.classBacked);
        SC_TEST_EXPECT(diagnostics.capacity == 2);
        SC_TEST_EXPECT(diagnostics.taskClass.capacity == 2);
        SC_TEST_EXPECT(diagnostics.taskClass.availableTasks == 2);
        SC_TEST_EXPECT(diagnostics.stackClass.capacity == 2);
        SC_TEST_EXPECT(diagnostics.stackClass.activeStacks == 0);

        FiberTaskPool secondPool;
        SC_TEST_EXPECT(not secondPool.create(taskClass, stackClass));

        FiberScheduler scheduler;

        FiberTask  rejectedTaskStorage;
        FiberTask* rejectedTask = &rejectedTaskStorage;
        SC_TEST_EXPECT(not pool.spawn(scheduler, FiberTask::Procedure(), &rejectedTask));
        SC_TEST_EXPECT(rejectedTask == nullptr);
        SC_TEST_EXPECT(taskClass.activeCount() == 0);
        SC_TEST_EXPECT(stackClass.activeCount() == 0);
        SC_TEST_EXPECT(pool.availableCount() == 2);

        FiberStack heldStacks[2] = {FiberStack({}), FiberStack({})};
        SC_TEST_EXPECT(stackClass.acquire(heldStacks[0]));
        SC_TEST_EXPECT(stackClass.acquire(heldStacks[1]));
        rejectedTask = &rejectedTaskStorage;
        SC_TEST_EXPECT(not pool.spawn(scheduler, FiberTask::Procedure([](FiberScheduler&) { return Result(true); }),
                                      &rejectedTask));
        SC_TEST_EXPECT(rejectedTask == nullptr);
        SC_TEST_EXPECT(taskClass.activeCount() == 0);
        SC_TEST_EXPECT(stackClass.activeCount() == 2);
        SC_TEST_EXPECT(pool.availableCount() == 0);
        SC_TEST_EXPECT(stackClass.release(heldStacks[0]));
        SC_TEST_EXPECT(stackClass.release(heldStacks[1]));
        SC_TEST_EXPECT(pool.availableCount() == 2);

        FiberTask  producer;
        char       producerStackMemory[64 * 1024] = {};
        FiberStack producerStack({producerStackMemory, sizeof(producerStackMemory)});
        State      state;
        state.pool = &pool;
        SC_TEST_EXPECT(scheduler.spawn(producer, producerStack,
                                       FiberTask::Procedure(
                                           [&state](FiberScheduler& currentScheduler)
                                           {
                                               state.producerWaited = state.pool->availableCount() == 0;
                                               SC_TRY(state.pool->waitForAvailableTasks(currentScheduler, 2));
                                               if (state.completed != 2)
                                               {
                                                   return fibersTestFailure(FibersTestFailure::BatchWaitResumedEarly);
                                               }
                                               return state.pool->spawn(currentScheduler, FiberTask::Procedure(
                                                                                              [&state](FiberScheduler&)
                                                                                              {
                                                                                                  state.completed += 1;
                                                                                                  return Result(true);
                                                                                              }));
                                           })));

        FiberTask* firstTask  = nullptr;
        FiberTask* secondTask = nullptr;
        SC_TEST_EXPECT(pool.spawn(scheduler,
                                  FiberTask::Procedure(
                                      [&state](FiberScheduler&)
                                      {
                                          state.completed += 1;
                                          return Result(true);
                                      }),
                                  &firstTask));
        SC_TEST_EXPECT(pool.spawn(scheduler,
                                  FiberTask::Procedure(
                                      [&state](FiberScheduler&)
                                      {
                                          state.completed += 1;
                                          return Result(true);
                                      }),
                                  &secondTask));
        SC_TEST_EXPECT(firstTask != nullptr);
        SC_TEST_EXPECT(secondTask != nullptr);
        SC_TEST_EXPECT(firstTask != secondTask);
        SC_TEST_EXPECT(pool.availableCount() == 0);
        pool.diagnostics(diagnostics);
        SC_TEST_EXPECT(diagnostics.activeTasks == 2);
        SC_TEST_EXPECT(diagnostics.availableTasks == 0);
        SC_TEST_EXPECT(diagnostics.taskClass.activeTasks == 2);
        SC_TEST_EXPECT(diagnostics.stackClass.activeStacks == 2);
        SC_TEST_EXPECT(not pool.close());
        SC_TEST_EXPECT(scheduler.run());
        SC_TEST_EXPECT(state.producerWaited);
        SC_TEST_EXPECT(state.completed == 3);
        SC_TEST_EXPECT(pool.activeCount() == 0);
        SC_TEST_EXPECT(pool.availableCount() == 2);
        pool.diagnostics(diagnostics);
        SC_TEST_EXPECT(diagnostics.taskClass.peakActiveTasks == 2);
        SC_TEST_EXPECT(diagnostics.stackClass.peakActiveStacks == 2);

        FiberTaskGroup group(scheduler);
        FiberTask*     groupedTask = nullptr;
        SC_TEST_EXPECT(
            group.spawn(pool, FiberTask::Procedure([](FiberScheduler&) { return Result(true); }), &groupedTask));
        SC_TEST_EXPECT(group.waitAll());
        SC_TEST_EXPECT(groupedTask != nullptr);
        SC_TEST_EXPECT(pool.availableCount() == 1);
        SC_TEST_EXPECT(taskClass.activeCount() == 1);
        SC_TEST_EXPECT(stackClass.activeCount() == 0);
        SC_TEST_EXPECT(not taskClass.release(*groupedTask));
        SC_TEST_EXPECT(group.reset());
        SC_TEST_EXPECT(pool.availableCount() == 2);
        SC_TEST_EXPECT(taskClass.activeCount() == 0);

        SC_TEST_EXPECT(pool.close());
        SC_TEST_EXPECT(taskClass.close());
        stackClass.release();
        SC_TEST_EXPECT(allocator.close());
    }

    void classBackedTaskPoolCancellation()
    {
        struct State
        {
            FiberTaskPool* pool          = nullptr;
            bool           waitCancelled = false;
        };

        char            taskMemory[64 * 1024] = {};
        FiberAllocator  allocator;
        FiberTaskClass  taskClass;
        FiberStackClass stackClass;
        FiberTaskPool   pool;
        SC_TEST_EXPECT(allocator.createFixed(taskMemory));
        SC_TEST_EXPECT(taskClass.create(allocator, {1}));
        SC_TEST_EXPECT(stackClass.reserve({64 * 1024, 1, false}));
        SC_TEST_EXPECT(pool.create(taskClass, stackClass));

        FiberScheduler scheduler;
        FiberTask*     pooledTask = nullptr;
        SC_TEST_EXPECT(pool.spawn(scheduler,
                                  FiberTask::Procedure(
                                      [](FiberScheduler& currentScheduler)
                                      {
                                          for (;;)
                                          {
                                              SC_TRY(currentScheduler.yield());
                                          }
                                      }),
                                  &pooledTask));

        FiberTask  producer;
        char       producerStackMemory[64 * 1024] = {};
        FiberStack producerStack({producerStackMemory, sizeof(producerStackMemory)});
        State      state;
        state.pool = &pool;
        SC_TEST_EXPECT(scheduler.spawn(producer, producerStack,
                                       FiberTask::Procedure(
                                           [&state](FiberScheduler& currentScheduler)
                                           {
                                               state.waitCancelled =
                                                   not state.pool->waitForSpawnCapacity(currentScheduler);
                                               return Result(true);
                                           })));

        SC_TEST_EXPECT(scheduler.runOnce());
        SC_TEST_EXPECT(scheduler.runOnce());
        SC_TEST_EXPECT(producer.status() == FiberTaskStatus::Waiting);
        SC_TEST_EXPECT(scheduler.requestCancel(producer));
        SC_TEST_EXPECT(scheduler.requestCancel(*pooledTask));
        SC_TEST_EXPECT(scheduler.run());
        SC_TEST_EXPECT(state.waitCancelled);
        SC_TEST_EXPECT(producer.result());
        SC_TEST_EXPECT(not pooledTask->result());
        SC_TEST_EXPECT(pool.availableCount() == 1);
        SC_TEST_EXPECT(pool.close());
        SC_TEST_EXPECT(taskClass.close());
        stackClass.release();
        SC_TEST_EXPECT(allocator.close());
    }

    void classBackedTaskPoolWorkers()
    {
        static constexpr size_t NumWorkers = 4;
        static constexpr size_t NumSlots   = 256;
        static constexpr size_t NumJobs    = 256;

        struct State
        {
            FiberTaskPool*  pool = nullptr;
            FiberEvent*     gate = nullptr;
            Atomic<int32_t> submitted;
            Atomic<int32_t> completed;
        };

        static char     taskMemory[NumSlots * sizeof(FiberTask) + NumSlots + 4096] = {};
        FiberAllocator  allocator;
        FiberTaskClass  taskClass;
        FiberStackClass stackClass;
        FiberTaskPool   pool;
        SC_TEST_EXPECT(allocator.createFixed(taskMemory));
        SC_TEST_EXPECT(taskClass.create(allocator, {NumSlots}));
        SC_TEST_EXPECT(stackClass.reserve({32 * 1024, NumSlots, true}));
        SC_TEST_EXPECT(pool.create(taskClass, stackClass));

        FiberScheduler scheduler;
        FiberTask      producer;
        static char    producerStackMemory[64 * 1024] = {};
        FiberStack     producerStack({producerStackMemory, sizeof(producerStackMemory)});
        FiberEvent     gate;
        State          state;
        state.pool = &pool;
        state.gate = &gate;
        SC_TEST_EXPECT(scheduler.spawn(
            producer, producerStack,
            FiberTask::Procedure(
                [&state](FiberScheduler& currentScheduler)
                {
                    for (size_t idx = 0; idx < NumJobs; ++idx)
                    {
                        while (not state.pool->hasAvailableTask())
                        {
                            SC_TRY(state.pool->waitForSpawnCapacity(currentScheduler));
                        }
                        SC_TRY(state.pool->spawn(currentScheduler, FiberTask::Procedure(
                                                                       [&state](FiberScheduler& childScheduler)
                                                                       {
                                                                           SC_TRY(state.gate->wait(childScheduler));
                                                                           for (size_t yield = 0; yield < 4; ++yield)
                                                                           {
                                                                               SC_TRY(childScheduler.yield());
                                                                           }
                                                                           state.completed.fetch_add(1);
                                                                           return Result(true);
                                                                       })));
                        state.submitted.fetch_add(1);
                        if (idx + 1 == NumSlots)
                        {
                            SC_TRY(state.gate->signal(currentScheduler));
                        }
                    }
                    return Result(true);
                })));

        FiberWorker       workers[NumWorkers];
        FiberWorkerThread threads[NumWorkers];
        FiberWorkerPool   workerPool;
        SC_TEST_EXPECT(workerPool.start(scheduler, {workers, NumWorkers}, {threads, NumWorkers}));
        SC_TEST_EXPECT(workerPool.join());
        SC_TEST_EXPECT(producer.result());
        SC_TEST_EXPECT(state.submitted.load() == static_cast<int32_t>(NumJobs));
        SC_TEST_EXPECT(state.completed.load() == static_cast<int32_t>(NumJobs));
        SC_TEST_EXPECT(pool.activeCount() == 0);
        SC_TEST_EXPECT(pool.availableCount() == NumSlots);

        FiberTaskPoolDiagnostics diagnostics;
        pool.diagnostics(diagnostics);
        SC_TEST_EXPECT(diagnostics.taskClass.peakActiveTasks == NumSlots);
        SC_TEST_EXPECT(diagnostics.stackClass.peakActiveStacks == NumSlots);
        SC_TEST_EXPECT(diagnostics.stackClass.committedSizeBytes < diagnostics.stackClass.peakCommittedBytes);
        SC_TEST_EXPECT(pool.close());
        SC_TEST_EXPECT(taskClass.close());
        stackClass.release();
        SC_TEST_EXPECT(allocator.close());
    }

    void deadlockDetection()
    {
        FiberScheduler scheduler;
        FiberCounter   counter;
        FiberTask      task;
        configureScheduler(scheduler);

        char       stackMemory[64 * 1024] = {};
        FiberStack stack                  = stackForTest({stackMemory, sizeof(stackMemory)});

        scheduler.add(counter);
        SC_TEST_EXPECT(scheduler.spawn(task, stack,
                                       FiberTask::Procedure(
                                           [&counter](FiberScheduler& scheduler)
                                           {
                                               SC_TRY(scheduler.wait(counter));
                                               return Result(true);
                                           })));

        SC_TEST_EXPECT(scheduler.runOnce());
        SC_TEST_EXPECT(task.status() == FiberTaskStatus::Waiting);

        Result deadlock = scheduler.runOnce();
        SC_TEST_EXPECT(not deadlock);

        SC_TEST_EXPECT(scheduler.done(counter));
        SC_TEST_EXPECT(scheduler.run());
        SC_TEST_EXPECT(task.isCompleted());
        SC_TEST_EXPECT(task.result());
    }

    void cooperativeCancellation()
    {
        struct State
        {
            FiberTask* task        = nullptr;
            bool       sawCurrent  = false;
            bool       sawCancel   = false;
            int        yieldPoints = 0;
        };

        FiberScheduler scheduler;
        FiberTask      task;
        configureScheduler(scheduler);

        char       stackMemory[64 * 1024] = {};
        FiberStack stack                  = stackForTest({stackMemory, sizeof(stackMemory)});

        State state;
        state.task = &task;

        SC_TEST_EXPECT(scheduler.spawn(task, stack,
                                       FiberTask::Procedure(
                                           [&state](FiberScheduler& scheduler)
                                           {
                                               state.sawCurrent = scheduler.currentTask() == state.task;
                                               for (;;)
                                               {
                                                   state.yieldPoints++;
                                                   Result yieldResult = scheduler.yield();
                                                   if (not yieldResult)
                                                   {
                                                       state.sawCancel = scheduler.isCurrentTaskCancellationRequested();
                                                       return yieldResult;
                                                   }
                                               }
                                           })));

        SC_TEST_EXPECT(scheduler.runOnce());
        SC_TEST_EXPECT(task.isActive());
        SC_TEST_EXPECT(task.status() == FiberTaskStatus::Ready);
        SC_TEST_EXPECT(state.sawCurrent);
        SC_TEST_EXPECT(state.yieldPoints == 1);

        SC_TEST_EXPECT(scheduler.requestCancel(task));
        SC_TEST_EXPECT(task.isCancellationRequested());
        SC_TEST_EXPECT(scheduler.run());
        SC_TEST_EXPECT(state.sawCancel);
        SC_TEST_EXPECT(task.isCompleted());
        SC_TEST_EXPECT(not task.result());
    }

    void cancellationToken()
    {
        {
            struct State
            {
                bool sawCancel = false;
            };

            FiberScheduler               scheduler;
            FiberCancellationTokenSource tokenSource;
            FiberTask                    task;
            configureScheduler(scheduler);

            char       stackMemory[64 * 1024] = {};
            FiberStack stack                  = stackForTest({stackMemory, sizeof(stackMemory)});

            State state;
            SC_TEST_EXPECT(not tokenSource.isCancellationRequested());
            SC_TEST_EXPECT(tokenSource.token().isValid());
            SC_TEST_EXPECT(tokenSource.check());

            SC_TEST_EXPECT(scheduler.spawn(task, stack,
                                           FiberTask::Procedure(
                                               [&state](FiberScheduler& scheduler)
                                               {
                                                   for (;;)
                                                   {
                                                       Result yieldResult = scheduler.yield();
                                                       if (not yieldResult)
                                                       {
                                                           state.sawCancel =
                                                               scheduler.isCurrentTaskCancellationRequested();
                                                           return yieldResult;
                                                       }
                                                   }
                                               }),
                                           tokenSource.token()));

            SC_TEST_EXPECT(scheduler.runOnce());
            SC_TEST_EXPECT(task.status() == FiberTaskStatus::Ready);
            SC_TEST_EXPECT(scheduler.requestCancel(tokenSource));
            SC_TEST_EXPECT(tokenSource.isCancellationRequested());
            SC_TEST_EXPECT(not tokenSource.check());
            SC_TEST_EXPECT(task.isCancellationRequested());
            SC_TEST_EXPECT(scheduler.run());
            SC_TEST_EXPECT(state.sawCancel);
            SC_TEST_EXPECT(task.isCompleted());
            SC_TEST_EXPECT(not task.result());

            tokenSource.reset();
            SC_TEST_EXPECT(not tokenSource.isCancellationRequested());
        }

        {
            FiberScheduler               scheduler;
            FiberCancellationTokenSource tokenSource;
            FiberCounter                 counter;
            FiberTask                    waitingTask;
            configureScheduler(scheduler);

            char       stackMemory[64 * 1024] = {};
            FiberStack stack                  = stackForTest({stackMemory, sizeof(stackMemory)});

            scheduler.add(counter);
            SC_TEST_EXPECT(scheduler.spawn(waitingTask, stack,
                                           FiberTask::Procedure(
                                               [&counter](FiberScheduler& scheduler)
                                               {
                                                   SC_TRY(scheduler.wait(counter));
                                                   return Result(true);
                                               }),
                                           tokenSource.token()));

            SC_TEST_EXPECT(scheduler.runOnce());
            SC_TEST_EXPECT(waitingTask.status() == FiberTaskStatus::Waiting);
            SC_TEST_EXPECT(scheduler.requestCancel(tokenSource));
            SC_TEST_EXPECT(waitingTask.status() == FiberTaskStatus::Ready);
            SC_TEST_EXPECT(scheduler.run());
            SC_TEST_EXPECT(waitingTask.isCompleted());
            SC_TEST_EXPECT(not waitingTask.result());

            SC_TEST_EXPECT(counter.value() == 1);
            SC_TEST_EXPECT(scheduler.done(counter));
        }

        {
            FiberScheduler               scheduler;
            FiberCancellationTokenSource tokenSource;
            FiberTask                    task;
            configureScheduler(scheduler);

            char       stackMemory[64 * 1024] = {};
            FiberStack stack                  = stackForTest({stackMemory, sizeof(stackMemory)});

            tokenSource.requestCancel();
            SC_TEST_EXPECT(scheduler.spawn(
                task, stack, FiberTask::Procedure([](FiberScheduler& scheduler) { return scheduler.yield(); }),
                tokenSource.token()));
            SC_TEST_EXPECT(task.isCancellationRequested());
            SC_TEST_EXPECT(scheduler.run());
            SC_TEST_EXPECT(task.isCompleted());
            SC_TEST_EXPECT(not task.result());
        }
    }

    void schedulerShutdown()
    {
        struct State
        {
            FiberCounter* counter          = nullptr;
            bool          yieldingCanceled = false;
            bool          waitingCanceled  = false;
        };

        FiberScheduler scheduler;
        FiberCounter   counter;
        FiberTask      yieldingTask;
        FiberTask      waitingTask;
        configureScheduler(scheduler);

        char       yieldingStackMemory[64 * 1024] = {};
        char       waitingStackMemory[64 * 1024]  = {};
        FiberStack yieldingStack                  = stackForTest({yieldingStackMemory, sizeof(yieldingStackMemory)});
        FiberStack waitingStack                   = stackForTest({waitingStackMemory, sizeof(waitingStackMemory)});

        State state;
        state.counter = &counter;

        scheduler.add(counter);
        SC_TEST_EXPECT(scheduler.spawn(yieldingTask, yieldingStack,
                                       FiberTask::Procedure(
                                           [&state](FiberScheduler& scheduler)
                                           {
                                               for (;;)
                                               {
                                                   Result result = scheduler.yield();
                                                   if (not result)
                                                   {
                                                       state.yieldingCanceled = true;
                                                       return result;
                                                   }
                                               }
                                           })));
        SC_TEST_EXPECT(scheduler.spawn(waitingTask, waitingStack,
                                       FiberTask::Procedure(
                                           [&state](FiberScheduler& scheduler)
                                           {
                                               Result result = scheduler.wait(*state.counter);
                                               if (not result)
                                               {
                                                   state.waitingCanceled = true;
                                               }
                                               return result;
                                           })));

        SC_TEST_EXPECT(scheduler.runOnce());
        SC_TEST_EXPECT(scheduler.runOnce());
        SC_TEST_EXPECT(yieldingTask.status() == FiberTaskStatus::Ready);
        SC_TEST_EXPECT(waitingTask.status() == FiberTaskStatus::Waiting);
        SC_TEST_EXPECT(scheduler.shutdown());
        SC_TEST_EXPECT(state.yieldingCanceled);
        SC_TEST_EXPECT(state.waitingCanceled);
        SC_TEST_EXPECT(yieldingTask.isCompleted());
        SC_TEST_EXPECT(waitingTask.isCompleted());
        SC_TEST_EXPECT(not yieldingTask.result());
        SC_TEST_EXPECT(not waitingTask.result());
        SC_TEST_EXPECT(not scheduler.hasActiveFibers());

        SC_TEST_EXPECT(counter.value() == 1);
        SC_TEST_EXPECT(scheduler.done(counter));

        SC_TEST_EXPECT(scheduler.shutdown());
        SC_TEST_EXPECT(scheduler.spawn(yieldingTask, yieldingStack,
                                       FiberTask::Procedure([](FiberScheduler&) { return Result(true); })));
        SC_TEST_EXPECT(scheduler.run());
        SC_TEST_EXPECT(yieldingTask.isCompleted());
        SC_TEST_EXPECT(yieldingTask.result());
    }

    void cancelWaitingTask()
    {
        FiberScheduler scheduler;
        FiberCounter   counter;
        FiberTask      task;
        configureScheduler(scheduler);

        char       stackMemory[64 * 1024] = {};
        FiberStack stack                  = stackForTest({stackMemory, sizeof(stackMemory)});

        scheduler.add(counter);
        SC_TEST_EXPECT(scheduler.spawn(task, stack,
                                       FiberTask::Procedure(
                                           [&counter](FiberScheduler& scheduler)
                                           {
                                               SC_TRY(scheduler.wait(counter));
                                               return Result(true);
                                           })));

        SC_TEST_EXPECT(scheduler.runOnce());
        SC_TEST_EXPECT(task.status() == FiberTaskStatus::Waiting);
        SC_TEST_EXPECT(scheduler.requestCancel(task));
        SC_TEST_EXPECT(task.status() == FiberTaskStatus::Ready);
        SC_TEST_EXPECT(scheduler.run());
        SC_TEST_EXPECT(task.isCompleted());
        SC_TEST_EXPECT(not task.result());

        SC_TEST_EXPECT(counter.value() == 1);
        SC_TEST_EXPECT(scheduler.done(counter));
        SC_TEST_EXPECT(counter.value() == 0);
    }

    void uninterruptibleWaitCancellation()
    {
        struct State
        {
            FiberCounter* counter = nullptr;
            FiberTask*    waiter  = nullptr;

            bool resumed           = false;
            bool resumedBeforeDone = false;
        };

        FiberScheduler scheduler;
        FiberCounter   counter;
        FiberTask      waiter;
        FiberTask      canceller;
        configureScheduler(scheduler);

        char       waiterStackMemory[64 * 1024]    = {};
        char       cancellerStackMemory[64 * 1024] = {};
        FiberStack waiterStack                     = stackForTest({waiterStackMemory, sizeof(waiterStackMemory)});
        FiberStack cancellerStack                  = stackForTest({cancellerStackMemory, sizeof(cancellerStackMemory)});

        State state;
        state.counter = &counter;
        state.waiter  = &waiter;

        scheduler.add(counter);
        SC_TEST_EXPECT(scheduler.spawn(waiter, waiterStack,
                                       FiberTask::Procedure(
                                           [&state](FiberScheduler& scheduler)
                                           {
                                               SC_TRY(scheduler.waitUninterruptible(*state.counter));
                                               state.resumed = true;
                                               return Result(true);
                                           })));
        SC_TEST_EXPECT(scheduler.spawn(canceller, cancellerStack,
                                       FiberTask::Procedure(
                                           [&state](FiberScheduler& scheduler)
                                           {
                                               SC_TRY(scheduler.requestCancel(*state.waiter));
                                               SC_TRY(scheduler.yield());
                                               state.resumedBeforeDone = state.resumed;
                                               SC_TRY(scheduler.requestCancel(*state.waiter));
                                               SC_TRY(scheduler.done(*state.counter));
                                               return Result(true);
                                           })));

        SC_TEST_EXPECT(scheduler.run());
        SC_TEST_EXPECT(not state.resumedBeforeDone);
        SC_TEST_EXPECT(state.resumed);
        SC_TEST_EXPECT(counter.value() == 0);
        SC_TEST_EXPECT(waiter.isCompleted());
        SC_TEST_EXPECT(canceller.isCompleted());
        SC_TEST_EXPECT(waiter.result());
        SC_TEST_EXPECT(canceller.result());
    }

    void taskGroup()
    {
        struct State
        {
            int completed = 0;
        };

        FiberScheduler scheduler;
        FiberTask      firstTask;
        FiberTask      secondTask;

        char       firstStackMemory[64 * 1024]  = {};
        char       secondStackMemory[64 * 1024] = {};
        FiberStack firstStack({firstStackMemory, sizeof(firstStackMemory)});
        FiberStack secondStack({secondStackMemory, sizeof(secondStackMemory)});

        State          state;
        FiberTaskGroup group(scheduler);
        SC_TEST_EXPECT(group.spawn(firstTask, firstStack,
                                   FiberTask::Procedure(
                                       [&state](FiberScheduler& scheduler)
                                       {
                                           SC_TRY(scheduler.yield());
                                           state.completed++;
                                           return Result(true);
                                       })));
        SC_TEST_EXPECT(group.spawn(secondTask, secondStack,
                                   FiberTask::Procedure(
                                       [&state](FiberScheduler&)
                                       {
                                           state.completed++;
                                           return Result(true);
                                       })));
        SC_TEST_EXPECT(group.pending() == 2);
        SC_TEST_EXPECT(group.wait());
        SC_TEST_EXPECT(group.pending() == 0);
        SC_TEST_EXPECT(state.completed == 2);
        SC_TEST_EXPECT(firstTask.result());
        SC_TEST_EXPECT(secondTask.result());

        {
            struct GroupOptionsState
            {
                FiberTask* task      = nullptr;
                bool       sawTask   = false;
                int        completed = 0;
            };

            FiberScheduler optionsScheduler;
            FiberTask      optionsTask;
            char           optionsStackMemory[64 * 1024] = {};
            FiberStack     optionsStack({optionsStackMemory, sizeof(optionsStackMemory)});

            GroupOptionsState     optionsState;
            FiberTaskGroup        optionsGroup(optionsScheduler);
            FiberTaskSpawnOptions options;
            options.userData    = &optionsState;
            options.setUserData = true;
            SC_TEST_EXPECT(optionsGroup.spawn(
                optionsTask, optionsStack,
                FiberTask::Procedure(
                    [](FiberScheduler& scheduler)
                    {
                        FiberTask* current = scheduler.currentTask();
                        if (current == nullptr)
                        {
                            return fibersTestFailure(FibersTestFailure::CurrentTaskUnavailable);
                        }
                        GroupOptionsState* state = static_cast<GroupOptionsState*>(current->userData());
                        if (state == nullptr)
                        {
                            return fibersTestFailure(FibersTestFailure::TaskUserDataUnavailable);
                        }
                        state->sawTask = current == state->task;
                        state->completed++;
                        return Result(true);
                    }),
                options));
            optionsState.task = &optionsTask;
            SC_TEST_EXPECT(optionsTask.userData() == &optionsState);
            SC_TEST_EXPECT(optionsGroup.waitAll());
            SC_TEST_EXPECT(optionsState.sawTask);
            SC_TEST_EXPECT(optionsState.completed == 1);
            SC_TEST_EXPECT(optionsTask.result());
            SC_TEST_EXPECT(optionsGroup.reset());

            FiberTask     poolTasks[1];
            char          poolStackMemory[64 * 1024] = {};
            FiberTaskPool pool({poolTasks, 1}, {poolStackMemory, sizeof(poolStackMemory)}, 64 * 1024);
            FiberTask*    spawnedTask = nullptr;
            SC_TEST_EXPECT(optionsGroup.spawn(
                pool,
                FiberTask::Procedure(
                    [](FiberScheduler& scheduler)
                    {
                        FiberTask* current = scheduler.currentTask();
                        if (current == nullptr)
                        {
                            return fibersTestFailure(FibersTestFailure::CurrentTaskUnavailable);
                        }
                        GroupOptionsState* state = static_cast<GroupOptionsState*>(current->userData());
                        if (state == nullptr)
                        {
                            return fibersTestFailure(FibersTestFailure::TaskUserDataUnavailable);
                        }
                        state->sawTask = current == state->task;
                        state->completed++;
                        return Result(true);
                    }),
                options, &spawnedTask));
            optionsState.task = spawnedTask;
            SC_TEST_EXPECT(spawnedTask != nullptr);
            if (spawnedTask != nullptr)
            {
                SC_TEST_EXPECT(spawnedTask->userData() == &optionsState);
                SC_TEST_EXPECT(optionsGroup.waitAll());
                SC_TEST_EXPECT(spawnedTask->result());
            }
            SC_TEST_EXPECT(optionsState.sawTask);
            SC_TEST_EXPECT(optionsState.completed == 2);
            SC_TEST_EXPECT(optionsGroup.reset());

            FiberCounter invalidCounter;
            options.counter       = &invalidCounter;
            Result invalidOptions = optionsGroup.spawn(
                optionsTask, optionsStack, FiberTask::Procedure([](FiberScheduler&) { return Result(true); }), options);
            SC_TEST_EXPECT(not invalidOptions);
        }

        {
            struct CancelState
            {
                FiberTask*  childTask         = nullptr;
                FiberStack* childStack        = nullptr;
                bool        parentEnteredWait = false;
                bool        parentCanceled    = false;
                bool        childCanceled     = false;
            };

            FiberScheduler cancelScheduler;
            FiberTask      parentTask;
            FiberTask      childTask;

            char       parentStackMemory[64 * 1024] = {};
            char       childStackMemory[64 * 1024]  = {};
            FiberStack parentStack({parentStackMemory, sizeof(parentStackMemory)});
            FiberStack childStack({childStackMemory, sizeof(childStackMemory)});

            CancelState cancelState;
            cancelState.childTask  = &childTask;
            cancelState.childStack = &childStack;

            SC_TEST_EXPECT(
                cancelScheduler.spawn(parentTask, parentStack,
                                      FiberTask::Procedure(
                                          [&cancelState](FiberScheduler& scheduler)
                                          {
                                              FiberTaskGroup childGroup(scheduler);
                                              SC_TRY(childGroup.spawn(*cancelState.childTask, *cancelState.childStack,
                                                                      FiberTask::Procedure(
                                                                          [&cancelState](FiberScheduler& scheduler)
                                                                          {
                                                                              for (;;)
                                                                              {
                                                                                  Result result = scheduler.yield();
                                                                                  if (not result)
                                                                                  {
                                                                                      cancelState.childCanceled = true;
                                                                                      return result;
                                                                                  }
                                                                              }
                                                                          })));

                                              cancelState.parentEnteredWait = true;
                                              Result result                 = childGroup.waitAllCancelOnParentCancel();
                                              if (not result)
                                              {
                                                  cancelState.parentCanceled = true;
                                              }
                                              return result;
                                          })));

            SC_TEST_EXPECT(cancelScheduler.runOnce());
            SC_TEST_EXPECT(cancelState.parentEnteredWait);
            SC_TEST_EXPECT(parentTask.status() == FiberTaskStatus::Waiting);
            SC_TEST_EXPECT(cancelScheduler.requestCancel(parentTask));
            SC_TEST_EXPECT(cancelScheduler.run());
            SC_TEST_EXPECT(cancelState.parentCanceled);
            SC_TEST_EXPECT(cancelState.childCanceled);
            SC_TEST_EXPECT(parentTask.isCompleted());
            SC_TEST_EXPECT(childTask.isCompleted());
            SC_TEST_EXPECT(not parentTask.result());
            SC_TEST_EXPECT(not childTask.result());
            SC_TEST_EXPECT(not cancelScheduler.hasActiveFibers());
        }
    }

    void taskGroupErrors()
    {
        {
            struct State
            {
                bool longTaskCanceled = false;
            };

            FiberScheduler scheduler;
            FiberTask      longTask;
            FiberTask      failingTask;

            char       longStackMemory[64 * 1024]    = {};
            char       failingStackMemory[64 * 1024] = {};
            FiberStack longStack({longStackMemory, sizeof(longStackMemory)});
            FiberStack failingStack({failingStackMemory, sizeof(failingStackMemory)});

            State          state;
            FiberTaskGroup group(scheduler);
            SC_TEST_EXPECT(group.spawn(longTask, longStack,
                                       FiberTask::Procedure(
                                           [&state](FiberScheduler& scheduler)
                                           {
                                               for (;;)
                                               {
                                                   Result yieldResult = scheduler.yield();
                                                   if (not yieldResult)
                                                   {
                                                       state.longTaskCanceled = true;
                                                       return yieldResult;
                                                   }
                                               }
                                           })));
            SC_TEST_EXPECT(group.spawn(failingTask, failingStack,
                                       FiberTask::Procedure(
                                           [](FiberScheduler& scheduler)
                                           {
                                               SC_TRY(scheduler.yield());
                                               return fibersTestFailure(FibersTestFailure::ExpectedTaskGroupFailure);
                                           })));

            Result firstError(true);
            Result waitResult = group.waitCancelOnError(&firstError);
            SC_TEST_EXPECT(not waitResult);
            SC_TEST_EXPECT(not firstError);
            SC_TEST_EXPECT(state.longTaskCanceled);
            SC_TEST_EXPECT(longTask.isCompleted());
            SC_TEST_EXPECT(failingTask.isCompleted());
            SC_TEST_EXPECT(group.pending() == 0);
        }

        runIndependentScenario(
            [&]
            {
                FiberScheduler scheduler;
                FiberTask      firstFailingTask;
                FiberTask      secondFailingTask;
                FiberTask      successfulTask;

                char       firstFailingStackMemory[64 * 1024]  = {};
                char       secondFailingStackMemory[64 * 1024] = {};
                char       successfulStackMemory[64 * 1024]    = {};
                FiberStack firstFailingStack({firstFailingStackMemory, sizeof(firstFailingStackMemory)});
                FiberStack secondFailingStack({secondFailingStackMemory, sizeof(secondFailingStackMemory)});
                FiberStack successfulStack({successfulStackMemory, sizeof(successfulStackMemory)});

                FiberTaskGroup group(scheduler);
                SC_TEST_EXPECT(
                    group.spawn(firstFailingTask, firstFailingStack,
                                FiberTask::Procedure([](FiberScheduler&)
                                                     { return Result::Error(ResultCategory(0x80000000u), 101u); })));
                SC_TEST_EXPECT(group.spawn(successfulTask, successfulStack,
                                           FiberTask::Procedure([](FiberScheduler&) { return Result(true); })));
                SC_TEST_EXPECT(group.spawn(secondFailingTask, secondFailingStack,
                                           FiberTask::Procedure(
                                               [](FiberScheduler& scheduler)
                                               {
                                                   SC_TRY(scheduler.yield());
                                                   return Result::Error(ResultCategory(0x80000000u), 102u);
                                               })));

                Result firstError(true);
                Result waitResult = group.waitAll(&firstError);
                SC_TEST_EXPECT(not waitResult);
                SC_TEST_EXPECT(not firstError);
                SC_TEST_EXPECT(firstFailingTask.isCompleted());
                SC_TEST_EXPECT(secondFailingTask.isCompleted());
                SC_TEST_EXPECT(successfulTask.isCompleted());
                SC_TEST_EXPECT(firstFailingTask.result().isError(ResultCategory(0x80000000u), 101u));
                SC_TEST_EXPECT(secondFailingTask.result().isError(ResultCategory(0x80000000u), 102u));
                SC_TEST_EXPECT(group.pending() == 0);
                SC_TEST_EXPECT(group.countErrors() == 2);

                FiberTaskGroupError errors[2];
                size_t              numErrors = 0;
                SC_TEST_EXPECT(group.collectErrors(errors, numErrors));
                SC_TEST_EXPECT(numErrors == 2);

                bool foundFirstError  = false;
                bool foundSecondError = false;
                for (const FiberTaskGroupError& error : errors)
                {
                    if (error.task == &firstFailingTask)
                    {
                        foundFirstError = true;
                        SC_TEST_EXPECT(error.result.isError(ResultCategory(0x80000000u), 101u));
                    }
                    if (error.task == &secondFailingTask)
                    {
                        foundSecondError = true;
                        SC_TEST_EXPECT(error.result.isError(ResultCategory(0x80000000u), 102u));
                    }
                }
                SC_TEST_EXPECT(foundFirstError);
                SC_TEST_EXPECT(foundSecondError);

                FiberTaskGroupError smallErrors[1];
                numErrors          = 0;
                Result smallResult = group.collectErrors(smallErrors, numErrors);
                SC_TEST_EXPECT(smallResult.isError(FibersResultCategory, FibersError::GroupStorageTooSmall));
                SC_TEST_EXPECT(numErrors == 1);
            });

        runIndependentScenario(
            [&]
            {
                FiberScheduler scheduler;
                FiberTask      tasks[2];
                char           stackMemory[2 * 64 * 1024] = {};
                FiberTaskPool  pool({tasks, 2}, {stackMemory, sizeof(stackMemory)}, 64 * 1024);
                FiberTaskGroup group(scheduler);

                SC_TEST_EXPECT(group.spawn(pool, FiberTask::Procedure(
                                                     [](FiberScheduler& scheduler)
                                                     {
                                                         SC_TRY(scheduler.yield());
                                                         return Result(true);
                                                     })));
                SC_TEST_EXPECT(group.spawn(pool, FiberTask::Procedure(
                                                     [](FiberScheduler& scheduler)
                                                     {
                                                         SC_TRY(scheduler.yield());
                                                         return Result(true);
                                                     })));
                FiberTask* noSlotTask = &tasks[0];
                Result     noSlot =
                    group.spawn(pool, FiberTask::Procedure([](FiberScheduler&) { return Result(true); }), &noSlotTask);
                SC_TEST_EXPECT(noSlot.isError(FibersResultCategory, FibersError::SlotUnavailable));
                SC_TEST_EXPECT(noSlotTask == nullptr);
                SC_TEST_EXPECT(group.waitAll());
            });

        runIndependentScenario(
            [&]
            {
                FiberScheduler scheduler;
                FiberTask      task;
                char           stackMemory[64 * 1024] = {};
                FiberTaskPool  pool({&task, 1}, {stackMemory, sizeof(stackMemory)}, sizeof(stackMemory));
                FiberTaskGroup group(scheduler);

                FiberTask* firstTask = nullptr;
                SC_TEST_EXPECT(group.spawn(
                    pool,
                    FiberTask::Procedure([](FiberScheduler&)
                                         { return fibersTestFailure(FibersTestFailure::ExpectedRetainedError); }),
                    &firstTask));
                SC_TEST_EXPECT(firstTask == &task);
                SC_TEST_EXPECT(group.reset().isError(FibersResultCategory, FibersError::InvalidState));

                Result firstWait = group.waitAll();
                SC_TEST_EXPECT(not firstWait);
                SC_TEST_EXPECT(group.pending() == 0);
                SC_TEST_EXPECT(group.countErrors() == 1);
                SC_TEST_EXPECT(pool.availableCount() == 0);

                FiberTaskGroupError errors[1];
                size_t              numErrors = 0;
                SC_TEST_EXPECT(group.collectErrors(errors, numErrors));
                SC_TEST_EXPECT(numErrors == 1);
                SC_TEST_EXPECT(errors[0].task == firstTask);
                SC_TEST_EXPECT(not errors[0].result);

                FiberTask* unavailableTask = &task;
                SC_TEST_EXPECT(not pool.spawn(
                    scheduler, FiberTask::Procedure([](FiberScheduler&) { return Result(true); }), &unavailableTask));
                SC_TEST_EXPECT(unavailableTask == nullptr);
                FiberStack directStack({stackMemory, sizeof(stackMemory)});
                SC_TEST_EXPECT(not scheduler.spawn(task, directStack,
                                                   FiberTask::Procedure([](FiberScheduler&) { return Result(true); })));

                SC_TEST_EXPECT(task.status() == FiberTaskStatus::Completed);
                SC_TEST_EXPECT(not task.result());

                FiberTask* nextWaveTask = &task;
                SC_TEST_EXPECT(
                    group.spawn(pool, FiberTask::Procedure([](FiberScheduler&) { return Result(true); }), &nextWaveTask)
                        .isError(FibersResultCategory, FibersError::GroupNotReset));
                SC_TEST_EXPECT(nextWaveTask == nullptr);

                SC_TEST_EXPECT(group.reset());
                SC_TEST_EXPECT(pool.availableCount() == 1);
                SC_TEST_EXPECT(group.spawn(pool, FiberTask::Procedure([](FiberScheduler&) { return Result(true); }),
                                           &nextWaveTask));
                SC_TEST_EXPECT(nextWaveTask == &task);
                SC_TEST_EXPECT(group.waitAll());
                SC_TEST_EXPECT(group.reset());
                SC_TEST_EXPECT(pool.availableCount() == 1);
            });
    }

    void taskPool()
    {
        struct State
        {
            int completed = 0;
        };

        FiberScheduler scheduler;
        FiberTask      tasks[2];
        char           stackMemory[2 * 64 * 1024] = {};
        FiberTaskPool  pool({tasks, 2}, {stackMemory, sizeof(stackMemory)}, 64 * 1024);

        State state;
        SC_TEST_EXPECT(pool.capacity() == 2);
        SC_TEST_EXPECT(pool.activeCount() == 0);
        SC_TEST_EXPECT(pool.availableCount() == 2);
        SC_TEST_EXPECT(pool.stackSizeInBytes() == 64 * 1024);

        FiberTaskPoolDiagnostics diagnostics;
        pool.diagnostics(diagnostics);
        SC_TEST_EXPECT(not diagnostics.classBacked);
        SC_TEST_EXPECT(diagnostics.capacity == 2);
        SC_TEST_EXPECT(diagnostics.activeTasks == 0);
        SC_TEST_EXPECT(diagnostics.availableTasks == 2);
        SC_TEST_EXPECT(diagnostics.taskClass.capacity == 2);
        SC_TEST_EXPECT(diagnostics.stackClass.capacity == 2);
        SC_TEST_EXPECT(diagnostics.stackClass.committedSizeBytes == sizeof(stackMemory));
        pool.fillHighWaterMarks();
        SC_TEST_EXPECT(pool.spawn(scheduler, FiberTask::Procedure(
                                                 [&state](FiberScheduler& scheduler)
                                                 {
                                                     SC_TRY(scheduler.yield());
                                                     state.completed++;
                                                     return Result(true);
                                                 })));
        SC_TEST_EXPECT(pool.activeCount() == 1);
        SC_TEST_EXPECT(pool.availableCount() == 1);
        SC_TEST_EXPECT(pool.spawn(scheduler, FiberTask::Procedure(
                                                 [&state](FiberScheduler&)
                                                 {
                                                     state.completed++;
                                                     return Result(true);
                                                 })));
        SC_TEST_EXPECT(pool.activeCount() == 2);
        SC_TEST_EXPECT(pool.availableCount() == 0);
        pool.diagnostics(diagnostics);
        SC_TEST_EXPECT(diagnostics.activeTasks == 2);
        SC_TEST_EXPECT(diagnostics.availableTasks == 0);

        FiberTask* fullPoolTask = &tasks[0];
        Result     fullPool =
            pool.spawn(scheduler, FiberTask::Procedure([](FiberScheduler&) { return Result(true); }), &fullPoolTask);
        SC_TEST_EXPECT(fullPool.isError(FibersResultCategory, FibersError::SlotUnavailable));
        SC_TEST_EXPECT(fullPoolTask == nullptr);
        SC_TEST_EXPECT(scheduler.run());
        SC_TEST_EXPECT(state.completed == 2);
        SC_TEST_EXPECT(pool.activeCount() == 0);
        SC_TEST_EXPECT(pool.availableCount() == 2);

        size_t firstStackUsed = 0;
        SC_TEST_EXPECT(pool.stackHighWaterUsedBytes(0, firstStackUsed));
        SC_TEST_EXPECT(firstStackUsed > 0);
        SC_TEST_EXPECT(firstStackUsed < pool.stackSizeInBytes());

        SC_TEST_EXPECT(pool.spawn(scheduler, FiberTask::Procedure(
                                                 [&state](FiberScheduler&)
                                                 {
                                                     state.completed++;
                                                     return Result(true);
                                                 })));
        SC_TEST_EXPECT(scheduler.run());
        SC_TEST_EXPECT(state.completed == 3);

        FiberTask     rotatingTasks[3];
        char          rotatingStackMemory[3 * 64 * 1024] = {};
        FiberTaskPool rotatingPool({rotatingTasks, 3}, {rotatingStackMemory, sizeof(rotatingStackMemory)}, 64 * 1024);
        FiberTask*    spawnedTask       = nullptr;
        int           rotatingCompleted = 0;

        SC_TEST_EXPECT(rotatingPool.spawn(scheduler,
                                          FiberTask::Procedure(
                                              [&rotatingCompleted](FiberScheduler&)
                                              {
                                                  rotatingCompleted++;
                                                  return Result(true);
                                              }),
                                          &spawnedTask));
        SC_TEST_EXPECT(spawnedTask == &rotatingTasks[0]);
        SC_TEST_EXPECT(rotatingPool.spawn(scheduler,
                                          FiberTask::Procedure(
                                              [&rotatingCompleted](FiberScheduler&)
                                              {
                                                  rotatingCompleted++;
                                                  return Result(true);
                                              }),
                                          &spawnedTask));
        SC_TEST_EXPECT(spawnedTask == &rotatingTasks[1]);
        SC_TEST_EXPECT(scheduler.run());
        SC_TEST_EXPECT(rotatingCompleted == 2);

        SC_TEST_EXPECT(rotatingPool.spawn(scheduler,
                                          FiberTask::Procedure(
                                              [&rotatingCompleted](FiberScheduler&)
                                              {
                                                  rotatingCompleted++;
                                                  return Result(true);
                                              }),
                                          &spawnedTask));
        SC_TEST_EXPECT(spawnedTask == &rotatingTasks[2]);
        SC_TEST_EXPECT(scheduler.run());
        SC_TEST_EXPECT(rotatingCompleted == 3);
    }

    void taskPoolAvailabilityWait()
    {
        struct State
        {
            int completed = 0;
            int waited    = 0;
        };

        FiberScheduler scheduler;
        FiberTask      poolTasks[2];
        char           poolStacks[2 * 64 * 1024] = {};
        FiberTaskPool  pool({poolTasks, 2}, {poolStacks, sizeof(poolStacks)}, 64 * 1024);
        FiberTask      producerTask;
        char           producerStackMemory[64 * 1024] = {};
        FiberStack     producerStack({producerStackMemory, sizeof(producerStackMemory)});
        State          state;

        SC_TEST_EXPECT(scheduler.spawn(producerTask, producerStack,
                                       FiberTask::Procedure(
                                           [&pool, &state](FiberScheduler& scheduler)
                                           {
                                               if (not pool.hasAvailableTask())
                                               {
                                                   return fibersTestFailure(
                                                       FibersTestFailure::PoolInitiallyUnavailable);
                                               }
                                               for (size_t idx = 0; idx < 2; ++idx)
                                               {
                                                   SC_TRY(pool.spawn(scheduler, FiberTask::Procedure(
                                                                                    [&state](FiberScheduler&)
                                                                                    {
                                                                                        state.completed++;
                                                                                        return Result(true);
                                                                                    })));
                                               }
                                               if (pool.hasAvailableTask())
                                               {
                                                   return fibersTestFailure(FibersTestFailure::PoolExpectedFull);
                                               }

                                               SC_TRY(pool.waitForAvailableTasks(scheduler, 2));
                                               if (pool.availableCount() != 2 or state.completed != 2)
                                               {
                                                   return fibersTestFailure(FibersTestFailure::PoolSlotCountMismatch);
                                               }
                                               state.waited++;
                                               SC_TRY(pool.spawn(scheduler, FiberTask::Procedure(
                                                                                [&state](FiberScheduler&)
                                                                                {
                                                                                    state.completed++;
                                                                                    return Result(true);
                                                                                })));
                                               return Result(true);
                                           })));

        SC_TEST_EXPECT(scheduler.run());
        SC_TEST_EXPECT(producerTask.result());
        SC_TEST_EXPECT(state.waited == 1);
        SC_TEST_EXPECT(state.completed == 3);
        SC_TEST_EXPECT(pool.availableCount() == 2);
        SC_TEST_EXPECT(not pool.waitForAvailableTasks(scheduler, 0));
        SC_TEST_EXPECT(not pool.waitForAvailableTasks(scheduler, 3));
    }

    void taskPoolAvailabilityCancellation()
    {
        struct State
        {
            int childCompleted    = 0;
            int producerCancelled = 0;
        };

        FiberScheduler scheduler;
        FiberTask      poolTasks[2];
        char           poolStacks[2 * 64 * 1024] = {};
        FiberTaskPool  pool({poolTasks, 2}, {poolStacks, sizeof(poolStacks)}, 64 * 1024);
        FiberCounter   blocker;
        FiberTask      producerTask;
        FiberTask      cancellerTask;
        char           producerStackMemory[64 * 1024]  = {};
        char           cancellerStackMemory[64 * 1024] = {};
        FiberStack     producerStack({producerStackMemory, sizeof(producerStackMemory)});
        FiberStack     cancellerStack({cancellerStackMemory, sizeof(cancellerStackMemory)});
        State          state;
        struct Context
        {
            FiberTaskPool* pool         = nullptr;
            FiberCounter*  blocker      = nullptr;
            FiberTask*     producerTask = nullptr;
            State*         state        = nullptr;
        };
        Context context = {&pool, &blocker, &producerTask, &state};

        scheduler.add(blocker);
        SC_TEST_EXPECT(scheduler.spawn(
            producerTask, producerStack,
            FiberTask::Procedure(
                [&context](FiberScheduler& scheduler)
                {
                    SC_TRY(context.pool->spawn(scheduler, FiberTask::Procedure(
                                                              [&context](FiberScheduler& scheduler)
                                                              {
                                                                  SC_TRY(
                                                                      scheduler.waitUninterruptible(*context.blocker));
                                                                  context.state->childCompleted++;
                                                                  return Result(true);
                                                              })));
                    SC_TRY(context.pool->spawn(scheduler, FiberTask::Procedure(
                                                              [&context](FiberScheduler& scheduler)
                                                              {
                                                                  SC_TRY(
                                                                      scheduler.waitUninterruptible(*context.blocker));
                                                                  context.state->childCompleted++;
                                                                  return Result(true);
                                                              })));
                    if (context.pool->hasAvailableTask())
                    {
                        return fibersTestFailure(FibersTestFailure::PoolExpectedFull);
                    }

                    Result waitResult = context.pool->waitForAvailableTasks(scheduler, 2);
                    if (waitResult)
                    {
                        return fibersTestFailure(FibersTestFailure::PoolWaitNotCancelled);
                    }
                    context.state->producerCancelled++;
                    return Result(true);
                })));
        SC_TEST_EXPECT(scheduler.spawn(cancellerTask, cancellerStack,
                                       FiberTask::Procedure(
                                           [&context](FiberScheduler& runningScheduler)
                                           {
                                               SC_TRY(runningScheduler.yield());
                                               SC_TRY(runningScheduler.requestCancel(*context.producerTask));
                                               SC_TRY(runningScheduler.done(*context.blocker));
                                               return Result(true);
                                           })));

        SC_TEST_EXPECT(scheduler.run());
        SC_TEST_EXPECT(producerTask.result());
        SC_TEST_EXPECT(cancellerTask.result());
        SC_TEST_EXPECT(poolTasks[0].result());
        SC_TEST_EXPECT(poolTasks[1].result());
        SC_TEST_EXPECT(state.producerCancelled == 1);
        SC_TEST_EXPECT(state.childCompleted == 2);
        SC_TEST_EXPECT(pool.availableCount() == 2);
    }

    void taskPoolAvailabilityWorkerPool()
    {
        static constexpr size_t NumWorkers = 4;
        static constexpr size_t NumTasks   = 2;
        static constexpr size_t NumJobs    = 6;

        struct State
        {
            Atomic<int32_t> completed;
            Atomic<int32_t> producerDone;
        };

        FiberScheduler    scheduler;
        FiberTask         poolTasks[NumTasks];
        static char       poolStacks[NumTasks * 64 * 1024] = {};
        FiberTaskPool     pool({poolTasks, NumTasks}, {poolStacks, sizeof(poolStacks)}, 64 * 1024);
        FiberTask         producerTask;
        static char       producerStackMemory[64 * 1024] = {};
        FiberStack        producerStack({producerStackMemory, sizeof(producerStackMemory)});
        FiberWorker       workers[NumWorkers];
        FiberWorkerThread threads[NumWorkers];
        FiberWorkerPool   workerPool;
        State             state;

        SC_TEST_EXPECT(scheduler.spawn(producerTask, producerStack,
                                       FiberTask::Procedure(
                                           [&pool, &state](FiberScheduler& scheduler)
                                           {
                                               for (size_t idx = 0; idx < NumJobs; ++idx)
                                               {
                                                   while (not pool.hasAvailableTask())
                                                   {
                                                       SC_TRY(pool.waitForAvailableTask(scheduler));
                                                   }
                                                   SC_TRY(pool.spawn(scheduler, FiberTask::Procedure(
                                                                                    [&state](FiberScheduler& scheduler)
                                                                                    {
                                                                                        for (int loop = 0; loop < 8;
                                                                                             ++loop)
                                                                                        {
                                                                                            SC_TRY(scheduler.yield());
                                                                                        }
                                                                                        state.completed.fetch_add(1);
                                                                                        return Result(true);
                                                                                    })));
                                               }
                                               state.producerDone.fetch_add(1);
                                               return Result(true);
                                           })));

        SC_TEST_EXPECT(workerPool.start(scheduler, {workers, NumWorkers}, {threads, NumWorkers}));
        SC_TEST_EXPECT(workerPool.join());
        SC_TEST_EXPECT(producerTask.result());
        SC_TEST_EXPECT(state.producerDone.load() == 1);
        SC_TEST_EXPECT(state.completed.load() == static_cast<int32_t>(NumJobs));
        SC_TEST_EXPECT(pool.availableCount() == NumTasks);
        SC_TEST_EXPECT(not scheduler.hasActiveFibers());
    }

    void taskPoolWorkerReusePressure()
    {
        static constexpr size_t NumWorkers = 4;
        static constexpr size_t NumTasks   = 2;
        static constexpr size_t NumJobs    = 256;
        static constexpr size_t StackSize  = 32 * 1024;

        struct State
        {
            Atomic<int32_t> submitted;
            Atomic<int32_t> completed;
            Atomic<int32_t> checksum;
        };

        FiberScheduler    scheduler;
        FiberTask         poolTasks[NumTasks];
        static char       poolStacks[NumTasks * StackSize] = {};
        FiberTaskPool     pool({poolTasks, NumTasks}, {poolStacks, sizeof(poolStacks)}, StackSize);
        FiberTask         producerTask;
        static char       producerStackMemory[StackSize] = {};
        FiberStack        producerStack({producerStackMemory, sizeof(producerStackMemory)});
        FiberWorker       workers[NumWorkers];
        FiberWorkerThread threads[NumWorkers];
        FiberWorkerPool   workerPool;
        State             state;

        SC_TEST_EXPECT(scheduler.spawn(producerTask, producerStack,
                                       FiberTask::Procedure(
                                           [&pool, &state](FiberScheduler& scheduler)
                                           {
                                               for (size_t idx = 0; idx < NumJobs; ++idx)
                                               {
                                                   while (not pool.hasAvailableTask())
                                                   {
                                                       SC_TRY(pool.waitForAvailableTask(scheduler));
                                                   }
                                                   SC_TRY(pool.spawn(
                                                       scheduler, FiberTask::Procedure(
                                                                      [&state, idx](FiberScheduler&)
                                                                      {
                                                                          int32_t value = 0;
                                                                          for (int32_t loop = 0; loop < 8; ++loop)
                                                                          {
                                                                              value += static_cast<int32_t>(idx) + loop;
                                                                          }
                                                                          state.checksum.fetch_add(value);
                                                                          state.completed.fetch_add(1);
                                                                          return Result(true);
                                                                      })));
                                                   state.submitted.fetch_add(1);
                                               }
                                               return Result(true);
                                           })));

        SC_TEST_EXPECT(workerPool.start(scheduler, {workers, NumWorkers}, {threads, NumWorkers}));
        SC_TEST_EXPECT(workerPool.join());
        SC_TEST_EXPECT(producerTask.result());
        SC_TEST_EXPECT(state.submitted.load() == static_cast<int32_t>(NumJobs));
        SC_TEST_EXPECT(state.completed.load() == static_cast<int32_t>(NumJobs));
        SC_TEST_EXPECT(state.checksum.load() == 268288);
        SC_TEST_EXPECT(pool.availableCount() == NumTasks);
        SC_TEST_EXPECT(not scheduler.hasActiveFibers());
    }

    void taskPoolSustainedStealingStress()
    {
        static constexpr size_t NumWorkers             = 4;
        static constexpr size_t NumTaskSlots           = 32;
        static constexpr size_t NumJobs                = 512;
        static constexpr size_t StackSize              = 32 * 1024;
        static constexpr size_t DequeCapacityPerWorker = 16;

        struct State
        {
            Atomic<int32_t>  nextJob;
            Atomic<int32_t>  submitted;
            Atomic<int32_t>  completed;
            Atomic<int32_t>* runCounts = nullptr;
        };

        FiberScheduler         scheduler;
        FiberAllocator         allocator;
        static char            dequeStorage[NumWorkers * DequeCapacityPerWorker * sizeof(FiberTask*) + 4096] = {};
        static FiberTask       poolTasks[NumTaskSlots];
        static char            poolStacks[NumTaskSlots * StackSize] = {};
        FiberTaskPool          pool({poolTasks, NumTaskSlots}, {poolStacks, sizeof(poolStacks)}, StackSize);
        FiberTask              producerTask;
        static char            producerStackMemory[StackSize] = {};
        FiberStack             producerStack({producerStackMemory, sizeof(producerStackMemory)});
        FiberWorker            workers[NumWorkers];
        FiberWorkerThread      threads[NumWorkers];
        FiberWorkerPool        workerPool;
        State                  state;
        static Atomic<int32_t> runCounts[NumJobs];

        for (Atomic<int32_t>& runCount : runCounts)
        {
            runCount.store(0);
        }
        state.runCounts = runCounts;

        FiberWorkerPoolOptions workerPoolOptions;
        workerPoolOptions.dequeAllocator         = &allocator;
        workerPoolOptions.dequeCapacityPerWorker = DequeCapacityPerWorker;

        SC_TEST_EXPECT(allocator.createFixed(dequeStorage));
        SC_TEST_EXPECT(scheduler.spawn(producerTask, producerStack,
                                       FiberTask::Procedure(
                                           [&pool, &state](FiberScheduler& scheduler)
                                           {
                                               for (;;)
                                               {
                                                   while (not pool.hasAvailableTask())
                                                   {
                                                       SC_TRY(pool.waitForAvailableTask(scheduler));
                                                   }

                                                   const int32_t jobIndex = state.nextJob.load();
                                                   if (jobIndex >= static_cast<int32_t>(NumJobs))
                                                   {
                                                       return Result(true);
                                                   }

                                                   Result spawnResult = pool.spawn(
                                                       scheduler, FiberTask::Procedure(
                                                                      [&state, jobIndex](FiberScheduler& scheduler)
                                                                      {
                                                                          for (int loop = 0; loop < 3; ++loop)
                                                                          {
                                                                              SC_TRY(scheduler.yield());
                                                                          }
                                                                          state.runCounts[jobIndex].fetch_add(1);
                                                                          state.completed.fetch_add(1);
                                                                          return Result(true);
                                                                      }));
                                                   if (not spawnResult)
                                                   {
                                                       SC_TRY(pool.waitForAvailableTask(scheduler));
                                                       continue;
                                                   }
                                                   state.nextJob.fetch_add(1);
                                                   state.submitted.fetch_add(1);
                                               }
                                           })));

        SC_TEST_EXPECT(workerPool.start(scheduler, {workers, NumWorkers}, {threads, NumWorkers}, workerPoolOptions));
        SC_TEST_EXPECT(workerPool.join());
        SC_TEST_EXPECT(producerTask.result());
        SC_TEST_EXPECT(state.submitted.load() == static_cast<int32_t>(NumJobs));
        SC_TEST_EXPECT(state.completed.load() == static_cast<int32_t>(NumJobs));
        for (Atomic<int32_t>& runCount : runCounts)
        {
            SC_TEST_EXPECT(runCount.load() == 1);
        }

        SC_TEST_EXPECT(pool.availableCount() == NumTaskSlots);
        SC_TEST_EXPECT(not scheduler.hasActiveFibers());
        SC_TEST_EXPECT(allocator.close());

        {
            static constexpr size_t NumStealJobs       = 128;
            static constexpr size_t StealDequeCapacity = NumStealJobs;

            FiberScheduler         stealScheduler;
            FiberAllocator         stealAllocator;
            static char            stealDequeStorage[NumWorkers * StealDequeCapacity * sizeof(FiberTask*) + 4096] = {};
            static FiberTask       stealTasks[NumStealJobs];
            static char            stealStacks[NumStealJobs * StackSize] = {};
            FiberTaskPool          stealPool({stealTasks, NumStealJobs}, {stealStacks, sizeof(stealStacks)}, StackSize);
            FiberWorker            stealWorkers[NumWorkers];
            FiberCounter           gate;
            static Atomic<int32_t> stealRunCounts[NumStealJobs];

            for (Atomic<int32_t>& runCount : stealRunCounts)
            {
                runCount.store(0);
            }

            SC_TEST_EXPECT(stealAllocator.createFixed(stealDequeStorage));
            SC_TEST_EXPECT(
                stealScheduler.createWorkerDeques(stealAllocator, {stealWorkers, NumWorkers}, StealDequeCapacity));
            stealScheduler.add(gate);
            for (size_t idx = 0; idx < NumStealJobs; ++idx)
            {
                SC_TEST_EXPECT(stealPool.spawn(stealScheduler, FiberTask::Procedure(
                                                                   [idx, &gate](FiberScheduler& runningScheduler)
                                                                   {
                                                                       SC_TRY(runningScheduler.wait(gate));
                                                                       stealRunCounts[idx].fetch_add(1);
                                                                       return Result(true);
                                                                   })));
            }
            for (size_t idx = 0; idx < NumStealJobs; ++idx)
            {
                SC_TEST_EXPECT(stealScheduler.runNoWait(stealWorkers[0], {stealWorkers, NumWorkers}));
                SC_TEST_EXPECT(stealTasks[idx].status() == FiberTaskStatus::Waiting);
            }

            SC_TEST_EXPECT(stealScheduler.done(gate));
            SC_TEST_EXPECT(stealScheduler.readyFiberCount() == NumStealJobs);
            SC_TEST_EXPECT(stealScheduler.readyFiberCount(stealWorkers[0]) == 0);
            for (size_t idx = 0; idx < NumStealJobs; ++idx)
            {
                FiberWorker& thief = stealWorkers[1 + (idx % (NumWorkers - 1))];
                SC_TEST_EXPECT(stealScheduler.runNoWait(thief, {stealWorkers, NumWorkers}));
            }

            for (Atomic<int32_t>& runCount : stealRunCounts)
            {
                SC_TEST_EXPECT(runCount.load() == 1);
            }
            FiberWorkerDiagnostics stealDiagnostics;
            stealScheduler.workerDiagnostics({stealWorkers, NumWorkers}, stealDiagnostics);
            SC_TEST_EXPECT(stealDiagnostics.stolenFibers == 0);
            SC_TEST_EXPECT(stealPool.availableCount() == NumStealJobs);
            SC_TEST_EXPECT(not stealScheduler.hasActiveFibers());
            stealScheduler.releaseWorkerDeques({stealWorkers, NumWorkers});
            SC_TEST_EXPECT(stealAllocator.close());
        }
    }

    void taskPoolAvailabilityExternalProducer()
    {
        struct State
        {
            int completed = 0;
        };

        FiberScheduler scheduler;
        FiberTask      poolTasks[1];
        char           poolStacks[64 * 1024] = {};
        FiberTaskPool  pool({poolTasks, 1}, {poolStacks, sizeof(poolStacks)}, 64 * 1024);
        State          state;

        SC_TEST_EXPECT(pool.spawn(scheduler, FiberTask::Procedure(
                                                 [&state](FiberScheduler& scheduler)
                                                 {
                                                     SC_TRY(scheduler.yield());
                                                     state.completed++;
                                                     return Result(true);
                                                 })));
        SC_TEST_EXPECT(not pool.hasAvailableTask());

        SC_TEST_EXPECT(pool.waitForAvailableTask(scheduler));
        SC_TEST_EXPECT(state.completed == 1);
        SC_TEST_EXPECT(pool.hasAvailableTask());
        SC_TEST_EXPECT(pool.spawn(scheduler, FiberTask::Procedure(
                                                 [&state](FiberScheduler&)
                                                 {
                                                     state.completed++;
                                                     return Result(true);
                                                 })));
        SC_TEST_EXPECT(scheduler.run());
        SC_TEST_EXPECT(state.completed == 2);
        SC_TEST_EXPECT(pool.availableCount() == 1);
    }

    void workerPool()
    {
        static constexpr size_t NumWorkers = 4;
        static constexpr size_t NumTasks   = 16;
        static constexpr int    NumYields  = 8;

        runIndependentScenario(
            [&]
            {
                FiberScheduler    scheduler;
                FiberWorker       workers[NumWorkers];
                FiberWorkerThread threads[NumWorkers];
                FiberWorkerPool   workerPool;

                SC_TEST_EXPECT(workerPool.requestStop());
                SC_TEST_EXPECT(workerPool.join());
                SC_TEST_EXPECT(workerPool.shutdown());
                SC_TEST_EXPECT(workerPool.shutdown());
                SC_TEST_EXPECT(not workerPool.isRunning());

                Result noWorkers = workerPool.start(scheduler, {}, {threads, NumWorkers});
                SC_TEST_EXPECT(noWorkers.isError(FibersResultCategory, FibersError::InvalidConfiguration));
                SC_TEST_EXPECT(not workerPool.isRunning());

                Result noThreads = workerPool.start(scheduler, {workers, NumWorkers}, {});
                SC_TEST_EXPECT(noThreads.isError(FibersResultCategory, FibersError::InvalidConfiguration));
                SC_TEST_EXPECT(not workerPool.isRunning());

                Result mismatch = workerPool.start(scheduler, {workers, NumWorkers - 1}, {threads, NumWorkers});
                SC_TEST_EXPECT(mismatch.isError(FibersResultCategory, FibersError::InvalidConfiguration));
                SC_TEST_EXPECT(not workerPool.isRunning());
                for (FiberWorkerThread& thread : threads)
                {
                    SC_TEST_EXPECT(not thread.wasStarted());
                }

                char           dequeAllocatorStorage[4096]   = {};
                char           existingAllocatorStorage[256] = {};
                FiberAllocator dequeAllocator;
                FiberAllocator existingAllocator;
                SC_TEST_EXPECT(dequeAllocator.createFixed(dequeAllocatorStorage));
                SC_TEST_EXPECT(existingAllocator.createFixed(existingAllocatorStorage));
                SC_TEST_EXPECT(scheduler.createWorkerDeques(existingAllocator, {workers + 1, 1}, 4));

                FiberWorkerPoolOptions partialDequeOptions;
                partialDequeOptions.dequeAllocator         = &dequeAllocator;
                partialDequeOptions.dequeCapacityPerWorker = 4;
                Result partialDequeStart =
                    workerPool.start(scheduler, {workers, NumWorkers}, {threads, NumWorkers}, partialDequeOptions);
                SC_TEST_EXPECT(not partialDequeStart);
                SC_TEST_EXPECT(not workerPool.isRunning());
                SC_TEST_EXPECT(dequeAllocator.used() == 0);
                SC_TEST_EXPECT(existingAllocator.used() != 0);
                for (FiberWorkerThread& thread : threads)
                {
                    SC_TEST_EXPECT(not thread.wasStarted());
                }

                scheduler.releaseWorkerDeques({workers + 1, 1});
                SC_TEST_EXPECT(existingAllocator.used() == 0);
                SC_TEST_EXPECT(
                    workerPool.start(scheduler, {workers, NumWorkers}, {threads, NumWorkers}, partialDequeOptions));
                SC_TEST_EXPECT(workerPool.join());
                SC_TEST_EXPECT(dequeAllocator.used() == 0);
                SC_TEST_EXPECT(dequeAllocator.close());
                SC_TEST_EXPECT(existingAllocator.close());

                char           allocatorStorage[4096] = {};
                FiberAllocator allocator;
                SC_TEST_EXPECT(allocator.createFixed(allocatorStorage));
                FiberWorkerPoolOptions exhaustedOptions;
                exhaustedOptions.dequeAllocator         = &allocator;
                exhaustedOptions.dequeCapacityPerWorker = 64;
                exhaustedOptions.injectionAllocator     = &allocator;
                exhaustedOptions.injectionCapacity      = 1024;
                Result exhausted =
                    workerPool.start(scheduler, {workers, NumWorkers}, {threads, NumWorkers}, exhaustedOptions);
                SC_TEST_EXPECT(not exhausted);
                SC_TEST_EXPECT(not workerPool.isRunning());
                SC_TEST_EXPECT(allocator.used() == 0);
                for (FiberWorkerThread& thread : threads)
                {
                    SC_TEST_EXPECT(not thread.wasStarted());
                }
                SC_TEST_EXPECT(workerPool.start(scheduler, {workers, NumWorkers}, {threads, NumWorkers}));
                SC_TEST_EXPECT(workerPool.join());
                SC_TEST_EXPECT(not workerPool.isRunning());
                SC_TEST_EXPECT(allocator.close());

                if (FiberStackGrowthRuntime::isSupported())
                {
                    FiberStackGrowthRuntime growthRuntime;
                    SC_TEST_EXPECT(growthRuntime.create());

                    FiberWorkerPoolOptions growthOptions;
                    growthOptions.stackGrowthRuntime = &growthRuntime;
#if !SC_PLATFORM_WINDOWS
                    char growthSignalStacks[NumWorkers * FiberStackGrowthSignalStackSize] = {};
                    growthOptions.stackGrowthSignalStackStorage                           = growthSignalStacks;

                    FiberWorkerPoolOptions insufficientGrowthOptions        = growthOptions;
                    insufficientGrowthOptions.stackGrowthSignalStackStorage = {growthSignalStacks,
                                                                               sizeof(growthSignalStacks) - 1};
                    SC_TEST_EXPECT(not workerPool.start(scheduler, {workers, NumWorkers}, {threads, NumWorkers},
                                                        insufficientGrowthOptions));
                    SC_TEST_EXPECT(not workerPool.isRunning());
                    SC_TEST_EXPECT(growthRuntime.registeredThreadCount() == 0);
                    for (FiberWorkerThread& thread : threads)
                    {
                        SC_TEST_EXPECT(not thread.wasStarted());
                    }
#endif

                    SC_TEST_EXPECT(
                        workerPool.start(scheduler, {workers, NumWorkers}, {threads, NumWorkers}, growthOptions));
                    SC_TEST_EXPECT(workerPool.join());
                    SC_TEST_EXPECT(growthRuntime.registeredThreadCount() == 0);
                    SC_TEST_EXPECT(
                        workerPool.start(scheduler, {workers, NumWorkers}, {threads, NumWorkers}, growthOptions));
                    SC_TEST_EXPECT(workerPool.join());
                    SC_TEST_EXPECT(growthRuntime.registeredThreadCount() == 0);
                    SC_TEST_EXPECT(growthRuntime.close());
                }

                uint64_t               mismatchedAffinityMasks[1] = {1};
                FiberWorkerPoolOptions badAffinityOptions;
                FiberWorkerThread      affinityThreads[NumWorkers];
                FiberWorkerPool        affinityPool;
                badAffinityOptions.affinityMasks = {mismatchedAffinityMasks, 1};
                Result badAffinity = affinityPool.start(scheduler, {workers, NumWorkers}, {affinityThreads, NumWorkers},
                                                        badAffinityOptions);
                SC_TEST_EXPECT(badAffinity.isError(FibersResultCategory, FibersError::InvalidConfiguration));
                SC_TEST_EXPECT(not affinityPool.isRunning());

                FiberWorkerPoolOptions priorityOptions;
                FiberWorkerThread      priorityThreads[NumWorkers];
                FiberWorkerPool        priorityPool;
                priorityOptions.threadPriority = FiberWorkerThreadPriority::High;
                Result priorityStart           = priorityPool.start(scheduler, {workers, NumWorkers},
                                                                    {priorityThreads, NumWorkers}, priorityOptions);
#if SC_PLATFORM_WINDOWS
                SC_TEST_EXPECT(priorityStart);
                SC_TEST_EXPECT(priorityPool.join());
#else
                SC_TEST_EXPECT(priorityStart.isError(FibersResultCategory, FibersError::OperationUnsupported));
                SC_TEST_EXPECT(not priorityPool.isRunning());
#endif
            });

        runIndependentScenario(
            [&]
            {
                struct State
                {
                    Atomic<int32_t> completed;
                };

                FiberScheduler    scheduler;
                FiberTask         tasks[NumTasks];
                static char       stackMemory[NumTasks * 64 * 1024] = {};
                FiberTaskPool     taskPool({tasks, NumTasks}, {stackMemory, sizeof(stackMemory)}, 64 * 1024);
                FiberWorker       workers[NumWorkers];
                FiberWorkerThread threads[NumWorkers];
                FiberWorkerPool   workerPool;
                State             state;

                for (size_t idx = 0; idx < NumTasks; ++idx)
                {
                    SC_TEST_EXPECT(taskPool.spawn(scheduler, FiberTask::Procedure(
                                                                 [&state](FiberScheduler& scheduler)
                                                                 {
                                                                     for (int loop = 0; loop < NumYields; ++loop)
                                                                     {
                                                                         SC_TRY(scheduler.yield());
                                                                     }
                                                                     state.completed.fetch_add(1);
                                                                     return Result(true);
                                                                 })));
                }

                Result startResult = workerPool.start(scheduler, {workers, NumWorkers}, {threads, NumWorkers});
                SC_TEST_EXPECT(startResult);
                SC_TEST_EXPECT(workerPool.isRunning());
                SC_TEST_EXPECT(workerPool.workerCount() == NumWorkers);
                SC_TEST_EXPECT(workerPool.join());
                SC_TEST_EXPECT(not workerPool.isRunning());
                SC_TEST_EXPECT(workerPool.join());
                SC_TEST_EXPECT(workerPool.shutdown());
                SC_TEST_EXPECT(not workerPool.isRunning());
                SC_TEST_EXPECT(state.completed.load() == static_cast<int32_t>(NumTasks));
                SC_TEST_EXPECT(not scheduler.hasActiveFibers());
                for (size_t idx = 0; idx < NumTasks; ++idx)
                {
                    SC_TEST_EXPECT(tasks[idx].result());
                }
            });

        runIndependentScenario(
            [&]
            {
                struct State
                {
                    Atomic<int32_t> iterations;
                    EventObject     iterationsReached;
                    bool            canceled = false;
                };

                FiberScheduler    scheduler;
                FiberTask         task;
                char              stackMemory[64 * 1024] = {};
                FiberStack        stack({stackMemory, sizeof(stackMemory)});
                FiberWorker       workers[NumWorkers];
                FiberWorkerThread threads[NumWorkers];
                FiberWorkerPool   workerPool;
                State             state;

                SC_TEST_EXPECT(scheduler.spawn(task, stack,
                                               FiberTask::Procedure(
                                                   [&state](FiberScheduler& scheduler)
                                                   {
                                                       while (true)
                                                       {
                                                           Result result = scheduler.yield();
                                                           if (state.iterations.fetch_add(1) == 3)
                                                           {
                                                               state.iterationsReached.signal();
                                                           }
                                                           if (not result)
                                                           {
                                                               state.canceled = true;
                                                               return result;
                                                           }
                                                       }
                                                   })));

                SC_TEST_EXPECT(workerPool.start(scheduler, {workers, NumWorkers}, {threads, NumWorkers}));
                state.iterationsReached.wait();
                SC_TEST_EXPECT(state.iterations.load() >= 4);
                SC_TEST_EXPECT(workerPool.shutdown());
                SC_TEST_EXPECT(state.canceled);
                SC_TEST_EXPECT(not scheduler.hasActiveFibers());
            });

        runIndependentScenario(
            [&]
            {
                struct State
                {
                    Atomic<int32_t> step;
                    FiberCounter*   counter = nullptr;
                    EventObject     waiting;
                };

                FiberScheduler    scheduler;
                FiberCounter      counter;
                FiberTask         task;
                char              stackMemory[64 * 1024] = {};
                FiberStack        stack({stackMemory, sizeof(stackMemory)});
                FiberWorker       workers[NumWorkers];
                FiberWorkerThread threads[NumWorkers];
                FiberWorkerPool   workerPool;
                State             state;
                state.counter = &counter;

                scheduler.add(counter);
                SC_TEST_EXPECT(scheduler.spawn(task, stack,
                                               FiberTask::Procedure(
                                                   [&state](FiberScheduler& scheduler)
                                                   {
                                                       state.step.store(1);
                                                       state.waiting.signal();
                                                       SC_TRY(scheduler.wait(*state.counter));
                                                       state.step.store(2);
                                                       return Result(true);
                                                   })));

                SC_TEST_EXPECT(workerPool.start(scheduler, {workers, NumWorkers}, {threads, NumWorkers}));
                state.waiting.wait();
                SC_TEST_EXPECT(state.step.load() == 1);
                SC_TEST_EXPECT(scheduler.done(counter));
                SC_TEST_EXPECT(workerPool.join());
                SC_TEST_EXPECT(state.step.load() == 2);
                SC_TEST_EXPECT(task.result());
                SC_TEST_EXPECT(not scheduler.hasActiveFibers());
            });

        runIndependentScenario(
            [&]
            {
                struct State
                {
                    FiberCounter* counter = nullptr;
                    Atomic<bool>  waiting;
                    EventObject   enteredWait;
                };

                FiberScheduler    scheduler;
                FiberCounter      counter;
                FiberTask         task;
                char              stackMemory[64 * 1024] = {};
                FiberStack        stack({stackMemory, sizeof(stackMemory)});
                FiberWorker       workers[NumWorkers];
                FiberWorkerThread threads[NumWorkers];
                FiberWorkerPool   workerPool;
                State             state;
                state.counter = &counter;

                scheduler.add(counter);
                SC_TEST_EXPECT(scheduler.spawn(task, stack,
                                               FiberTask::Procedure(
                                                   [&state](FiberScheduler& scheduler)
                                                   {
                                                       state.waiting.store(true);
                                                       state.enteredWait.signal();
                                                       return scheduler.wait(*state.counter);
                                                   })));
                SC_TEST_EXPECT(workerPool.start(scheduler, {workers, NumWorkers}, {threads, NumWorkers}));
                state.enteredWait.wait();
                SC_TEST_EXPECT(state.waiting.load());
                SC_TEST_EXPECT(workerPool.shutdown());
                SC_TEST_EXPECT(task.isCompleted());
                SC_TEST_EXPECT(not task.result());
                SC_TEST_EXPECT(counter.value() == 1);
                SC_TEST_EXPECT(not scheduler.hasActiveFibers());
                SC_TEST_EXPECT(scheduler.done(counter));
                SC_TEST_EXPECT(counter.value() == 0);
            });

        runIndependentScenario(
            [&]
            {
                struct State
                {
                    Atomic<int32_t> step;
                    FiberCounter*   counter = nullptr;
                    EventObject     waiting;
                };

                FiberScheduler    scheduler;
                FiberCounter      counter;
                FiberTask         task;
                char              stackMemory[64 * 1024] = {};
                FiberStack        stack({stackMemory, sizeof(stackMemory)});
                FiberWorker       firstWorkers[NumWorkers];
                FiberWorkerThread firstThreads[NumWorkers];
                FiberWorkerPool   firstPool;
                FiberWorker       secondWorkers[NumWorkers];
                FiberWorkerThread secondThreads[NumWorkers];
                FiberWorkerPool   secondPool;
                State             state;
                state.counter = &counter;

                scheduler.add(counter);
                SC_TEST_EXPECT(scheduler.spawn(task, stack,
                                               FiberTask::Procedure(
                                                   [&state](FiberScheduler& scheduler)
                                                   {
                                                       state.step.store(1);
                                                       state.waiting.signal();
                                                       SC_TRY(scheduler.wait(*state.counter));
                                                       state.step.store(2);
                                                       return Result(true);
                                                   })));

                SC_TEST_EXPECT(firstPool.start(scheduler, {firstWorkers, NumWorkers}, {firstThreads, NumWorkers}));
                state.waiting.wait();
                SC_TEST_EXPECT(state.step.load() == 1);

                Result secondStart =
                    secondPool.start(scheduler, {secondWorkers, NumWorkers}, {secondThreads, NumWorkers});
                SC_TEST_EXPECT(not secondStart);
                SC_TEST_EXPECT(not secondPool.isRunning());
                for (FiberWorkerThread& thread : secondThreads)
                {
                    SC_TEST_EXPECT(not thread.wasStarted());
                }

                SC_TEST_EXPECT(scheduler.done(counter));
                SC_TEST_EXPECT(firstPool.join());
                SC_TEST_EXPECT(state.step.load() == 2);
                SC_TEST_EXPECT(task.result());
                SC_TEST_EXPECT(not scheduler.hasActiveFibers());
            });
    }

    void workerPoolTaskWaves()
    {
        static constexpr size_t NumWorkers = 4;
        static constexpr size_t NumTasks   = 8;
        static constexpr size_t NumWaves   = 8;
        static constexpr int    NumYields  = 3;

        struct State
        {
            Atomic<int32_t> completed;
            Atomic<int32_t> taskRuns[NumTasks];
        };

        FiberScheduler    scheduler;
        FiberTask         tasks[NumTasks];
        static char       stackMemory[NumTasks * 64 * 1024] = {};
        FiberTaskPool     taskPool({tasks, NumTasks}, {stackMemory, sizeof(stackMemory)}, 64 * 1024);
        FiberWorker       workers[NumWorkers];
        FiberWorkerThread threads[NumWorkers];
        FiberWorkerPool   workerPool;
        State             state;

        for (size_t wave = 0; wave < NumWaves; ++wave)
        {
            for (size_t idx = 0; idx < NumTasks; ++idx)
            {
                SC_TEST_EXPECT(taskPool.spawn(scheduler, FiberTask::Procedure(
                                                             [&state, idx](FiberScheduler& scheduler)
                                                             {
                                                                 for (int loop = 0; loop < NumYields; ++loop)
                                                                 {
                                                                     SC_TRY(scheduler.yield());
                                                                 }
                                                                 state.taskRuns[idx].fetch_add(1);
                                                                 state.completed.fetch_add(1);
                                                                 return Result(true);
                                                             })));
            }

            SC_TEST_EXPECT(workerPool.start(scheduler, {workers, NumWorkers}, {threads, NumWorkers}));
            SC_TEST_EXPECT(workerPool.join());
            SC_TEST_EXPECT(not scheduler.hasActiveFibers());

            FiberWorkerPoolWakeDiagnostics wakeDiagnostics;
            workerPool.wakeDiagnostics(wakeDiagnostics);
            SC_TEST_EXPECT(wakeDiagnostics.wakeNotifications == NumTasks * NumYields + 1);
            SC_TEST_EXPECT(wakeDiagnostics.wakeSignals <= NumTasks * NumYields);

            SC_TEST_EXPECT(state.completed.load() == static_cast<int32_t>((wave + 1) * NumTasks));
            for (size_t idx = 0; idx < NumTasks; ++idx)
            {
                SC_TEST_EXPECT(tasks[idx].result());
                SC_TEST_EXPECT(state.taskRuns[idx].load() == static_cast<int32_t>(wave + 1));
            }
        }
    }

    void workerPoolBenchmark()
    {
        static constexpr size_t NumWorkers             = 4;
        static constexpr size_t NumTasks               = 256;
        static constexpr size_t StackSize              = 64 * 1024;
        static constexpr size_t DequeCapacityPerWorker = NumTasks;
        static constexpr int    NumYields              = 4096;

        struct State
        {
            Atomic<int32_t> completed;
            Atomic<int32_t> totalYields;
        };

        FiberScheduler    scheduler;
        FiberTask         tasks[NumTasks];
        static char       stackMemory[NumTasks * StackSize] = {};
        FiberTaskPool     taskPool({tasks, NumTasks}, {stackMemory, sizeof(stackMemory)}, StackSize);
        FiberWorker       workers[NumWorkers];
        FiberWorkerThread threads[NumWorkers];
        FiberWorkerPool   workerPool;
        FiberAllocator    allocator;
        char              dequeStorage[64 * 1024] = {};
        State             state;

        FiberWorkerPoolOptions workerPoolOptions;
        workerPoolOptions.dequeAllocator         = &allocator;
        workerPoolOptions.dequeCapacityPerWorker = DequeCapacityPerWorker;

        SC_TEST_EXPECT(allocator.createFixed(dequeStorage));
        taskPool.fillHighWaterMarks();

        for (size_t idx = 0; idx < NumTasks; ++idx)
        {
            SC_TEST_EXPECT(taskPool.spawn(scheduler, FiberTask::Procedure(
                                                         [&state](FiberScheduler& scheduler)
                                                         {
                                                             for (int loop = 0; loop < NumYields; ++loop)
                                                             {
                                                                 state.totalYields.fetch_add(1);
                                                                 SC_TRY(scheduler.yield());
                                                             }
                                                             state.completed.fetch_add(1);
                                                             return Result(true);
                                                         })));
        }

        Time::HighResolutionCounter start;
        start.snap();
        SC_TEST_EXPECT(workerPool.start(scheduler, {workers, NumWorkers}, {threads, NumWorkers}, workerPoolOptions));
        SC_TEST_EXPECT(workerPool.join());
        Time::HighResolutionCounter finish;
        finish.snap();
        SC_TEST_EXPECT(allocator.used() == 0);
        const FiberAllocatorStatistics allocatorStatistics = allocator.statistics();
        SC_TEST_EXPECT(allocator.close());

        const Time::HighResolutionCounter elapsed     = finish.subtractExact(start);
        const int64_t                     elapsedNs   = elapsed.toNanoseconds().ns > 0 ? elapsed.toNanoseconds().ns : 1;
        const int64_t                     elapsedMs   = elapsed.toMilliseconds().ms;
        const int64_t                     completed   = state.completed.load();
        const int64_t                     totalYields = state.totalYields.load();
        const int64_t                     tasksPerSec = completed * 1000000000 / elapsedNs;
        const int64_t                     yieldsPerSec = totalYields * 1000000000 / elapsedNs;

        FiberWorkerDiagnostics diagnostics;
        scheduler.workerDiagnostics({workers, NumWorkers}, diagnostics);
        const size_t totalSteals = diagnostics.stolenFibers;

        FiberSchedulerDiagnostics schedulerDiagnostics;
        scheduler.schedulerDiagnostics(schedulerDiagnostics);

        size_t maxStackUsed = 0;
        for (size_t idx = 0; idx < taskPool.capacity(); ++idx)
        {
            size_t usedBytes = 0;
            SC_TEST_EXPECT(taskPool.stackHighWaterUsedBytes(idx, usedBytes));
            if (usedBytes > maxStackUsed)
            {
                maxStackUsed = usedBytes;
            }
        }

        SC_TEST_EXPECT(completed == static_cast<int64_t>(NumTasks));
        SC_TEST_EXPECT(totalYields == static_cast<int64_t>(NumTasks * NumYields));
        SC_TEST_EXPECT(not scheduler.hasActiveFibers());

        report.console.print("Fibers worker pool benchmark: workers={} tasks={}\n", NumWorkers, NumTasks);
        report.console.print("  dequeCapacityPerWorker={}\n", DequeCapacityPerWorker);
        report.console.print("  yieldsPerTask={} totalYields={}\n", static_cast<size_t>(NumYields),
                             static_cast<size_t>(totalYields));
        report.console.print("  elapsedMs={} elapsedNs={}\n", static_cast<size_t>(elapsedMs),
                             static_cast<size_t>(elapsedNs));
        report.console.print("  tasksPerSec={} yieldsPerSec={}\n", static_cast<size_t>(tasksPerSec),
                             static_cast<size_t>(yieldsPerSec));
        report.console.print("  totalSteals={} failedSteals={}\n", totalSteals, diagnostics.failedSteals);
        report.console.print("  queuePeak={} spilled={}\n", diagnostics.readyPeakFibers, diagnostics.spilledFibers);
        report.console.print("  runAttempts={} idlePolls={}\n", diagnostics.runAttempts, diagnostics.idlePolls);
        report.console.print("  executedFibers={} completedFibers={}\n", diagnostics.executedFibers,
                             diagnostics.completedFibers);
        report.console.print("  yieldedFibers={} waitingFibers={}\n", diagnostics.yieldedFibers,
                             diagnostics.waitingFibers);
        report.console.print("  schedulerLockContentions={} schedulerLockSpinRetries={}\n",
                             schedulerDiagnostics.lockContentions, schedulerDiagnostics.lockSpinRetries);
        report.console.print("  schedulerLockPeakSpinRetries={}\n", schedulerDiagnostics.lockPeakSpinRetries);
        report.console.print("  allocatorPeakBytes={} allocatorFailures={}\n", allocatorStatistics.peakBytesInUse,
                             allocatorStatistics.numAllocationFailures);
        report.console.print("  maxStackUsed={}\n", maxStackUsed);
        for (size_t idx = 0; idx < NumWorkers; ++idx)
        {
            report.console.print("  worker[{}] steals={}\n", idx, scheduler.stolenFiberCount(workers[idx]));
        }
    }

    void workerPoolAutoResetEventCoalescing()
    {
        static constexpr size_t NumWorkers = 4;
        static constexpr size_t NumWaiters = 4;

        struct State
        {
            FiberAutoResetEvent* event = nullptr;
            Atomic<int32_t>      started;
            Atomic<int32_t>      completed;

            Semaphore   releaseWaiters;
            EventObject signalsFinished;
            Semaphore   completions;
        } state;

        FiberScheduler      scheduler;
        FiberAutoResetEvent event;
        FiberTask           tasks[NumWaiters + 1];
        static char         stackMemory[(NumWaiters + 1) * 64 * 1024] = {};
        FiberTaskPool       taskPool({tasks, NumWaiters + 1}, {stackMemory, sizeof(stackMemory)}, 64 * 1024);
        FiberWorker         workers[NumWorkers];
        FiberWorkerThread   threads[NumWorkers];
        FiberWorkerPool     workerPool;
        state.event = &event;

        for (size_t idx = 0; idx < NumWaiters; ++idx)
        {
            SC_TEST_EXPECT(taskPool.spawn(scheduler, FiberTask::Procedure(
                                                         [&state, idx](FiberScheduler& owner)
                                                         {
                                                             state.started.fetch_add(1);
                                                             if (idx != 0)
                                                                 state.releaseWaiters.acquire();
                                                             SC_TRY(state.event->wait(owner));
                                                             state.completed.fetch_add(1);
                                                             state.completions.release();
                                                             return Result(true);
                                                         })));
        }
        SC_TEST_EXPECT(taskPool.spawn(scheduler, FiberTask::Procedure(
                                                     [&state](FiberScheduler& owner)
                                                     {
                                                         while (state.started.load() !=
                                                                static_cast<int32_t>(NumWaiters))
                                                             SC_TRY(owner.yield());
                                                         for (size_t idx = 0; idx < NumWaiters; ++idx)
                                                         {
                                                             SC_TRY(state.event->signal(owner));
                                                             SC_TRY(owner.yield());
                                                         }
                                                         state.signalsFinished.signal();
                                                         return Result(true);
                                                     })));

        SC_TEST_EXPECT(workerPool.start(scheduler, {workers, NumWorkers}, {threads, NumWorkers}));
        state.signalsFinished.wait();
        SC_TEST_EXPECT(event.isSignaled());
        for (size_t idx = 1; idx < NumWaiters; ++idx)
            state.releaseWaiters.release();
        state.completions.acquire();
        state.completions.acquire();

        // One enrolled waiter and one retained signal consume all four signal calls.
        SC_TEST_EXPECT(state.completed.load() == 2);
        SC_TEST_EXPECT(not event.isSignaled());
        for (size_t idx = 2; idx < NumWaiters; ++idx)
        {
            SC_TEST_EXPECT(event.signal(scheduler));
            state.completions.acquire();
        }
        SC_TEST_EXPECT(workerPool.join());
        SC_TEST_EXPECT(state.completed.load() == static_cast<int32_t>(NumWaiters));
        SC_TEST_EXPECT(not scheduler.hasActiveFibers());
    }

    void workerPoolPrimitives()
    {
        static constexpr size_t NumWorkers    = 4;
        static constexpr size_t NumWaiters    = 4;
        static constexpr size_t NumMutexTasks = 8;
        static constexpr int    NumMutexLoops = 4;

        {
            struct State
            {
                FiberEvent*     event = nullptr;
                Atomic<int32_t> started;
                Atomic<int32_t> completed;
            };

            FiberScheduler    scheduler;
            FiberEvent        event;
            FiberTask         tasks[NumWaiters + 1];
            static char       stackMemory[(NumWaiters + 1) * 64 * 1024] = {};
            FiberTaskPool     taskPool({tasks, NumWaiters + 1}, {stackMemory, sizeof(stackMemory)}, 64 * 1024);
            FiberWorker       workers[NumWorkers];
            FiberWorkerThread threads[NumWorkers];
            FiberWorkerPool   workerPool;
            State             state;
            state.event = &event;

            for (size_t idx = 0; idx < NumWaiters; ++idx)
            {
                SC_TEST_EXPECT(taskPool.spawn(scheduler, FiberTask::Procedure(
                                                             [&state](FiberScheduler& scheduler)
                                                             {
                                                                 state.started.fetch_add(1);
                                                                 SC_TRY(state.event->wait(scheduler));
                                                                 state.completed.fetch_add(1);
                                                                 return Result(true);
                                                             })));
            }
            SC_TEST_EXPECT(taskPool.spawn(scheduler, FiberTask::Procedure(
                                                         [&state](FiberScheduler& scheduler)
                                                         {
                                                             while (state.started.load() !=
                                                                    static_cast<int32_t>(NumWaiters))
                                                             {
                                                                 SC_TRY(scheduler.yield());
                                                             }
                                                             return state.event->signal(scheduler);
                                                         })));

            SC_TEST_EXPECT(workerPool.start(scheduler, {workers, NumWorkers}, {threads, NumWorkers}));
            SC_TEST_EXPECT(workerPool.join());
            SC_TEST_EXPECT(state.completed.load() == static_cast<int32_t>(NumWaiters));
            SC_TEST_EXPECT(not scheduler.hasActiveFibers());
        }

        {
            struct State
            {
                FiberAutoResetEvent* event = nullptr;
                Atomic<int32_t>      started;
                Atomic<int32_t>      completed;
            };

            FiberScheduler      scheduler;
            FiberAutoResetEvent event;
            FiberTask           tasks[NumWaiters + 1];
            static char         stackMemory[(NumWaiters + 1) * 64 * 1024] = {};
            FiberTaskPool       taskPool({tasks, NumWaiters + 1}, {stackMemory, sizeof(stackMemory)}, 64 * 1024);
            FiberWorker         workers[NumWorkers];
            FiberWorkerThread   threads[NumWorkers];
            FiberWorkerPool     workerPool;
            State               state;
            state.event = &event;

            for (size_t idx = 0; idx < NumWaiters; ++idx)
            {
                SC_TEST_EXPECT(taskPool.spawn(scheduler, FiberTask::Procedure(
                                                             [&state](FiberScheduler& scheduler)
                                                             {
                                                                 state.started.fetch_add(1);
                                                                 SC_TRY(state.event->wait(scheduler));
                                                                 state.completed.fetch_add(1);
                                                                 return Result(true);
                                                             })));
            }
            SC_TEST_EXPECT(
                taskPool.spawn(scheduler, FiberTask::Procedure(
                                              [&state](FiberScheduler& scheduler)
                                              {
                                                  while (state.started.load() != static_cast<int32_t>(NumWaiters))
                                                  {
                                                      SC_TRY(scheduler.yield());
                                                  }
                                                  for (size_t idx = 0; idx < NumWaiters; ++idx)
                                                  {
                                                      SC_TRY(state.event->signal(scheduler));
                                                      // Yields do not guarantee enrollment; consume each
                                                      // signal before the next one can coalesce with it.
                                                      do
                                                      {
                                                          SC_TRY(scheduler.yield());
                                                      } while (state.completed.load() != static_cast<int32_t>(idx + 1));
                                                  }
                                                  return Result(true);
                                              })));

            SC_TEST_EXPECT(workerPool.start(scheduler, {workers, NumWorkers}, {threads, NumWorkers}));
            SC_TEST_EXPECT(workerPool.join());
            SC_TEST_EXPECT(state.completed.load() == static_cast<int32_t>(NumWaiters));
            SC_TEST_EXPECT(not event.isSignaled());
            SC_TEST_EXPECT(not scheduler.hasActiveFibers());
        }

        {
            struct State
            {
                FiberSemaphore* semaphore = nullptr;
                Atomic<int32_t> started;
                Atomic<int32_t> completed;
            };

            FiberScheduler    scheduler;
            FiberSemaphore    semaphore;
            FiberTask         tasks[NumWaiters + 1];
            static char       stackMemory[(NumWaiters + 1) * 64 * 1024] = {};
            FiberTaskPool     taskPool({tasks, NumWaiters + 1}, {stackMemory, sizeof(stackMemory)}, 64 * 1024);
            FiberWorker       workers[NumWorkers];
            FiberWorkerThread threads[NumWorkers];
            FiberWorkerPool   workerPool;
            State             state;
            state.semaphore = &semaphore;

            for (size_t idx = 0; idx < NumWaiters; ++idx)
            {
                SC_TEST_EXPECT(taskPool.spawn(scheduler, FiberTask::Procedure(
                                                             [&state](FiberScheduler& scheduler)
                                                             {
                                                                 state.started.fetch_add(1);
                                                                 SC_TRY(state.semaphore->wait(scheduler));
                                                                 state.completed.fetch_add(1);
                                                                 return Result(true);
                                                             })));
            }
            SC_TEST_EXPECT(taskPool.spawn(scheduler, FiberTask::Procedure(
                                                         [&state](FiberScheduler& scheduler)
                                                         {
                                                             while (state.started.load() !=
                                                                    static_cast<int32_t>(NumWaiters))
                                                             {
                                                                 SC_TRY(scheduler.yield());
                                                             }
                                                             return state.semaphore->signal(scheduler, NumWaiters);
                                                         })));

            SC_TEST_EXPECT(workerPool.start(scheduler, {workers, NumWorkers}, {threads, NumWorkers}));
            SC_TEST_EXPECT(workerPool.join());
            SC_TEST_EXPECT(state.completed.load() == static_cast<int32_t>(NumWaiters));
            SC_TEST_EXPECT(not scheduler.hasActiveFibers());
        }

        {
            struct State
            {
                FiberMutex* mutex  = nullptr;
                int         inside = 0;
                int         value  = 0;
            };

            FiberScheduler    scheduler;
            FiberMutex        mutex;
            FiberTask         tasks[NumMutexTasks];
            static char       stackMemory[NumMutexTasks * 64 * 1024] = {};
            FiberTaskPool     taskPool({tasks, NumMutexTasks}, {stackMemory, sizeof(stackMemory)}, 64 * 1024);
            FiberWorker       workers[NumWorkers];
            FiberWorkerThread threads[NumWorkers];
            FiberWorkerPool   workerPool;
            State             state;
            state.mutex = &mutex;

            for (size_t idx = 0; idx < NumMutexTasks; ++idx)
            {
                SC_TEST_EXPECT(taskPool.spawn(
                    scheduler, FiberTask::Procedure(
                                   [&state](FiberScheduler& scheduler)
                                   {
                                       for (int loop = 0; loop < NumMutexLoops; ++loop)
                                       {
                                           SC_TRY(state.mutex->lock(scheduler));
                                           state.inside += 1;
                                           if (state.inside != 1)
                                           {
                                               return fibersTestFailure(FibersTestFailure::MutexOwnerCountMismatch);
                                           }
                                           const int value = state.value;
                                           SC_TRY(scheduler.yield());
                                           state.value = value + 1;
                                           state.inside -= 1;
                                           SC_TRY(state.mutex->unlock(scheduler));
                                           SC_TRY(scheduler.yield());
                                       }
                                       return Result(true);
                                   })));
            }

            SC_TEST_EXPECT(workerPool.start(scheduler, {workers, NumWorkers}, {threads, NumWorkers}));
            SC_TEST_EXPECT(workerPool.join());
            SC_TEST_EXPECT(state.value == static_cast<int>(NumMutexTasks * NumMutexLoops));
            SC_TEST_EXPECT(state.inside == 0);
            SC_TEST_EXPECT(not mutex.isLocked());
            SC_TEST_EXPECT(not scheduler.hasActiveFibers());
            for (FiberTask& task : tasks)
            {
                SC_TEST_EXPECT(task.result());
            }
        }
    }

    void workerPoolCounterCancellationStress()
    {
        static constexpr size_t NumWorkers    = 4;
        static constexpr size_t NumTasks      = 64;
        static constexpr size_t StackSize     = FiberStackSize::ThirtyTwoKiB;
        static constexpr size_t NumYields     = 8;
        static constexpr size_t NumRounds     = 16;
        static constexpr size_t DequeCapacity = NumTasks;

        struct State
        {
            FiberCounter*   gate      = nullptr;
            Atomic<int32_t> entered   = 0;
            Atomic<int32_t> completed = 0;
            Atomic<int32_t> cancelled = 0;
            Semaphore       tasksEntered;
        };

        auto runRound = [](bool cancelWaiters) -> Result
        {
            static FiberTask tasks[NumTasks];
            static char      stackMemory[NumTasks * StackSize] = {};
            static char      allocatorStorage[32 * 1024]       = {};

            FiberScheduler               scheduler;
            FiberCancellationTokenSource cancellationSource;
            FiberCounter                 gate;
            FiberTaskPool                taskPool({tasks, NumTasks}, {stackMemory, sizeof(stackMemory)}, StackSize);
            FiberWorker                  workers[NumWorkers];
            FiberWorkerThread            threads[NumWorkers];
            FiberWorkerPool              workerPool;
            FiberAllocator               allocator;
            FiberWorkerPoolOptions       options;
            State                        state;
            state.gate = &gate;

            SC_TRY(allocator.createFixed(allocatorStorage));
            options.dequeAllocator         = &allocator;
            options.dequeCapacityPerWorker = DequeCapacity;

            scheduler.add(gate);
            FiberTaskSpawnOptions spawnOptions;
            if (cancelWaiters)
            {
                spawnOptions.cancellationToken = cancellationSource.token();
            }
            for (size_t taskIndex = 0; taskIndex < NumTasks; ++taskIndex)
            {
                SC_TRY(taskPool.spawn(scheduler,
                                      FiberTask::Procedure(
                                          [&state](FiberScheduler& currentScheduler)
                                          {
                                              state.entered.fetch_add(1, memory_order_release);
                                              state.tasksEntered.release();
                                              Result waitResult = currentScheduler.wait(*state.gate);
                                              if (not waitResult)
                                              {
                                                  state.cancelled.fetch_add(1, memory_order_relaxed);
                                                  return waitResult;
                                              }
                                              for (size_t yieldIndex = 0; yieldIndex < NumYields; ++yieldIndex)
                                              {
                                                  SC_TRY(currentScheduler.yield());
                                              }
                                              state.completed.fetch_add(1, memory_order_relaxed);
                                              return Result(true);
                                          }),
                                      spawnOptions));
            }

            SC_TRY(workerPool.start(scheduler, {workers, NumWorkers}, {threads, NumWorkers}, options));

            for (size_t taskIndex = 0; taskIndex < NumTasks; ++taskIndex)
            {
                state.tasksEntered.acquire();
            }

            const bool allWaitersEntered = state.entered.load(memory_order_acquire) == static_cast<int32_t>(NumTasks);
            Result     releaseResult     = Result(true);
            if (allWaitersEntered)
            {
                if (cancelWaiters)
                {
                    releaseResult = scheduler.requestCancel(cancellationSource);
                }
                else
                {
                    releaseResult = scheduler.done(gate);
                }
            }
            else
            {
                releaseResult = scheduler.requestCancelAll();
            }

            SC_TRY(workerPool.join());
            SC_TRY(releaseResult);
            SC_TRY(fibersTestCheck(allWaitersEntered, FibersTestFailure::WorkerWaitersNotEntered));
            SC_TRY(fibersTestCheck(not scheduler.hasActiveFibers(), FibersTestFailure::ActiveFibersRemain));
            SC_TRY(fibersTestCheck(taskPool.availableCount() == NumTasks, FibersTestFailure::TaskSlotsNotRecycled));
            if (cancelWaiters)
            {
                SC_TRY(fibersTestCheck(state.completed.load(memory_order_relaxed) == 0,
                                       FibersTestFailure::CancelledTasksCompleted));
                SC_TRY(fibersTestCheck(state.cancelled.load(memory_order_relaxed) == static_cast<int32_t>(NumTasks),
                                       FibersTestFailure::WaitersNotCancelled));
            }
            else
            {
                SC_TRY(fibersTestCheck(state.completed.load(memory_order_relaxed) == static_cast<int32_t>(NumTasks),
                                       FibersTestFailure::TasksNotCompleted));
                SC_TRY(fibersTestCheck(state.cancelled.load(memory_order_relaxed) == 0,
                                       FibersTestFailure::TasksUnexpectedlyCancelled));
            }
            return allocator.close();
        };

        for (size_t round = 0; round < NumRounds; ++round)
        {
            SC_TEST_EXPECT(runRound(false));
            SC_TEST_EXPECT(runRound(true));
        }
    }

    void workerPoolExternalSpawnStress()
    {
        static constexpr size_t NumWorkers    = 4;
        static constexpr size_t NumTasks      = 64;
        static constexpr size_t StackSize     = FiberStackSize::ThirtyTwoKiB;
        static constexpr size_t NumYields     = 4;
        static constexpr size_t NumRounds     = 3;
        static constexpr size_t DequeCapacity = NumTasks;

        struct State
        {
            FiberCounter*   gate      = nullptr;
            Atomic<int32_t> entered   = 0;
            Atomic<int32_t> completed = 0;
            Atomic<int32_t> cancelled = 0;
            Semaphore       tasksEntered;
            Semaphore       tasksCancelled;
        };

        auto runRound = [](bool cancelWaiters) -> Result
        {
            static FiberTask anchor;
            static FiberTask tasks[NumTasks];
            static char      anchorStackMemory[StackSize]          = {};
            static char      taskStackMemory[NumTasks * StackSize] = {};
            static char      allocatorStorage[32 * 1024]           = {};

            FiberScheduler               scheduler;
            FiberCancellationTokenSource cancellationSource;
            FiberCounter                 gate;
            FiberWorker                  workers[NumWorkers];
            FiberWorkerThread            threads[NumWorkers];
            FiberWorkerPool              workerPool;
            FiberAllocator               allocator;
            FiberWorkerPoolOptions       workerPoolOptions;
            State                        state;
            state.gate = &gate;

            SC_TRY(allocator.createFixed(allocatorStorage));
            workerPoolOptions.dequeAllocator         = &allocator;
            workerPoolOptions.dequeCapacityPerWorker = DequeCapacity;
            workerPoolOptions.injectionAllocator     = &allocator;
            workerPoolOptions.injectionCapacity      = NumTasks;
            workerPoolOptions.idleSpinAttempts       = 0;

            scheduler.add(gate);
            FiberStack anchorStack({anchorStackMemory, sizeof(anchorStackMemory)});
            SC_TRY(scheduler.spawn(anchor, anchorStack,
                                   FiberTask::Procedure([&gate](FiberScheduler& currentScheduler)
                                                        { return currentScheduler.wait(gate); })));
            SC_TRY(workerPool.start(scheduler, {workers, NumWorkers}, {threads, NumWorkers}, workerPoolOptions));

            FiberTaskSpawnOptions spawnOptions;
            if (cancelWaiters)
            {
                spawnOptions.cancellationToken = cancellationSource.token();
            }
            for (size_t taskIndex = 0; taskIndex < NumTasks; ++taskIndex)
            {
                FiberStack taskStack({taskStackMemory + taskIndex * StackSize, StackSize});
                SC_TRY(scheduler.spawn(tasks[taskIndex], taskStack,
                                       FiberTask::Procedure(
                                           [&state](FiberScheduler& currentScheduler)
                                           {
                                               state.entered.fetch_add(1, memory_order_release);
                                               state.tasksEntered.release();
                                               Result waitResult = currentScheduler.wait(*state.gate);
                                               if (not waitResult)
                                               {
                                                   state.cancelled.fetch_add(1, memory_order_relaxed);
                                                   state.tasksCancelled.release();
                                                   return waitResult;
                                               }
                                               for (size_t yieldIndex = 0; yieldIndex < NumYields; ++yieldIndex)
                                               {
                                                   SC_TRY(currentScheduler.yield());
                                               }
                                               state.completed.fetch_add(1, memory_order_relaxed);
                                               return Result(true);
                                           }),
                                       spawnOptions));
            }

            for (size_t taskIndex = 0; taskIndex < NumTasks; ++taskIndex)
            {
                state.tasksEntered.acquire();
            }

            const bool allWaitersEntered  = state.entered.load(memory_order_acquire) == static_cast<int32_t>(NumTasks);
            Result     cancellationResult = Result(true);
            if (cancelWaiters)
            {
                cancellationResult = scheduler.requestCancel(cancellationSource);
            }
            else if (not allWaitersEntered)
            {
                cancellationResult = scheduler.requestCancelAll();
            }

            if (cancelWaiters)
            {
                for (size_t taskIndex = 0; taskIndex < NumTasks; ++taskIndex)
                {
                    state.tasksCancelled.acquire();
                }
            }
            const Result releaseResult = scheduler.done(gate);

            SC_TRY(workerPool.join());
            FiberWorkerDiagnostics workerDiagnostics;
            scheduler.workerDiagnostics({workers, NumWorkers}, workerDiagnostics);
            SC_TRY(cancellationResult);
            SC_TRY(releaseResult);
            SC_TRY(fibersTestCheck(allWaitersEntered, FibersTestFailure::WorkerWaitersNotEntered));
            SC_TRY(fibersTestCheck(anchor.result(), FibersTestFailure::ExternalAnchorNotCompleted));
            SC_TRY(fibersTestCheck(not scheduler.hasActiveFibers(), FibersTestFailure::ActiveFibersRemain));
            SC_TRY(
                fibersTestCheck(workerDiagnostics.idleSpinIterations == 0, FibersTestFailure::ImmediateParkingIgnored));
            if (cancelWaiters)
            {
                SC_TRY(fibersTestCheck(state.completed.load(memory_order_relaxed) == 0,
                                       FibersTestFailure::CancelledTasksCompleted));
                SC_TRY(fibersTestCheck(state.cancelled.load(memory_order_relaxed) == static_cast<int32_t>(NumTasks),
                                       FibersTestFailure::WaitersNotCancelled));
            }
            else
            {
                SC_TRY(fibersTestCheck(state.completed.load(memory_order_relaxed) == static_cast<int32_t>(NumTasks),
                                       FibersTestFailure::TasksNotCompleted));
                SC_TRY(fibersTestCheck(state.cancelled.load(memory_order_relaxed) == 0,
                                       FibersTestFailure::TasksUnexpectedlyCancelled));
            }
            for (FiberTask& task : tasks)
            {
                SC_TRY(fibersTestCheck(cancelWaiters ? not task.result() : task.result(),
                                       FibersTestFailure::ExternalTaskResultMismatch));
            }
            return allocator.close();
        };

        for (size_t round = 0; round < NumRounds; ++round)
        {
            SC_TEST_EXPECT(runRound(false));
            SC_TEST_EXPECT(runRound(true));
        }
    }

    void workerPoolConcurrentExternalStress()
    {
        static constexpr size_t NumWorkers          = 4;
        static constexpr size_t NumProducers        = 4;
        static constexpr size_t NumTasksPerProducer = 16;
        static constexpr size_t NumTasks            = NumProducers * NumTasksPerProducer;
        static constexpr size_t NumCancelledTasks   = NumTasks / 2;
        static constexpr size_t StackSize           = FiberStackSize::ThirtyTwoKiB;
        static constexpr size_t NumYields           = 4;
        static constexpr size_t NumRounds           = 3;
        static constexpr size_t DequeCapacity       = NumTasks;

        struct State
        {
            FiberCounter*   gate      = nullptr;
            Atomic<int32_t> entered   = 0;
            Atomic<int32_t> completed = 0;
            Atomic<int32_t> cancelled = 0;
            Semaphore       tasksEntered;
            Semaphore       tasksCancelled;
        };

        struct Producer
        {
            FiberScheduler*        scheduler = nullptr;
            FiberCancellationToken cancellationToken;
            Barrier*               start       = nullptr;
            State*                 state       = nullptr;
            FiberTask*             tasks       = nullptr;
            char*                  stackMemory = nullptr;
            Result                 result      = Result(true);
            bool                   cancelTasks = false;
        };

        auto runRound = []() -> Result
        {
            static FiberTask tasks[NumTasks];
            static char      stackMemory[NumTasks * StackSize] = {};
            static char      anchorStackMemory[StackSize]      = {};
            static char      allocatorStorage[32 * 1024]       = {};

            FiberScheduler               scheduler;
            FiberCancellationTokenSource cancellationSource;
            FiberCounter                 gate;
            FiberTask                    anchor;
            FiberWorker                  workers[NumWorkers];
            FiberWorkerThread            workerThreads[NumWorkers];
            FiberWorkerPool              workerPool;
            FiberAllocator               allocator;
            FiberWorkerPoolOptions       workerPoolOptions;
            Thread                       producerThreads[NumProducers];
            Producer                     producers[NumProducers];
            Barrier                      producersStart(NumProducers + 1);
            State                        state;
            state.gate = &gate;

            SC_TRY(allocator.createFixed(allocatorStorage));
            workerPoolOptions.dequeAllocator         = &allocator;
            workerPoolOptions.dequeCapacityPerWorker = DequeCapacity;
            workerPoolOptions.injectionAllocator     = &allocator;
            workerPoolOptions.injectionCapacity      = NumTasks;

            scheduler.add(gate);
            FiberStack anchorStack({anchorStackMemory, sizeof(anchorStackMemory)});
            SC_TRY(scheduler.spawn(anchor, anchorStack,
                                   FiberTask::Procedure([&gate](FiberScheduler& currentScheduler)
                                                        { return currentScheduler.wait(gate); })));
            SC_TRY(workerPool.start(scheduler, {workers, NumWorkers}, {workerThreads, NumWorkers}, workerPoolOptions));

            for (size_t producerIndex = 0; producerIndex < NumProducers; ++producerIndex)
            {
                Producer& producer         = producers[producerIndex];
                producer.scheduler         = &scheduler;
                producer.cancellationToken = cancellationSource.token();
                producer.start             = &producersStart;
                producer.state             = &state;
                producer.tasks             = tasks + producerIndex * NumTasksPerProducer;
                producer.stackMemory       = stackMemory + producerIndex * NumTasksPerProducer * StackSize;
                producer.cancelTasks       = producerIndex % 2 != 0;

                SC_TRY(producerThreads[producerIndex].start(
                    [&producer](Thread&)
                    {
                        producer.start->wait();

                        FiberTaskSpawnOptions spawnOptions;
                        if (producer.cancelTasks)
                        {
                            spawnOptions.cancellationToken = producer.cancellationToken;
                        }
                        for (size_t taskIndex = 0; taskIndex < NumTasksPerProducer; ++taskIndex)
                        {
                            FiberStack taskStack({producer.stackMemory + taskIndex * StackSize, StackSize});
                            producer.result = producer.scheduler->spawn(
                                producer.tasks[taskIndex], taskStack,
                                FiberTask::Procedure(
                                    [state = producer.state](FiberScheduler& currentScheduler)
                                    {
                                        state->entered.fetch_add(1, memory_order_release);
                                        state->tasksEntered.release();
                                        Result waitResult = currentScheduler.wait(*state->gate);
                                        if (not waitResult)
                                        {
                                            state->cancelled.fetch_add(1, memory_order_relaxed);
                                            state->tasksCancelled.release();
                                            return waitResult;
                                        }
                                        for (size_t yieldIndex = 0; yieldIndex < NumYields; ++yieldIndex)
                                        {
                                            SC_TRY(currentScheduler.yield());
                                        }
                                        state->completed.fetch_add(1, memory_order_relaxed);
                                        return Result(true);
                                    }),
                                spawnOptions);
                            if (not producer.result)
                            {
                                return;
                            }
                        }
                    }));
            }

            producersStart.wait();
            bool producerFailed = false;
            for (size_t producerIndex = 0; producerIndex < NumProducers; ++producerIndex)
            {
                SC_TRY(producerThreads[producerIndex].join());
                producerFailed = producerFailed or not producers[producerIndex].result;
            }
            if (producerFailed)
            {
                SC_TRY(scheduler.requestCancelAll());
                SC_TRY(workerPool.join());
                return fibersTestFailure(FibersTestFailure::ConcurrentProducerFailed);
            }

            for (size_t taskIndex = 0; taskIndex < NumTasks; ++taskIndex)
            {
                state.tasksEntered.acquire();
            }
            if (state.entered.load(memory_order_acquire) != static_cast<int32_t>(NumTasks))
            {
                SC_TRY(scheduler.requestCancelAll());
                SC_TRY(workerPool.join());
                return fibersTestFailure(FibersTestFailure::ConcurrentTasksNotWaiting);
            }

            SC_TRY(scheduler.requestCancel(cancellationSource));

            for (size_t taskIndex = 0; taskIndex < NumCancelledTasks; ++taskIndex)
            {
                state.tasksCancelled.acquire();
            }
            if (state.cancelled.load(memory_order_acquire) != static_cast<int32_t>(NumCancelledTasks))
            {
                SC_TRY(scheduler.requestCancelAll());
                SC_TRY(workerPool.join());
                return fibersTestFailure(FibersTestFailure::ConcurrentCancellationNotObserved);
            }

            SC_TRY(scheduler.done(gate));
            SC_TRY(workerPool.join());

            FiberWorkerDiagnostics workerDiagnostics;
            scheduler.workerDiagnostics({workers, NumWorkers}, workerDiagnostics);
            SC_TRY(fibersTestCheck(anchor.result(), FibersTestFailure::ExternalAnchorNotCompleted));
            SC_TRY(fibersTestCheck(not scheduler.hasActiveFibers(), FibersTestFailure::ActiveFibersRemain));
            SC_TRY(fibersTestCheck(state.completed.load(memory_order_relaxed) ==
                                       static_cast<int32_t>(NumTasks - NumCancelledTasks),
                                   FibersTestFailure::TasksNotCompleted));
            SC_TRY(
                fibersTestCheck(state.cancelled.load(memory_order_relaxed) == static_cast<int32_t>(NumCancelledTasks),
                                FibersTestFailure::WaitersNotCancelled));
            SC_TRY(fibersTestCheck(workerDiagnostics.executedFibers >= NumTasks + 1,
                                   FibersTestFailure::ConcurrentTaskExecutionIncomplete));
            for (size_t taskIndex = 0; taskIndex < NumTasks; ++taskIndex)
            {
                const bool shouldBeCancelled = (taskIndex / NumTasksPerProducer) % 2 != 0;
                SC_TRY(fibersTestCheck(shouldBeCancelled ? not tasks[taskIndex].result() : tasks[taskIndex].result(),
                                       FibersTestFailure::ConcurrentTaskResultMismatch));
            }
            return allocator.close();
        };

        for (size_t round = 0; round < NumRounds; ++round)
        {
            SC_TEST_EXPECT(runRound());
        }
    }

    void workerPoolDuplicateExternalSpawn()
    {
        static constexpr size_t StackSize = FiberStackSize::ThirtyTwoKiB;

        struct State
        {
            Semaphore       entered;
            Semaphore       release;
            Atomic<int32_t> completed;
        };

        struct Producer
        {
            FiberScheduler* scheduler   = nullptr;
            FiberTask*      task        = nullptr;
            char*           stackMemory = nullptr;
            Barrier*        start       = nullptr;
            State*          state       = nullptr;
            Result          result      = Result(true);
        };

        FiberScheduler    scheduler;
        FiberAllocator    allocator;
        char              allocatorStorage[4096] = {};
        FiberTask         anchor;
        char              anchorStackMemory[StackSize] = {};
        FiberTask         task;
        char              taskStackMemory[StackSize] = {};
        FiberCounter      anchorGate;
        FiberWorker       worker;
        FiberWorkerThread workerThread;
        FiberWorkerPool   workerPool;
        Thread            producerThreads[2];
        Producer          producers[2];
        Barrier           producerStart(3);
        State             state;

        SC_TEST_EXPECT(allocator.createFixed(allocatorStorage));
        FiberWorkerPoolOptions options;
        options.dequeAllocator         = &allocator;
        options.dequeCapacityPerWorker = 2;
        options.injectionAllocator     = &allocator;
        options.injectionCapacity      = 2;

        scheduler.add(anchorGate);
        FiberStack anchorStack({anchorStackMemory, sizeof(anchorStackMemory)});
        SC_TEST_EXPECT(scheduler.spawn(anchor, anchorStack,
                                       FiberTask::Procedure([&anchorGate](FiberScheduler& currentScheduler)
                                                            { return currentScheduler.wait(anchorGate); })));
        SC_TEST_EXPECT(workerPool.start(scheduler, {&worker, 1}, {&workerThread, 1}, options));

        for (Producer& producer : producers)
        {
            producer.scheduler   = &scheduler;
            producer.task        = &task;
            producer.stackMemory = taskStackMemory;
            producer.start       = &producerStart;
            producer.state       = &state;
            SC_TEST_EXPECT(producerThreads[&producer - producers].start(
                [&producer](Thread&)
                {
                    producer.start->wait();
                    FiberStack stack({producer.stackMemory, StackSize});
                    producer.result =
                        producer.scheduler->spawn(*producer.task, stack,
                                                  FiberTask::Procedure(
                                                      [state = producer.state](FiberScheduler&)
                                                      {
                                                          state->entered.release();
                                                          state->release.acquire();
                                                          state->completed.fetch_add(1, memory_order_relaxed);
                                                          return Result(true);
                                                      }));
                }));
        }

        producerStart.wait();
        for (Thread& producerThread : producerThreads)
        {
            SC_TEST_EXPECT(producerThread.join());
        }
        const size_t successfulSpawns = (producers[0].result ? 1u : 0u) + (producers[1].result ? 1u : 0u);
        SC_TEST_EXPECT(successfulSpawns == 1);
        const Result rejected = producers[0].result ? producers[1].result : producers[0].result;
        SC_TEST_EXPECT(rejected.isError(FibersResultCategory, FibersError::InvalidState));

        state.entered.acquire();
        state.release.release();
        SC_TEST_EXPECT(scheduler.done(anchorGate));
        SC_TEST_EXPECT(workerPool.join());

        FiberSchedulerDiagnostics diagnostics;
        scheduler.schedulerDiagnostics(diagnostics);
        SC_TEST_EXPECT(state.completed.load(memory_order_relaxed) == 1);
        SC_TEST_EXPECT(task.result());
        SC_TEST_EXPECT(anchor.result());
        SC_TEST_EXPECT(diagnostics.injectionPublishing == 0);
        SC_TEST_EXPECT(not scheduler.hasActiveFibers());
        SC_TEST_EXPECT(allocator.used() == 0);
        SC_TEST_EXPECT(allocator.close());
    }

    void workerPoolMixedTransitionStress()
    {
        static constexpr size_t NumWorkers    = 4;
        static constexpr size_t NumTasks      = 64;
        static constexpr size_t NumRounds     = 5;
        static constexpr size_t StackSize     = FiberStackSize::ThirtyTwoKiB;
        static constexpr size_t DequeCapacity = NumTasks;

        struct State
        {
            Atomic<bool>    allowFinish;
            Atomic<int32_t> completed;
            Atomic<int32_t> cancelled;
            Atomic<int32_t> deterministicSteps;
        };
        struct Context
        {
            State*        state     = nullptr;
            FiberCounter* counter   = nullptr;
            size_t        numYields = 0;
        };
        struct ReleaseContext
        {
            FiberTask*    tasks        = nullptr;
            FiberCounter* counters     = nullptr;
            size_t*       publishOrder = nullptr;
            bool*         cancelTask   = nullptr;
        };

        auto runRound = [](uint32_t seed) -> Result
        {
            static FiberTask tasks[NumTasks];
            static char      stackMemory[NumTasks * StackSize] = {};
            static char      allocatorStorage[16 * 1024]       = {};
            static FiberTask releaseTask;
            static char      releaseStackMemory[StackSize] = {};

            FiberScheduler    scheduler;
            FiberCounter      counters[NumTasks];
            FiberWorker       workers[NumWorkers];
            FiberWorkerThread workerThreads[NumWorkers];
            FiberWorkerPool   workerPool;
            FiberAllocator    allocator;
            Context           contexts[NumTasks];
            size_t            publishOrder[NumTasks];
            bool              cancelTask[NumTasks] = {};
            State             state;

            SC_TRY(allocator.createFixed(allocatorStorage));
            SC_TRY(scheduler.createWorkerDeques(allocator, {workers, NumWorkers}, DequeCapacity));

            size_t expectedCompleted = 0;
            size_t expectedCancelled = 0;
            size_t expectedSteps     = 0;
            for (size_t taskIndex = 0; taskIndex < NumTasks; ++taskIndex)
            {
                seed                          = seed * 1664525u + 1013904223u;
                cancelTask[taskIndex]         = (seed & 3u) == 0;
                contexts[taskIndex].state     = &state;
                contexts[taskIndex].counter   = &counters[taskIndex];
                contexts[taskIndex].numYields = 1 + ((seed >> 8u) & 7u);
                publishOrder[taskIndex]       = taskIndex;
                expectedCancelled += cancelTask[taskIndex] ? 1 : 0;
                expectedCompleted += cancelTask[taskIndex] ? 0 : 1;
                expectedSteps += cancelTask[taskIndex] ? 0 : contexts[taskIndex].numYields;

                scheduler.add(counters[taskIndex]);
                Context*   context = &contexts[taskIndex];
                FiberStack stack({stackMemory + taskIndex * StackSize, StackSize});
                SC_TRY(
                    scheduler.spawn(tasks[taskIndex], stack,
                                    FiberTask::Procedure(
                                        [context](FiberScheduler& currentScheduler)
                                        {
                                            Result waitResult = currentScheduler.wait(*context->counter);
                                            if (not waitResult)
                                            {
                                                context->state->cancelled.fetch_add(1, memory_order_relaxed);
                                                return waitResult;
                                            }
                                            while (not context->state->allowFinish.load(memory_order_acquire))
                                            {
                                                SC_TRY(currentScheduler.yield());
                                            }
                                            for (size_t yieldIndex = 0; yieldIndex < context->numYields; ++yieldIndex)
                                            {
                                                context->state->deterministicSteps.fetch_add(1, memory_order_relaxed);
                                                SC_TRY(currentScheduler.yield());
                                            }
                                            context->state->completed.fetch_add(1, memory_order_relaxed);
                                            return Result(true);
                                        })));
                SC_TRY(scheduler.runNoWait(workers[0], {workers, NumWorkers}));
                SC_TRY(fibersTestCheck(tasks[taskIndex].status() == FiberTaskStatus::Waiting,
                                       FibersTestFailure::MixedTasksNotWaiting));
            }

            for (size_t index = NumTasks; index > 1; --index)
            {
                seed                    = seed * 1664525u + 1013904223u;
                const size_t swapIdx    = seed % index;
                const size_t current    = publishOrder[index - 1];
                publishOrder[index - 1] = publishOrder[swapIdx];
                publishOrder[swapIdx]   = current;
            }

            ReleaseContext releaseContext;
            releaseContext.tasks        = tasks;
            releaseContext.counters     = counters;
            releaseContext.publishOrder = publishOrder;
            releaseContext.cancelTask   = cancelTask;
            ReleaseContext* release     = &releaseContext;
            FiberStack      releaseStack({releaseStackMemory, sizeof(releaseStackMemory)});
            SC_TRY(scheduler.spawn(releaseTask, releaseStack,
                                   FiberTask::Procedure(
                                       [release](FiberScheduler& currentScheduler)
                                       {
                                           for (size_t publishIndex = 0; publishIndex < NumTasks; ++publishIndex)
                                           {
                                               const size_t taskIndex = release->publishOrder[publishIndex];
                                               if (release->cancelTask[taskIndex])
                                               {
                                                   SC_TRY(currentScheduler.requestCancel(release->tasks[taskIndex]));
                                               }
                                               SC_TRY(currentScheduler.done(release->counters[taskIndex]));
                                           }
                                           return Result(true);
                                       })));
            SC_TRY(scheduler.runNoWait(workers[0], {workers, NumWorkers}));
            SC_TRY(releaseTask.result());
            SC_TRY(fibersTestCheck(scheduler.readyFiberCount(workers[0]) == NumTasks,
                                   FibersTestFailure::OwnerBacklogNotReady));

            SC_TRY(workerPool.start(scheduler, {workers, NumWorkers}, {workerThreads, NumWorkers}));
            bool observedSteal = false;
            for (size_t attempt = 0; attempt < 1000; ++attempt)
            {
                FiberWorkerDiagnostics activeDiagnostics;
                scheduler.workerDiagnostics({workers, NumWorkers}, activeDiagnostics);
                if (activeDiagnostics.stolenFibers > 0)
                {
                    observedSteal = true;
                    break;
                }
                // Give peer workers time to steal before releasing tasks from this deliberately staged stress round.
                Thread::Sleep(1);
            }
            state.allowFinish.store(true, memory_order_release);
            SC_TRY(workerPool.join());

            FiberWorkerDiagnostics diagnostics;
            scheduler.workerDiagnostics({workers, NumWorkers}, diagnostics);
            scheduler.releaseWorkerDeques({workers, NumWorkers});
            SC_TRY(allocator.close());
            SC_TRY(fibersTestCheck(not scheduler.hasActiveFibers(), FibersTestFailure::ActiveFibersRemain));
            SC_TRY(
                fibersTestCheck(state.completed.load(memory_order_relaxed) == static_cast<int32_t>(expectedCompleted),
                                FibersTestFailure::CompletedCountMismatch));
            SC_TRY(
                fibersTestCheck(state.cancelled.load(memory_order_relaxed) == static_cast<int32_t>(expectedCancelled),
                                FibersTestFailure::CancellationCountMismatch));
            SC_TRY(fibersTestCheck(state.deterministicSteps.load(memory_order_relaxed) ==
                                       static_cast<int32_t>(expectedSteps),
                                   FibersTestFailure::ContinuationStepMismatch));
            SC_TRY(fibersTestCheck(observedSteal and diagnostics.stolenFibers > 0, FibersTestFailure::WorkNotStolen));
            for (size_t taskIndex = 0; taskIndex < NumTasks; ++taskIndex)
            {
                SC_TRY(
                    fibersTestCheck(cancelTask[taskIndex] ? not tasks[taskIndex].result() : tasks[taskIndex].result(),
                                    FibersTestFailure::MixedTaskResultMismatch));
                SC_TRY(fibersTestCheck(counters[taskIndex].value() == 0, FibersTestFailure::CounterNotDrained));
            }
            return Result(true);
        };

        uint32_t seed = 0xC001CAFEu;
        for (size_t round = 0; round < NumRounds; ++round)
        {
            SC_TEST_EXPECT(runRound(seed));
            seed = seed * 1664525u + 1013904223u;
        }
    }

    void workerStealing()
    {
        {
            struct State
            {
                int  step          = 0;
                bool ranAfterSteal = false;
            };

            FiberScheduler scheduler;
            FiberTask      task;
            char           stackMemory[64 * 1024] = {};
            FiberStack     stack({stackMemory, sizeof(stackMemory)});
            FiberWorker    workers[2];
            State          state;

            SC_TEST_EXPECT(scheduler.spawn(task, stack,
                                           FiberTask::Procedure(
                                               [&state](FiberScheduler& scheduler)
                                               {
                                                   state.step = 1;
                                                   SC_TRY(scheduler.yield());
                                                   state.step          = 2;
                                                   state.ranAfterSteal = true;
                                                   return Result(true);
                                               })));

            SC_TEST_EXPECT(scheduler.runNoWait(workers[0], {workers, 2}));
            SC_TEST_EXPECT(state.step == 1);
            SC_TEST_EXPECT(scheduler.readyFiberCount() == 1);
            SC_TEST_EXPECT(scheduler.readyFiberCount(workers[0]) == 1);
            SC_TEST_EXPECT(scheduler.readyFiberCount(workers[1]) == 0);
            SC_TEST_EXPECT(scheduler.stolenFiberCount(workers[0]) == 0);
            SC_TEST_EXPECT(scheduler.stolenFiberCount(workers[1]) == 0);
            SC_TEST_EXPECT(scheduler.stolenFiberCount({workers, 2}) == 0);
            SC_TEST_EXPECT(not task.isCompleted());

            FiberWorker unrelatedWorker;
            Result      unrelatedRun = scheduler.runNoWait(unrelatedWorker);
            SC_TEST_EXPECT(not unrelatedRun);
            SC_TEST_EXPECT(scheduler.readyFiberCount() == 1);
            SC_TEST_EXPECT(scheduler.readyFiberCount(unrelatedWorker) == 0);
            SC_TEST_EXPECT(scheduler.stolenFiberCount(unrelatedWorker) == 0);

            SC_TEST_EXPECT(scheduler.runReadyFibers(workers[1], {workers, 2}));
            SC_TEST_EXPECT(state.step == 2);
            SC_TEST_EXPECT(state.ranAfterSteal);
            SC_TEST_EXPECT(task.isCompleted());
            SC_TEST_EXPECT(task.result());
            SC_TEST_EXPECT(not scheduler.hasActiveFibers());
            SC_TEST_EXPECT(scheduler.readyFiberCount() == 0);
            SC_TEST_EXPECT(scheduler.readyFiberCount(workers[0]) == 0);
            SC_TEST_EXPECT(scheduler.readyFiberCount(workers[1]) == 0);
            SC_TEST_EXPECT(scheduler.stolenFiberCount(workers[1]) == 1);
            SC_TEST_EXPECT(scheduler.stolenFiberCount({workers, 2}) == 1);
            scheduler.resetWorkerDiagnostics(workers[1]);
            SC_TEST_EXPECT(scheduler.stolenFiberCount({workers, 2}) == 0);
        }

        {
            struct State
            {
                int taskSteps[2] = {};
                int firstResumed = -1;
            };

            FiberScheduler scheduler;
            FiberTask      tasks[2];
            char           stackMemory[2][64 * 1024] = {};
            FiberStack     stacks[2]                 = {
                FiberStack({stackMemory[0], sizeof(stackMemory[0])}),
                FiberStack({stackMemory[1], sizeof(stackMemory[1])}),
            };
            FiberWorker workers[3];
            State       state;

            SC_TEST_EXPECT(scheduler.spawn(tasks[0], stacks[0],
                                           FiberTask::Procedure(
                                               [&state](FiberScheduler& scheduler)
                                               {
                                                   state.taskSteps[0] = 1;
                                                   SC_TRY(scheduler.yield());
                                                   state.taskSteps[0] = 2;
                                                   if (state.firstResumed < 0)
                                                   {
                                                       state.firstResumed = 0;
                                                   }
                                                   return Result(true);
                                               })));
            SC_TEST_EXPECT(scheduler.spawn(tasks[1], stacks[1],
                                           FiberTask::Procedure(
                                               [&state](FiberScheduler& scheduler)
                                               {
                                                   state.taskSteps[1] = 1;
                                                   SC_TRY(scheduler.yield());
                                                   state.taskSteps[1] = 2;
                                                   if (state.firstResumed < 0)
                                                   {
                                                       state.firstResumed = 2;
                                                   }
                                                   return Result(true);
                                               })));

            SC_TEST_EXPECT(scheduler.runNoWait(workers[0], {workers, 3}));
            SC_TEST_EXPECT(scheduler.runNoWait(workers[2], {workers, 3}));
            SC_TEST_EXPECT(state.taskSteps[0] == 1);
            SC_TEST_EXPECT(state.taskSteps[1] == 1);
            SC_TEST_EXPECT(scheduler.readyFiberCount() == 2);

            SC_TEST_EXPECT(scheduler.runNoWait(workers[1], {workers, 3}));
            SC_TEST_EXPECT(state.firstResumed == 2);
            SC_TEST_EXPECT(tasks[1].isCompleted());
            SC_TEST_EXPECT(scheduler.runReadyFibers(workers[1], {workers, 3}));
            SC_TEST_EXPECT(tasks[0].isCompleted());
            SC_TEST_EXPECT(tasks[0].result());
            SC_TEST_EXPECT(tasks[1].result());
            SC_TEST_EXPECT(not scheduler.hasActiveFibers());
        }

        {
            struct State
            {
                FiberEvent* event       = nullptr;
                int         resumedTask = -1;
            };

            FiberScheduler scheduler;
            FiberEvent     event;
            FiberTask      tasks[3];
            char           stackMemory[3][64 * 1024] = {};
            FiberStack     stacks[3]                 = {
                FiberStack({stackMemory[0], sizeof(stackMemory[0])}),
                FiberStack({stackMemory[1], sizeof(stackMemory[1])}),
                FiberStack({stackMemory[2], sizeof(stackMemory[2])}),
            };
            FiberWorker workers[3];
            State       state;
            state.event = &event;

            for (int idx = 0; idx < 3; ++idx)
            {
                SC_TEST_EXPECT(scheduler.spawn(tasks[idx], stacks[idx],
                                               FiberTask::Procedure(
                                                   [&state, idx](FiberScheduler& scheduler)
                                                   {
                                                       SC_TRY(state.event->wait(scheduler));
                                                       if (state.resumedTask < 0)
                                                       {
                                                           state.resumedTask = idx;
                                                       }
                                                       return Result(true);
                                                   })));
            }

            SC_TEST_EXPECT(scheduler.runNoWait(workers[0], {workers, 3}));
            SC_TEST_EXPECT(scheduler.runNoWait(workers[0], {workers, 3}));
            SC_TEST_EXPECT(scheduler.runNoWait(workers[2], {workers, 3}));
            SC_TEST_EXPECT(event.signal(scheduler));
            SC_TEST_EXPECT(scheduler.readyFiberCount(workers[0]) == 2);
            SC_TEST_EXPECT(scheduler.readyFiberCount(workers[2]) == 1);

            SC_TEST_EXPECT(scheduler.runNoWait(workers[1], {workers, 3}));
            SC_TEST_EXPECT(state.resumedTask == 0);
            SC_TEST_EXPECT(scheduler.stolenFiberCount(workers[1]) == 1);
            SC_TEST_EXPECT(scheduler.runReadyFibers(workers[1], {workers, 3}));
            SC_TEST_EXPECT(not scheduler.hasActiveFibers());
            for (FiberTask& task : tasks)
            {
                SC_TEST_EXPECT(task.result());
            }
            scheduler.resetWorkerDiagnostics({workers, 3});
            SC_TEST_EXPECT(scheduler.stolenFiberCount({workers, 3}) == 0);
        }

        {
            struct State
            {
                FiberEvent* event       = nullptr;
                int         resumeOrder = -1;
            };

            FiberScheduler scheduler;
            FiberEvent     event;
            FiberTask      tasks[2];
            char           stackMemory[2][64 * 1024] = {};
            FiberStack     stacks[2]                 = {
                FiberStack({stackMemory[0], sizeof(stackMemory[0])}),
                FiberStack({stackMemory[1], sizeof(stackMemory[1])}),
            };
            FiberWorker workers[2];
            State       state;
            state.event = &event;

            SC_TEST_EXPECT(scheduler.spawn(tasks[0], stacks[0],
                                           FiberTask::Procedure(
                                               [&state](FiberScheduler& scheduler)
                                               {
                                                   SC_TRY(state.event->wait(scheduler));
                                                   if (state.resumeOrder < 0)
                                                   {
                                                       state.resumeOrder = 0;
                                                   }
                                                   return Result(true);
                                               })));
            SC_TEST_EXPECT(scheduler.spawn(tasks[1], stacks[1],
                                           FiberTask::Procedure(
                                               [&state](FiberScheduler& scheduler)
                                               {
                                                   SC_TRY(state.event->wait(scheduler));
                                                   if (state.resumeOrder < 0)
                                                   {
                                                       state.resumeOrder = 1;
                                                   }
                                                   return Result(true);
                                               })));

            SC_TEST_EXPECT(scheduler.runNoWait(workers[0], {workers, 2}));
            SC_TEST_EXPECT(scheduler.runNoWait(workers[0], {workers, 2}));
            SC_TEST_EXPECT(event.signal(scheduler));
            SC_TEST_EXPECT(scheduler.readyFiberCount() == 2);

            SC_TEST_EXPECT(scheduler.runNoWait(workers[0], {workers, 2}));
            SC_TEST_EXPECT(state.resumeOrder == 1);
            SC_TEST_EXPECT(scheduler.runReadyFibers(workers[0], {workers, 2}));
            SC_TEST_EXPECT(not scheduler.hasActiveFibers());
        }

        {
            struct State
            {
                FiberEvent* event       = nullptr;
                int         resumeOrder = -1;
            };

            FiberScheduler scheduler;
            FiberEvent     event;
            FiberTask      tasks[2];
            char           stackMemory[2][64 * 1024] = {};
            FiberStack     stacks[2]                 = {
                FiberStack({stackMemory[0], sizeof(stackMemory[0])}),
                FiberStack({stackMemory[1], sizeof(stackMemory[1])}),
            };
            FiberWorker workers[2];
            State       state;
            state.event = &event;

            SC_TEST_EXPECT(scheduler.spawn(tasks[0], stacks[0],
                                           FiberTask::Procedure(
                                               [&state](FiberScheduler& scheduler)
                                               {
                                                   SC_TRY(state.event->wait(scheduler));
                                                   if (state.resumeOrder < 0)
                                                   {
                                                       state.resumeOrder = 0;
                                                   }
                                                   return Result(true);
                                               })));
            SC_TEST_EXPECT(scheduler.spawn(tasks[1], stacks[1],
                                           FiberTask::Procedure(
                                               [&state](FiberScheduler& scheduler)
                                               {
                                                   SC_TRY(state.event->wait(scheduler));
                                                   if (state.resumeOrder < 0)
                                                   {
                                                       state.resumeOrder = 1;
                                                   }
                                                   return Result(true);
                                               })));

            SC_TEST_EXPECT(scheduler.runNoWait(workers[0], {workers, 2}));
            SC_TEST_EXPECT(scheduler.runNoWait(workers[0], {workers, 2}));
            SC_TEST_EXPECT(event.signal(scheduler));
            SC_TEST_EXPECT(scheduler.readyFiberCount() == 2);

            SC_TEST_EXPECT(scheduler.runNoWait(workers[1], {workers, 2}));
            SC_TEST_EXPECT(state.resumeOrder == 0);
            SC_TEST_EXPECT(scheduler.runReadyFibers(workers[0], {workers, 2}));
            SC_TEST_EXPECT(not scheduler.hasActiveFibers());
        }

        {
            static constexpr size_t NumChildren = 32;
            static constexpr size_t StackSize   = 32 * 1024;

            struct State
            {
                FiberTask*    children    = nullptr;
                char*         childStacks = nullptr;
                FiberCounter* gate        = nullptr;

                Atomic<int32_t> completed;
            };

            FiberScheduler    scheduler;
            FiberAllocator    allocator;
            char              allocatorStorage[4096] = {};
            static FiberTask  children[NumChildren];
            static char       childStacks[NumChildren * StackSize] = {};
            FiberTask         producer;
            char              producerStackMemory[StackSize] = {};
            FiberStack        producerStack({producerStackMemory, sizeof(producerStackMemory)});
            FiberCounter      gate;
            FiberWorker       workers[2];
            FiberWorkerThread threads[2];
            FiberWorkerPool   workerPool;
            State             state;

            state.children    = children;
            state.childStacks = childStacks;
            state.gate        = &gate;

            SC_TEST_EXPECT(allocator.createFixed(allocatorStorage));
            FiberWorkerPoolOptions options;
            options.dequeAllocator         = &allocator;
            options.dequeCapacityPerWorker = NumChildren;

            scheduler.add(gate);
            SC_TEST_EXPECT(scheduler.spawn(
                producer, producerStack,
                FiberTask::Procedure(
                    [&state](FiberScheduler& scheduler)
                    {
                        SC_TRY(scheduler.wait(*state.gate));
                        for (size_t childIndex = 0; childIndex < NumChildren; ++childIndex)
                        {
                            FiberStack childStack({state.childStacks + childIndex * StackSize, StackSize});
                            SC_TRY(scheduler.spawn(state.children[childIndex], childStack,
                                                   FiberTask::Procedure(
                                                       [&state](FiberScheduler&)
                                                       {
                                                           state.completed.fetch_add(1, memory_order_relaxed);
                                                           return Result(true);
                                                       })));
                        }

                        for (size_t attempt = 0; attempt < 5000; ++attempt)
                        {
                            if (state.completed.load(memory_order_acquire) == static_cast<int32_t>(NumChildren))
                            {
                                return Result(true);
                            }
                            // Keep the producer's worker occupied so the peer must steal its owner-local children.
                            Thread::Sleep(1);
                        }
                        return fibersTestFailure(FibersTestFailure::PeerDidNotStealAll);
                    })));
            SC_TEST_EXPECT(workerPool.start(scheduler, {workers, 2}, {threads, 2}, options));

            bool producerWaiting = false;
            // FiberTask status has no blocking notification; observe suspension before opening the gate.
            for (size_t attempt = 0; attempt < 5000; ++attempt)
            {
                producerWaiting = producer.status() == FiberTaskStatus::Waiting;
                if (producerWaiting)
                {
                    break;
                }
                Thread::Sleep(1);
            }
            SC_TEST_EXPECT(producerWaiting);
            scheduler.resetSchedulerDiagnostics();
            SC_TEST_EXPECT(scheduler.done(gate));
            SC_TEST_EXPECT(workerPool.join());

            FiberSchedulerDiagnostics schedulerDiagnostics;
            scheduler.schedulerDiagnostics(schedulerDiagnostics);
            FiberWorkerDiagnostics workerDiagnostics;
            scheduler.workerDiagnostics({workers, 2}, workerDiagnostics);
            SC_TEST_EXPECT(producer.result());
            SC_TEST_EXPECT(state.completed.load(memory_order_relaxed) == static_cast<int32_t>(NumChildren));
            SC_TEST_EXPECT(workerDiagnostics.stolenFibers >= NumChildren);
            SC_TEST_EXPECT(schedulerDiagnostics.lockAcquisitions < NumChildren / 2);
            for (FiberTask& child : children)
            {
                SC_TEST_EXPECT(child.result());
            }
            SC_TEST_EXPECT(not scheduler.hasActiveFibers());
            SC_TEST_EXPECT(allocator.used() == 0);
            SC_TEST_EXPECT(allocator.close());
        }
    }

    void workerDeque()
    {
        struct State
        {
            int resumeOrder[3] = {};
            int numResumed     = 0;
        };

        struct WaitContext
        {
            FiberCounter* counter = nullptr;
            State*        state   = nullptr;
            int           id      = 0;
        };

        auto spawnWaiters = [](FiberScheduler& scheduler, FiberCounter& counter, State& state, Span<FiberTask> tasks,
                               Span<FiberStack> stacks, Span<WaitContext> contexts) -> Result
        {
            scheduler.add(counter);
            for (size_t idx = 0; idx < tasks.sizeInElements(); ++idx)
            {
                contexts[idx].counter = &counter;
                contexts[idx].state   = &state;
                contexts[idx].id      = static_cast<int>(idx);
                WaitContext* context  = &contexts[idx];
                SC_TRY(scheduler.spawn(tasks[idx], stacks[idx],
                                       FiberTask::Procedure(
                                           [context](FiberScheduler& scheduler)
                                           {
                                               SC_TRY(scheduler.wait(*context->counter));
                                               context->state->resumeOrder[context->state->numResumed++] = context->id;
                                               return Result(true);
                                           })));
            }
            return Result(true);
        };

        runIndependentScenario(
            [&]
            {
                FiberScheduler   scheduler;
                FiberAllocator   allocator;
                char             allocatorStorage[4096] = {};
                FiberWorker      workers[2];
                static FiberTask tasks[4];
                static char      stackMemory[4][64 * 1024] = {};
                FiberStack       stacks[4]                 = {
                    FiberStack({stackMemory[0], sizeof(stackMemory[0])}),
                    FiberStack({stackMemory[1], sizeof(stackMemory[1])}),
                    FiberStack({stackMemory[2], sizeof(stackMemory[2])}),
                    FiberStack({stackMemory[3], sizeof(stackMemory[3])}),
                };
                WaitContext  contexts[3];
                FiberCounter counter;
                State        state;

                SC_TEST_EXPECT(allocator.createFixed(allocatorStorage));
                SC_TEST_EXPECT(scheduler.createWorkerDeques(allocator, {workers, 2}, 4));
                SC_TEST_EXPECT(spawnWaiters(scheduler, counter, state, {tasks, 3}, {stacks, 3}, {contexts, 3}));
                SC_TEST_EXPECT(scheduler.spawn(
                    tasks[3], stacks[3],
                    FiberTask::Procedure([&counter](FiberScheduler& scheduler) { return scheduler.done(counter); })));
                for (size_t idx = 0; idx < 3; ++idx)
                {
                    SC_TEST_EXPECT(scheduler.runNoWait(workers[0], {workers, 2}));
                }
                SC_TEST_EXPECT(scheduler.runNoWait(workers[0], {workers, 2}));
                SC_TEST_EXPECT(scheduler.readyFiberCount(workers[0]) == 3);
                SC_TEST_EXPECT(scheduler.runNoWait(workers[0], {workers, 2}));
                SC_TEST_EXPECT(scheduler.runNoWait(workers[0], {workers, 2}));
                SC_TEST_EXPECT(scheduler.runNoWait(workers[0], {workers, 2}));
                SC_TEST_EXPECT(state.numResumed == 3);
                SC_TEST_EXPECT(state.resumeOrder[0] == 2);
                SC_TEST_EXPECT(state.resumeOrder[1] == 1);
                SC_TEST_EXPECT(state.resumeOrder[2] == 0);
                SC_TEST_EXPECT(not scheduler.hasActiveFibers());
                scheduler.releaseWorkerDeques({workers, 2});
                SC_TEST_EXPECT(allocator.close());
            });

        runIndependentScenario(
            [&]
            {
                FiberScheduler   scheduler;
                FiberAllocator   allocator;
                char             allocatorStorage[4096] = {};
                FiberWorker      workers[2];
                static FiberTask tasks[4];
                static char      stackMemory[4][64 * 1024] = {};
                FiberStack       stacks[4]                 = {
                    FiberStack({stackMemory[0], sizeof(stackMemory[0])}),
                    FiberStack({stackMemory[1], sizeof(stackMemory[1])}),
                    FiberStack({stackMemory[2], sizeof(stackMemory[2])}),
                    FiberStack({stackMemory[3], sizeof(stackMemory[3])}),
                };
                WaitContext  contexts[3];
                FiberCounter counter;
                State        state;

                SC_TEST_EXPECT(allocator.createFixed(allocatorStorage));
                SC_TEST_EXPECT(scheduler.createWorkerDeques(allocator, {workers, 2}, 4));
                SC_TEST_EXPECT(spawnWaiters(scheduler, counter, state, {tasks, 3}, {stacks, 3}, {contexts, 3}));
                SC_TEST_EXPECT(scheduler.spawn(
                    tasks[3], stacks[3],
                    FiberTask::Procedure([&counter](FiberScheduler& scheduler) { return scheduler.done(counter); })));
                for (size_t idx = 0; idx < 3; ++idx)
                {
                    SC_TEST_EXPECT(scheduler.runNoWait(workers[0], {workers, 2}));
                }
                SC_TEST_EXPECT(scheduler.runNoWait(workers[0], {workers, 2}));
                SC_TEST_EXPECT(scheduler.readyFiberCount(workers[0]) == 3);
                SC_TEST_EXPECT(scheduler.runNoWait(workers[1], {workers, 2}));
                SC_TEST_EXPECT(scheduler.runNoWait(workers[1], {workers, 2}));
                SC_TEST_EXPECT(scheduler.runNoWait(workers[1], {workers, 2}));
                SC_TEST_EXPECT(state.numResumed == 3);
                SC_TEST_EXPECT(state.resumeOrder[0] == 0);
                SC_TEST_EXPECT(state.resumeOrder[1] == 1);
                SC_TEST_EXPECT(state.resumeOrder[2] == 2);
                SC_TEST_EXPECT(scheduler.stolenFiberCount(workers[1]) == 3);
                FiberWorkerDiagnostics thiefDiagnostics;
                scheduler.workerDiagnostics(workers[1], thiefDiagnostics);
                SC_TEST_EXPECT(thiefDiagnostics.stealAttempts == 1);
                SC_TEST_EXPECT(thiefDiagnostics.stealVictimProbes == 1);
                SC_TEST_EXPECT(thiefDiagnostics.stolenFibers == 3);
                SC_TEST_EXPECT(thiefDiagnostics.stolenBatches == 1);
                SC_TEST_EXPECT(thiefDiagnostics.stolenBatchPeak == 3);
                SC_TEST_EXPECT(thiefDiagnostics.failedSteals == 0);
                SC_TEST_EXPECT(not scheduler.hasActiveFibers());
                scheduler.releaseWorkerDeques({workers, 2});
                SC_TEST_EXPECT(allocator.close());
            });

        runIndependentScenario(
            [&]
            {
                FiberScheduler   scheduler;
                FiberAllocator   allocator;
                char             allocatorStorage[4096] = {};
                FiberWorker      workers[2];
                static FiberTask tasks[4];
                static char      stackMemory[4][64 * 1024] = {};
                FiberStack       stacks[4]                 = {
                    FiberStack({stackMemory[0], sizeof(stackMemory[0])}),
                    FiberStack({stackMemory[1], sizeof(stackMemory[1])}),
                    FiberStack({stackMemory[2], sizeof(stackMemory[2])}),
                    FiberStack({stackMemory[3], sizeof(stackMemory[3])}),
                };
                WaitContext  contexts[3];
                FiberCounter counter;
                State        state;

                SC_TEST_EXPECT(allocator.createFixed(allocatorStorage));
                SC_TEST_EXPECT(scheduler.createWorkerDeques(allocator, {workers, 2}, 2));
                SC_TEST_EXPECT(spawnWaiters(scheduler, counter, state, {tasks, 3}, {stacks, 3}, {contexts, 3}));
                SC_TEST_EXPECT(scheduler.spawn(
                    tasks[3], stacks[3],
                    FiberTask::Procedure([&counter](FiberScheduler& scheduler) { return scheduler.done(counter); })));
                for (size_t idx = 0; idx < 3; ++idx)
                {
                    SC_TEST_EXPECT(scheduler.runNoWait(workers[0], {workers, 2}));
                }
                SC_TEST_EXPECT(scheduler.runNoWait(workers[0], {workers, 2}));
                SC_TEST_EXPECT(scheduler.readyFiberCount() == 3);
                SC_TEST_EXPECT(scheduler.readyFiberCount(workers[0]) == 2);
                FiberWorkerDiagnostics spillDiagnostics;
                scheduler.workerDiagnostics(workers[0], spillDiagnostics);
                SC_TEST_EXPECT(spillDiagnostics.readyFibers == 2);
                SC_TEST_EXPECT(spillDiagnostics.readyPeakFibers == 2);
                SC_TEST_EXPECT(spillDiagnostics.dequeCapacity == 2);
                SC_TEST_EXPECT(spillDiagnostics.spilledFibers == 1);
                SC_TEST_EXPECT(scheduler.runNoWait(workers[0], {workers, 2}));
                SC_TEST_EXPECT(scheduler.runNoWait(workers[0], {workers, 2}));
                SC_TEST_EXPECT(scheduler.runNoWait(workers[0], {workers, 2}));
                SC_TEST_EXPECT(state.numResumed == 3);
                SC_TEST_EXPECT(state.resumeOrder[0] == 1);
                SC_TEST_EXPECT(state.resumeOrder[1] == 0);
                SC_TEST_EXPECT(state.resumeOrder[2] == 2);
                scheduler.workerDiagnostics(workers[0], spillDiagnostics);
                SC_TEST_EXPECT(spillDiagnostics.readyFibers == 0);
                SC_TEST_EXPECT(spillDiagnostics.readyPeakFibers == 2);
                SC_TEST_EXPECT(spillDiagnostics.spilledFibers == 1);
                SC_TEST_EXPECT(not scheduler.hasActiveFibers());
                scheduler.releaseWorkerDeques({workers, 2});
                SC_TEST_EXPECT(allocator.close());
            });

        runIndependentScenario(
            [&]
            {
                FiberScheduler scheduler;
                FiberAllocator allocator;
                char           allocatorStorage[4096] = {};
                FiberWorker    workers[2];

                SC_TEST_EXPECT(allocator.createFixed(allocatorStorage));
                SC_TEST_EXPECT(scheduler.createWorkerDeques(allocator, {workers, 2}, 1));
                SC_TEST_EXPECT(scheduler.runNoWait(workers[0], {workers, 2}));

                FiberWorkerDiagnostics diagnostics;
                scheduler.workerDiagnostics(workers[0], diagnostics);
                SC_TEST_EXPECT(diagnostics.stealAttempts == 0);
                SC_TEST_EXPECT(diagnostics.stealVictimProbes == 0);
                SC_TEST_EXPECT(diagnostics.stolenFibers == 0);
                SC_TEST_EXPECT(diagnostics.failedSteals == 0);

                scheduler.resetWorkerDiagnostics(workers[0]);
                scheduler.workerDiagnostics(workers[0], diagnostics);
                SC_TEST_EXPECT(diagnostics.readyPeakFibers == 0);
                SC_TEST_EXPECT(diagnostics.spilledFibers == 0);
                SC_TEST_EXPECT(diagnostics.stealAttempts == 0);
                SC_TEST_EXPECT(diagnostics.stealVictimProbes == 0);
                SC_TEST_EXPECT(diagnostics.stolenFibers == 0);
                SC_TEST_EXPECT(diagnostics.stolenBatches == 0);
                SC_TEST_EXPECT(diagnostics.stolenBatchPeak == 0);
                SC_TEST_EXPECT(diagnostics.failedSteals == 0);
                SC_TEST_EXPECT(diagnostics.runAttempts == 0);
                SC_TEST_EXPECT(diagnostics.idlePolls == 0);
                SC_TEST_EXPECT(diagnostics.executedFibers == 0);
                SC_TEST_EXPECT(diagnostics.completedFibers == 0);
                SC_TEST_EXPECT(diagnostics.yieldedFibers == 0);
                SC_TEST_EXPECT(diagnostics.waitingFibers == 0);
                scheduler.releaseWorkerDeques({workers, 2});
                SC_TEST_EXPECT(allocator.close());
            });

        runIndependentScenario(
            [&]
            {
                struct CancelState
                {
                    int cancelled[2] = {};
                };

                struct CancelContext
                {
                    FiberEvent*  event = nullptr;
                    CancelState* state = nullptr;
                    int          id    = 0;
                };

                FiberScheduler   scheduler;
                FiberAllocator   allocator;
                char             allocatorStorage[4096] = {};
                FiberWorker      workers[2];
                FiberEvent       event;
                static FiberTask tasks[2];
                static char      stackMemory[2][64 * 1024] = {};
                FiberStack       stacks[2]                 = {
                    FiberStack({stackMemory[0], sizeof(stackMemory[0])}),
                    FiberStack({stackMemory[1], sizeof(stackMemory[1])}),
                };
                CancelContext contexts[2];
                CancelState   state;

                SC_TEST_EXPECT(allocator.createFixed(allocatorStorage));
                SC_TEST_EXPECT(scheduler.createWorkerDeques(allocator, {workers, 2}, 4));
                for (size_t idx = 0; idx < 2; ++idx)
                {
                    contexts[idx].event    = &event;
                    contexts[idx].state    = &state;
                    contexts[idx].id       = static_cast<int>(idx);
                    CancelContext* context = &contexts[idx];
                    SC_TEST_EXPECT(scheduler.spawn(tasks[idx], stacks[idx],
                                                   FiberTask::Procedure(
                                                       [context](FiberScheduler& scheduler)
                                                       {
                                                           Result result = context->event->wait(scheduler);
                                                           if (not result)
                                                           {
                                                               context->state->cancelled[context->id]++;
                                                           }
                                                           return result;
                                                       })));
                    SC_TEST_EXPECT(scheduler.runNoWait(workers[0], {workers, 2}));
                    SC_TEST_EXPECT(tasks[idx].status() == FiberTaskStatus::Waiting);
                }

                SC_TEST_EXPECT(scheduler.requestCancel(tasks[0]));
                SC_TEST_EXPECT(scheduler.requestCancel(tasks[1]));
                SC_TEST_EXPECT(scheduler.readyFiberCount() == 2);
                SC_TEST_EXPECT(scheduler.readyFiberCount(workers[0]) == 0);
                SC_TEST_EXPECT(scheduler.runNoWait(workers[1], {workers, 2}));
                SC_TEST_EXPECT(scheduler.runNoWait(workers[1], {workers, 2}));
                SC_TEST_EXPECT(state.cancelled[0] == 1);
                SC_TEST_EXPECT(state.cancelled[1] == 1);
                SC_TEST_EXPECT(scheduler.stolenFiberCount(workers[1]) == 0);
                SC_TEST_EXPECT(not tasks[0].result());
                SC_TEST_EXPECT(not tasks[1].result());
                SC_TEST_EXPECT(not scheduler.hasActiveFibers());
                scheduler.releaseWorkerDeques({workers, 2});
                SC_TEST_EXPECT(allocator.close());
            });

        runIndependentScenario(
            [&]
            {
                FiberScheduler   scheduler;
                FiberAllocator   allocator;
                char             allocatorStorage[4096] = {};
                FiberWorker      workers[2];
                static FiberTask tasks[3];
                static char      stackMemory[3][64 * 1024] = {};
                FiberStack       stacks[3]                 = {
                    FiberStack({stackMemory[0], sizeof(stackMemory[0])}),
                    FiberStack({stackMemory[1], sizeof(stackMemory[1])}),
                    FiberStack({stackMemory[2], sizeof(stackMemory[2])}),
                };
                WaitContext  contexts[3];
                FiberCounter counter;
                State        state;

                SC_TEST_EXPECT(allocator.createFixed(allocatorStorage));
                SC_TEST_EXPECT(scheduler.createWorkerDeques(allocator, {workers, 2}, 1));
                SC_TEST_EXPECT(spawnWaiters(scheduler, counter, state, {tasks, 3}, {stacks, 3}, {contexts, 3}));
                for (size_t idx = 0; idx < 3; ++idx)
                {
                    SC_TEST_EXPECT(scheduler.runNoWait(workers[0], {workers, 2}));
                }
                SC_TEST_EXPECT(scheduler.done(counter));
                SC_TEST_EXPECT(scheduler.readyFiberCount() == 3);
                SC_TEST_EXPECT(scheduler.readyFiberCount(workers[0]) == 0);
                SC_TEST_EXPECT(scheduler.shutdown(workers[1], {workers, 2}));
                SC_TEST_EXPECT(not tasks[0].result());
                SC_TEST_EXPECT(not tasks[1].result());
                SC_TEST_EXPECT(not tasks[2].result());
                SC_TEST_EXPECT(not scheduler.hasActiveFibers());
                scheduler.releaseWorkerDeques({workers, 2});
                SC_TEST_EXPECT(allocator.close());
            });

        runIndependentScenario(
            [&]
            {
                struct RaceContext
                {
                    FiberCounter* counter = nullptr;
                    int*          runs    = nullptr;
                };

                FiberScheduler   scheduler;
                FiberAllocator   allocator;
                char             allocatorStorage[4096] = {};
                FiberWorker      workers[2];
                static FiberTask tasks[3];
                static char      stackMemory[3][64 * 1024] = {};
                FiberStack       stacks[3]                 = {
                    FiberStack({stackMemory[0], sizeof(stackMemory[0])}),
                    FiberStack({stackMemory[1], sizeof(stackMemory[1])}),
                    FiberStack({stackMemory[2], sizeof(stackMemory[2])}),
                };
                FiberCounter counters[2];
                RaceContext  contexts[2];
                int          waitRuns[2] = {};
                int          yieldRuns   = 0;

                SC_TEST_EXPECT(allocator.createFixed(allocatorStorage));
                SC_TEST_EXPECT(scheduler.createWorkerDeques(allocator, {workers, 2}, 4));

                for (size_t idx = 0; idx < 2; ++idx)
                {
                    scheduler.add(counters[idx]);
                    contexts[idx].counter = &counters[idx];
                    contexts[idx].runs    = &waitRuns[idx];
                    RaceContext* context  = &contexts[idx];
                    SC_TEST_EXPECT(scheduler.spawn(tasks[idx], stacks[idx],
                                                   FiberTask::Procedure(
                                                       [context](FiberScheduler& scheduler)
                                                       {
                                                           SC_TRY(scheduler.wait(*context->counter));
                                                           *context->runs += 1;
                                                           return Result(true);
                                                       })));
                    SC_TEST_EXPECT(scheduler.runNoWait(workers[0], {workers, 2}));
                    SC_TEST_EXPECT(tasks[idx].status() == FiberTaskStatus::Waiting);
                }

                SC_TEST_EXPECT(scheduler.spawn(tasks[2], stacks[2],
                                               FiberTask::Procedure(
                                                   [&yieldRuns](FiberScheduler& scheduler)
                                                   {
                                                       SC_TRY(scheduler.yield());
                                                       yieldRuns += 1;
                                                       return Result(true);
                                                   })));
                SC_TEST_EXPECT(scheduler.runNoWait(workers[0], {workers, 2}));
                SC_TEST_EXPECT(tasks[2].status() == FiberTaskStatus::Ready);

                SC_TEST_EXPECT(scheduler.done(counters[0]));
                SC_TEST_EXPECT(scheduler.requestCancel(tasks[0]));
                SC_TEST_EXPECT(scheduler.readyFiberCount() == 2);
                SC_TEST_EXPECT(scheduler.readyFiberCount(workers[0]) == 1);

                SC_TEST_EXPECT(scheduler.requestCancel(tasks[1]));
                SC_TEST_EXPECT(scheduler.done(counters[1]));
                SC_TEST_EXPECT(scheduler.readyFiberCount() == 3);
                SC_TEST_EXPECT(scheduler.readyFiberCount(workers[0]) == 1);

                SC_TEST_EXPECT(scheduler.requestCancel(tasks[2]));
                SC_TEST_EXPECT(scheduler.readyFiberCount() == 3);
                SC_TEST_EXPECT(scheduler.readyFiberCount(workers[0]) == 1);

                SC_TEST_EXPECT(scheduler.runNoWait(workers[1], {workers, 2}));
                SC_TEST_EXPECT(scheduler.runNoWait(workers[1], {workers, 2}));
                SC_TEST_EXPECT(scheduler.runNoWait(workers[1], {workers, 2}));
                SC_TEST_EXPECT(waitRuns[0] == 0);
                SC_TEST_EXPECT(waitRuns[1] == 0);
                SC_TEST_EXPECT(yieldRuns == 0);
                SC_TEST_EXPECT(not tasks[0].result());
                SC_TEST_EXPECT(not tasks[1].result());
                SC_TEST_EXPECT(not tasks[2].result());
                SC_TEST_EXPECT(scheduler.stolenFiberCount(workers[1]) == 1);
                SC_TEST_EXPECT(not scheduler.hasActiveFibers());
                scheduler.releaseWorkerDeques({workers, 2});
                SC_TEST_EXPECT(allocator.close());
            });
    }

    void workerDequeExternalWakeRouting()
    {
        static constexpr size_t NumTasks   = 3;
        static constexpr size_t NumWorkers = 2;

        struct State
        {
            int completed = 0;
        };

        FiberScheduler   scheduler;
        FiberAllocator   allocator;
        char             allocatorStorage[4096] = {};
        FiberWorker      workers[NumWorkers];
        FiberCounter     gate;
        static FiberTask tasks[NumTasks];
        static char      stackMemory[NumTasks][64 * 1024] = {};
        FiberStack       stacks[NumTasks]                 = {
            FiberStack({stackMemory[0], sizeof(stackMemory[0])}),
            FiberStack({stackMemory[1], sizeof(stackMemory[1])}),
            FiberStack({stackMemory[2], sizeof(stackMemory[2])}),
        };
        State state;

        SC_TEST_EXPECT(allocator.createFixed(allocatorStorage));
        SC_TEST_EXPECT(scheduler.createWorkerDeques(allocator, {workers, NumWorkers}, 1));
        scheduler.add(gate);
        for (size_t idx = 0; idx < NumTasks; ++idx)
        {
            SC_TEST_EXPECT(scheduler.spawn(tasks[idx], stacks[idx],
                                           FiberTask::Procedure(
                                               [&state, &gate](FiberScheduler& scheduler)
                                               {
                                                   SC_TRY(scheduler.wait(gate));
                                                   state.completed += 1;
                                                   return Result(true);
                                               })));
        }

        for (size_t idx = 0; idx < NumTasks; ++idx)
        {
            SC_TEST_EXPECT(scheduler.runNoWait(workers[0], {workers, NumWorkers}));
            SC_TEST_EXPECT(tasks[idx].status() == FiberTaskStatus::Waiting);
        }
        SC_TEST_EXPECT(scheduler.done(gate));
        SC_TEST_EXPECT(scheduler.readyFiberCount() == NumTasks);
        SC_TEST_EXPECT(scheduler.readyFiberCount(workers[0]) == 0);

        FiberWorkerDiagnostics diagnostics;
        scheduler.workerDiagnostics(workers[0], diagnostics);
        SC_TEST_EXPECT(diagnostics.spilledFibers == 0);

        SC_TEST_EXPECT(scheduler.runReadyFibers(workers[0], {workers, NumWorkers}));
        SC_TEST_EXPECT(state.completed == static_cast<int>(NumTasks));
        SC_TEST_EXPECT(not scheduler.hasActiveFibers());
        scheduler.releaseWorkerDeques({workers, NumWorkers});
        SC_TEST_EXPECT(allocator.close());
    }

    void workerPoolDeque()
    {
        static constexpr size_t NumWorkers = 4;
        static constexpr size_t NumTasks   = 16;
        static constexpr int    NumYields  = 8;

        struct State
        {
            Atomic<int32_t> completed;
            Atomic<int32_t> resumes[NumTasks];
        };
        struct TaskContext
        {
            State* state = nullptr;
            size_t index = 0;
        };

        FiberScheduler    scheduler;
        FiberAllocator    allocator;
        char              allocatorStorage[8192] = {};
        FiberTask         tasks[NumTasks];
        static char       stackMemory[NumTasks * 64 * 1024] = {};
        FiberTaskPool     taskPool({tasks, NumTasks}, {stackMemory, sizeof(stackMemory)}, 64 * 1024);
        FiberWorker       workers[NumWorkers];
        FiberWorkerThread threads[NumWorkers];
        FiberWorkerPool   workerPool;
        State             state;
        TaskContext       contexts[NumTasks];

        FiberWorkerPoolOptions badOptions;
        badOptions.dequeCapacityPerWorker = 4;
        Result badStart = workerPool.start(scheduler, {workers, NumWorkers}, {threads, NumWorkers}, badOptions);
        SC_TEST_EXPECT(not badStart);
        SC_TEST_EXPECT(not workerPool.isRunning());

        SC_TEST_EXPECT(allocator.createFixed(allocatorStorage));
        FiberWorkerPoolOptions options;
        options.dequeAllocator         = &allocator;
        options.dequeCapacityPerWorker = 4;

        for (size_t idx = 0; idx < NumTasks; ++idx)
        {
            contexts[idx].state  = &state;
            contexts[idx].index  = idx;
            TaskContext* context = &contexts[idx];
            SC_TEST_EXPECT(taskPool.spawn(scheduler, FiberTask::Procedure(
                                                         [context](FiberScheduler& scheduler)
                                                         {
                                                             for (int loop = 0; loop < NumYields; ++loop)
                                                             {
                                                                 context->state->resumes[context->index].fetch_add(1);
                                                                 SC_TRY(scheduler.yield());
                                                             }
                                                             context->state->completed.fetch_add(1);
                                                             return Result(true);
                                                         })));
        }

        SC_TEST_EXPECT(workerPool.start(scheduler, {workers, NumWorkers}, {threads, NumWorkers}, options));
        SC_TEST_EXPECT(allocator.used() > 0);
        SC_TEST_EXPECT(workerPool.join());
        const FiberAllocatorStatistics allocatorStatistics = allocator.statistics();
        FiberWorkerDiagnostics         workerDiagnostics;
        scheduler.workerDiagnostics({workers, NumWorkers}, workerDiagnostics);
        SC_TEST_EXPECT(allocator.used() == 0);
        SC_TEST_EXPECT(allocator.close());
        SC_TEST_EXPECT(allocatorStatistics.peakBytesInUse > 0);
        SC_TEST_EXPECT(allocatorStatistics.numAllocationFailures == 0);
        SC_TEST_EXPECT(workerDiagnostics.executedFibers >= NumTasks);
        SC_TEST_EXPECT(workerDiagnostics.completedFibers == NumTasks);
        SC_TEST_EXPECT(workerDiagnostics.yieldedFibers > 0);
        SC_TEST_EXPECT(state.completed.load() == static_cast<int32_t>(NumTasks));
        SC_TEST_EXPECT(not scheduler.hasActiveFibers());
        for (FiberTask& task : tasks)
        {
            SC_TEST_EXPECT(task.result());
        }
        for (const Atomic<int32_t>& resumes : state.resumes)
        {
            SC_TEST_EXPECT(resumes.load() == NumYields);
        }
    }

    void workerOwnerYieldFastPath()
    {
        static constexpr size_t NumYields = 128;

        FiberScheduler    scheduler;
        FiberAllocator    allocator;
        char              allocatorStorage[4096] = {};
        FiberTask         task;
        static char       stackMemory[64 * 1024] = {};
        FiberStack        stack({stackMemory, sizeof(stackMemory)});
        FiberWorker       worker;
        FiberWorkerThread thread;
        FiberWorkerPool   workerPool;
        Atomic<int32_t>   completedYields;

        SC_TEST_EXPECT(allocator.createFixed(allocatorStorage));
        FiberWorkerPoolOptions options;
        options.dequeAllocator         = &allocator;
        options.dequeCapacityPerWorker = 2;

        SC_TEST_EXPECT(scheduler.spawn(task, stack,
                                       FiberTask::Procedure(
                                           [&completedYields](FiberScheduler& scheduler)
                                           {
                                               for (size_t yieldIndex = 0; yieldIndex < NumYields; ++yieldIndex)
                                               {
                                                   SC_TRY(scheduler.yield());
                                                   completedYields.fetch_add(1, memory_order_relaxed);
                                               }
                                               return Result(true);
                                           })));
        scheduler.resetSchedulerDiagnostics();
        SC_TEST_EXPECT(workerPool.start(scheduler, {&worker, 1}, {&thread, 1}, options));
        SC_TEST_EXPECT(workerPool.join());

        FiberSchedulerDiagnostics diagnostics;
        scheduler.schedulerDiagnostics(diagnostics);
        SC_TEST_EXPECT(completedYields.load(memory_order_relaxed) == static_cast<int32_t>(NumYields));
        SC_TEST_EXPECT(task.result());
        SC_TEST_EXPECT(not scheduler.hasActiveFibers());
        SC_TEST_EXPECT(diagnostics.lockAcquisitions < NumYields / 2);
        SC_TEST_EXPECT(allocator.used() == 0);
        SC_TEST_EXPECT(allocator.close());
    }

    void workerCompletionFastPath()
    {
        static constexpr size_t NumTasks = 32;

        FiberScheduler    scheduler;
        FiberAllocator    allocator;
        char              allocatorStorage[4096] = {};
        static FiberTask  tasks[NumTasks];
        static char       stackMemory[NumTasks * 32 * 1024] = {};
        FiberWorker       worker;
        FiberWorkerThread thread;
        FiberWorkerPool   workerPool;
        Atomic<int32_t>   completed;

        SC_TEST_EXPECT(allocator.createFixed(allocatorStorage));
        FiberWorkerPoolOptions options;
        options.dequeAllocator         = &allocator;
        options.dequeCapacityPerWorker = 4;

        for (size_t taskIndex = 0; taskIndex < NumTasks; ++taskIndex)
        {
            FiberStack stack({stackMemory + taskIndex * 32 * 1024, 32 * 1024});
            SC_TEST_EXPECT(scheduler.spawn(tasks[taskIndex], stack,
                                           FiberTask::Procedure(
                                               [&completed](FiberScheduler&)
                                               {
                                                   completed.fetch_add(1, memory_order_relaxed);
                                                   return Result(true);
                                               })));
        }
        scheduler.resetSchedulerDiagnostics();
        SC_TEST_EXPECT(workerPool.start(scheduler, {&worker, 1}, {&thread, 1}, options));
        SC_TEST_EXPECT(workerPool.join());

        FiberSchedulerDiagnostics diagnostics;
        scheduler.schedulerDiagnostics(diagnostics);
        SC_TEST_EXPECT(completed.load(memory_order_relaxed) == static_cast<int32_t>(NumTasks));
        SC_TEST_EXPECT(not scheduler.hasActiveFibers());
        SC_TEST_EXPECT(diagnostics.lockAcquisitions < NumTasks + 12);
        for (FiberTask& task : tasks)
        {
            SC_TEST_EXPECT(task.result());
        }
        SC_TEST_EXPECT(allocator.used() == 0);
        SC_TEST_EXPECT(allocator.close());
    }

    void counterCompletionFastPath()
    {
        static constexpr size_t NumThreads     = 4;
        static constexpr size_t NumCompletions = 128;

        struct State
        {
            FiberScheduler* scheduler = nullptr;
            FiberCounter*   counter   = nullptr;

            Atomic<int32_t> successfulCompletions;
            Atomic<int32_t> resumed;
            Atomic<bool>    start;
            Atomic<bool>    failed;
        };
        struct ThreadContext
        {
            State*   state = nullptr;
            Barrier* start = nullptr;
        };

        FiberScheduler scheduler;
        FiberCounter   counter;
        FiberTask      waiter;
        char           waiterStackMemory[64 * 1024] = {};
        FiberStack     waiterStack({waiterStackMemory, sizeof(waiterStackMemory)});
        Thread         threads[NumThreads];
        ThreadContext  contexts[NumThreads];
        Barrier        start(NumThreads + 1);
        State          state;

        state.scheduler = &scheduler;
        state.counter   = &counter;
        for (size_t completionIndex = 0; completionIndex < NumCompletions; ++completionIndex)
        {
            scheduler.add(counter);
        }
        SC_TEST_EXPECT(scheduler.spawn(waiter, waiterStack,
                                       FiberTask::Procedure(
                                           [&state](FiberScheduler& scheduler)
                                           {
                                               SC_TRY(scheduler.wait(*state.counter));
                                               state.resumed.fetch_add(1, memory_order_relaxed);
                                               return Result(true);
                                           })));
        SC_TEST_EXPECT(scheduler.runOnce());
        SC_TEST_EXPECT(waiter.status() == FiberTaskStatus::Waiting);

        scheduler.resetSchedulerDiagnostics();
        for (size_t threadIndex = 0; threadIndex < NumThreads; ++threadIndex)
        {
            contexts[threadIndex].state = &state;
            contexts[threadIndex].start = &start;
            ThreadContext* context      = &contexts[threadIndex];
            SC_TEST_EXPECT(threads[threadIndex].start(
                [context](Thread&)
                {
                    context->start->wait();
                    for (size_t completionIndex = 0; completionIndex < NumCompletions / NumThreads; ++completionIndex)
                    {
                        if (context->state->scheduler->done(*context->state->counter))
                        {
                            context->state->successfulCompletions.fetch_add(1, memory_order_relaxed);
                        }
                        else
                        {
                            context->state->failed.store(true, memory_order_relaxed);
                        }
                    }
                }));
        }
        state.start.store(true, memory_order_release);
        start.wait();
        for (Thread& thread : threads)
        {
            SC_TEST_EXPECT(thread.join());
        }

        FiberSchedulerDiagnostics diagnostics;
        scheduler.schedulerDiagnostics(diagnostics);
        SC_TEST_EXPECT(not state.failed.load(memory_order_relaxed));
        SC_TEST_EXPECT(state.successfulCompletions.load(memory_order_relaxed) == static_cast<int32_t>(NumCompletions));
        SC_TEST_EXPECT(counter.value() == 0);
        SC_TEST_EXPECT(waiter.status() == FiberTaskStatus::Ready);
        SC_TEST_EXPECT(diagnostics.readyFibers == 1);
        SC_TEST_EXPECT(diagnostics.lockAcquisitions <= 3);
        SC_TEST_EXPECT(scheduler.done(counter).isError(FibersResultCategory, FibersError::CounterUnderflow));

        SC_TEST_EXPECT(scheduler.run());
        SC_TEST_EXPECT(state.resumed.load(memory_order_relaxed) == 1);
        SC_TEST_EXPECT(waiter.result());
        SC_TEST_EXPECT(not scheduler.hasActiveFibers());
    }

    void workerCounterCompletionFastPath()
    {
        static constexpr size_t NumTasks = 32;

        FiberScheduler    scheduler;
        FiberAllocator    allocator;
        char              allocatorStorage[4096] = {};
        static FiberTask  tasks[NumTasks];
        static char       stackMemory[NumTasks * 32 * 1024] = {};
        FiberCounter      completionCounter;
        FiberWorker       worker;
        FiberWorkerThread thread;
        FiberWorkerPool   workerPool;
        Atomic<int32_t>   completed;

        SC_TEST_EXPECT(allocator.createFixed(allocatorStorage));
        FiberWorkerPoolOptions options;
        options.dequeAllocator         = &allocator;
        options.dequeCapacityPerWorker = 4;

        for (size_t taskIndex = 0; taskIndex < NumTasks; ++taskIndex)
        {
            FiberStack stack({stackMemory + taskIndex * 32 * 1024, 32 * 1024});
            SC_TEST_EXPECT(scheduler.spawn(tasks[taskIndex], stack,
                                           FiberTask::Procedure(
                                               [&completed](FiberScheduler&)
                                               {
                                                   completed.fetch_add(1, memory_order_relaxed);
                                                   return Result(true);
                                               }),
                                           &completionCounter));
        }
        scheduler.resetSchedulerDiagnostics();
        SC_TEST_EXPECT(workerPool.start(scheduler, {&worker, 1}, {&thread, 1}, options));
        SC_TEST_EXPECT(workerPool.join());

        FiberSchedulerDiagnostics diagnostics;
        scheduler.schedulerDiagnostics(diagnostics);
        SC_TEST_EXPECT(completed.load(memory_order_relaxed) == static_cast<int32_t>(NumTasks));
        SC_TEST_EXPECT(completionCounter.value() == 0);
        SC_TEST_EXPECT(not scheduler.hasActiveFibers());
        SC_TEST_EXPECT(diagnostics.lockAcquisitions < NumTasks + 14);
        for (FiberTask& task : tasks)
        {
            SC_TEST_EXPECT(task.result());
        }
        SC_TEST_EXPECT(allocator.used() == 0);
        SC_TEST_EXPECT(allocator.close());
    }

    void workerClaimBatchFastPath()
    {
        static constexpr size_t NumTasks = 32;

        struct State
        {
            size_t          executionOrder[NumTasks] = {};
            Atomic<int32_t> completed;
        };

        FiberScheduler    scheduler;
        FiberAllocator    allocator;
        char              allocatorStorage[4096] = {};
        static FiberTask  tasks[NumTasks];
        static char       stackMemory[NumTasks * 32 * 1024] = {};
        FiberWorker       worker;
        FiberWorkerThread thread;
        FiberWorkerPool   workerPool;
        State             state;

        SC_TEST_EXPECT(allocator.createFixed(allocatorStorage));
        FiberWorkerPoolOptions options;
        options.dequeAllocator         = &allocator;
        options.dequeCapacityPerWorker = 4;

        for (size_t taskIndex = 0; taskIndex < NumTasks; ++taskIndex)
        {
            FiberStack stack({stackMemory + taskIndex * 32 * 1024, 32 * 1024});
            SC_TEST_EXPECT(scheduler.spawn(tasks[taskIndex], stack,
                                           FiberTask::Procedure(
                                               [&state, taskIndex](FiberScheduler&)
                                               {
                                                   const int32_t executionIndex =
                                                       state.completed.fetch_add(1, memory_order_relaxed);
                                                   state.executionOrder[executionIndex] = taskIndex;
                                                   return Result(true);
                                               })));
        }
        scheduler.resetSchedulerDiagnostics();
        SC_TEST_EXPECT(workerPool.start(scheduler, {&worker, 1}, {&thread, 1}, options));
        SC_TEST_EXPECT(workerPool.join());

        FiberSchedulerDiagnostics diagnostics;
        scheduler.schedulerDiagnostics(diagnostics);
        SC_TEST_EXPECT(state.completed.load(memory_order_relaxed) == static_cast<int32_t>(NumTasks));
        SC_TEST_EXPECT(not scheduler.hasActiveFibers());
        SC_TEST_EXPECT(diagnostics.lockAcquisitions < NumTasks / 2 + 12);
        for (size_t taskIndex = 0; taskIndex < NumTasks; ++taskIndex)
        {
            SC_TEST_EXPECT(tasks[taskIndex].result());
            SC_TEST_EXPECT(state.executionOrder[taskIndex] == taskIndex);
        }
        SC_TEST_EXPECT(allocator.used() == 0);
        SC_TEST_EXPECT(allocator.close());
    }

    void workerOwnerSpawnFastPath()
    {
        static constexpr size_t NumChildren = 64;
        static constexpr size_t StackSize   = 32 * 1024;

        {
            struct State
            {
                FiberTask*             children    = nullptr;
                char*                  childStacks = nullptr;
                FiberCounter*          gate        = nullptr;
                FiberCancellationToken cancelledToken;

                Result          spawnResult = Result(true);
                Atomic<int32_t> entered;
                Atomic<int32_t> completed;
                Atomic<int32_t> cancelled;
            };

            FiberScheduler               scheduler;
            FiberAllocator               allocator;
            char                         allocatorStorage[4096] = {};
            static FiberTask             children[NumChildren];
            static char                  childStacks[NumChildren * StackSize] = {};
            FiberTask                    producer;
            char                         producerStackMemory[StackSize] = {};
            FiberStack                   producerStack({producerStackMemory, sizeof(producerStackMemory)});
            FiberCounter                 gate;
            FiberWorker                  worker;
            FiberWorkerThread            thread;
            FiberWorkerPool              workerPool;
            FiberCancellationTokenSource cancelledSource;
            State                        state;

            state.children       = children;
            state.childStacks    = childStacks;
            state.gate           = &gate;
            state.cancelledToken = cancelledSource.token();
            cancelledSource.requestCancel();
            scheduler.add(gate);

            SC_TEST_EXPECT(allocator.createFixed(allocatorStorage));
            FiberWorkerPoolOptions options;
            options.dequeAllocator         = &allocator;
            options.dequeCapacityPerWorker = NumChildren + 1;

            SC_TEST_EXPECT(scheduler.spawn(
                producer, producerStack,
                FiberTask::Procedure(
                    [&state](FiberScheduler& scheduler)
                    {
                        state.entered.store(1, memory_order_release);
                        SC_TRY(scheduler.wait(*state.gate));
                        for (size_t childIndex = 0; childIndex < NumChildren; ++childIndex)
                        {
                            FiberStack childStack({state.childStacks + childIndex * StackSize, StackSize});
                            Result     spawnResult(true);
                            if (childIndex == 0)
                            {
                                FiberTaskSpawnOptions spawnOptions;
                                spawnOptions.cancellationToken = state.cancelledToken;
                                spawnResult                    = scheduler.spawn(
                                    state.children[childIndex], childStack,
                                    FiberTask::Procedure(
                                        [&state](FiberScheduler& scheduler)
                                        {
                                            Result result =
                                                scheduler.isCurrentTaskCancellationRequested()
                                                                       ? fibersTestFailure(FibersTestFailure::ExpectedCancellation)
                                                                       : Result(true);
                                            if (not result)
                                            {
                                                state.cancelled.fetch_add(1, memory_order_relaxed);
                                            }
                                            return result;
                                        }),
                                    spawnOptions);
                            }
                            else
                            {
                                spawnResult =
                                    scheduler.spawn(state.children[childIndex], childStack,
                                                    FiberTask::Procedure(
                                                        [&state](FiberScheduler&)
                                                        {
                                                            state.completed.fetch_add(1, memory_order_relaxed);
                                                            return Result(true);
                                                        }));
                            }
                            if (not spawnResult)
                            {
                                state.spawnResult = spawnResult;
                                return spawnResult;
                            }
                        }
                        return Result(true);
                    })));
            SC_TEST_EXPECT(workerPool.start(scheduler, {&worker, 1}, {&thread, 1}, options));

            bool producerWaiting = false;
            // FiberTask status has no blocking notification; observe suspension before measuring the fast path.
            for (size_t attempt = 0; attempt < 5000; ++attempt)
            {
                producerWaiting =
                    state.entered.load(memory_order_acquire) == 1 and producer.status() == FiberTaskStatus::Waiting;
                if (producerWaiting)
                {
                    break;
                }
                Thread::Sleep(1);
            }
            SC_TEST_EXPECT(producerWaiting);
            scheduler.resetSchedulerDiagnostics();
            SC_TEST_EXPECT(scheduler.done(gate));
            SC_TEST_EXPECT(workerPool.join());

            FiberSchedulerDiagnostics diagnostics;
            scheduler.schedulerDiagnostics(diagnostics);
            SC_TEST_EXPECT(state.spawnResult);
            SC_TEST_EXPECT(state.completed.load(memory_order_relaxed) == static_cast<int32_t>(NumChildren - 1));
            SC_TEST_EXPECT(state.cancelled.load(memory_order_relaxed) == 1);
            SC_TEST_EXPECT(producer.result());
            SC_TEST_EXPECT(not children[0].result());
            for (size_t childIndex = 1; childIndex < NumChildren; ++childIndex)
            {
                SC_TEST_EXPECT(children[childIndex].result());
            }
            SC_TEST_EXPECT(diagnostics.lockAcquisitions < NumChildren / 4);
            SC_TEST_EXPECT(not scheduler.hasActiveFibers());
            SC_TEST_EXPECT(allocator.used() == 0);
            SC_TEST_EXPECT(allocator.close());
        }

        {
            static constexpr size_t NumAttempts = 4;

            struct State
            {
                FiberTask* tasks      = nullptr;
                char*      taskStacks = nullptr;

                Result spawnResults[NumAttempts] = {
                    Result(true),
                    Result(true),
                    Result(true),
                    Result(true),
                };

                Atomic<int32_t> completed;
            };

            FiberScheduler    scheduler;
            FiberAllocator    allocator;
            char              allocatorStorage[4096] = {};
            static FiberTask  tasks[NumAttempts];
            static char       taskStacks[NumAttempts * StackSize] = {};
            FiberTask         producer;
            char              producerStackMemory[StackSize] = {};
            FiberStack        producerStack({producerStackMemory, sizeof(producerStackMemory)});
            FiberWorker       worker;
            FiberWorkerThread thread;
            FiberWorkerPool   workerPool;
            State             state;

            state.tasks      = tasks;
            state.taskStacks = taskStacks;

            SC_TEST_EXPECT(allocator.createFixed(allocatorStorage));
            FiberWorkerPoolOptions options;
            options.dequeAllocator         = &allocator;
            options.dequeCapacityPerWorker = 2;
            options.injectionAllocator     = &allocator;
            options.injectionCapacity      = 1;

            SC_TEST_EXPECT(scheduler.spawn(
                producer, producerStack,
                FiberTask::Procedure(
                    [&state](FiberScheduler& scheduler)
                    {
                        for (size_t taskIndex = 0; taskIndex < NumAttempts; ++taskIndex)
                        {
                            FiberStack taskStack({state.taskStacks + taskIndex * StackSize, StackSize});
                            state.spawnResults[taskIndex] =
                                scheduler.spawn(state.tasks[taskIndex], taskStack,
                                                FiberTask::Procedure(
                                                    [&state](FiberScheduler&)
                                                    {
                                                        state.completed.fetch_add(1, memory_order_relaxed);
                                                        return Result(true);
                                                    }));
                        }
                        return Result(true);
                    })));
            SC_TEST_EXPECT(workerPool.start(scheduler, {&worker, 1}, {&thread, 1}, options));
            SC_TEST_EXPECT(workerPool.join());

            SC_TEST_EXPECT(state.spawnResults[0]);
            SC_TEST_EXPECT(state.spawnResults[1]);
            SC_TEST_EXPECT(state.spawnResults[2]);
            SC_TEST_EXPECT(state.spawnResults[3].isError(FibersResultCategory, FibersError::QueueUnavailable));
            SC_TEST_EXPECT(tasks[3].status() == FiberTaskStatus::Invalid);
            SC_TEST_EXPECT(state.completed.load(memory_order_relaxed) == 3);
            SC_TEST_EXPECT(producer.result());
            for (size_t taskIndex = 0; taskIndex < NumAttempts - 1; ++taskIndex)
            {
                SC_TEST_EXPECT(tasks[taskIndex].result());
            }
            SC_TEST_EXPECT(not scheduler.hasActiveFibers());
            SC_TEST_EXPECT(allocator.used() == 0);
            SC_TEST_EXPECT(allocator.close());
        }
    }

    void workerPoolInjectionQueue()
    {
        static constexpr size_t NumWorkers        = 2;
        static constexpr size_t NumTasks          = 6;
        static constexpr size_t InjectionCapacity = 2;

        struct State
        {
            Atomic<int32_t> blockersEntered;
            Atomic<int32_t> blockersCompleted;
            Atomic<int32_t> completed;
            Semaphore       blockersStarted;
            EventObject     waiterStarted;
            Semaphore       releaseBlockers;
        };

        FiberScheduler    scheduler;
        FiberAllocator    allocator;
        char              allocatorStorage[4096] = {};
        static FiberTask  tasks[NumTasks];
        static char       stackMemory[NumTasks * 64 * 1024] = {};
        FiberWorker       workers[NumWorkers];
        FiberWorkerThread threads[NumWorkers];
        FiberWorkerPool   workerPool;
        FiberCounter      gate;
        State             state;

        FiberWorkerPoolOptions badOptions;
        badOptions.injectionCapacity = InjectionCapacity;
        Result badStart = workerPool.start(scheduler, {workers, NumWorkers}, {threads, NumWorkers}, badOptions);
        SC_TEST_EXPECT(not badStart);
        SC_TEST_EXPECT(not workerPool.isRunning());

        SC_TEST_EXPECT(allocator.createFixed(allocatorStorage));
        scheduler.add(gate);
        FiberStack waiterStack({stackMemory, 64 * 1024});
        SC_TEST_EXPECT(scheduler.spawn(tasks[0], waiterStack,
                                       FiberTask::Procedure(
                                           [&state, &gate](FiberScheduler& scheduler)
                                           {
                                               state.waiterStarted.signal();
                                               SC_TRY(scheduler.wait(gate));
                                               state.completed.fetch_add(1);
                                               return Result(true);
                                           })));
        for (size_t taskIndex = 1; taskIndex <= NumWorkers; ++taskIndex)
        {
            FiberStack stack({stackMemory + taskIndex * 64 * 1024, 64 * 1024});
            SC_TEST_EXPECT(scheduler.spawn(tasks[taskIndex], stack,
                                           FiberTask::Procedure(
                                               [&state](FiberScheduler&)
                                               {
                                                   state.blockersEntered.fetch_add(1, memory_order_release);
                                                   state.blockersStarted.release();
                                                   state.releaseBlockers.acquire();
                                                   state.blockersCompleted.fetch_add(1);
                                                   return Result(true);
                                               })));
        }

        FiberWorkerPoolOptions options;
        options.dequeAllocator         = &allocator;
        options.dequeCapacityPerWorker = InjectionCapacity;
        options.injectionAllocator     = &allocator;
        options.injectionCapacity      = InjectionCapacity;
        options.idleSpinAttempts       = 0;
        SC_TEST_EXPECT(workerPool.start(scheduler, {workers, NumWorkers}, {threads, NumWorkers}, options));

        state.waiterStarted.wait();
        for (size_t workerIndex = 0; workerIndex < NumWorkers; ++workerIndex)
        {
            state.blockersStarted.acquire();
        }
        const bool workersPinned = tasks[0].status() == FiberTaskStatus::Waiting and
                                   state.blockersEntered.load(memory_order_acquire) == static_cast<int32_t>(NumWorkers);
        SC_TEST_EXPECT(workersPinned);
        if (not workersPinned)
        {
            for (size_t workerIndex = 0; workerIndex < NumWorkers; ++workerIndex)
            {
                state.releaseBlockers.release();
            }
            SC_TEST_EXPECT(scheduler.requestCancelAll());
            SC_TEST_EXPECT(scheduler.done(gate));
            SC_TEST_EXPECT(workerPool.join());
            SC_TEST_EXPECT(allocator.close());
            return;
        }

        scheduler.resetSchedulerDiagnostics();
        FiberStack invalidStack({});
        Result     invalidSpawn =
            scheduler.spawn(tasks[3], invalidStack, FiberTask::Procedure([](FiberScheduler&) { return Result(true); }));
        SC_TEST_EXPECT(not invalidSpawn);
        SC_TEST_EXPECT(tasks[3].status() == FiberTaskStatus::Invalid);
        FiberSchedulerDiagnostics failedInitializationDiagnostics;
        scheduler.schedulerDiagnostics(failedInitializationDiagnostics);
        SC_TEST_EXPECT(failedInitializationDiagnostics.injectionReady == 0);
        SC_TEST_EXPECT(failedInitializationDiagnostics.injectionPublishing == 0);

        for (size_t taskIndex = 3; taskIndex < 5; ++taskIndex)
        {
            FiberStack stack({stackMemory + taskIndex * 64 * 1024, 64 * 1024});
            SC_TEST_EXPECT(scheduler.spawn(tasks[taskIndex], stack,
                                           FiberTask::Procedure(
                                               [&state](FiberScheduler&)
                                               {
                                                   state.completed.fetch_add(1);
                                                   return Result(true);
                                               })));
        }
        FiberStack rejectedStack({stackMemory + 5 * 64 * 1024, 64 * 1024});
        Result     rejectedSpawn = scheduler.spawn(tasks[5], rejectedStack,
                                                   FiberTask::Procedure([](FiberScheduler&) { return Result(true); }));
        SC_TEST_EXPECT(not rejectedSpawn);
        SC_TEST_EXPECT(tasks[5].status() == FiberTaskStatus::Invalid);

        SC_TEST_EXPECT(scheduler.done(gate));
        FiberSchedulerDiagnostics diagnostics;
        scheduler.schedulerDiagnostics(diagnostics);
        SC_TEST_EXPECT(diagnostics.readyFibers == 3);
        SC_TEST_EXPECT(diagnostics.globalReadyFibers == 3);
        SC_TEST_EXPECT(diagnostics.activeFibers == 5);
        SC_TEST_EXPECT(diagnostics.injectionCapacity == InjectionCapacity);
        SC_TEST_EXPECT(diagnostics.injectionReady == InjectionCapacity);
        SC_TEST_EXPECT(diagnostics.injectionPublishing == 0);
        SC_TEST_EXPECT(diagnostics.injectionPeak == InjectionCapacity);
        SC_TEST_EXPECT(diagnostics.injectionSpills == 1);
        SC_TEST_EXPECT(diagnostics.injectionClaimBatchPeak == 0);
        SC_TEST_EXPECT(diagnostics.injectionLockAcquisitions >= 3);
        SC_TEST_EXPECT(diagnostics.lockSpawn == 0);

        for (size_t workerIndex = 0; workerIndex < NumWorkers; ++workerIndex)
        {
            state.releaseBlockers.release();
        }
        SC_TEST_EXPECT(workerPool.join());
        scheduler.schedulerDiagnostics(diagnostics);
        SC_TEST_EXPECT(state.blockersCompleted.load() == static_cast<int32_t>(NumWorkers));
        SC_TEST_EXPECT(state.completed.load() == 3);
        SC_TEST_EXPECT(diagnostics.injectionCapacity == 0);
        SC_TEST_EXPECT(diagnostics.injectionReady == 0);
        SC_TEST_EXPECT(diagnostics.injectionPublishing == 0);
        SC_TEST_EXPECT(diagnostics.globalReadyFibers == 0);
        SC_TEST_EXPECT(diagnostics.injectionPeak == InjectionCapacity);
        SC_TEST_EXPECT(diagnostics.injectionSpills == 1);
        SC_TEST_EXPECT(diagnostics.injectionClaimBatchPeak > 0);
        SC_TEST_EXPECT(diagnostics.injectionClaimBatchPeak <= 2);
        SC_TEST_EXPECT(diagnostics.injectionLockAcquisitions >= 3);
        SC_TEST_EXPECT(diagnostics.lockSpawn == 0);
        SC_TEST_EXPECT(not scheduler.hasActiveFibers());
        SC_TEST_EXPECT(allocator.used() == 0);
        SC_TEST_EXPECT(allocator.close());
        for (size_t taskIndex = 0; taskIndex < 5; ++taskIndex)
        {
            SC_TEST_EXPECT(tasks[taskIndex].result());
        }
    }

    void schedulerDiagnostics()
    {
        FiberScheduler            scheduler;
        FiberSchedulerDiagnostics diagnostics;
        scheduler.schedulerDiagnostics(diagnostics);
        SC_TEST_EXPECT(diagnostics.readyFibers == 0);
        SC_TEST_EXPECT(diagnostics.globalReadyFibers == 0);
        SC_TEST_EXPECT(diagnostics.activeFibers == 0);
        SC_TEST_EXPECT(diagnostics.lockAcquisitions > 0);
        SC_TEST_EXPECT(diagnostics.lockContentions <= diagnostics.lockAcquisitions);
        SC_TEST_EXPECT(diagnostics.lockPeakSpinRetries <= diagnostics.lockSpinRetries);
        SC_TEST_EXPECT(diagnostics.injectionLockContentions <= diagnostics.injectionLockAcquisitions);
        SC_TEST_EXPECT(diagnostics.injectionLockPeakSpinRetries <= diagnostics.injectionLockSpinRetries);
        SC_TEST_EXPECT(diagnostics.lockSpawn + diagnostics.lockReady + diagnostics.lockSynchronization +
                           diagnostics.lockCompletion + diagnostics.lockControl ==
                       diagnostics.lockAcquisitions);

        scheduler.resetSchedulerDiagnostics();
        scheduler.schedulerDiagnostics(diagnostics);
        SC_TEST_EXPECT(diagnostics.lockAcquisitions == 1);
        SC_TEST_EXPECT(diagnostics.lockContentions == 0);
        SC_TEST_EXPECT(diagnostics.lockSpinRetries == 0);
        SC_TEST_EXPECT(diagnostics.lockPeakSpinRetries == 0);
        SC_TEST_EXPECT(diagnostics.lockSpawn == 0);
        SC_TEST_EXPECT(diagnostics.lockReady == 0);
        SC_TEST_EXPECT(diagnostics.lockSynchronization == 0);
        SC_TEST_EXPECT(diagnostics.lockCompletion == 0);
        SC_TEST_EXPECT(diagnostics.lockControl == 1);
        SC_TEST_EXPECT(diagnostics.injectionLockAcquisitions == 1);
        SC_TEST_EXPECT(diagnostics.injectionPublishing == 0);

        FiberTask  task;
        char       stackMemory[64 * 1024] = {};
        FiberStack stack({stackMemory, sizeof(stackMemory)});
        SC_TEST_EXPECT(scheduler.spawn(task, stack,
                                       FiberTask::Procedure(
                                           [](FiberScheduler& scheduler)
                                           {
                                               SC_TRY(scheduler.yield());
                                               return Result(true);
                                           })));

        scheduler.schedulerDiagnostics(diagnostics);
        SC_TEST_EXPECT(diagnostics.readyFibers == 1);
        SC_TEST_EXPECT(diagnostics.globalReadyFibers == 1);
        SC_TEST_EXPECT(diagnostics.activeFibers == 1);
        SC_TEST_EXPECT(diagnostics.lockSpawn == 1);
        SC_TEST_EXPECT(scheduler.run());
        scheduler.schedulerDiagnostics(diagnostics);
        SC_TEST_EXPECT(diagnostics.readyFibers == 0);
        SC_TEST_EXPECT(diagnostics.globalReadyFibers == 0);
        SC_TEST_EXPECT(diagnostics.activeFibers == 0);
        SC_TEST_EXPECT(diagnostics.lockAcquisitions > 1);
        SC_TEST_EXPECT(diagnostics.lockReady > 0);
        SC_TEST_EXPECT(diagnostics.lockCompletion > 0);
        SC_TEST_EXPECT(diagnostics.lockSpawn + diagnostics.lockReady + diagnostics.lockSynchronization +
                           diagnostics.lockCompletion + diagnostics.lockControl ==
                       diagnostics.lockAcquisitions);
        SC_TEST_EXPECT(task.result());
    }

    void traceHooks()
    {
        struct TraceState
        {
            size_t counts[4]              = {};
            size_t schedulerMatches       = 0;
            size_t workerMatches          = 0;
            size_t taskMatches            = 0;
            size_t completionValues       = 0;
            bool   completionWasProtected = false;
            bool   completionWasActive    = false;

            FiberScheduler* expectedScheduler = nullptr;
            FiberTask*      expectedTask      = nullptr;
        };

        FiberScheduler scheduler;
        FiberTask      task;
        char           stackMemory[64 * 1024] = {};
        FiberStack     stack({stackMemory, sizeof(stackMemory)});
        TraceState     state;

        state.expectedScheduler = &scheduler;
        state.expectedTask      = &task;

        FiberTraceHooks hooks;
        hooks.userData = &state;
        hooks.callback = [](void* userData, const FiberTraceEvent& event)
        {
            TraceState& state = *static_cast<TraceState*>(userData);
            state.counts[static_cast<size_t>(event.type)] += 1;
            if (event.scheduler == state.expectedScheduler)
            {
                state.schedulerMatches += 1;
            }
            if (event.worker != nullptr)
            {
                state.workerMatches += 1;
            }
            if (event.task == state.expectedTask)
            {
                state.taskMatches += 1;
            }
            if (event.type == FiberTraceEventType::TaskCompleted)
            {
                state.completionValues += event.value;
                state.completionWasProtected = event.task->status() == FiberTaskStatus::Completing;
                state.completionWasActive    = event.scheduler->hasActiveFibers();
            }
        };
        scheduler.setTraceHooks(hooks);

        SC_TEST_EXPECT(scheduler.spawn(task, stack,
                                       FiberTask::Procedure(
                                           [](FiberScheduler& scheduler)
                                           {
                                               SC_TRY(scheduler.yield());
                                               return Result(true);
                                           })));
        SC_TEST_EXPECT(scheduler.run());
        SC_TEST_EXPECT(task.result());

        SC_TEST_EXPECT(state.counts[static_cast<size_t>(FiberTraceEventType::TaskStarted)] == 2);
        SC_TEST_EXPECT(state.counts[static_cast<size_t>(FiberTraceEventType::TaskYielded)] == 1);
        SC_TEST_EXPECT(state.counts[static_cast<size_t>(FiberTraceEventType::TaskWaiting)] == 0);
        SC_TEST_EXPECT(state.counts[static_cast<size_t>(FiberTraceEventType::TaskCompleted)] == 1);
        SC_TEST_EXPECT(state.schedulerMatches == 4);
        SC_TEST_EXPECT(state.workerMatches == 4);
        SC_TEST_EXPECT(state.taskMatches == 4);
        SC_TEST_EXPECT(state.completionValues == 1);
        SC_TEST_EXPECT(state.completionWasProtected);
        SC_TEST_EXPECT(state.completionWasActive);

        scheduler.clearTraceHooks();
    }

    void stackDiagnostics()
    {
        char       stackMemory[64 * 1024] = {};
        FiberStack stack({stackMemory, sizeof(stackMemory)});
        SC_TEST_EXPECT(stack.sizeInBytes() == sizeof(stackMemory));
        SC_TEST_EXPECT(stack.alignmentWasteInBytes() < static_cast<size_t>(FiberStackAlignment));
        SC_TEST_EXPECT(stack.usableSizeInBytes() >= sizeof(stackMemory) - FiberStackAlignment);
        SC_TEST_EXPECT(stack.isUsable());
        stack.fillHighWaterMark();
        SC_TEST_EXPECT(stack.highWaterUsedBytes() == 0);
        SC_TEST_EXPECT(stack.highWaterUnusedBytes() == stack.usableSizeInBytes());

        char       smallStackMemory[1024] = {};
        FiberStack smallStack({smallStackMemory, sizeof(smallStackMemory)});
        SC_TEST_EXPECT(not smallStack.isUsable());

        FiberScheduler scheduler;
        FiberTask      task;
        SC_TEST_EXPECT(
            scheduler.spawn(task, stack, FiberTask::Procedure([](FiberScheduler&) { return Result(true); })));
        SC_TEST_EXPECT(scheduler.run());
        SC_TEST_EXPECT(task.isCompleted());
        SC_TEST_EXPECT(task.result());
        SC_TEST_EXPECT(stack.highWaterUsedBytes() > 0);
        SC_TEST_EXPECT(stack.highWaterUnusedBytes() < stack.usableSizeInBytes());

        FiberTask     tasks[1];
        char          poolStackMemory[64 * 1024] = {};
        FiberTaskPool pool({tasks, 1}, {poolStackMemory, sizeof(poolStackMemory)}, 64 * 1024);
        size_t        poolStackUsed = 0;
        size_t        poolStackFree = 0;
        pool.fillHighWaterMarks();
        SC_TEST_EXPECT(pool.spawn(scheduler, FiberTask::Procedure([](FiberScheduler&) { return Result(true); })));
        SC_TEST_EXPECT(scheduler.run());
        SC_TEST_EXPECT(pool.stackHighWaterUsedBytes(0, poolStackUsed));
        SC_TEST_EXPECT(pool.stackHighWaterUnusedBytes(0, poolStackFree));
        SC_TEST_EXPECT(poolStackUsed > 0);
        SC_TEST_EXPECT(poolStackFree < pool.stackSizeInBytes());
        SC_TEST_EXPECT(not pool.stackHighWaterUsedBytes(1, poolStackUsed));
    }

    void stackGrowthLifecycle()
    {
        FiberStackGrowthRuntime runtime;
        FiberStackGrowthRuntime competingRuntime;
        FiberStackGrowthThread  growthThread;

        SC_TEST_EXPECT(not runtime.isOpen());
        if (not FiberStackGrowthRuntime::isSupported())
        {
            SC_TEST_EXPECT(runtime.create().isError(FibersResultCategory, FibersError::OperationUnsupported));
            return;
        }
        SC_TEST_EXPECT(runtime.create());
        SC_TEST_EXPECT(runtime.create().isError(FibersResultCategory, FibersError::InvalidState));
        SC_TEST_EXPECT(runtime.isOpen());
        SC_TEST_EXPECT(runtime.registeredThreadCount() == 0);
        SC_TEST_EXPECT(competingRuntime.create().isError(FibersResultCategory, FibersError::InvalidState));

#if SC_PLATFORM_WINDOWS
        SC_TEST_EXPECT(growthThread.create(runtime, {}));
#else
        char signalStack[FiberStackGrowthSignalStackSize] = {};
        char insufficientSignalStack[4096]                = {};
        SC_TEST_EXPECT(growthThread.create(runtime, insufficientSignalStack)
                           .isError(FibersResultCategory, FibersError::StorageTooSmall));
        SC_TEST_EXPECT(growthThread.create(runtime, signalStack));
#endif
        SC_TEST_EXPECT(growthThread.isOpen());
        SC_TEST_EXPECT(runtime.registeredThreadCount() == 1);
        SC_TEST_EXPECT(runtime.close().isError(FibersResultCategory, FibersError::InvalidState));

        Atomic<bool> foreignCloseRejected;
        Thread       foreignThread;
        SC_TEST_EXPECT(foreignThread.start(
            [&growthThread, &foreignCloseRejected](Thread&)
            {
                foreignCloseRejected.store(growthThread.close().isError(FibersResultCategory, FibersError::WrongOwner));
            }));
        SC_TEST_EXPECT(foreignThread.join());
        SC_TEST_EXPECT(foreignCloseRejected.load());
        SC_TEST_EXPECT(growthThread.isOpen());

        SC_TEST_EXPECT(growthThread.close());
        SC_TEST_EXPECT(not growthThread.isOpen());
        SC_TEST_EXPECT(runtime.registeredThreadCount() == 0);
        SC_TEST_EXPECT(runtime.close());
        SC_TEST_EXPECT(not runtime.isOpen());

        SC_TEST_EXPECT(runtime.create());
#if SC_PLATFORM_WINDOWS
        SC_TEST_EXPECT(growthThread.create(runtime, {}));
#else
        SC_TEST_EXPECT(growthThread.create(runtime, signalStack));
#endif
        SC_TEST_EXPECT(growthThread.close());
        SC_TEST_EXPECT(runtime.close());
    }

    static SC_FIBERS_TEST_NO_INLINE void consumeIncrementalStack(size_t depth, size_t& checksum)
    {
        volatile char stackUse[4096];
        for (size_t index = 0; index < sizeof(stackUse); ++index)
        {
            stackUse[index] = static_cast<char>(depth + index);
        }
        checksum += static_cast<unsigned char>(stackUse[depth % sizeof(stackUse)]);
        if (depth > 0)
        {
            consumeIncrementalStack(depth - 1, checksum);
        }
        checksum += static_cast<unsigned char>(stackUse[(depth + 1) % sizeof(stackUse)]);
    }

    void incrementalStackGrowth()
    {
        if (not FiberStackGrowthRuntime::isSupported())
        {
#if SC_COMPILER_MSVC
#pragma warning(push)
#pragma warning(disable : 4996) // getenv
#endif
            const char* required = ::getenv("SC_FIBERS_TEST_REQUIRE_STACK_GROWTH");
#if SC_COMPILER_MSVC
#pragma warning(pop)
#endif
            SC_TEST_EXPECT(required == nullptr or required[0] != '1');
            return;
        }

        FiberStackGrowthRuntime runtime;
        FiberStackGrowthThread  growthThread;
        SC_TEST_EXPECT(runtime.create());

        char            taskMemory[64 * 1024] = {};
        FiberAllocator  allocator;
        FiberTaskClass  taskClass;
        FiberStackClass stackClass;
        FiberTaskPool   pool;
        SC_TEST_EXPECT(allocator.createFixed(taskMemory));
        SC_TEST_EXPECT(taskClass.create(allocator, {1}));

        FiberStackClassOptions stackOptions;
        stackOptions.stackSizeInBytes         = 256 * 1024;
        stackOptions.maxStacks                = 1;
        stackOptions.guardPage                = true;
        stackOptions.commitMode               = FiberStackCommitMode::Incremental;
        stackOptions.initialCommitSizeInBytes = 32 * 1024;
        stackOptions.growthCommitSizeInBytes  = FiberStackSize::FourKiB;
        SC_TEST_EXPECT(stackClass.reserve(stackOptions));
        stackClass.fillHighWaterMarks();
        SC_TEST_EXPECT(pool.create(taskClass, stackClass));

        FiberStackClassDiagnostics before;
        stackClass.diagnostics(before);
        const size_t metadataBytes = before.committedSizeBytes;

        FiberScheduler scheduler;
        {
            bool           unregisteredTaskRan = false;
            FiberTaskGroup unregisteredGroup(scheduler);
            SC_TEST_EXPECT(unregisteredGroup.spawn(pool, FiberTask::Procedure(
                                                             [&unregisteredTaskRan](FiberScheduler&)
                                                             {
                                                                 unregisteredTaskRan = true;
                                                                 return Result(true);
                                                             })));
            Result firstError(true);
            SC_TEST_EXPECT(not unregisteredGroup.waitAll(&firstError));
            SC_TEST_EXPECT(not firstError);
            SC_TEST_EXPECT(not unregisteredTaskRan);
            SC_TEST_EXPECT(unregisteredGroup.countErrors() == 1);
            stackClass.diagnostics(before);
            SC_TEST_EXPECT(before.activeStacks == 0);
            SC_TEST_EXPECT(before.committedSizeBytes == metadataBytes);
            SC_TEST_EXPECT(unregisteredGroup.reset());
            SC_TEST_EXPECT(pool.availableCount() == 1);
        }

#if SC_PLATFORM_WINDOWS
        SC_TEST_EXPECT(growthThread.create(runtime, {}));
#else
        char signalStack[FiberStackGrowthSignalStackSize] = {};
        SC_TEST_EXPECT(growthThread.create(runtime, signalStack));
#endif

        size_t checksum = 0;
        SC_TEST_EXPECT(pool.spawn(scheduler, FiberTask::Procedure(
                                                 [&checksum](FiberScheduler& currentScheduler)
                                                 {
                                                     consumeIncrementalStack(24, checksum);
                                                     SC_TRY(currentScheduler.yield());
                                                     consumeIncrementalStack(4, checksum);
                                                     return Result(true);
                                                 })));
        SC_TEST_EXPECT(scheduler.run());
        SC_TEST_EXPECT(checksum != 0);

        FiberStackClassDiagnostics after;
        stackClass.diagnostics(after);
        SC_TEST_EXPECT(after.activeStacks == 0);
        SC_TEST_EXPECT(after.committedSizeBytes == metadataBytes);
        SC_TEST_EXPECT(after.peakCommittedBytes > metadataBytes + after.initialCommitSizeInBytes);
        const size_t grownBytes = after.peakCommittedBytes - metadataBytes - after.initialCommitSizeInBytes;
        SC_TEST_EXPECT(grownBytes >= 2 * after.growthCommitSizeInBytes);
        SC_TEST_EXPECT(grownBytes % after.growthCommitSizeInBytes == 0);
        SC_TEST_EXPECT(after.peakCommittedBytes <= metadataBytes + after.stackSizeInBytes);
        SC_TEST_EXPECT(after.highWaterUsedBytes > after.initialCommitSizeInBytes);
        SC_TEST_EXPECT(after.highWaterUsedBytes <= after.stackSizeInBytes);
        SC_TEST_EXPECT(pool.availableCount() == 1);
        const size_t peakBeforeMigration = after.peakCommittedBytes;

        char           dequeMemory[4096] = {};
        FiberAllocator dequeAllocator;
        FiberWorker    workers[2];
        SC_TEST_EXPECT(dequeAllocator.createFixed(dequeMemory));
        SC_TEST_EXPECT(scheduler.createWorkerDeques(dequeAllocator, {workers, 2}, 4));

        struct MigrationState
        {
            uint64_t firstThread  = 0;
            uint64_t secondThread = 0;
            size_t   checksum     = 0;
        } migration;
        SC_TEST_EXPECT(pool.spawn(scheduler, FiberTask::Procedure(
                                                 [&migration](FiberScheduler& currentScheduler)
                                                 {
                                                     migration.firstThread = Thread::CurrentThreadID();
                                                     consumeIncrementalStack(8, migration.checksum);
                                                     SC_TRY(currentScheduler.yield());
                                                     migration.secondThread = Thread::CurrentThreadID();
                                                     consumeIncrementalStack(40, migration.checksum);
                                                     return Result(true);
                                                 })));

        Result workerResults[2] = {Result(true), Result(true)};

        static char workerSignalStacks[2][FiberStackGrowthSignalStackSize] = {};

        EventObject peerReady;
        EventObject firstYielded;
        EventObject secondCompleted;
        struct WorkerRunState
        {
            FiberStackGrowthRuntime* runtime    = nullptr;
            FiberScheduler*          scheduler  = nullptr;
            FiberWorker*             workers    = nullptr;
            FiberStackClass*         stackClass = nullptr;

            Result* result         = nullptr;
            char*   signalStack    = nullptr;
            size_t* suspendedBytes = nullptr;

            EventObject* peerReady       = nullptr;
            EventObject* firstYielded    = nullptr;
            EventObject* secondCompleted = nullptr;

            size_t workerIndex = 0;
        } workerStates[2];
        size_t suspendedBytes = 0;
        Thread workerThreads[2];
        for (size_t workerIndex = 0; workerIndex < 2; ++workerIndex)
        {
            WorkerRunState& state = workerStates[workerIndex];
            state.runtime         = &runtime;
            state.scheduler       = &scheduler;
            state.workers         = workers;
            state.stackClass      = &stackClass;
            state.result          = &workerResults[workerIndex];
            state.signalStack     = workerSignalStacks[workerIndex];
            state.suspendedBytes  = &suspendedBytes;
            state.peerReady       = &peerReady;
            state.firstYielded    = &firstYielded;
            state.secondCompleted = &secondCompleted;
            state.workerIndex     = workerIndex;
            Result startResult    = workerThreads[workerIndex].start(
                [state = &state](Thread&)
                {
                    FiberStackGrowthThread workerGrowthThread;
#if SC_PLATFORM_WINDOWS
                    *state->result = workerGrowthThread.create(*state->runtime, {});
#else
                    *state->result = workerGrowthThread.create(*state->runtime,
                                                               {state->signalStack, FiberStackGrowthSignalStackSize});
#endif
                    if (state->workerIndex == 0)
                    {
                        state->peerReady->wait();
                        if (*state->result)
                        {
                            *state->result = state->scheduler->runNoWait(state->workers[0], {state->workers, 2});
                        }
                        if (*state->result)
                        {
                            FiberStackClassDiagnostics suspended;
                            state->stackClass->diagnostics(suspended);
                            *state->suspendedBytes = suspended.committedSizeBytes;
                        }
                        state->firstYielded->signal();
                        state->secondCompleted->wait();
                    }
                    else
                    {
                        state->peerReady->signal();
                        state->firstYielded->wait();
                        if (*state->result)
                        {
                            *state->result = state->scheduler->runNoWait(state->workers[1], {state->workers, 2});
                        }
                        state->secondCompleted->signal();
                    }
                    Result closeResult = workerGrowthThread.close();
                    if (*state->result and not closeResult)
                    {
                        *state->result = closeResult;
                    }
                });
            SC_TEST_EXPECT(startResult);
        }
        for (size_t workerIndex = 0; workerIndex < 2; ++workerIndex)
        {
            SC_TEST_EXPECT(workerThreads[workerIndex].join());
            SC_TEST_EXPECT(workerResults[workerIndex]);
        }
        SC_TEST_EXPECT(migration.firstThread != 0);
        SC_TEST_EXPECT(migration.secondThread != 0);
        SC_TEST_EXPECT(migration.firstThread != migration.secondThread);
        SC_TEST_EXPECT(migration.checksum != 0);
        SC_TEST_EXPECT(suspendedBytes > metadataBytes + after.initialCommitSizeInBytes);
        SC_TEST_EXPECT(not scheduler.hasActiveFibers());
        stackClass.diagnostics(after);
        SC_TEST_EXPECT(after.activeStacks == 0);
        SC_TEST_EXPECT(after.committedSizeBytes == metadataBytes);
        SC_TEST_EXPECT(after.peakCommittedBytes > peakBeforeMigration);
        SC_TEST_EXPECT(after.peakCommittedBytes > suspendedBytes);
        scheduler.releaseWorkerDeques({workers, 2});
        SC_TEST_EXPECT(dequeAllocator.close());

        FiberTask* cancelTask = nullptr;
        SC_TEST_EXPECT(pool.spawn(scheduler,
                                  FiberTask::Procedure(
                                      [](FiberScheduler& currentScheduler)
                                      {
                                          size_t cancellationChecksum = 0;
                                          consumeIncrementalStack(12, cancellationChecksum);
                                          for (;;)
                                          {
                                              SC_TRY(currentScheduler.yield());
                                          }
                                      }),
                                  &cancelTask));
        SC_TEST_EXPECT(scheduler.runOnce());
        SC_TEST_EXPECT(cancelTask != nullptr);
        FiberStackClassDiagnostics beforeCancellation;
        stackClass.diagnostics(beforeCancellation);
        SC_TEST_EXPECT(beforeCancellation.activeStacks == 1);
        SC_TEST_EXPECT(beforeCancellation.committedSizeBytes >
                       metadataBytes + beforeCancellation.initialCommitSizeInBytes);
        SC_TEST_EXPECT(scheduler.requestCancel(*cancelTask));
        SC_TEST_EXPECT(scheduler.run());
        SC_TEST_EXPECT(pool.availableCount() == 1);
        stackClass.diagnostics(after);
        SC_TEST_EXPECT(after.activeStacks == 0);
        SC_TEST_EXPECT(after.committedSizeBytes == metadataBytes);

        bool reusedSlotRan = false;
        SC_TEST_EXPECT(pool.spawn(scheduler, FiberTask::Procedure(
                                                 [&reusedSlotRan](FiberScheduler&)
                                                 {
                                                     reusedSlotRan = true;
                                                     return Result(true);
                                                 })));
        SC_TEST_EXPECT(scheduler.run());
        SC_TEST_EXPECT(reusedSlotRan);
        SC_TEST_EXPECT(pool.availableCount() == 1);

        struct ShutdownState
        {
            Atomic<int32_t> iterations;
            EventObject     started;
            bool            canceled = false;
        } shutdownState;
        SC_TEST_EXPECT(pool.spawn(scheduler, FiberTask::Procedure(
                                                 [&shutdownState](FiberScheduler& currentScheduler)
                                                 {
                                                     size_t shutdownChecksum = 0;
                                                     consumeIncrementalStack(12, shutdownChecksum);
                                                     for (;;)
                                                     {
                                                         Result result = currentScheduler.yield();
                                                         if (shutdownState.iterations.fetch_add(1) == 3)
                                                         {
                                                             shutdownState.started.signal();
                                                         }
                                                         if (not result)
                                                         {
                                                             shutdownState.canceled = true;
                                                             return result;
                                                         }
                                                     }
                                                 })));

        FiberWorker            poolWorkers[2];
        FiberWorkerThread      poolThreads[2];
        FiberWorkerPool        workerPool;
        FiberWorkerPoolOptions workerPoolOptions;
        workerPoolOptions.stackGrowthRuntime = &runtime;
#if !SC_PLATFORM_WINDOWS
        workerPoolOptions.stackGrowthSignalStackStorage = {&workerSignalStacks[0][0], sizeof(workerSignalStacks)};
#endif
        SC_TEST_EXPECT(workerPool.start(scheduler, poolWorkers, poolThreads, workerPoolOptions));
        shutdownState.started.wait();
        SC_TEST_EXPECT(workerPool.shutdown());
        SC_TEST_EXPECT(shutdownState.canceled);
        SC_TEST_EXPECT(runtime.registeredThreadCount() == 1);
        SC_TEST_EXPECT(pool.availableCount() == 1);
        stackClass.diagnostics(after);
        SC_TEST_EXPECT(after.activeStacks == 0);
        SC_TEST_EXPECT(after.committedSizeBytes == metadataBytes);

        SC_TEST_EXPECT(pool.close());
        SC_TEST_EXPECT(taskClass.close());
        stackClass.release();
        SC_TEST_EXPECT(allocator.close());
        SC_TEST_EXPECT(growthThread.close());
        SC_TEST_EXPECT(runtime.close());
    }

#if !SC_PLATFORM_WINDOWS
    static void incrementalStackForeignHandler(int) { _exit(73); }
#endif

    void incrementalStackFaults()
    {
        if (not FiberStackGrowthRuntime::isSupported())
        {
            return;
        }

        const StringSpan sections[] = {
            "incremental stack terminal child",
            "incremental stack foreign child",
            "incremental stack restoration child",
#if !SC_PLATFORM_WINDOWS
            "incremental stack nested child",
#endif
        };
        for (size_t sectionIndex = 0; sectionIndex < sizeof(sections) / sizeof(sections[0]); ++sectionIndex)
        {
            Process    process;
            StringSpan arguments[] = {report.executableFile.view(), "--quiet", "--test", "FibersTest", "--test-section",
                                      sections[sectionIndex]};
            SC_TEST_EXPECT(
                process.launch(arguments, Process::StdOut::Ignore(), Process::StdIn(), Process::StdErr::Ignore()));
            SC_TEST_EXPECT(process.waitForExitSync());
            if (sectionIndex == 0)
            {
#if SC_PLATFORM_WINDOWS
                const int32_t exitStatus = process.getExitStatus();
                SC_TEST_EXPECT(exitStatus == static_cast<int32_t>(0xC00000FDu) or
                               exitStatus == static_cast<int32_t>(0xC0000005u));
#else
                const int32_t exitStatus = process.getExitStatus();
                SC_TEST_EXPECT(exitStatus == SIGSEGV or exitStatus == SIGBUS or exitStatus == 128 + SIGSEGV or
                               exitStatus == 128 + SIGBUS);
#endif
            }
            else if (sectionIndex == 1)
            {
#if SC_PLATFORM_WINDOWS
                SC_TEST_EXPECT(process.getExitStatus() == static_cast<int32_t>(0xC0000005u));
#else
                SC_TEST_EXPECT(process.getExitStatus() == 73);
#endif
            }
            else if (sectionIndex == 2)
            {
                SC_TEST_EXPECT(process.getExitStatus() == 0);
            }
#if !SC_PLATFORM_WINDOWS
            else
            {
                SC_TEST_EXPECT(process.getExitStatus() == 73);
            }
#endif
        }
    }

    void incrementalStackTerminalChild()
    {
        if (not FiberStackGrowthRuntime::isSupported())
        {
            return;
        }

        FiberStackGrowthRuntime runtime;
        FiberStackGrowthThread  growthThread;
        SC_TEST_EXPECT(runtime.create());
#if SC_PLATFORM_WINDOWS
        SC_TEST_EXPECT(growthThread.create(runtime, {}));
#else
        char signalStack[FiberStackGrowthSignalStackSize] = {};
        SC_TEST_EXPECT(growthThread.create(runtime, signalStack));
#endif

        char            taskMemory[64 * 1024] = {};
        FiberAllocator  allocator;
        FiberTaskClass  taskClass;
        FiberStackClass stackClass;
        FiberTaskPool   pool;
        SC_TEST_EXPECT(allocator.createFixed(taskMemory));
        SC_TEST_EXPECT(taskClass.create(allocator, {1}));

        FiberStackClassOptions stackOptions;
        stackOptions.stackSizeInBytes         = 64 * 1024;
        stackOptions.maxStacks                = 1;
        stackOptions.guardPage                = true;
        stackOptions.commitMode               = FiberStackCommitMode::Incremental;
        stackOptions.initialCommitSizeInBytes = 32 * 1024;
        stackOptions.growthCommitSizeInBytes  = FiberStackSize::FourKiB;
        SC_TEST_EXPECT(stackClass.reserve(stackOptions));
        SC_TEST_EXPECT(pool.create(taskClass, stackClass));

        FiberScheduler scheduler;
        size_t         checksum = 0;
        SC_TEST_EXPECT(pool.spawn(scheduler, FiberTask::Procedure(
                                                 [&checksum](FiberScheduler&)
                                                 {
                                                     consumeIncrementalStack(96, checksum);
                                                     return Result(true);
                                                 })));
        SC_TEST_EXPECT(not scheduler.run());
    }

    void incrementalStackForeignChild()
    {
        if (not FiberStackGrowthRuntime::isSupported())
        {
            return;
        }

#if !SC_PLATFORM_WINDOWS
        struct sigaction action = {};
        action.sa_handler       = incrementalStackForeignHandler;
        sigemptyset(&action.sa_mask);
        SC_TEST_EXPECT(sigaction(SIGSEGV, &action, nullptr) == 0);
        SC_TEST_EXPECT(sigaction(SIGBUS, &action, nullptr) == 0);
#endif

        FiberStackGrowthRuntime runtime;
        FiberStackGrowthThread  growthThread;
        SC_TEST_EXPECT(runtime.create());
#if SC_PLATFORM_WINDOWS
        SC_TEST_EXPECT(growthThread.create(runtime, {}));
#else
        char signalStack[FiberStackGrowthSignalStackSize] = {};
        SC_TEST_EXPECT(growthThread.create(runtime, signalStack));
#endif
        *reinterpret_cast<volatile int*>(static_cast<size_t>(1)) = 1;
    }

    void incrementalStackRestorationChild()
    {
        if (not FiberStackGrowthRuntime::isSupported())
        {
            return;
        }

#if SC_PLATFORM_WINDOWS
        FiberStackGrowthRuntime runtime;
        SC_TEST_EXPECT(runtime.create());
        SC_TEST_EXPECT(runtime.close());
#else
        struct sigaction previousSegmentation = {};
        struct sigaction previousBus          = {};
        struct sigaction action               = {};
        action.sa_handler                     = incrementalStackForeignHandler;
        sigemptyset(&action.sa_mask);
        SC_TEST_EXPECT(sigaction(SIGSEGV, &action, &previousSegmentation) == 0);
        SC_TEST_EXPECT(sigaction(SIGBUS, &action, &previousBus) == 0);

        FiberStackGrowthRuntime runtime;
        SC_TEST_EXPECT(runtime.create());
        SC_TEST_EXPECT(runtime.close());

        struct sigaction restoredSegmentation = {};
        struct sigaction restoredBus          = {};
        SC_TEST_EXPECT(sigaction(SIGSEGV, nullptr, &restoredSegmentation) == 0);
        SC_TEST_EXPECT(sigaction(SIGBUS, nullptr, &restoredBus) == 0);
        SC_TEST_EXPECT(restoredSegmentation.sa_handler == incrementalStackForeignHandler);
        SC_TEST_EXPECT(restoredBus.sa_handler == incrementalStackForeignHandler);
        SC_TEST_EXPECT(sigaction(SIGBUS, &previousBus, nullptr) == 0);
        SC_TEST_EXPECT(sigaction(SIGSEGV, &previousSegmentation, nullptr) == 0);
#endif
    }

#if !SC_PLATFORM_WINDOWS
    void incrementalStackNestedChild()
    {
        if (not FiberStackGrowthRuntime::isSupported())
        {
            return;
        }

        struct sigaction action = {};
        action.sa_handler       = incrementalStackForeignHandler;
        sigemptyset(&action.sa_mask);
        SC_TEST_EXPECT(sigaction(SIGSEGV, &action, nullptr) == 0);
        SC_TEST_EXPECT(sigaction(SIGBUS, &action, nullptr) == 0);

        FiberStackGrowthRuntime runtime;
        FiberStackGrowthThread  growthThread;
        SC_TEST_EXPECT(runtime.create());
        char signalStack[FiberStackGrowthSignalStackSize] = {};
        SC_TEST_EXPECT(growthThread.create(runtime, signalStack));

        const size_t pageSize = static_cast<size_t>(sysconf(_SC_PAGESIZE));
        char         path[]   = "/tmp/sc-fibers-nested-XXXXXX";
        const int    file     = mkstemp(path);
        SC_TEST_EXPECT(file >= 0);
        SC_TEST_EXPECT(unlink(path) == 0);
        SC_TEST_EXPECT(ftruncate(file, static_cast<off_t>(pageSize)) == 0);
        void* stackClassPage = mmap(nullptr, pageSize, PROT_READ | PROT_WRITE, MAP_SHARED, file, 0);
        SC_TEST_EXPECT(stackClassPage != MAP_FAILED);

        auto& stackClass = *static_cast<FiberStackClass*>(stackClassPage);
        placementNew(stackClass);

        char           taskMemory[64 * 1024] = {};
        FiberAllocator allocator;
        FiberTaskClass taskClass;
        FiberTaskPool  pool;
        SC_TEST_EXPECT(allocator.createFixed(taskMemory));
        SC_TEST_EXPECT(taskClass.create(allocator, {1}));

        FiberStackClassOptions stackOptions;
        stackOptions.stackSizeInBytes         = 256 * 1024;
        stackOptions.maxStacks                = 1;
        stackOptions.guardPage                = true;
        stackOptions.commitMode               = FiberStackCommitMode::Incremental;
        stackOptions.initialCommitSizeInBytes = 32 * 1024;
        stackOptions.growthCommitSizeInBytes  = FiberStackSize::FourKiB;
        SC_TEST_EXPECT(stackClass.reserve(stackOptions));
        SC_TEST_EXPECT(pool.create(taskClass, stackClass));

        FiberScheduler scheduler;
        size_t         checksum = 0;
        SC_TEST_EXPECT(
            pool.spawn(scheduler, FiberTask::Procedure(
                                      [file, &checksum](FiberScheduler&)
                                      {
                                          SC_TRY(fibersTestCheck(ftruncate(file, 0) == 0,
                                                                 FibersTestFailure::NestedFaultAccountingResetFailed));
                                          consumeIncrementalStack(24, checksum);
                                          return Result(true);
                                      })));
        SC_TEST_EXPECT(not scheduler.run());
    }
#endif

    void virtualStack()
    {
        FiberVirtualStackOptions options;
        options.usableSizeInBytes = 64 * 1024;

        FiberVirtualStack        virtualStack;
        FiberVirtualStackOptions invalidOptions;
        invalidOptions.usableSizeInBytes = 0;
        const Result invalidSize         = virtualStack.reserve(invalidOptions);
        SC_TEST_EXPECT(invalidSize.isError(FibersResultCategory, FibersError::StorageTooSmall));
        SC_TEST_EXPECT(virtualStack.reserve(options));
        const Result repeatedReserve = virtualStack.reserve(options);
        SC_TEST_EXPECT(repeatedReserve.isError(FibersResultCategory, FibersError::InvalidState));
        SC_TEST_EXPECT(virtualStack.isReserved());
        SC_TEST_EXPECT(virtualStack.guardSizeInBytes() > 0);
        SC_TEST_EXPECT(virtualStack.usableSizeInBytes() >= options.usableSizeInBytes);
        SC_TEST_EXPECT(virtualStack.reservedSizeInBytes() >=
                       virtualStack.usableSizeInBytes() + virtualStack.guardSizeInBytes());
        SC_TEST_EXPECT(virtualStack.memory().data() != nullptr);
        FiberStack stack = virtualStack.stack();
        SC_TEST_EXPECT(stack.isUsable());

        FiberScheduler scheduler;
        FiberTask      task;
        int            value = 0;
        SC_TEST_EXPECT(scheduler.spawn(task, stack,
                                       FiberTask::Procedure(
                                           [&value](FiberScheduler& scheduler)
                                           {
                                               value = 1;
                                               SC_TRY(scheduler.yield());
                                               value = 2;
                                               return Result(true);
                                           })));
        SC_TEST_EXPECT(scheduler.activeFiberCount() == 1);
        SC_TEST_EXPECT(scheduler.run());
        SC_TEST_EXPECT(scheduler.activeFiberCount() == 0);
        SC_TEST_EXPECT(task.isCompleted());
        SC_TEST_EXPECT(task.result());
        SC_TEST_EXPECT(value == 2);

        virtualStack.release();
        SC_TEST_EXPECT(not virtualStack.isReserved());
        SC_TEST_EXPECT(virtualStack.memory().data() == nullptr);
        SC_TEST_EXPECT(virtualStack.usableSizeInBytes() == 0);
    }

    void stackClass()
    {
        SC_TEST_EXPECT(FiberStackSize::FourKiB == FiberStackMinimumSize);
        SC_TEST_EXPECT(FiberStackSize::EightKiB > FiberStackSize::FourKiB);
        SC_TEST_EXPECT(FiberStackSize::ThirtyTwoKiB > FiberStackSize::EightKiB);
        SC_TEST_EXPECT(FiberStackSize::SixtyFourKiB > FiberStackSize::ThirtyTwoKiB);

        FiberStackClassOptions options;
        options.stackSizeInBytes = FiberStackSize::ThirtyTwoKiB;
        options.maxStacks        = 2;
        options.guardPage        = true;

        FiberStackClass stackClass;
        SC_TEST_EXPECT(stackClass.reserve({}).isError(FibersResultCategory, FibersError::InvalidConfiguration));
        SC_TEST_EXPECT(stackClass.reserve(options));
        SC_TEST_EXPECT(stackClass.reserve(options).isError(FibersResultCategory, FibersError::InvalidState));
        SC_TEST_EXPECT(stackClass.isReserved());
        SC_TEST_EXPECT(stackClass.capacity() == 2);
        SC_TEST_EXPECT(stackClass.activeCount() == 0);

        FiberStackClassDiagnostics diagnostics;
        stackClass.diagnostics(diagnostics);
        SC_TEST_EXPECT(diagnostics.capacity == 2);
        SC_TEST_EXPECT(diagnostics.activeStacks == 0);
        SC_TEST_EXPECT(diagnostics.peakActiveStacks == 0);
        SC_TEST_EXPECT(diagnostics.stackSizeInBytes >= options.stackSizeInBytes);
        SC_TEST_EXPECT(diagnostics.guardSizeInBytes > 0);
        SC_TEST_EXPECT(diagnostics.reservedSizeBytes >= diagnostics.guardSizeInBytes * options.maxStacks +
                                                            diagnostics.stackSizeInBytes * options.maxStacks);
        SC_TEST_EXPECT(diagnostics.committedSizeBytes > 0);
        SC_TEST_EXPECT(diagnostics.committedSizeBytes < diagnostics.reservedSizeBytes);
        SC_TEST_EXPECT(diagnostics.peakCommittedBytes == diagnostics.committedSizeBytes);

        stackClass.fillHighWaterMarks();
        stackClass.diagnostics(diagnostics);
        SC_TEST_EXPECT(diagnostics.highWaterUsedBytes == 0);

        FiberStack firstStack({});
        FiberStack secondStack({});
        FiberStack exhaustedStack({});
        SC_TEST_EXPECT(stackClass.acquire(firstStack));
        SC_TEST_EXPECT(stackClass.acquire(secondStack));
        SC_TEST_EXPECT(firstStack.isUsable());
        SC_TEST_EXPECT(secondStack.isUsable());
        SC_TEST_EXPECT(stackClass.owns(firstStack));
        SC_TEST_EXPECT(stackClass.owns(secondStack));
        SC_TEST_EXPECT(firstStack.memory().data() != secondStack.memory().data());
        SC_TEST_EXPECT(stackClass.activeCount() == 2);
        SC_TEST_EXPECT(stackClass.acquire(exhaustedStack).isError(FibersResultCategory, FibersError::SlotUnavailable));

        FiberScheduler scheduler;
        FiberTask      task;
        SC_TEST_EXPECT(scheduler.spawn(task, firstStack,
                                       FiberTask::Procedure(
                                           [](FiberScheduler& scheduler)
                                           {
                                               SC_TRY(scheduler.yield());
                                               return Result(true);
                                           })));
        SC_TEST_EXPECT(scheduler.run());
        SC_TEST_EXPECT(task.result());

        stackClass.diagnostics(diagnostics);
        SC_TEST_EXPECT(diagnostics.activeStacks == 2);
        SC_TEST_EXPECT(diagnostics.peakActiveStacks == 2);
        SC_TEST_EXPECT(diagnostics.committedSizeBytes > diagnostics.peakCommittedBytes / 2);
        SC_TEST_EXPECT(diagnostics.committedSizeBytes == diagnostics.peakCommittedBytes);
        SC_TEST_EXPECT(diagnostics.highWaterUsedBytes > 0);

        SC_TEST_EXPECT(stackClass.release(firstStack));
        SC_TEST_EXPECT(stackClass.release(secondStack));
        SC_TEST_EXPECT(firstStack.memory().data() == nullptr);
        SC_TEST_EXPECT(secondStack.memory().data() == nullptr);
        SC_TEST_EXPECT(stackClass.activeCount() == 0);
        stackClass.diagnostics(diagnostics);
        SC_TEST_EXPECT(diagnostics.committedSizeBytes < diagnostics.peakCommittedBytes);
        SC_TEST_EXPECT(diagnostics.highWaterUsedBytes > 0);

        FiberStack reusedStack({});
        SC_TEST_EXPECT(stackClass.acquire(reusedStack));
        SC_TEST_EXPECT(stackClass.release(reusedStack));
        stackClass.release();
        SC_TEST_EXPECT(not stackClass.isReserved());

        if (not FiberStackGrowthRuntime::isSupported())
        {
            return;
        }

        FiberStackClassOptions incrementalOptions;
        incrementalOptions.stackSizeInBytes         = FiberStackSize::ThirtyTwoKiB;
        incrementalOptions.maxStacks                = 2;
        incrementalOptions.guardPage                = true;
        incrementalOptions.commitMode               = FiberStackCommitMode::Incremental;
        incrementalOptions.initialCommitSizeInBytes = FiberStackSize::FourKiB;
        incrementalOptions.growthCommitSizeInBytes  = FiberStackSize::FourKiB;

        FiberStackClass        incrementalClass;
        FiberStackClassOptions invalidIncrementalOptions   = incrementalOptions;
        invalidIncrementalOptions.initialCommitSizeInBytes = 0;
        SC_TEST_EXPECT(incrementalClass.reserve(invalidIncrementalOptions)
                           .isError(FibersResultCategory, FibersError::InvalidConfiguration));
        invalidIncrementalOptions                         = incrementalOptions;
        invalidIncrementalOptions.growthCommitSizeInBytes = incrementalOptions.stackSizeInBytes * 2;
        SC_TEST_EXPECT(incrementalClass.reserve(invalidIncrementalOptions)
                           .isError(FibersResultCategory, FibersError::InvalidConfiguration));
        SC_TEST_EXPECT(incrementalClass.reserve(incrementalOptions));

        incrementalClass.diagnostics(diagnostics);
        const size_t incrementalMetadataBytes = diagnostics.committedSizeBytes;
        SC_TEST_EXPECT(diagnostics.commitMode == FiberStackCommitMode::Incremental);
        SC_TEST_EXPECT(diagnostics.initialCommitSizeInBytes >= FiberStackSize::FourKiB);
        SC_TEST_EXPECT(diagnostics.initialCommitSizeInBytes <= diagnostics.stackSizeInBytes);
        SC_TEST_EXPECT(diagnostics.growthCommitSizeInBytes >= FiberStackSize::FourKiB);
#if SC_PLATFORM_WINDOWS
        SC_TEST_EXPECT(diagnostics.growthCommitSizeInBytes == 2 * diagnostics.initialCommitSizeInBytes);
#endif
        SC_TEST_EXPECT(diagnostics.growthCommitSizeInBytes <= diagnostics.stackSizeInBytes);

        FiberStack incrementalFirst({});
        FiberStack incrementalSecond({});
        SC_TEST_EXPECT(incrementalClass.acquire(incrementalFirst));
        incrementalClass.diagnostics(diagnostics);
        SC_TEST_EXPECT(diagnostics.committedSizeBytes ==
                       incrementalMetadataBytes + diagnostics.initialCommitSizeInBytes);
        SC_TEST_EXPECT(incrementalClass.acquire(incrementalSecond));
        incrementalClass.diagnostics(diagnostics);
        SC_TEST_EXPECT(diagnostics.committedSizeBytes ==
                       incrementalMetadataBytes + 2 * diagnostics.initialCommitSizeInBytes);
        SC_TEST_EXPECT(incrementalClass.release(incrementalFirst));
        SC_TEST_EXPECT(incrementalClass.release(incrementalSecond));
        incrementalClass.diagnostics(diagnostics);
        SC_TEST_EXPECT(diagnostics.committedSizeBytes == incrementalMetadataBytes);
        SC_TEST_EXPECT(diagnostics.peakCommittedBytes ==
                       incrementalMetadataBytes + 2 * diagnostics.initialCommitSizeInBytes);
        incrementalClass.release();
    }

    void fiberEvent()
    {
        struct State
        {
            FiberEvent* event = nullptr;
            int         step  = 0;
        };

        FiberScheduler scheduler;
        FiberTask      task;
        FiberEvent     event;
        configureScheduler(scheduler);

        char       stackMemory[64 * 1024] = {};
        FiberStack stack                  = stackForTest({stackMemory, sizeof(stackMemory)});

        State state;
        state.event = &event;
        SC_TEST_EXPECT(event.wait(scheduler).isError(FibersResultCategory, FibersError::WrongExecutionContext));

        FiberEvent signaledEvent(true);
        SC_TEST_EXPECT(signaledEvent.wait(scheduler).isError(FibersResultCategory, FibersError::WrongExecutionContext));
        SC_TEST_EXPECT(signaledEvent.isSignaled());

        SC_TEST_EXPECT(scheduler.spawn(task, stack,
                                       FiberTask::Procedure(
                                           [&state](FiberScheduler& scheduler)
                                           {
                                               state.step = 1;
                                               SC_TRY(state.event->wait(scheduler));
                                               state.step = 2;
                                               return Result(true);
                                           })));

        SC_TEST_EXPECT(scheduler.runOnce());
        SC_TEST_EXPECT(task.status() == FiberTaskStatus::Waiting);
        SC_TEST_EXPECT(state.step == 1);
        SC_TEST_EXPECT(event.signal(scheduler));
        SC_TEST_EXPECT(event.isSignaled());
        SC_TEST_EXPECT(scheduler.run());
        SC_TEST_EXPECT(state.step == 2);
        event.reset();
        SC_TEST_EXPECT(not event.isSignaled());
    }

    void fiberAutoResetEvent()
    {
        struct State
        {
            FiberAutoResetEvent* event     = nullptr;
            int                  completed = 0;
        };

        FiberScheduler      scheduler;
        FiberTask           firstTask;
        FiberTask           secondTask;
        FiberAutoResetEvent event(true);
        configureScheduler(scheduler);
        char       firstStackMemory[64 * 1024]  = {};
        char       secondStackMemory[64 * 1024] = {};
        FiberStack firstStack                   = stackForTest({firstStackMemory, sizeof(firstStackMemory)});
        FiberStack secondStack                  = stackForTest({secondStackMemory, sizeof(secondStackMemory)});

        SC_TEST_EXPECT(event.isSignaled());
        SC_TEST_EXPECT(event.wait(scheduler).isError(FibersResultCategory, FibersError::WrongExecutionContext));
        SC_TEST_EXPECT(event.isSignaled());
        State state;
        state.event = &event;

        FiberTask::Procedure procedure = FiberTask::Procedure(
            [&state](FiberScheduler& scheduler)
            {
                SC_TRY(state.event->wait(scheduler));
                state.completed += 1;
                return Result(true);
            });

        SC_TEST_EXPECT(scheduler.spawn(firstTask, firstStack, procedure));
        SC_TEST_EXPECT(scheduler.spawn(secondTask, secondStack, procedure));

        SC_TEST_EXPECT(scheduler.runNoWait());
        SC_TEST_EXPECT(state.completed == 1);
        SC_TEST_EXPECT(not event.isSignaled());
        SC_TEST_EXPECT(firstTask.isCompleted());
        SC_TEST_EXPECT(secondTask.status() == FiberTaskStatus::Ready);

        SC_TEST_EXPECT(scheduler.runNoWait());
        SC_TEST_EXPECT(secondTask.status() == FiberTaskStatus::Waiting);
        SC_TEST_EXPECT(state.completed == 1);

        SC_TEST_EXPECT(event.signal(scheduler));
        SC_TEST_EXPECT(not event.isSignaled());
        SC_TEST_EXPECT(scheduler.run());
        SC_TEST_EXPECT(state.completed == 2);
        SC_TEST_EXPECT(secondTask.isCompleted());

        SC_TEST_EXPECT(event.signal(scheduler));
        SC_TEST_EXPECT(event.isSignaled());
        event.reset();
        SC_TEST_EXPECT(not event.isSignaled());
    }

    void fiberSemaphore()
    {
        struct State
        {
            FiberSemaphore* semaphore = nullptr;
            int             completed = 0;
        };

        FiberScheduler scheduler;
        FiberTask      firstTask;
        FiberTask      secondTask;
        FiberSemaphore semaphore;
        configureScheduler(scheduler);
        char       firstStackMemory[64 * 1024]  = {};
        char       secondStackMemory[64 * 1024] = {};
        FiberStack firstStack                   = stackForTest({firstStackMemory, sizeof(firstStackMemory)});
        FiberStack secondStack                  = stackForTest({secondStackMemory, sizeof(secondStackMemory)});
        State      state;
        state.semaphore = &semaphore;
        SC_TEST_EXPECT(semaphore.wait(scheduler).isError(FibersResultCategory, FibersError::WrongExecutionContext));

        FiberSemaphore availableSemaphore(1);
        SC_TEST_EXPECT(
            availableSemaphore.wait(scheduler).isError(FibersResultCategory, FibersError::WrongExecutionContext));
        SC_TEST_EXPECT(availableSemaphore.available() == 1);

        FiberTask::Procedure procedure = FiberTask::Procedure(
            [&state](FiberScheduler& scheduler)
            {
                SC_TRY(state.semaphore->wait(scheduler));
                state.completed++;
                return Result(true);
            });

        SC_TEST_EXPECT(scheduler.spawn(firstTask, firstStack, procedure));
        SC_TEST_EXPECT(scheduler.spawn(secondTask, secondStack, procedure));
        SC_TEST_EXPECT(scheduler.runOnce());
        SC_TEST_EXPECT(scheduler.runOnce());
        SC_TEST_EXPECT(firstTask.status() == FiberTaskStatus::Waiting);
        SC_TEST_EXPECT(secondTask.status() == FiberTaskStatus::Waiting);

        SC_TEST_EXPECT(semaphore.signal(scheduler));
        SC_TEST_EXPECT(scheduler.runOnce());
        SC_TEST_EXPECT(state.completed == 1);
        SC_TEST_EXPECT(firstTask.isCompleted());
        SC_TEST_EXPECT(secondTask.status() == FiberTaskStatus::Waiting);

        SC_TEST_EXPECT(semaphore.signal(scheduler));
        SC_TEST_EXPECT(scheduler.run());
        SC_TEST_EXPECT(state.completed == 2);
        SC_TEST_EXPECT(secondTask.isCompleted());
    }

    void fiberMutex()
    {
        struct State
        {
            FiberMutex* mutex = nullptr;
            int         value = 0;
        };

        FiberScheduler scheduler;
        FiberTask      firstTask;
        FiberTask      secondTask;
        FiberMutex     mutex;
        configureScheduler(scheduler);

        char       firstStackMemory[64 * 1024]  = {};
        char       secondStackMemory[64 * 1024] = {};
        FiberStack firstStack                   = stackForTest({firstStackMemory, sizeof(firstStackMemory)});
        FiberStack secondStack                  = stackForTest({secondStackMemory, sizeof(secondStackMemory)});

        State state;
        state.mutex                    = &mutex;
        FiberTask::Procedure procedure = FiberTask::Procedure(
            [&state](FiberScheduler& scheduler)
            {
                SC_TRY(state.mutex->lock(scheduler));
                const int value = state.value;
                SC_TRY(scheduler.yield());
                state.value = value + 1;
                SC_TRY(state.mutex->unlock(scheduler));
                return Result(true);
            });

        SC_TEST_EXPECT(scheduler.spawn(firstTask, firstStack, procedure));
        SC_TEST_EXPECT(scheduler.spawn(secondTask, secondStack, procedure));
        SC_TEST_EXPECT(scheduler.run());
        SC_TEST_EXPECT(state.value == 2);
        SC_TEST_EXPECT(not mutex.isLocked());
        SC_TEST_EXPECT(firstTask.result());
        SC_TEST_EXPECT(secondTask.result());
        SC_TEST_EXPECT(not mutex.isOwnedByCurrentTask(scheduler));
        SC_TEST_EXPECT(mutex.lock(scheduler).isError(FibersResultCategory, FibersError::WrongExecutionContext));
        SC_TEST_EXPECT(mutex.unlock(scheduler).isError(FibersResultCategory, FibersError::WrongExecutionContext));

        struct HandoffState
        {
            FiberMutex* mutex            = nullptr;
            bool        waiterOwnedMutex = false;
        };

        FiberScheduler handoffScheduler;
        FiberTask      ownerTask;
        FiberTask      waiterTask;
        FiberMutex     handoffMutex;
        configureScheduler(handoffScheduler);

        char       ownerStackMemory[64 * 1024]  = {};
        char       waiterStackMemory[64 * 1024] = {};
        FiberStack ownerStack                   = stackForTest({ownerStackMemory, sizeof(ownerStackMemory)});
        FiberStack waiterStack                  = stackForTest({waiterStackMemory, sizeof(waiterStackMemory)});

        HandoffState handoffState;
        handoffState.mutex = &handoffMutex;
        SC_TEST_EXPECT(handoffScheduler.spawn(ownerTask, ownerStack,
                                              FiberTask::Procedure(
                                                  [&handoffState](FiberScheduler& scheduler)
                                                  {
                                                      SC_TRY(handoffState.mutex->lock(scheduler));
                                                      SC_TRY(scheduler.yield());
                                                      return handoffState.mutex->unlock(scheduler);
                                                  })));
        SC_TEST_EXPECT(handoffScheduler.spawn(waiterTask, waiterStack,
                                              FiberTask::Procedure(
                                                  [&handoffState](FiberScheduler& scheduler)
                                                  {
                                                      SC_TRY(handoffState.mutex->lock(scheduler));
                                                      handoffState.waiterOwnedMutex =
                                                          handoffState.mutex->isOwnedByCurrentTask(scheduler);
                                                      return handoffState.mutex->unlock(scheduler);
                                                  })));
        SC_TEST_EXPECT(handoffScheduler.run());
        SC_TEST_EXPECT(ownerTask.result());
        SC_TEST_EXPECT(waiterTask.result());
        SC_TEST_EXPECT(handoffState.waiterOwnedMutex);
        SC_TEST_EXPECT(not handoffMutex.isLocked());
    }

    void multiWorkerPrimitives()
    {
        static constexpr size_t NumWorkers    = 4;
        static constexpr size_t NumWaiters    = 4;
        static constexpr size_t NumMutexTasks = 4;
        static constexpr int    NumMutexLoops = 8;

        {
            struct State
            {
                FiberScheduler* scheduler = nullptr;
                FiberEvent*     event     = nullptr;
                Atomic<int32_t> started;
                Atomic<int32_t> completed;
                Atomic<bool>    workerSucceeded[NumWorkers];
            };

            FiberScheduler scheduler;
            FiberEvent     event;
            FiberTask      tasks[NumWaiters + 1];
            static char    stackMemory[NumWaiters + 1][64 * 1024] = {};
            FiberStack     stacks[NumWaiters + 1]                 = {
                FiberStack({stackMemory[0], sizeof(stackMemory[0])}),
                FiberStack({stackMemory[1], sizeof(stackMemory[1])}),
                FiberStack({stackMemory[2], sizeof(stackMemory[2])}),
                FiberStack({stackMemory[3], sizeof(stackMemory[3])}),
                FiberStack({stackMemory[4], sizeof(stackMemory[4])}),
            };

            State state;
            state.scheduler = &scheduler;
            state.event     = &event;
            for (size_t idx = 0; idx < NumWorkers; ++idx)
            {
                state.workerSucceeded[idx].store(true);
            }

            for (size_t idx = 0; idx < NumWaiters; ++idx)
            {
                SC_TEST_EXPECT(scheduler.spawn(tasks[idx], stacks[idx],
                                               FiberTask::Procedure(
                                                   [&state](FiberScheduler& scheduler)
                                                   {
                                                       state.started.fetch_add(1);
                                                       SC_TRY(state.event->wait(scheduler));
                                                       state.completed.fetch_add(1);
                                                       return Result(true);
                                                   })));
            }
            SC_TEST_EXPECT(scheduler.spawn(tasks[NumWaiters], stacks[NumWaiters],
                                           FiberTask::Procedure(
                                               [&state](FiberScheduler& scheduler)
                                               {
                                                   while (state.started.load() != static_cast<int32_t>(NumWaiters))
                                                   {
                                                       SC_TRY(scheduler.yield());
                                                   }
                                                   return state.event->signal(scheduler);
                                               })));

            Thread workers[NumWorkers];
            for (size_t idx = 0; idx < NumWorkers; ++idx)
            {
                SC_TEST_EXPECT(workers[idx].start(
                    [&state, idx](Thread&)
                    {
                        while (state.scheduler->hasActiveFibers())
                        {
                            Result result = state.scheduler->runNoWait();
                            if (not result)
                            {
                                state.workerSucceeded[idx].store(false);
                                return;
                            }
                        }
                    }));
            }
            for (size_t idx = 0; idx < NumWorkers; ++idx)
            {
                SC_TEST_EXPECT(workers[idx].join());
                SC_TEST_EXPECT(state.workerSucceeded[idx].load());
            }
            SC_TEST_EXPECT(state.completed.load() == static_cast<int32_t>(NumWaiters));
            SC_TEST_EXPECT(not scheduler.hasActiveFibers());
        }

        {
            struct State
            {
                FiberScheduler* scheduler = nullptr;
                FiberSemaphore* semaphore = nullptr;
                Atomic<int32_t> started;
                Atomic<int32_t> completed;
                Atomic<bool>    workerSucceeded[NumWorkers];
            };

            FiberScheduler scheduler;
            FiberSemaphore semaphore;
            FiberTask      tasks[NumWaiters + 1];
            static char    stackMemory[NumWaiters + 1][64 * 1024] = {};
            FiberStack     stacks[NumWaiters + 1]                 = {
                FiberStack({stackMemory[0], sizeof(stackMemory[0])}),
                FiberStack({stackMemory[1], sizeof(stackMemory[1])}),
                FiberStack({stackMemory[2], sizeof(stackMemory[2])}),
                FiberStack({stackMemory[3], sizeof(stackMemory[3])}),
                FiberStack({stackMemory[4], sizeof(stackMemory[4])}),
            };

            State state;
            state.scheduler = &scheduler;
            state.semaphore = &semaphore;
            for (size_t idx = 0; idx < NumWorkers; ++idx)
            {
                state.workerSucceeded[idx].store(true);
            }

            for (size_t idx = 0; idx < NumWaiters; ++idx)
            {
                SC_TEST_EXPECT(scheduler.spawn(tasks[idx], stacks[idx],
                                               FiberTask::Procedure(
                                                   [&state](FiberScheduler& scheduler)
                                                   {
                                                       state.started.fetch_add(1);
                                                       SC_TRY(state.semaphore->wait(scheduler));
                                                       state.completed.fetch_add(1);
                                                       return Result(true);
                                                   })));
            }
            SC_TEST_EXPECT(scheduler.spawn(tasks[NumWaiters], stacks[NumWaiters],
                                           FiberTask::Procedure(
                                               [&state](FiberScheduler& scheduler)
                                               {
                                                   while (state.started.load() != static_cast<int32_t>(NumWaiters))
                                                   {
                                                       SC_TRY(scheduler.yield());
                                                   }
                                                   return state.semaphore->signal(scheduler, NumWaiters);
                                               })));

            Thread workers[NumWorkers];
            for (size_t idx = 0; idx < NumWorkers; ++idx)
            {
                SC_TEST_EXPECT(workers[idx].start(
                    [&state, idx](Thread&)
                    {
                        while (state.scheduler->hasActiveFibers())
                        {
                            Result result = state.scheduler->runNoWait();
                            if (not result)
                            {
                                state.workerSucceeded[idx].store(false);
                                return;
                            }
                        }
                    }));
            }
            for (size_t idx = 0; idx < NumWorkers; ++idx)
            {
                SC_TEST_EXPECT(workers[idx].join());
                SC_TEST_EXPECT(state.workerSucceeded[idx].load());
            }
            SC_TEST_EXPECT(state.completed.load() == static_cast<int32_t>(NumWaiters));
            SC_TEST_EXPECT(semaphore.available() == 0);
            SC_TEST_EXPECT(not scheduler.hasActiveFibers());
        }

        {
            struct State
            {
                FiberScheduler* scheduler = nullptr;
                FiberMutex*     mutex     = nullptr;
                Atomic<bool>    workerSucceeded[NumWorkers];
                int             value = 0;
            };

            FiberScheduler scheduler;
            FiberMutex     mutex;
            FiberTask      tasks[NumMutexTasks];
            static char    stackMemory[NumMutexTasks][64 * 1024] = {};
            FiberStack     stacks[NumMutexTasks]                 = {
                FiberStack({stackMemory[0], sizeof(stackMemory[0])}),
                FiberStack({stackMemory[1], sizeof(stackMemory[1])}),
                FiberStack({stackMemory[2], sizeof(stackMemory[2])}),
                FiberStack({stackMemory[3], sizeof(stackMemory[3])}),
            };

            State state;
            state.scheduler = &scheduler;
            state.mutex     = &mutex;
            for (size_t idx = 0; idx < NumWorkers; ++idx)
            {
                state.workerSucceeded[idx].store(true);
            }

            for (size_t idx = 0; idx < NumMutexTasks; ++idx)
            {
                SC_TEST_EXPECT(scheduler.spawn(tasks[idx], stacks[idx],
                                               FiberTask::Procedure(
                                                   [&state](FiberScheduler& scheduler)
                                                   {
                                                       for (int loop = 0; loop < NumMutexLoops; ++loop)
                                                       {
                                                           SC_TRY(state.mutex->lock(scheduler));
                                                           const int value = state.value;
                                                           SC_TRY(scheduler.yield());
                                                           state.value = value + 1;
                                                           SC_TRY(state.mutex->unlock(scheduler));
                                                           SC_TRY(scheduler.yield());
                                                       }
                                                       return Result(true);
                                                   })));
            }

            Thread workers[NumWorkers];
            for (size_t idx = 0; idx < NumWorkers; ++idx)
            {
                SC_TEST_EXPECT(workers[idx].start(
                    [&state, idx](Thread&)
                    {
                        while (state.scheduler->hasActiveFibers())
                        {
                            Result result = state.scheduler->runNoWait();
                            if (not result)
                            {
                                state.workerSucceeded[idx].store(false);
                                return;
                            }
                        }
                    }));
            }
            for (size_t idx = 0; idx < NumWorkers; ++idx)
            {
                SC_TEST_EXPECT(workers[idx].join());
                SC_TEST_EXPECT(state.workerSucceeded[idx].load());
            }
            SC_TEST_EXPECT(state.value == static_cast<int>(NumMutexTasks * NumMutexLoops));
            SC_TEST_EXPECT(not mutex.isLocked());
            SC_TEST_EXPECT(not scheduler.hasActiveFibers());
        }
    }

    void primitiveCancellation()
    {
        {
            struct State
            {
                FiberEvent* event    = nullptr;
                bool        canceled = false;
            };

            FiberScheduler scheduler;
            FiberTask      task;
            FiberEvent     event;
            configureScheduler(scheduler);
            char       stackMemory[64 * 1024] = {};
            FiberStack stack                  = stackForTest({stackMemory, sizeof(stackMemory)});
            State      state;
            state.event = &event;

            SC_TEST_EXPECT(scheduler.spawn(task, stack,
                                           FiberTask::Procedure(
                                               [&state](FiberScheduler& scheduler)
                                               {
                                                   Result result  = state.event->wait(scheduler);
                                                   state.canceled = not result;
                                                   return result;
                                               })));
            SC_TEST_EXPECT(scheduler.runOnce());
            SC_TEST_EXPECT(task.status() == FiberTaskStatus::Waiting);
            SC_TEST_EXPECT(scheduler.requestCancel(task));
            SC_TEST_EXPECT(scheduler.run());
            SC_TEST_EXPECT(state.canceled);
            SC_TEST_EXPECT(not task.result());
        }

        {
            FiberScheduler      scheduler;
            FiberTask           tasks[2];
            FiberAutoResetEvent event;
            configureScheduler(scheduler);
            char       stackMemory[2][64 * 1024] = {};
            FiberStack stacks[2]                 = {
                stackForTest({stackMemory[0], sizeof(stackMemory[0])}),
                stackForTest({stackMemory[1], sizeof(stackMemory[1])}),
            };
            bool                 completed[2]  = {};
            FiberTask::Procedure procedures[2] = {
                FiberTask::Procedure(
                    [&event, outCompleted = &completed[0]](FiberScheduler& currentScheduler)
                    {
                        SC_TRY(event.wait(currentScheduler));
                        *outCompleted = true;
                        return Result(true);
                    }),
                FiberTask::Procedure(
                    [&event, outCompleted = &completed[1]](FiberScheduler& currentScheduler)
                    {
                        SC_TRY(event.wait(currentScheduler));
                        *outCompleted = true;
                        return Result(true);
                    }),
            };

            for (size_t idx = 0; idx < 2; ++idx)
            {
                SC_TEST_EXPECT(scheduler.spawn(tasks[idx], stacks[idx], procedures[idx]));
                SC_TEST_EXPECT(scheduler.runOnce());
                SC_TEST_EXPECT(tasks[idx].status() == FiberTaskStatus::Waiting);
            }

            SC_TEST_EXPECT(event.signal(scheduler));
            SC_TEST_EXPECT(scheduler.requestCancel(tasks[0]));
            SC_TEST_EXPECT(scheduler.run());
            SC_TEST_EXPECT(not tasks[0].result());
            SC_TEST_EXPECT(tasks[1].result());
            SC_TEST_EXPECT(not completed[0]);
            SC_TEST_EXPECT(completed[1]);
            SC_TEST_EXPECT(not event.isSignaled());
        }

        {
            struct State
            {
                FiberSemaphore* semaphore = nullptr;
                bool            canceled  = false;
            };

            FiberScheduler scheduler;
            FiberTask      task;
            FiberSemaphore semaphore;
            configureScheduler(scheduler);
            char       stackMemory[64 * 1024] = {};
            FiberStack stack                  = stackForTest({stackMemory, sizeof(stackMemory)});
            State      state;
            state.semaphore = &semaphore;

            SC_TEST_EXPECT(scheduler.spawn(task, stack,
                                           FiberTask::Procedure(
                                               [&state](FiberScheduler& scheduler)
                                               {
                                                   Result result  = state.semaphore->wait(scheduler);
                                                   state.canceled = not result;
                                                   return result;
                                               })));
            SC_TEST_EXPECT(scheduler.runOnce());
            SC_TEST_EXPECT(task.status() == FiberTaskStatus::Waiting);
            SC_TEST_EXPECT(semaphore.signal(scheduler));
            SC_TEST_EXPECT(scheduler.requestCancel(task));
            SC_TEST_EXPECT(scheduler.run());
            SC_TEST_EXPECT(state.canceled);
            SC_TEST_EXPECT(semaphore.available() == 1);
            SC_TEST_EXPECT(not task.result());
        }

        {
            struct State
            {
                FiberMutex* mutex    = nullptr;
                bool        canceled = false;
            };

            FiberScheduler scheduler;
            FiberTask      ownerTask;
            FiberTask      waiterTask;
            FiberMutex     mutex;
            configureScheduler(scheduler);
            char       ownerStackMemory[64 * 1024]  = {};
            char       waiterStackMemory[64 * 1024] = {};
            FiberStack ownerStack                   = stackForTest({ownerStackMemory, sizeof(ownerStackMemory)});
            FiberStack waiterStack                  = stackForTest({waiterStackMemory, sizeof(waiterStackMemory)});
            State      state;
            state.mutex = &mutex;

            SC_TEST_EXPECT(scheduler.spawn(ownerTask, ownerStack,
                                           FiberTask::Procedure(
                                               [&state](FiberScheduler& scheduler)
                                               {
                                                   SC_TRY(state.mutex->lock(scheduler));
                                                   SC_TRY(scheduler.yield());
                                                   SC_TRY(state.mutex->unlock(scheduler));
                                                   return Result(true);
                                               })));
            SC_TEST_EXPECT(scheduler.spawn(waiterTask, waiterStack,
                                           FiberTask::Procedure(
                                               [&state](FiberScheduler& scheduler)
                                               {
                                                   Result result  = state.mutex->lock(scheduler);
                                                   state.canceled = not result;
                                                   return result;
                                               })));

            SC_TEST_EXPECT(scheduler.runOnce());
            SC_TEST_EXPECT(mutex.isLocked());
            SC_TEST_EXPECT(scheduler.runOnce());
            SC_TEST_EXPECT(waiterTask.status() == FiberTaskStatus::Waiting);
            SC_TEST_EXPECT(scheduler.runOnce());
            SC_TEST_EXPECT(ownerTask.isCompleted());
            SC_TEST_EXPECT(mutex.isLocked());
            SC_TEST_EXPECT(scheduler.requestCancel(waiterTask));
            SC_TEST_EXPECT(scheduler.run());
            SC_TEST_EXPECT(state.canceled);
            SC_TEST_EXPECT(not mutex.isLocked());
            SC_TEST_EXPECT(not waiterTask.result());
        }
    }
};

void SC::FibersTest::structuredErrorsAndFormatter()
{

    const Result own = Result::Error(FibersResultCategory, FibersError::SlotUnavailable);

    char              message[64];
    ResultErrorFormat formatted = formatFibersError(own, message);
    SC_TEST_EXPECT(formatted.status == ResultErrorFormatStatus::Success);
    SC_TEST_EXPECT(formatted.requiredCapacity > 1 and formatted.requiredCapacity <= sizeof(message));
    if (formatted.requiredCapacity > 0 and formatted.requiredCapacity <= sizeof(message))
        SC_TEST_EXPECT(message[formatted.requiredCapacity - 1] == '\0');

    formatted = formatFibersError(FibersError::GroupNotReset, {});
    SC_TEST_EXPECT(formatted.status == ResultErrorFormatStatus::InsufficientCapacity);
    SC_TEST_EXPECT(formatted.requiredCapacity > 1);

    char tooSmall[2] = {'x', 'x'};
    formatted        = formatFibersError(FibersError::SlotUnavailable, tooSmall);
    SC_TEST_EXPECT(formatted.status == ResultErrorFormatStatus::InsufficientCapacity);
    SC_TEST_EXPECT(tooSmall[0] == '\0');
    SC_TEST_EXPECT(formatFibersError(Result(true), message).status == ResultErrorFormatStatus::NotAnError);
    SC_TEST_EXPECT(formatFibersError(Result::Error(ResultCategory(99), 1), message).status ==
                   ResultErrorFormatStatus::ForeignCategory);
    SC_TEST_EXPECT(formatFibersError(Result::Error(FibersResultCategory, 999), message).status ==
                   ResultErrorFormatStatus::UnknownError);
}

namespace SC
{
void runFibersTest(SC::TestReport& report) { FibersTest test(report); }
} // namespace SC
