@page library_async_fibers AsyncFibers

@brief 🟨 Wait for sockets, files and timers inside ordinary C++ functions

Suppose you want to copy a large file while your program keeps responding to other requests. The copy itself
is easy to describe. Read a chunk, write it, advance the offset and repeat. The tricky part is letting other
work run while you wait, then picking up the loop with the right buffer and offset.

AsyncFibers lets you keep that loop. A **fiber** is a task with its own call stack. When a read is pending, the fiber can
pause inside the read call. The event loop handles other work. Once the data is ready, the fiber resumes and
the next line of C++ can use the bytes it received.

The core is MVP on macOS, Linux and Windows. Each concurrent task needs a stack, and you decide how much
storage to set aside. You can start with one thread.

[Download SaneCppAsyncFibers.h](https://github.com/Pagghiu/SaneCppLibraries/releases/latest/download/SaneCppAsyncFibers.h)
and follow the [single-file setup](@ref page_single_file_libs), or try the example in the repository.

[TOC]

# Try a file copy

Run these commands from the repository root. On Windows use `SC.bat` in place of `./SC.sh`.
Choose a fresh destination if you want to keep an existing `_Build/fiber-copy.md`.

```sh
./SC.sh build configure
./SC.sh build compile AsyncFibersFileCopy Debug
./SC.sh build run AsyncFibersFileCopy Debug -- README.md _Build/fiber-copy.md
```

Compare the two files. Then try a source larger than 64 KiB. The same 64 KiB buffer handles the entire
copy, one chunk at a time. Here is the loop from the executable.

@snippet Examples/AsyncFibersFileCopy/AsyncFibersFileCopy.cpp AsyncFibersFileCopyLoop

Follow a single chunk through the loop.

1. `fileReadAt` reads at `copiedBytes`. Its result is a view into the caller's buffer. A short read gives
   you a shorter view.
2. `fileWriteAllAt` takes that view. The fiber can pause again, so the buffer must stay intact until the
   write returns.
3. The loop checks the byte count, advances the offset and reuses the buffer. An empty read without an
   end-of-file indication is an error because another iteration would make no progress.

The example opens both files for nonblocking I/O and associates their descriptors with the event loop.
It checks that the destination is a different file before truncating the same descriptor it checked.
That protects the source even if the two names are links to the same file. **The copy can overwrite an
existing destination.** An I/O error can leave it partially written.

# How a wait works on one thread

Three objects do different jobs.

| Object | Responsibility |
|---|---|
| [FiberScheduler](@ref SC::FiberScheduler) | Chooses which ready task gets the next turn. |
| [AsyncEventLoop](@ref SC::AsyncEventLoop) | Receives I/O and timer completions on its owner thread. |
| [AsyncFiberIO](@ref SC::AsyncFiberIO) | Starts an operation, suspends the calling fiber and makes it ready when the operation finishes. |

Create the loop and the scheduler, then pass both to `AsyncFiberIO`. Construct the bridge on the thread
that drives the loop. Call I/O methods from a fiber running on that scheduler, even for an empty buffer.

For a small example with two waits, run `FibersDemo`.

```sh
./SC.sh build compile FibersDemo Debug
./SC.sh build run FibersDemo Debug
```

Look for `AsyncFibers sleeps completed: 2`. Both tasks call `sleep`. While the first timer is pending, the
second task can start its own timer on the same thread. Each resumes after its own wait and increments
`completed`. The tasks take turns on one thread, so this example needs no lock around the increment.

@snippet Examples/FibersDemo/FibersDemo.cpp AsyncFibersSleepSnippet

Notice the two checks after spawning. `io.runUntilComplete()` drives the scheduler and the event loop.
When it succeeds, the tasks and bridge operations have finished. `group.collectErrors()` tells you whether the tasks succeeded.
For a single task, check `task.result()`. A failed operation can propagate through `SC_TRY` just like a
failure in any other function.

# Choose the right operation

Each call returns an SC::Result. Pass an output record for data such as a byte count or a view of the bytes
received. Keep the underlying storage alive while you use that view.

| Goal | Call | What to check |
|---|---|---|
| Receive available socket data | `receive` | Use the returned span and check `disconnected`. One receive may hold only part of a message. |
| Send a buffer | `send` or `sendAll` | Check the count for `send`. Use `sendAll` to continue after short sends. |
| Read up to a buffer's capacity | `fileRead` | Use the returned span and check `endOfFile`. |
| Fill the entire buffer | `fileReadExact` | Early EOF returns `UnexpectedEndOfFile` with the partial span. |
| Write a file buffer | `fileWrite` or `fileWriteAll` | Both submit the same `AsyncFileWrite` request. A backend can report an incomplete write as an error. |

The file methods ending in `At` take an explicit offset. Opening files and associating descriptors are still
the caller's responsibility. Buffered file operations can block the owner on backends that perform synchronous
filesystem calls. A blocking call in unrelated code also blocks the thread that runs it.

# When to add worker threads

Start with the single-threaded loop for tasks that mostly wait. If a task spends a long time computing between
waits, other tasks on that thread have to wait for it to yield. You can split the calculation into shorter turns
or run the fibers on a worker pool. The event loop stays on its original thread in both cases.

| Who runs the fibers? | What the owner calls | Command storage |
|---|---|---|
| The event-loop owner | `runUntilComplete()` | Can be omitted. |
| A `FiberWorkerPool` | `runOwnerUntilComplete()` | Supply an array of `AsyncFiberCommand` that outlives the bridge. |

For an application with its own main loop, `runOnce` and `runOwnerOnce` can wait for an event. Use
`runNoWait` or `runOwnerNoWait` to poll. Only the owner calls the bridge's `run*` methods or `cancelAll()`.

A worker posts a command to the owner and suspends the fiber. The owner starts or stops the request.
The task can resume on a different worker, so keep its state on the fiber stack or in an object it owns.
Synchronize access to shared state when several workers can update it.

The last part of `FibersDemo` runs one task on a pool of two workers. Notice that the owner drives I/O
**before** joining the workers. Joining first could leave the workers waiting for a timer that nobody services.

@snippet Examples/FibersDemo/FibersDemo.cpp AsyncFibersWorkerPoolSnippet

## What if the command queue fills?

Count the starts and stops that workers might post before the owner can drain the queue. The queue holds
pending commands. Once the owner takes a start command, that slot can be reused while the I/O is still active.

- A new worker request returns `CommandStorageEmpty` if no slots were provided, or `CommandQueueFull` if
  all slots are occupied. Limit submissions or retry after the owner has made progress.
- A worker cancelling an active request waits for space and retries when the owner takes a command.
  Keep the owner running even during shutdown.

# Cancel and shut down safely

The request and callback state live on the suspended fiber's stack. This is why a request can survive a
wait without a separate heap allocation. It is also why you cannot free the stack as soon as you request
cancellation. Completion may win the race, and cancellation cannot undo bytes already transferred.

1. Stop submitting tasks. To cancel one, call `scheduler.requestCancel(task)`. To cancel every active task on
   that scheduler, call `io.cancelAll()` on the owner. This leaves unrelated callback requests on the loop alone.
2. Keep driving the appropriate loop until the tasks and commands drain. A loop error alone does not establish
   that draining finished. During recovery keep tasks, stacks, captures, descriptors, buffers and output records
   at stable addresses.
3. Join any workers and inspect task results. You can release a buffer once its operation has returned and
   nobody needs its contents.
4. Destroy the bridge before releasing the scheduler, command storage or event loop. Close the loop after its
   users finish. Destroying a bridge with outstanding operations or queued commands triggers a release assertion.

# Which library fits?

- Choose [Fibers](@ref library_fibers) for cooperative tasks that only need to coordinate with each other.
- Choose [Async](@ref library_async) when you want to handle completion callbacks directly and avoid a stack
  for each waiting task.
- Choose [Await](@ref library_await) when your code already uses C++20 coroutines and `co_await`.
- Choose `AsyncFibers` when a wait belongs inside an ordinary helper several calls deep and you want to
  preserve that call stack across the wait.

# Dependencies
- Dependencies: [Async](@ref library_async), [Fibers](@ref library_fibers)
- All dependencies: [Async](@ref library_async), [Fibers](@ref library_fibers), [File](@ref library_file), [FileSystem](@ref library_file_system), [Socket](@ref library_socket), [Threading](@ref library_threading)

![Dependency Graph](AsyncFibers.svg)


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
- [December 2026 Update](https://pagghiu.github.io/site/blog/2026-12-31-SaneCppLibrariesUpdate.html)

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
