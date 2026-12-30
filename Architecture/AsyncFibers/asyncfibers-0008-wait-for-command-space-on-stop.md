# ASYNCFIBERS-0008 - Wait for command space on stop

Status: Accepted
Date: 2026-12-30

## Context

A worker can observe a full command queue when cancelling a request that the owner already started.
Returning immediately would invalidate the request on the fiber stack. Waiting for normal completion
can stall shutdown indefinitely when a peer sends no data.

## Decision

Reject new starts on exhaustion with `CommandQueueFull`. For a stop, arm a shared `FiberCounter`
while holding the command lock, release the lock and wait uninterruptibly. The owner wakes waiters
after removing a command. Each waiter rechecks capacity before posting through the same bounded queue.
The owner still resolves completion versus stop and acknowledges the stop before the fiber unwinds.

## Consequences

The bridge needs one additional counter. Recompile consumers that provide its storage. The owner and
workers must keep running through cancellation. There is no FIFO guarantee for competing producers.
Quiesce new producers before shutdown.

## Confirmation

The `cancel with full command queue` test starts a timer, fills the only slot with a second start and
cancels the timer on a worker. Popping the start makes the first task ready to retry. The timer returns
`Cancelled` and the second task succeeds. The separate overflow test verifies failed starts and reuse.

## Related

- [Bounded command posting](asyncfibers-0002-keep-asynceventloop-owner-thread-affine-with-bounded-command-posting.md)
- [Completion-aware cancellation](asyncfibers-0006-keep-cancellation-completion-aware-across-async-stop-races.md)
