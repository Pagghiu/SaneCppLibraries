@page library_fibers Fibers

@brief 🟨 Run tasks that can pause inside ordinary C++ functions and resume where they left off

Imagine walking a large directory tree while a second task updates a progress display. Halfway through a recursive
call, the walker gives the display a turn. When the walker resumes, its local variables, loop position and chain
of function calls are still there. You can write the traversal as an ordinary recursive function.

That saved call stack is what makes a fiber **stackful**. Each task gets its own stack. You choose how many tasks
can be active and how much stack space each gets. One thread can take turns running them. A pool of threads can
also run them in parallel.

[Download SaneCppFibers.h](https://github.com/Pagghiu/SaneCppLibraries/releases/latest/download/SaneCppFibers.h)
or try the example below. The native stackful runtime is MVP on macOS, Linux and Windows.

[TOC]

# Pause a function and resume it

Suppose you want to show progress while scanning a large block of text. Here the input is just two lines
and we give the caller a turn at each newline. Save this example next to `SaneCppFibers.h` and watch
`lines` in a debugger. The `SC_TRY` macro returns early if a call fails.

```cpp
#define SANE_CPP_IMPLEMENTATION
#include "SaneCppFibers.h"

using namespace SC;

Result scan(FiberScheduler& scheduler, const char* text, int& lines)
{
    for (const char* cursor = text; *cursor; ++cursor)
    {
        if (*cursor == '\n')
        {
            ++lines;
            SC_TRY(scheduler.yield());
        }
    }
    return Result(true);
}

Result example()
{
    int  lines = 0;
    char storage[64 * 1024] = {};

    FiberStack     stack(storage);
    FiberTask      task;
    FiberScheduler scheduler;

    auto work = [&lines](FiberScheduler& current) { return scan(current, "red\nblue\n", lines); };
    SC_TRY(scheduler.spawn(task, stack, work));
    SC_TRY(scheduler.runOnce()); // First newline. The caller can display lines == 1.
    SC_TRY(scheduler.run());     // Finish the scan. Now lines == 2.
    return task.result();
}

int main()
{
    return example() ? 0 : 1;
}
```

After the first yield, `scan` is still partway through its loop. When the scheduler resumes the task, execution
continues just after `yield()` and the loop advances `cursor` to the letter `b`. The caller never has to store a
restart position. For a real file, you might yield every few thousand lines to spend less time switching tasks.

`spawn` makes the task ready. `runOnce` gives a ready task one turn. `yield` puts the current task back on
the ready queue, so another task can run. `run` keeps taking turns until the work finishes or the scheduler
reports an error. Check `task.result()` for the outcome of the function itself.

**The task chooses when to give up the thread.** A long calculation needs explicit breaks. A blocking system call
still blocks the thread. For a socket or timer wait that lets another fiber run, see
[AsyncFibers](@ref library_async_fibers).

# Try three tasks on one thread

From the repository root, build and run the demo. On Windows use `SC.bat` in place of `./SC.sh`.

```sh
./SC.sh build configure
./SC.sh build compile FibersDemo Debug
./SC.sh build run FibersDemo Debug
```

Look for `CPU fibers completed: partials=[10, 20, 30], total=60`. Three tasks each add the numbers 0 through 4
with a different multiplier. Each yields after every addition. Try removing the yield. The sums stay the same,
but each task now finishes its loop in a single turn.

@snippet Examples/FibersDemo/FibersDemo.cpp FibersCpuTasksSnippet

The demo uses a **pool** to supply three task records and three 64 KiB stacks. A **group** tracks which tasks
belong to this calculation. Here `group.waitAll()` drives the scheduler from the calling thread and reports a task
failure if one occurred. The partial sums live in the caller, so they are still available after the tasks finish.

# How many tasks fit?

The demo budgets 192 KiB for stack storage, plus the task records and scheduler. With that same budget you can
process thousands of items in batches of three. For each batch, spawn the tasks, wait for the group, inspect
the results and call `group.reset()` before submitting the next batch.

A group retains completed task records so `countErrors()` and `collectErrors()` can identify the tasks that
failed. `reset()` releases the records and fails if work is still pending. If all three records belong to the
current group, waiting for a fourth slot before resetting the group can leave the producer waiting forever.

| What happened | What to do |
|---|---|
| A fixed pool returned `SlotUnavailable` | Finish a batch or have a producing fiber call `waitForSpawnCapacity()` and retry. A wake reserves no slot. |
| A later spawn failed after earlier ones succeeded | Drain the accepted work before leaving its storage scope. The demo uses `scheduler.shutdown()`. |
| The scheduler returned `NoProgress` | Check which event, counter or external operation must wake the waiting tasks. |
| A task returned an error | Inspect `task.result()` or collect group errors before reusing the records. |

An external producer must drive the scheduler or coordinate with workers. Use one producer for a fixed pool,
or serialize access to its slot selection. Workers can still run the selected tasks concurrently.

# Wait for another task

A yield asks for another turn as soon as the scheduler is ready. A wait takes a task out of circulation until
something happens. Pick the primitive that describes what the task needs.

| The task needs to… | Use |
|---|---|
| Finish a set of child tasks and inspect their results | `FiberTaskGroup` |
| Wait for a count to reach zero | `FiberCounter` |
| Wake everyone waiting for the same condition | `FiberEvent` |
| Wake one waiter or retain a single signal | `FiberAutoResetEvent` |
| Limit concurrent users of a resource | `FiberSemaphore` |
| Give one fiber exclusive access | `FiberMutex` |

Event, semaphore and mutex waits belong inside a fiber on the supplied scheduler. A counter wait can also drive
ready tasks from the calling thread. Another thread can signal an event or semaphore through the same scheduler.

This example lets up to four tasks call `doWork()` at once. Release the permit even when the work fails.

```cpp
FiberSemaphore limit(4);

SC_TRY(group.spawn(pool, FiberTask::Procedure(
                             [&limit](FiberScheduler& scheduler)
                             {
                                 SC_TRY(limit.wait(scheduler));
                                 Result result = doWork();
                                 SC_TRY(limit.signal(scheduler));
                                 return result;
                             })));
```

## Cancel work and drain the scheduler

Cancellation is cooperative. `FiberCancellationTokenSource` can request cancellation for a group of spawned tasks, and
the scheduler wakes interruptible waits so tasks can return an error `Result`.

```cpp
FiberCancellationTokenSource cancelSource;
FiberTaskSpawnOptions        options;
options.cancellationToken = cancelSource.token();

SC_TRY(pool.spawn(scheduler, makeCancellableJob(), options));
SC_TRY(scheduler.requestCancel(cancelSource));
```

Keep driving the scheduler after requesting cancellation. A task in a long calculation must check its token or
reach a cancellation-aware yield or wait. `scheduler.shutdown()` requests cancellation for all active tasks and
drives them to completion. You can submit new work afterward.

# Run tasks in parallel

Use a `FiberWorkerPool` when you have independent work that can run on multiple cores. The pool starts OS threads
that share a scheduler. An idle worker can take a ready task from another worker. A task can therefore resume on
a different thread after any yield or wait. Keep thread-affine work on a scheduler driven by a single thread.

The example below shows the lifetime of one task. Submit more tasks before `start()` to use the other workers.

```cpp
static constexpr size_t NumWorkers = 4;

FiberScheduler    scheduler;
FiberWorker       workers[NumWorkers];
FiberWorkerThread threads[NumWorkers];
FiberWorkerPool   workerPool;

char       storage[64 * 1024] = {};
FiberStack stack(storage);
FiberTask  task;
SC_TRY(scheduler.spawn(task, stack, FiberTask::Procedure([](FiberScheduler& current) { return current.yield(); })));
const Result started = workerPool.start(scheduler, workers, threads);
if (not started)
{
    SC_TRY(scheduler.shutdown());
    return started;
}
SC_TRY(workerPool.join());
SC_TRY(task.result());
```

Submit the initial work before starting the pool. Workers may exit once the scheduler has no active tasks or
pending publications. If an external producer needs to submit more tasks, keep a task active until submissions
finish or join and restart for the next wave. Check task results separately from the result of `join()`.

Stop external submissions before calling `requestStop()`. Workers wake and request cooperative cancellation.
`shutdown()` combines that request with `join()`. Uninterruptible waits still need their normal wake, so keep
any required I/O owner running until the tasks drain. If `start()` fails, the pool rolls back its own resources.
The caller still owns any work submitted to the scheduler.

## What must stay alive?

`FiberTask` execution is not pinned to the OS thread that first started the task. A task may yield, become ready again,
and later resume on a different worker thread, for example after work stealing or when another thread drives the same
`FiberScheduler`.

Do not use C++ `thread_local` variables or platform TLS to store logical fiber task state. Those values belong to the
current OS thread, not to the fiber, so a resumed task may observe a different value than it wrote before suspension.
Use explicit task state instead, such as captured state in the task procedure, caller-owned objects, or
`FiberTask::userData()`.

During `Completing`, the procedure has returned and `isCompleted()` can already be true, but the worker still
uses the stack. For a directly owned task, wait for `FiberTaskStatus::Completed` before reuse. For pooled tasks,
use the pool's capacity and group reset rules. A pointer to a recycled slot no longer identifies the earlier task.

The task object, its stack, procedure captures, `userData`, synchronization primitives, and any state reached through
them must remain alive and at stable addresses until the task completes. A `FiberTaskGroup` helps join related work but
does not make borrowed state owning. Destroying a scheduler or storage class while work is active is a programming
error diagnosed by the library.

Cancellation tokens borrow their `FiberCancellationTokenSource`; the source must outlive every token and every task
spawned with one. Treat `FiberCancellationTokenSource::reset()` as a between-wave lifecycle operation after all prior
token users have completed, not as a way to revoke cancellation from active work.

# Which library should I use?

| If you need… | Start with |
|---|---|
| Nested calls that can yield or wait for other tasks | `Fibers` |
| The same style of code with socket, file or timer waits | [AsyncFibers](@ref library_async_fibers) |
| An event loop with explicit completion callbacks | [Async](@ref library_async) |
| C++20 coroutines with `co_await` | [Await](@ref library_await) |
| A dedicated OS thread for blocking calls or thread-affine code | [Threading](@ref library_threading) |

# Status

🟨 MVP

The native stackful core targets macOS, Linux and Windows. Qualification used ARM64 on all three.
Rebuild callers with matching headers when updating. Caller-sized records have no stable binary layout.

| Area | MVP scope |
|---|---|
| Storage | Caller-provided or virtual stacks, bounded task and stack classes, fixed and class-backed pools |
| Scheduling | Single-thread execution, worker pools, migration, work stealing and optional worker queues |
| Coordination | Yield, counter waits, task groups, events, semaphores, mutexes and cooperative cancellation |
| Diagnostics | No-progress detection, scheduler and storage counters, allocation-free tracing hooks |

## Outside the MVP

- The stackless `FiberJob` scheduler, pools, groups and workers remain prototypes.
- Incremental stack commitment is opt-in. It requires fault handling and separate lifecycle tests.
- The Fil-C/glibc prototype uses runtime-owned stacks with a thread-pinned scheduler. It excludes migration,
  worker pools and caller-owned stacks.
- NetBSD, FreeBSD and OpenBSD remain experimental.

# How much stack space do I need?

For small fixed workloads, `FiberTaskPool(Span<FiberTask>, Span<char>, stackSize)` partitions one buffer into stack
slots. Budget the full stack size for each slot. A stack overflow is unrecoverable, so include space for nested
calls, local buffers and the deepest error path.

For larger systems, the API also has reusable allocator-backed task records and virtual-memory-backed stack slots:

```cpp
FiberAllocator allocator;
FiberAllocatorVirtualOptions allocatorOptions;
allocatorOptions.reserveBytes       = 8 * 1024 * 1024;
allocatorOptions.initialCommitBytes = 64 * 1024;
SC_TRY(allocator.createVirtual(allocatorOptions));

FiberTaskClass taskClass;
FiberTaskClassOptions taskOptions;
taskOptions.maxTasks = 1024;
SC_TRY(taskClass.create(allocator, taskOptions));

FiberStackClass stackClass;
FiberStackClassOptions stackOptions;
stackOptions.stackSizeInBytes = FiberStackSize::ThirtyTwoKiB;
stackOptions.maxStacks        = 1024;
stackOptions.guardPage        = true;
SC_TRY(stackClass.reserve(stackOptions));

FiberTaskPool pool;
SC_TRY(pool.create(taskClass, stackClass));
```

`FiberStackClass` reserves fixed-size virtual slots, optionally with guard pages, and reports committed and high-water
usage. `FiberTaskClass` bounds reusable task records. Both must outlive every slot acquired from them, and close-time
validation rejects live allocations or task/stack slots. A class-backed `FiberTaskPool::spawn()` owns both a task and
a stack or neither: failed stack acquisition or scheduler publication returns every acquired slot, clears a provided
`outTask`, and leaves the pool reusable.

## Measure stack use

`FiberStackSize` names common requested sizes for virtual stacks: `FourKiB`, `EightKiB`, `ThirtyTwoKiB`, and
`SixtyFourKiB`. These are inputs to `FiberVirtualStackOptions` and `FiberStackClassOptions`, not runtime-selected
profiles. The OS rounds requested stack and guard sizes to its page size, so `FiberStackClassDiagnostics` is the source
of truth for actual reservation and committed bytes.

Use 4 KiB or 8 KiB only for shallow, measured procedures. 32 KiB is a reasonable starting point for dense cooperative
workloads, while 64 KiB remains the conservative default. Stack requirements include ordinary nested calls, C++
temporaries, and any library work below a suspension point. Measure high-water use with `fillHighWaterMarks()` before
reducing a production stack class, and retain enough margin for platform and build-mode variation.

## Allocation policy

`Fibers` follows the Sane C++ allocation rules:

- no hidden dynamic allocation in normal scheduling paths;
- tasks, stacks, workers, and thread handles are caller-owned;
- queue/deque storage is explicit through `FiberAllocator` when enabled;
- `FiberAllocator::createMalloc()` exists only as an explicit opt-in mode;
- virtual stack storage uses explicit reservation and capacity limits;
- close-time validation catches live allocations or live task/stack slots.

This means the runtime applies backpressure instead of silently growing. Producers provide enough capacity, wait for
capacity, or handle setup/allocation failure. `FiberAllocator::createMalloc()` is an explicit interoperability escape
hatch; choosing it gives up the fixed-memory property even though allocation remains visible in configuration and
statistics.

# Tune worker queues

For higher-throughput scheduling, explicit deque storage can be provided through `FiberAllocator`. The fixed allocator
uses a caller buffer; the virtual allocator reserves a caller-selected address-space budget and commits pages on demand.

```cpp
char           allocatorStorage[64 * 1024] = {};
FiberAllocator allocator;
SC_TRY(allocator.createFixed(allocatorStorage));

FiberWorkerPoolOptions options;
options.dequeAllocator         = &allocator;
options.dequeCapacityPerWorker = 256;
options.injectionAllocator     = &allocator;
options.injectionCapacity      = 256;

SC_TRY(workerPool.start(scheduler, workers, threads, options));
SC_TRY(workerPool.join());
SC_TRY(allocator.close());
```

The injection queue accepts work from external producers. If it fills, a new `spawn()` can return
`QueueUnavailable`. An active task that needs to wake can still use links in its own task record. Workers
check this overflow path first. Budget `injectionCapacity * FiberInjectionSlotStorageSize` bytes in addition
to worker queues and alignment.

If you submit work in batches, `waitForAvailableTasks(scheduler, minimumAvailable)` lets a producing fiber wait
for several reusable task and stack pairs. Choose a minimum between one and the pool's capacity. Waiters
are served in arrival order, so a large request at the front can delay smaller ones. Cancellation removes
a waiting fiber from the queue.

Before increasing a queue's capacity, check `FiberSchedulerDiagnostics`. Peak occupancy and the number of
overflow events remain available after `join()`. Workers can move several tasks into a local queue at once.
`injectionClaimBatchPeak` records the largest such transfer. To see how often a wake required an OS signal,
compare `wakeNotifications` with `wakeSignals` in `FiberWorkerPool::wakeDiagnostics()`. Several notifications
can share one signal, and broadcasts only count toward notifications.

# Incremental stack growth (Draft)

Incremental execution is an opt-in Draft capability with growth, migration, teardown, and isolated fault
coverage on the supported CPU/OS paths. Full commitment remains the simpler portable choice for configurations that
cannot give Fibers ownership of process fault handling.

Full commitment remains the `FiberStackClass` default. Opt-in `FiberStackCommitMode::Incremental` classes take explicit
non-zero `initialCommitSizeInBytes` and `growthCommitSizeInBytes`; both are page-rounded, bounded by the usable stack,
and exposed through `FiberStackClassDiagnostics`. Windows rounds the effective growth interval to at least two pages,
leaving one writable page below the native guard for exception dispatch. Acquisition commits only the initial high end
of the downward-growing stack, release decommits its actual committed interval, and committed-byte diagnostics include
metadata plus active slot commitment rather than virtual reservation.

The scheduler publishes the active incremental slot in thread-local execution state immediately before entering it and
clears that state immediately after returning to the worker root. A valid fault commits one bounded growth increment;
yielding and migration republish the same slot on the resuming OS thread. Completion and cancellation release the
slot's actual committed interval before it becomes reusable. On Windows, the first dispatch may commit one growth
increment while preparing the native guard page, so diagnostics rather than the requested initial size remain the
source of truth for physical commitment. Exhausting the reservation is always fatal; Windows can report either native
stack overflow when no further guard can be created or native access violation when the final stack probe crosses the
reservation boundary.

High-water diagnostics remain exact for fully committed classes. For an incremental stack they scan the initial
interval until growth occurs, then conservatively report its committed boundary; diagnostics never read a live guard
or uncommitted page and may therefore overestimate actual use within the committed interval.

The POSIX growth handler relies on the validated macOS and Linux signal-context behavior of page protection changes
and lock-free native accounting. Incremental execution is therefore supported only on the CPU/OS paths explicitly
qualified by the library rather than being implied by generic POSIX availability.

The POSIX action permits same-signal re-entry so a fault raised inside growth handling reaches the re-entrancy guard
and is forwarded to the previously installed handler. Windows uses native guard-page growth and leaves nested native
faults under OS exception dispatch.

One `FiberStackGrowthRuntime` owns the process-wide fault-handler integration. Every OS thread that may execute an
incremental stack will register one thread-affine `FiberStackGrowthThread`. On POSIX, registration requires at least
`FiberStackGrowthSignalStackSize` bytes of caller-owned alternate signal-stack storage; Windows accepts an empty span.
The thread registration and its storage must remain alive until `close()` runs on that same OS thread.

```cpp
FiberStackGrowthRuntime growthRuntime;
FiberStackGrowthThread  growthThread;

SC_TRY(growthRuntime.create());

#if SC_PLATFORM_WINDOWS
SC_TRY(growthThread.create(growthRuntime, {}));
#else
char signalStack[FiberStackGrowthSignalStackSize] = {};
SC_TRY(growthThread.create(growthRuntime, signalStack));
#endif

// Class-backed incremental tasks may execute while this registration is alive.

SC_TRY(growthThread.close());
SC_TRY(growthRuntime.close());
```

The runtime rejects shutdown while threads remain registered, competing process owners, foreign-thread registration
teardown, and replacement of a registered POSIX alternate signal stack. Creation is unavailable under AddressSanitizer
or an attached debugger because those tools also own fault handling. Full stack commitment remains the compatible
default, including under those tools. Dispatching an incremental class without a matching thread registration finishes
that task with an error before entering its stack.

Close every incremental growth runtime before attaching a debugger to the process. Attaching after incremental
execution starts is outside the supported tooling contract.

Incremental commitment is available on ARM64 and x86_64 NetBSD, FreeBSD, and OpenBSD. NetBSD reserves inaccessible
pages with future read/write protection so stack commits work under PaX MPROTECT. OpenBSD uses registered stack mappings
and validates the interrupted stack pointer against those mappings. All three BSD ports belong to the lower experimental
platform tier described in [Platforms](@ref page_platforms).

`FiberWorkerPool` can register and close all of its worker threads through `FiberWorkerPoolOptions`. Set
`stackGrowthRuntime` to the open process owner. On POSIX, also provide one flat
`stackGrowthSignalStackStorage` span containing at least `workerCount * FiberStackGrowthSignalStackSize` bytes; the
pool partitions it into stable per-worker spans without allocating. Startup rejects the complete configuration before
launching a worker if the budget is insufficient, and partial OS-thread startup rollback closes every registration
that was already created. `join()` leaves the runtime with zero registered threads, so the same worker/thread/storage
objects can start another wave immediately or the runtime can close.

# Stackless Jobs (Prototype)

`FiberJob` is for small CPU callbacks that never yield or wait. The caller supplies fixed ready-queue storage and can
either drive the scheduler explicitly or attach a bounded worker pool. Job failures remain on the completed job, while
`run()` reports scheduler failures.

```cpp
FiberJobScheduler jobScheduler;
FiberJob*         readyStorage[32] = {};
FiberJob          jobs[32];

SC_TRY(jobScheduler.create(readyStorage));
for (FiberJob& job : jobs)
{
    SC_TRY(jobScheduler.spawn(
        job, FiberJob::Procedure([](FiberJobContext& context)
                                 {
                                     SC_TRY(context.checkCancellation());
                                     return Result(true);
                                 })));
}
SC_TRY(jobScheduler.run());
SC_TRY(jobScheduler.close());
```

The queue never allocates or grows. `spawn()` reports capacity exhaustion, and a running job may submit children only
while a slot is available. `FiberJobContext` intentionally has no `yield()` or fiber synchronization API. Parallel job
workers execute and steal accepted jobs without reserving per-job stacks. Recursive help-while-full fan-out remains
future Draft work; use `FiberTask` whenever the callback must suspend or call `AsyncFibers`.

`FiberJobPool` provides O(1) acquisition from a fixed `Span<FiberJob>`. A completed job remains retained until the
caller has inspected `result()` and calls `release()`. This makes result lifetime and backpressure explicit: failed
scheduler publication immediately returns the attempted record, while unreleased completed records continue to count
against pool capacity. For allocator-backed storage, create a `FiberJobClass` with an explicit `FiberAllocator` and
bind the pool with `pool.create(jobClass)`. The class owns only stable record storage; the pool contract stays the same.

`FiberJobGroup` submits one bounded wave through a pool, drives its scheduler with `run()`, and retains every job result
for `countErrors()` or caller-provided `collectErrors()` storage. Call `reset()` after inspection to return all records
to their originating pools. A group never allocates and cannot start another completed wave before reset. Internal pool
retention and group membership are serialized in preparation for parallel workers, and group ownership is established
before scheduler publication. Group wave construction and result inspection remain caller-driven lifecycle operations;
do not mutate one group concurrently.

`FiberJobWorker` is a caller-owned parallel execution record. Its bounded local deque storage is
created explicitly through `FiberJobScheduler::createWorkerDeques()` and a `FiberAllocator`; partial setup failure
rolls back every deque allocated by that call. The worker overloads of `runOne()` and `run()` provide deterministic
manual execution: jobs spawned by a running worker publish to its local deque, and another supplied worker can steal
from the opposite end. Once worker-local work exists, callers must continue with a worker overload; plain `run()`
reports that it cannot drain local deques. The bounded external queue is serialized independently, so caller-managed
threads may invoke worker `runOne()` concurrently and execute jobs in parallel.

Callers that own contiguous stable records can publish them transactionally with
`FiberJobScheduler::spawn(Span<FiberJob>, Procedure)`. An external producer validates the entire span and bounded queue,
copies the fixed-size procedure into each record under one queue lock, updates accounting once, and wakes the pool as a
batch. A running job instead places the complete batch on its owner deque when it fits, with one accounting update and
one deque-bottom publication, then wakes one parked peer to steal from the opposite end. Later publications recruit
more peers without broadcasting at every recursive fan-out node. If the complete batch does not fit locally, the
scheduler uses the bounded external transaction rather than splitting the call. Empty spans, active records, invalid
pooled records, or insufficient capacity return an error without partial publication.

`FiberJobWorkerPool` adds library-owned OS threads without depending on `Threading`. Worker records and thread records
remain caller-owned, while every local deque comes from the explicit `FiberAllocator` in the options. By default,
`join()` drains one accepted wave. Set `keepAliveWhenIdle` to keep the same threads and deques parked between waves;
`waitIdle()` then marks each wave boundary, and `requestStop()` is required before the final `join()`. Stop wakes every
parked worker and makes cancellation observable through `FiberJobContext`. Multi-worker pools transfer claimed batches
to cache-line-isolated worker ready and active counters, so local execution and completion do not contend on
scheduler-wide counters. `readyJobCount()` and `activeJobCount()` are exact at stable observation points. Positive
concurrent totals may combine observations from different instants and can conservatively overcount an ownership
transfer. A candidate zero is confirmed while all accounting-domain activation gates are held: neither getter reports
zero unless every corresponding count is zero at one observation point. No stack is reserved for a job.

```cpp
FiberJobWorkerPoolOptions options;
options.dequeAllocator         = &allocator;
options.dequeCapacityPerWorker = 256;

SC_TRY(jobScheduler.spawn(job, procedure));
SC_TRY(workerPool.start(jobScheduler, workers, threads, options));
SC_TRY(workerPool.join());
```

Long-lived runtimes can accept repeated bounded waves without recreating their OS threads:

```cpp
FiberJobWorkerPoolOptions options;
options.dequeAllocator         = &allocator;
options.dequeCapacityPerWorker = 256;
options.keepAliveWhenIdle      = true;

SC_TRY(workerPool.start(jobScheduler, workers, threads, options));
SC_TRY(jobScheduler.spawn(firstJob, firstProcedure));
SC_TRY(workerPool.waitIdle());
SC_TRY(jobScheduler.spawn(secondJob, secondProcedure));
SC_TRY(workerPool.waitIdle());
SC_TRY(workerPool.requestStop());
SC_TRY(workerPool.join());
```

`waitIdle()` observes that all work accepted before that idle point has completed. External producers must be stopped
or otherwise coordinated if the caller needs a closed submission boundary; a concurrent later spawn begins a new wave.
A persistent pool rejects `join()` until stop has been requested, avoiding an accidental indefinite wait while it is
still accepting work.

An idle observation does not stop producers or pin the scheduler at zero. Work accepted after that observation can
already be running when `waitIdle()` returns. Keep scheduler, worker and deque storage alive until the pool joins;
coordinate producers before closing the scheduler or releasing records that they can still submit.

`Examples/FibersMandelbrot` applies this model to a bounded image renderer. It preallocates one stable job per possible
row, starts a persistent worker pool, transactionally publishes the requested rows, waits for the wave, and then
inspects every retained result before writing the image:

@snippet Examples/FibersMandelbrot/FibersMandelbrot.cpp FibersMandelbrotRun

The example deliberately keeps worker count explicit. Its job, ready-queue, pixel, worker, thread, and deque capacities
all have fixed maxima, and invalid dimensions fail rather than growing them. This is the intended `FiberJob` shape for
independent CPU records that cannot suspend. Its command-line positional array is also stable storage; assigning a
temporary braced span to `CommandLineSpec::positionals` would leave a dangling borrowed view before parsing.

One batch procedure is copied into every submitted record. The renderer therefore uses `context.job()` to map each
stable record to its row in caller-owned sidecar storage. This preserves compact records and transactional publication,
but is less direct than per-record payload fields; keep that tradeoff in mind when choosing between one shared batch
procedure and individually captured job procedures.

# Dependencies
- Dependencies: *(none)*
- All dependencies: *(none)*

![Dependency Graph](Fibers.svg)


# API Reference

The complete class and method reference is in [the Fibers API group](@ref group_fibers). Start with
[FiberScheduler](@ref SC::FiberScheduler), [FiberTaskPool](@ref SC::FiberTaskPool),
[FiberTaskGroup](@ref SC::FiberTaskGroup), [FiberWorkerPool](@ref SC::FiberWorkerPool), and the stackless
[FiberJobScheduler](@ref SC::FiberJobScheduler). Storage-heavy deployments
should also read [FiberTaskClass](@ref SC::FiberTaskClass), [FiberStackClass](@ref SC::FiberStackClass), and their
diagnostics types.

# Further Examples

- `Examples/FibersDemo` shows a tiny CPU fiber workload, `AsyncFibers` sleeps, and worker-pool I/O.
- `Examples/FibersMandelbrot` renders a bounded grayscale image with one stackless job per row and reports worker
  execution and stealing diagnostics.
- `Examples/FibersBenchmark` contains explicit benchmark-style workloads for yield/resume, sustained micro-tasking,
  raw stackless dispatch, and pooled stackless acquire/run/release overhead. Its
  `--job-worker-matrix --job-rounds <COUNT>` mode runs one warm-up and bounded repeated samples at unique
  1/2/4/8/hardware-worker counts, reporting minimum, median, mean, and maximum throughput without allocating sample
  storage. Its `--job-worker-sustained --job-workers <COUNT>` mode keeps one job worker pool alive and reuses a fixed
  8,192-record batch across one million jobs, timing transactional batch publication through each explicit idle
  boundary. It reports both the stackful-comparable shared-atomic payload and an independent per-record output variant
  that isolates scheduler throughput from application cache-line contention. Its equal-reservation density modes use
  `--mass-suspension <COUNT> --mass-suspension-commit full` and `incremental`; compare matching Release runs rather
  than unlike stack sizes or task counts. The output separates reservation, metadata and slot commitment, peak
  commitment, spawn/acquire, suspension, wake, and completion/slot-release boundaries.
- Worker-local `FiberJob` batch publication wakes one parked peer when it creates a new local backlog. Appending a
  batch behind work that is already visible still advances the wake generation, closing the publication-versus-park
  race, but avoids another condition-variable signal. Single-job publication retains wake-one behavior and external
  batch publication retains wake-all behavior.
- `Examples/FibersSkynetBenchmark` is enabled after `./SC.sh package install taskflow-benchmarks` and compares the
  stackful scheduler and stackless jobs with Taskflow's pinned upstream Skynet backend. The stackful depth limit is
  explicit because each live `FiberTask` owns a fixed stack; the `FiberJob` backend uses distinct stable continuation
  records and supports the canonical million-leaf workload without per-job stacks. Its persistent worker pool is reused
  across warm-up and measured waves at each depth. `--job-idle-spins <COUNT>` isolates the bounded worker spin policy
  when profiling parking and wake overhead; its default matches `FiberJobWorkerPoolOptions`. `--job-diagnostics`
  reports the per-sample worker execution range and stealing totals. Tree nodes use deterministic breadth-first slots,
  avoiding a benchmark-only global allocation counter in both SC backends.
- `Tests/Libraries/Fibers/FibersTest.cpp` is the best source of focused examples for cancellation, primitives,
  task pools, worker pools, work stealing, diagnostics, virtual stacks, and allocator-backed storage.

# Blog

Development notes and design changes are recorded in the project updates:

- [July 2026 Update](https://pagghiu.github.io/site/blog/2026-07-31-SaneCppLibrariesUpdate.html)
- [August 2026 Update](https://pagghiu.github.io/site/blog/2026-08-31-SaneCppLibrariesUpdate.html)
- [September 2026 Update](https://pagghiu.github.io/site/blog/2026-09-30-SaneCppLibrariesUpdate.html)
- [October 2026 Update](https://pagghiu.github.io/site/blog/2026-10-31-SaneCppLibrariesUpdate.html)
- [November 2026 Update](https://pagghiu.github.io/site/blog/2026-11-30-SaneCppLibrariesUpdate.html)
- [December 2026 Update](https://pagghiu.github.io/site/blog/2026-12-31-SaneCppLibrariesUpdate.html)

# Statistics
LOC counts exclude comments. Library counts files physically under `Libraries/Fibers`.
Single File counts
`SaneCppFibers.h`.
Standalone counts `SaneCppFibersStandalone.h` and intentionally includes dependency
payloads.

| Metric      | Header | Source | Sum   |
|-------------|--------|--------|-------|
| Library     | 1671		| 9102		| 10773	|
| Single File | 2573		| 9367		| 11940	|
| Standalone  | 2573		| 9367		| 11940	|
