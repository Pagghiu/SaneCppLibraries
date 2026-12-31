# LIVE-0003 - Compare ordered WebSocket and HTTP frame delivery

Status: Experimental

## Context

At two million points the Int16 display stream alone needs 960 MB/s for 120 updates/s.
A persistent connection may reduce request overhead. Browser buffering and GPU work can also
limit throughput, so the comparison uses fresh frames completed by WebGL.

## Decision

Keep ordinary editing and delivery samples on loopback HTTP. During a WebSocket rendering run,
upgrade a single same-origin GET on /stream using SC::HttpWebSocketHandshake and its self-contained
provider. The optional Apple provider requires CommonCrypto headers. Use SC::HttpWebSocketConnectionPump
and SC::HttpWebSocketMessageAssembler to parse bounded client messages. Each text message has
the same count, time delta and mode as an HTTP frame request.

Use SC::HttpWebSocketFrameWriter to emit a binary response with a four-byte worker round-trip
time followed by the same native payload used for HTTP. Queue the prefix and payload as separate
SC::AsyncBufferView writes on the connection stream. The next update may use a free slot
while the socket drains. Keep the prefix and payload alive together. Fetch
a full snapshot before worker replacement because streaming bypasses the host's normal live buffer.

## Consequences

Concurrent clients share one simulation. The browser closes the stream after a run and
resumes HTTP. Ordered browser slots bound outstanding requests. More slots trade latency and
memory for potential throughput. HTTP waits for headers before starting the next request.
WebSocket can send consecutive requests immediately. This compares the two implementations
including their scheduling and browser costs, without isolating protocol overhead.

## Confirmation

The native test pipelines packed and Float32 requests on one upgraded socket, checks their
counts and coordinates against frozen HTTP responses, then swaps the worker. Use matching
scene, drawing buffer, slot count, update mode and sprite style for browser comparisons.
