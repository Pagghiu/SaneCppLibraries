@page library_async_fibers AsyncFibers

@brief 🟨 Stackful fiber I/O bridge over Async

[TOC]

[SaneCppAsyncFibers.h](https://github.com/Pagghiu/SaneCppLibraries/releases/latest/download/SaneCppAsyncFibers.h)
lets a [Fibers](@ref library_fibers) task wait for [Async](@ref library_async) I/O using ordinary function calls. It is
for code that benefits from blocking-shaped control flow but must not block the event-loop thread.

# Dependencies
- Dependencies: [Async](@ref library_async), [Fibers](@ref library_fibers)
- All dependencies: [Async](@ref library_async), [Fibers](@ref library_fibers), [File](@ref library_file), [FileSystem](@ref library_file_system), [Socket](@ref library_socket), [Threading](@ref library_threading)

![Dependency Graph](AsyncFibers.svg)


# The bridge, not another runtime

`AsyncFibers` does not own an I/O runtime or a scheduler. Its central object, SC::AsyncFiberIO, joins a caller-owned
SC::AsyncEventLoop to a caller-owned SC::FiberScheduler. A fiber calls `sleep`, `receive`, `fileRead`, or another helper;
the bridge starts the corresponding `AsyncRequest`, suspends that fiber, and makes it ready again when the request
completes. Other fibers and callbacks can continue on the same loop in the meantime.

This is the useful mental model:

1. operation state and the underlying async request live on the current fiber's stable stack;
2. the fiber waits on a `FiberCounter`, yielding its OS thread;
3. the async callback records a plain SC::Result and wakes the fiber;
4. the original call resumes and returns that result.

There is no coroutine transformation and no second hidden event loop. The price is that every call must run inside a
scheduled fiber, and the application must explicitly drive both the scheduler and the event loop.

# A complete wait

The demo's sleep example is compiled as part of the `FibersDemo` executable:

@snippet Examples/FibersDemo/FibersDemo.cpp AsyncFibersSleepSnippet

SC::AsyncFiberIO::runUntilComplete drives ready fibers and async completions until neither remains. The shorter
`runOnce`, `runNoWait`, and `runUntilIdle` variants exist for embedding the bridge in a larger application loop. A
successful wait does not mean that an OS thread slept: only the calling fiber was suspended.

The example also exposes the storage model. The caller supplies the event loop, scheduler, command slots, tasks, stacks,
task group, and error collection. `AsyncFiberIO` itself borrows the event loop, scheduler, and command span; the
scheduler and task group use the remaining storage.

# A bounded file-copy consumer

`Examples/AsyncFibersFileCopy` is a complete command-line file copier rather than a sleep demonstration. It resolves
two input paths, opens non-blocking descriptors, associates them with the event loop, and copies through a fixed 64 KiB
buffer owned by the caller:

@snippet Examples/AsyncFibersFileCopy/AsyncFibersFileCopy.cpp AsyncFibersFileCopyLoop

`fileReadAt` sizes its result span to the bytes received. The example passes that span to `fileWriteAllAt` and
checks the completed byte count before advancing the offset. It rejects an empty non-EOF read. The
copier opens an existing destination for reading and writing or creates a new file exclusively. It checks the
descriptor against the source before truncating that same descriptor. This rejects aliases through hard links
or symbolic links. A later I/O error can leave a partial destination. Run it with
`./SC.sh build run AsyncFibersFileCopy -- <source> <destination>`.

Using the API in this consumer exposes one intentional boundary: opening and associating descriptors is still explicit
`File`/`Async` setup. `AsyncFibers` adapts waits on an existing descriptor; it does not hide resource creation or turn
filesystem metadata operations into fiber calls.

# What the I/O calls return

Operations return SC::Result for success, cancellation, or an OS/backend error. Values produced by an operation use
small explicit output records:

- socket sends report a byte count; receives report a span into the supplied buffer and whether the peer disconnected;
- file reads report a span into the supplied buffer and EOF; writes report the byte count;
- file-to-socket transfer reports bytes transferred and whether the backend used zero-copy;
- process and signal waits report exit or delivery information.

Use `sendAll` to continue a short socket send. Both `fileWrite` and `fileWriteAll` submit the same
`AsyncFileWrite` request for the entire span. A backend can report an incomplete write as an error.
`fileReadExact` repeats reads and returns `UnexpectedEndOfFile` with the partial span if EOF arrives early.
Use the `At` variants to specify the position explicitly. Buffered file I/O can still block the owner on
backends that perform synchronous filesystem calls.

The bridge currently covers timers, TCP and datagram sockets, files and readiness, file-to-socket transfer, process
exit, and one-shot signal waits. It is not a stream protocol, buffered reader, DNS resolver, or general blocking-call
adapter; framing, buffering, retries, and higher-level protocols remain application or neighboring-library policy.

# Memory and lifetime are part of the API

Normal operation does not allocate a coroutine frame or heap-backed request. That predictability requires several hard
lifetime rules:

- SC::AsyncEventLoop and SC::FiberScheduler must outlive SC::AsyncFiberIO;
- each SC::FiberTask and its SC::FiberStack must remain alive and memory-stable until the task completes;
- descriptors, input spans, receive buffers, and output records must remain valid until their call resumes;
- cross-thread SC::AsyncFiberCommand storage must outlive the bridge and any operation using it.

The request and callback state are stack-local, which is safe specifically because a suspended fiber retains its stack.
Destroying or moving any referenced storage early is a correctness bug, not an operation the bridge copies around.

Capacity is similarly explicit. The application chooses the number and size of fiber stacks and, for worker-pool I/O,
the number of command slots. This makes peak memory visible, but it also means exhaustion is possible and must be
designed for.

# Worker threads and the event-loop owner

SC::AsyncEventLoop remains owner-thread-affine. A fiber may nevertheless resume on a worker thread. In that case the
bridge queues the request's start or stop procedure in caller-provided SC::AsyncFiberCommand storage, wakes the owner,
and waits for the owner to execute it.

The source-backed worker-pool example shows the division of responsibilities:

@snippet Examples/FibersDemo/FibersDemo.cpp AsyncFibersWorkerPoolSnippet

Construct the bridge on the event-loop owner. Only that thread calls `runOwnerUntilComplete()` while workers
execute fibers. Provide command storage whenever a task can run off the owner thread. A worker posting an I/O start gets
`CommandStorageEmpty` for zero slots or `CommandQueueFull` when all slots are occupied. A worker stopping an active
request waits cooperatively for space and retries when the owner pops a command. Size the queue for the expected
concurrency. A scheduler driven entirely on the owner needs no command slots.

All `run*`, `runOwner*`, and `cancelAll()` methods are event-loop-owner calls. Every I/O operation method, including a
zero-length fast path, must be called by a currently running fiber of the bridge's scheduler. The bridge rejects an
operation before creating pending state or starting an `AsyncRequest` when that fiber context is absent; this keeps its
stack-local request and callback state valid for the entire suspension.

# Cancellation and shutdown

Cancellation is cooperative. SC::FiberScheduler::requestCancel wakes an interruptible fiber wait; the bridge stops the
underlying request when necessary and resumes the call with an error `Result`. SC::AsyncFiberIO::cancelAll asks the
scheduler to cancel all active fibers. Their pending bridge operations are then stopped through the same cooperative
path; callback-style requests sharing the event loop are not selected by this call.

Completion can win a race with cancellation. The call returns only after the owner has finished using the request
and its callbacks. Cancellation cannot undo bytes already transferred.

Stop submitting new work before shutdown. Request cancellation if needed, then keep driving `runUntilComplete()`
or `runOwnerUntilComplete()` until the tasks and commands drain. Join any workers and check task results separately.
A loop error alone does not establish that the bridge has drained. Keep all borrowed state alive through recovery.
Destroy the bridge before releasing its storage and close the event loop after its users finish.

`AsyncFiberIO` is a non-copyable, non-movable borrowed wrapper. The scheduler, event loop, command storage, operation
buffers, and descriptors must outlive every operation that uses them. Destroying the wrapper with a pending operation
or queued owner-thread command is a programming error diagnosed by a release assertion. Command exhaustion is a normal
bounded-capacity error: it does not consume a slot permanently, and the same wrapper remains usable after the owner
drains previously queued work.

# Choosing between the neighboring libraries

Use [Async](@ref library_async) directly when callbacks fit the state machine, minimizing per-operation stack memory and
making every suspension point explicit. Add `AsyncFibers` when a workflow is easier to express as nested ordinary calls
or must suspend through existing call layers. Each concurrent fiber then needs its own explicitly sized stack.

[Await](@ref library_await) offers another sequential syntax over the same `AsyncEventLoop`. It uses C++20 `co_await`
and allocator-backed coroutine frames; `AsyncFibers` uses stackful switching and caller-provided stacks. Await generally
fits code designed around coroutines. AsyncFibers fits code that needs to suspend through ordinary non-coroutine helper
functions, at the cost of coarser stack reservations and explicit stack lifetimes.

[Fibers](@ref library_fibers) remains the scheduling and synchronization layer. It is useful without I/O, while
`AsyncFibers` is specifically the adapter from its tasks to `Async`. Neither library turns arbitrary blocking system
calls into cooperative waits.

# Status and practical limits

🟨 MVP

The concrete `AsyncFiberIO` bridge covers owner-driven and worker-pool waits on macOS, Linux and Windows.
Qualification used ARM64 on all three. The core includes timers, TCP accept/connect/send/receive, UDP,
file reads and writes with explicit offsets, bounded command posting, cooperative cancellation and draining.
Rebuild callers against matching headers when updating the bridge.

Readiness, file-to-socket transfer, process and signal helpers follow the selected Async backend and remain
outside this baseline. BSD ports and the thread-pinned Fil-C prototype remain experimental. DNS, stream
buffering and a backend-neutral facade are outside the current API.

For the exact operation list and result fields, see [SC::AsyncFiberIO](@ref SC::AsyncFiberIO) and the
[AsyncFibers module](@ref group_async_fibers). `Examples/FibersDemo` is the smallest end-to-end example;
`Tests/Libraries/AsyncFibers/AsyncFibersTest.cpp` contains the edge cases.

# Blog

Development notes and design changes are recorded in the project updates:

- [July 2026 Update](https://pagghiu.github.io/site/blog/2026-07-31-SaneCppLibrariesUpdate.html)
- [September 2026 Update](https://pagghiu.github.io/site/blog/2026-09-30-SaneCppLibrariesUpdate.html)
- [October 2026 Update](https://pagghiu.github.io/site/blog/2026-10-31-SaneCppLibrariesUpdate.html)
- [November 2026 Update](https://pagghiu.github.io/site/blog/2026-11-30-SaneCppLibrariesUpdate.html)

# Roadmap

- Add DNS or stream helpers only when concrete consumers establish the right ownership and buffering model.
- Continue stress-testing cancellation, shutdown, and command-capacity races.
- Consider a backend-neutral fiber I/O facade only after a second real backend exists.

# Statistics
LOC counts exclude comments. Library counts files physically under `Libraries/AsyncFibers`.
Single File counts
`SaneCppAsyncFibers.h`.
Standalone counts `SaneCppAsyncFibersStandalone.h` and intentionally includes dependency
payloads.

| Metric      | Header | Source | Sum   |
|-------------|--------|--------|-------|
| Library     | 209		| 790		| 999	|
| Single File | 926		| 946		| 1872	|
| Standalone  | 12184		| 25781		| 37965	|
