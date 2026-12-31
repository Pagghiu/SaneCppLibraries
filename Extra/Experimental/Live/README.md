# Sane C++ Live

Edit an orbit in the browser, compile it into a new native executable and continue with the same particles.
The four scenes use procedural orbits and smooth interpolation, not a gravitational N-body solver.

## Run locally

Use FTLC on macOS or Linux. The integration test passed with FTLC 0.5.9 on both ARM64 targets.
From the repository root, run

```sh
FTLC=/absolute/path/to/ftlc Extra/Experimental/Live/run.sh
```

With FTLC on PATH or a matching release in `_Build/ftlc`, just run `Extra/Experimental/Live/run.sh`.
Open [127.0.0.1:7843](http://127.0.0.1:7843/) in one tab. Stop with Ctrl+C in the launcher terminal.
The POSIX shell launcher invokes FTLC directly on the repository sources. No generated SC headers,
Python or package installs are required. The host builds each new worker with FTLC, C++23, -O3 and
FTLC_NOCACHE=1. Set SC_LIVE_PORT to use another loopback port and a separate build directory.

## Try it

1. Switch from Spiral Galaxy to Rose Nebula. Watch the worker number and the compile and handoff times.
2. Change the radius to `0.75 * cos(5 * a + t * 0.4) + 0.15 * r` and the angle to `a + 0.15 * t`.
   Choose **Compile & swap**. Try changing 5 to 9, then try an incomplete expression.
3. Drag to rotate, scroll to zoom, or use the pause, restart and focus buttons. On a narrow screen,
   scroll down to reach the editor and runtime panel. Use a wide window to see them side by side.
4. Choose **Benchmark** → **3M stars preset** → **Run with rendering**. This draws individual
   stars with the original shader, shared Int16 positions, WebSocket and three browser slots.
   Use **3M density preset** to compare grid rendering on the same orbit.

### Presenting Live

At widths of 1000 CSS pixels or more, press **P** to float the editor over the simulation.
The camera rotates slowly while the simulation plays. Drag to take control, or pause with
Space. Press **1–4** outside the editor to compile a scene, or edit the two expressions
and press **Compile & swap**. Escape returns to the ordinary layout. Try Rose Nebula and
change the 5 in the cosine to 9. Each edit launches a new FTLC executable with the
latest positions. Live reports compilation, preparation and the final swap separately.
The current worker keeps streaming during compilation and process startup. The swap
timer covers the final state copy, acknowledgement and retirement of the old worker.

The two fields support decimal literals, arithmetic, parentheses, sin, cos, abs, sqrt and four variables.
The deterministic seeds give each particle a radius r, a random angle a and a spiral angle s.
The host supplies simulation time t in seconds. Only the two expressions are editable. Expression.h
validates tokens and generates the bodies of two assignments in Rule.h. It does not expose a general
C++ compiler endpoint. Non-finite or out-of-range points map to the origin.

## What SC does

- SC::StringView borrows request fields. SC::StringBuilder::formatTo writes metadata and generated
  source into bounded UTF-8 buffers. SC::Path::join builds native paths in SC::StringPath.
- SC::FileDescriptor::readExact reads worker commands. SC::AsyncFileRead collects partial frame replies.
- SC::Process launches FTLC and reuses two workers after synchronous waits. SC::FileDescriptor writes Rule.h.
- SC::PipeDescriptor carries commands and completion notifications. A failed
  expression or compilation leaves the previous worker intact. The browser continues drawing during preparation.
- SC::HttpAsyncServer serves loopback HTTP on SC::AsyncEventLoop. SC::AsyncLoopWork moves
  compilation and worker replacement off the event loop. Clients share one simulation.
- SC::HttpWebSocketHandshake upgrades a same-origin request. SC::HttpWebSocketConnectionPump
  handles incoming frames. SC::AsyncBufferView lets both transports borrow worker output until
  the write completes or the socket closes.
- SC::TemporaryFile owns the backing file. SC::FileMapping maps it in both
  processes. Each worker has its own seeds, full-precision positions and two display slots.
  The host closes the owner after the readiness signal. Shared modes pass an eight-byte
  acknowledgement through the pipe. Pipe mode sends the full payload for comparison.
- SC::ThreadPool schedules 32 ranges across twelve threads for large point updates. Density uses
  twelve private histograms followed by twelve disjoint reduction tasks.
- SC::Time::HighResolutionCounter measures the compiler invocation, handoff and worker update separately.
- The browser uses WebGL 2 for point sprites and additive glow, with a simpler Canvas fallback. JavaScript
  handles controls, benchmarking and presentation. All live orbit positions come from the C++ worker.

## Reading the numbers

Choose **Benchmark**, then select HTTP or WebSocket, 1–4 million particles, a queue depth and a
pipeline. **Original stars** keeps the full shader. **Pixel stars** uses one pixel and simpler
coloring per point, with the same population and glow passes. The density grid has its own shader. Choose **Run with rendering**.
Switch only the transport and repeat to see the last two matching results together. The benchmark
advances the live simulation. It keeps the chosen population and update mode and returns to HTTP
after each run. Keep one tab visible and the window size fixed.
After one second of warmup, the browser counts fresh frames whose WebGL 2 fences signal during the
ten-second measurement interval. Each fence follows the last draw for that frame. The counter excludes
unfinished frames at the cutoff. It cannot verify compositor presentation or physical display scanout.
The ordinary HUD measures submissions. Canvas fallback has no GPU benchmark.

Update includes orbit evaluation, interpolation and either packing or binning. Handoff is host round
trip minus worker time. Transport + queue + browser is the remaining request time through receipt of
the binary data, including scheduling, queueing and browser copies. WebGL submission measures CPU time issuing commands. No GPU timer is
assumed. HTTP starts the next request after receiving headers. WebSocket can immediately send
another command. Both allow two to four slots in simulation order. Requests can overlap, so a request longer than 8.33 ms can still sustain 120 frames per second.

**Delivery only** runs a separate search up to 1,048,576 positions, comparing median request times
at 262,144 before trying larger or smaller batches. It omits rendering and uses separate worker state.

### Three million individual stars at 1080p with FTLC 0.4.28

Select **Supernova**, then **Benchmark** → **3M stars preset**. Set the drawing buffer
to **1920 × 1080** and choose **Run with rendering**. The canvas fits this buffer into the
available space and returns to the window size afterwards. These measurements used the
same orbit, renderer and buffer dimensions in a local capture harness on an Apple M5 Pro
running macOS ARM64. The host and worker used FTLC 0.4.28 with C++23 and -O3.

| Chrome for Testing 159 | Completed / submitted | Completed FPS | Update + encode median | WebGL submission median |
|---|---:|---:|---:|---:|
| Uncapped run 1 | 1499 / 1500 | 149.90 | 4.67 ms | 0.60 ms |
| Uncapped run 2 | 1436 / 1436 | 143.42 | 4.82 ms | 0.70 ms |
| Uncapped run 3 | 1439 / 1441 | 143.90 | 4.91 ms | 0.60 ms |

The median was **143.90 GPU-completed frames/s** with Chrome launched using
`--disable-frame-rate-limit --disable-gpu-vsync` in a separate test profile. The browser
scheduled 191–200 animation callbacks per second, including callbacks without a new frame.
The default Chrome configuration capped callbacks at about 60 Hz. Firefox 162 measured
90.89 and 97.98 FPS with three slots. These rates are specific to this scene and hardware.
The 60 FPS video uses a separate fixed-step render of the native simulation. The table
measures real-time throughput without recording. A separate run with the canvas also
feeding a 60 FPS VP8 recorder completed 1,367 frames in 10.001 seconds (136.69 FPS).

### Three million individual stars with FTLC 0.4.27

On an M5 Pro running macOS ARM64, use the in-app browser with a 908 × 721 drawing buffer.
Compile radius `0.2 + 0.85 * r + 0.5 * sin(t + a)` and angle `a + 0.16 * sin(24 * a * a + t)`,
then run **3M stars preset**. The host and worker use FTLC 0.4.27 at -O3. These three consecutive
runs include the original shader, glow layers and 12 MB of coordinates per frame.
Timing columns show median / p95 in milliseconds.

| Completed FPS | Completed / submitted | Empty ticks | Update + encode | Shared handoff + dispatch | Full request | WebGL submission |
|---:|---:|---:|---:|---:|---:|---:|
| 119.34 | 1194 / 1194 | 6 | 5.02 / 8.07 | 0.02 / 0.08 | 11.00 / 21.10 | 0.50 / 1.10 |
| 119.91 | 1200 / 1200 | 0 | 5.50 / 6.90 | 0.02 / 0.04 | 11.90 / 15.00 | 0.40 / 0.80 |
| 119.92 | 1200 / 1200 | 0 | 5.27 / 5.68 | 0.02 / 0.04 | 10.90 / 12.50 | 0.50 / 1.00 |

Two separate effects mattered in the investigation.

- With the original seed order, setting accepted sockets nonblocking reduced p95 handoff and
  dispatch from 15.03 to 0.03 ms in a paired run. Throughput rose from 85.89 to 88.85 FPS.
  A separate slow HTTP reader held up an unrelated /info request for 1.44 s before the fix.
  The same request completed in 0.73 ms afterwards.
- Grouping seeds by angle and radius once at startup improved locality. In a separate experiment
  with a browser worker receiving WebSocket messages, the grouped version reached 120.00 and
  120.01 FPS around an ungrouped run at 104.22 FPS. The final version uses the original browser
  receive path. It needs neither a browser worker nor delta encoding.

These are results for this orbit and viewport. Expressions that scatter nearby seeds can reduce
the benefit. The order changes which vertex IDs supply each star's color and brightness variation.

### Async host comparison with FTLC 0.4.26

Both hosts ran on the same M5 Pro with macOS ARM64. FTLC built both hosts and all workers
with C++23 and -O3. One foreground in-app browser tab used a 908 × 721 drawing buffer,
WebSocket, three browser slots and shared memory. Each run measured ten seconds after warmup.
All runs used 3,000,000 particles with the same radius and angle expressions listed below.
Host order was async, blocking, async, blocking, blocking, async. The last two pairs ran stars first.

| Host | Renderer | Completed FPS by run | Median FPS | Empty ticks by run |
|---|---|---|---:|---|
| Blocking | Density | 119.93, 119.85, 119.96 | 119.93 | 0, 1, 0 |
| Async | Density | 119.95, 119.95, 119.74 | 119.95 | 0, 0, 2 |
| Blocking | Original stars, Int16 | 92.29, 91.07, 92.09 | 92.09 | 244, 254, 249 |
| Async | Original stars, Int16 | 93.24, 92.48, 90.34 | 92.48 | 219, 244, 261 |

The differences fall within run-to-run variation. Async density completed 3,598 of 3,598
submitted frames. Its median update and encode time ranged from 6.28 to 7.03 ms. The last
run had a full request p95 of 18.60 ms, up from 7.30 and 8.10 ms in the first two runs.

Individual stars require 12 MB per frame. On the async host the median update and encode
took 5.63–6.65 ms, transport including queueing and browser receipt took 15.03–17.09 ms,
and WebGL submission took 4.90–5.10 ms. These stages overlap across frames. The shared
handoff and dispatch median was 0.02 ms, but its p95 reached 10.46–11.06 ms for stars
versus 0.02–0.03 ms on the blocking host. This metric includes event loop scheduling.
The async host can serve other requests while streaming. The runs show no clear FPS gain.

### Earlier blocking host with FTLC 0.4.26 in the in-app browser

M5 Pro, macOS ARM64, 1252 × 721 drawing buffer. All five runs used 3,000,000 particles,
WebSocket, three slots and shared memory. The radius was `0.2 + 0.85 * r + 0.5 * sin(t + a)`
and the angle was `a + 0.16 * sin(24 * a * a + t)`. Rows are in run order. Times show
median / p95 in milliseconds.

| Renderer | Completed FPS | Completed / submitted | Empty ticks | Update + encode | Full request | WebGL submission |
|---|---:|---:|---:|---:|---:|---:|
| Density | 119.73 | 1198 / 1198 | 2 | 6.53 / 6.85 | 7.20 / 7.60 | 0.10 / 0.10 |
| Density | 119.84 | 1199 / 1199 | 1 | 6.66 / 6.98 | 7.30 / 7.80 | 0.10 / 0.10 |
| Density | 119.92 | 1200 / 1200 | 0 | 6.68 / 6.98 | 7.40 / 7.70 | 0.10 / 0.10 |
| Original stars, Int16 | 84.41 | 845 / 847 | 278 | 7.30 / 8.27 | 27.70 / 37.90 | 6.20 / 11.90 |
| Density | 119.43 | 1195 / 1195 | 5 | 6.70 / 8.49 | 7.40 / 22.00 | 0.10 / 0.10 |

The best run completed every frame in 10.006 seconds. Median shared handoff was 0.02 ms
in all five runs. Median transport, queueing and browser receipt took 0.61–0.68 ms for
density and 20.67 ms for individual stars. The different browsers and viewport sizes below
prevent attributing any change from 0.4.24 to the compiler alone.

### Three million particles with shared memory

On the M5 Pro, FTLC 0.4.24, Firefox, 1188 × 729 WebGL drawing buffer, use radius
`0.2 + 0.85 * r + 0.5 * sin(t + a)` and angle `a + 0.16 * sin(24 * a * a + t)`.
The table compares the same Pixel stars shader and Int16 coordinates. Times are medians in ms.

| Transport | Slots | Worker output | Update | Handoff | Full request | Completed FPS |
|---|---:|---|---:|---:|---:|---:|
| HTTP | 3 | Pipe | 5.48 | 1.58 | 15 | 80.89 |
| HTTP | 3 | Shared | 5.41 | 0.01 | 13 | 85.63 |
| WebSocket | 4 | Pipe | 5.62 | 1.73 | 25 | 79.09 |
| WebSocket | 4 | Shared | 5.57 | 0.01 | 23 | 81.55 |

The worker-to-host copy disappears. The browser still receives 12,000,000 bytes of positions per
frame and submits three million individual points. The density renderer instead updates all particles,
bins them into a 1024 × 1024 grid in C++ and sends 1,048,576 bytes plus headers. WebGL colors the
grid and samples mip levels for glow. Counts saturate at 255 per cell. Positions outside [-2, 2)
on either axis are clipped. The benchmark orbit fits in this region. Individual sprite appearance
and sub-cell position are lost, while live Float32 simulation state survives edits.

The final density shader used linear filtering for glow. WebSocket with three browser slots
gave these ten-second runs, in order, at the same drawing buffer size. Each includes the native
update, histogram reduction, transfer, texture upload, mipmap generation and WebGL draw.

| Particles | Completed FPS | Completed / submitted | Empty ticks | Update + binning median / p95 (ms) |
|---:|---:|---:|---:|---:|
| 3,000,000 | 118.84 | 1189 / 1189 | 11 | 6.30 / 6.49 |
| 3,400,000 | 119.78 | 1198 / 1198 | 0 | 7.12 / 7.36 |
| 3,500,000 | 119.05 | 1191 / 1192 | 8 | 7.43 / 8.72 |
| 3,000,000 | 119.85 | 1199 / 1199 | 0 | 6.41 / 6.59 |
| 3,000,000 | 119.95 | 1200 / 1200 | 0 | 6.40 / 6.66 |

The fastest run completed 1,200 frames in 10.004 seconds. At 3.5 million, the p95 native update
alone exceeded the 8.33 ms budget. These short measurements show the range on this machine.
They do not guarantee a locked frame rate across scenes or browsers.

### Earlier HTTP baseline with ten worker threads

Apple M5 Pro, macOS ARM64, FTLC 0.4.24, in-app browser, 1115 × 721 drawing buffer.
Use radius `0.2 + 0.85 * r + 0.5 * sin(t + a)` and angle `a + 0.16 * sin(24 * a * a + t)`.
Times in milliseconds. Each row is one run.

| Points | Pipeline | Completed FPS | Update median | Request median / p95 | Empty ticks |
|---:|---|---:|---:|---:|---:|
| 1,000,000 | Serial Float32 | 57.56 | 13.73 | 20.10 / 21.50 | 624 |
| 1,000,000 | Pool Float32 | 119.92 | 1.90 | 7.40 / 7.70 | 0 |
| 1,000,000 | Pool Int16 | 119.92 | 1.93 | 5.20 / 5.50 | 0 |
| 1,750,000 | Pool Int16 | 119.42 | 3.38 | 8.50 / 10.40 | 5 |
| 2,000,000 | Pool Int16 | 119.92 | 4.08 | 10.20 / 11.00 | 0 |
| 2,000,000 | Pool Int16 | 119.91 | 4.21 | 10.50 / 11.20 | 0 |

At one million packed positions, pipe and dispatch took 0.52 ms and HTTP plus browser took 2.73 ms
at the median. At two million the stream approaches 960 MB/s of payload alone. Timing varies with
system load, browser, viewport and rule. Use one million for repeatable headroom.

### HTTP versus WebSocket with twelve worker threads

Same custom rule, M5 Pro, FTLC and in-app drawing buffer as above. Original stars, Int16,
two slots. Each row is a separate ten-second run. That version of the WebSocket host used one additional
writer thread and alternated buffers. Results include that scheduling difference.

| Points | Transport | Completed FPS | Update median | Request median / p95 | Empty ticks |
|---:|---|---:|---:|---:|---:|
| 2,200,000 | HTTP | 118.19 | 4.27 | 11.50 / 12.80 | 17 |
| 2,200,000 | WebSocket | 118.97 | 4.18 | 8.90 / 14.80 | 7 |
| 2,400,000 | HTTP | 110.78 | 4.45 | 12.00 / 14.50 | 88 |
| 2,400,000 | WebSocket | 114.32 | 4.27 | 9.70 / 16.20 | 52 |

At 2.4 million WebSocket reduced median request time but had a longer tail. WebGL submission
reached 6.90 ms at p95. Either late delivery or a busy renderer can cause missed frames.
Browser choice matters. Firefox at 1188 × 729 with the same two-slot original style reached
108.18 FPS over HTTP and 103.66 over WebSocket at 2.2 million. Re-run both on the target machine.

### Firefox queue depth

With Pixel stars at 1188 × 729, three slots raised WebSocket throughput at 2.2 million from
102.45 to 115.68 FPS. Four slots gave 115.05 FPS. More outstanding requests can absorb uneven
delivery but add memory use and input latency. At 2.1 million and three slots, reversing the
order of the two transports gave these results.

| Points | HTTP FPS | WebSocket FPS | HTTP empty ticks | WebSocket empty ticks |
|---:|---:|---:|---:|---:|
| 2,100,000, WebSocket first | 119.58 | 118.73 | 0 | 0 |
| 2,100,000, HTTP first | 115.67 | 118.65 | 29 | 0 |
| 2,300,000, WebSocket first | 112.97 | 107.78 | 0 | 12 |

An empty tick means there was no new position buffer to draw. Browser tick rate varied, and
a submitted frame may still be waiting for its fence at the end of the run. Even zero empty
ticks does not guarantee 120 completed frames per second.

## Check the prototype

Run `Extra/Experimental/Live/run.sh test` from the repository root. This launches a separate host
on port 17843 by default and builds the native HTTP and WebSocket test client with FTLC. It checks serial and
parallel equivalence, invalid edits, worker replacements, packed precision and isolation of
delivery samples. It also checks four pipelined 3-million-point responses against HTTP byte for
byte, excluding timing metadata. The test requests /info during streaming, disconnects mid-frame and checks recovery.
A serial histogram checks every output cell. Live is separate from SCTest.
Use only in a trusted checkout. The host has no sandbox or worker watchdog. Keep it on loopback.

[Worker handoff](../../../Architecture/Live/live-0001-worker-handoff.md) ·
[Rendering pipeline](../../../Architecture/Live/live-0002-rendering.md) ·
[WebSocket comparison](../../../Architecture/Live/live-0003-websocket.md) ·
[Shared frames](../../../Architecture/Live/live-0004-shared-frames.md) ·
[SC integration](Integration.md)
