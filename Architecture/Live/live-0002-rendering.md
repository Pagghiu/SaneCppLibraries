# LIVE-0002 - Stream parallel native updates over Sane HTTP

Status: Experimental

## Context

Serial orbit updates alone exceeded the 8.33 ms frame budget at one million particles.
The full standalone HTTP amalgamation pulled in CoreFoundation on macOS, unavailable to FTLC 0.4.24.

## Decision

Compile only the required SC source units directly into the FTLC host, worker and integration client.
Run SC::HttpAsyncServer on SC::AsyncEventLoop with eight loopback connections. Queue up to
16 jobs in arrival order. Only one job may change the simulation at a time. Use SC::AsyncFileRead
for worker replies so a pending frame leaves the event loop free to handle other clients.
Schedule independent particle ranges through SC::ThreadPool. Keep Float32 state in the worker.
Optionally send signed 16-bit coordinates scaled by 4095 and decode in the vertex shader.
Request a full-precision snapshot at zero blend before replacing a worker after packed delivery.

Group seeds once by angle and radius in fixed batches of 25,000. Keep the first batch in
generation order because the glow passes draw a prefix of the vertex buffer. Prepare complete
batches even when the requested population ends inside one. This makes the association between
a seed and its simulation state deterministic across growth and worker replacement.

Bound the number of ordered browser frame slots. Start the next request once the previous response
headers arrive. Fence each measured frame after all WebGL draws and count only observed completions.

## Consequences

A full batch preserves the set of input seeds. A partial batch can favor some angles, and
reordering changes the vertex IDs used for brightness and jitter. Grouping helps when nearby
seeds land in nearby screen tiles. Custom orbit rules can break this locality.

Packing halves transfer volume at the cost of less than 0.000245 coordinate error. Overlap can
increase input latency. HTTP still copies large buffers and opens a connection per request.
The local host only supports bounded requests with known body length. It serves plain HTTP on loopback.
The separate delivery benchmark has its own state. The rendered benchmark advances the live scene.

## Confirmation

Run the native integration test, then compare serial, pooled and packed modes at fixed resolution
in the browser. Record request percentiles and empty animation ticks alongside completed FPS.
