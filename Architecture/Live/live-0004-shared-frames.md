# LIVE-0004 - Share worker output and rasterize particle density

Status: Experimental

## Context

Three million packed positions occupy 12 MB per update. At 120 Hz, the worker pipe and
browser connection would each carry 1.44 GB/s of payload. A faster pipe alone cannot reduce
the number of vertices or browser copies.

## Decision

Keep the command pipe and use its reply to signal completion. For the shared modes, the host
creates a private temporary file, sizes it with SC::FileDescriptor and maps two output slots.
The new worker opens and maps the same file. The host unlinks it after receiving the initial
response. Each worker generation has its own mapping. The slot layout check is confined to
SharedFrames.inl. SC::FileMapping owns each view. FTLC supports file-backed MAP_SHARED on the two tested targets.

The command selects the slot. The worker joins its SC::ThreadPool tasks, publishes the header
and returns eight bytes on the reply pipe. HTTP and WebSocket borrow the selected slot until the
writable stream completes that payload or closes. When both slots are busy, defer dispatch. Wait for
both slots before a build because retiring a worker unmaps its output. The simulation owns full-precision state.
A swap still obtains a Float32 snapshot for the new worker.

Keep individual Int16 point rendering for comparison. Add a separate density renderer. Twelve
tasks each update a disjoint range and deposit particles in private 1024 × 1024 histograms.
A second parallel pass sums disjoint ranges of bins directly into a shared R8 texture. Saturation
at 255 on each task and on the sum gives the same result as saturating the final count. WebGL
maps the texture onto the viewport, colors it and samples its mip levels for glow.

## Consequences

The density path transfers 1 MiB per frame plus headers. It preserves all particle updates but
loses individual sprite appearance, sub-cell detail and counts above 255. Coordinates outside
the half-open square from -2 to 2 on both axes are clipped. The benchmark orbit fits in this
domain. Two packed slots reserve about 32 MB per worker mapping and private histograms about
12 MiB. The mapping is shared only by the two native processes. Browser delivery still copies.
A crash before the initial handshake can leave a temporary file in the build directory.

## Confirmation

Run the Live integration test. Compare frozen positions across HTTP, pipelined WebSocket and
shared slots, then check every density byte against a serial histogram of three million Float32
positions. Verify a replacement after a density request. For throughput, record renderer, browser,
viewport, slot count, actual GPU completions and empty ticks.
