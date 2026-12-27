# PROCESS-0006 - Reuse Process after a synchronous wait

Status: Accepted
Date: 2026-12-26

## Context

A worker supervisor launches a sequence of executables using the same storage. Appending
arguments from successive launches can give a worker an obsolete file path. On Windows,
building the inherited environment can also modify the saved override count.

## Decision

Prepare each command once, before redirecting streams or connecting pipeline stages.
Reject a new command while a child awaits a synchronous wait or belongs to a chain.
Reset command storage and release leftover redirections from failed launches. Keep the
configured environment, working directory, options and caller-provided buffers.
On Windows, append inherited entries using local cursors into the environment buffer.

## Consequences

A successful synchronous wait retires the native handle and retains the exit status and PID.
Asynchronous observers receive the handle independently and cannot mark the Process reusable.
Use a fresh Process for those launches.

## Validation

ProcessTest captures successive commands in a small caller buffer, checks rejected launches
and retries through a chain after exhausting the command buffer.
