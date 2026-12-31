# LIVE-0001 - Replace the orbit worker through SC pipes

Status: Experimental
Date: 2026-12-26

## Context

The Live example needs to change native C++ orbit rules without losing the current particle positions.
FTLC 0.4.24 cannot load a newly built shared library. Its Apple runtime lacks the SDKs used by SC's GUI examples.

## Decision

Keep a local host and build successive workers with FTLC. Use SC Process and File pipes for the
worker protocol and SC::HttpAsyncServer for the loopback browser connection. The host controls
simulation time and requests a full snapshot when the simulation has advanced. Give a new worker that snapshot with zero blend and wait for its
first response before retiring the previous process. Use a separate frame for benchmark samples.
The browser draws positions and sends only bounded arithmetic expressions to a restricted parser.

## Consequences

The native code is shared across the tested macOS and Linux targets. Each revision has a process
startup cost. SC::AsyncLoopWork runs compilation and handoff on a dedicated pool thread.
The browser holds the last frame while the event loop continues serving the page and worker info. The in-memory protocol assumes the same native
layout and little-endian representation on both sides. A child process is not a security sandbox.

## Confirmation

Run the Live integration test with the browser closed. Check for byte-identical particle positions
across a replacement, unchanged state after a rejected edit and after benchmarking, and bounded
error for packed coordinates. No FTLC-specific build integration is required in SC's normal targets.
