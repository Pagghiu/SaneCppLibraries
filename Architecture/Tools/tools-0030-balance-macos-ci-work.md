# TOOLS-0030 - Balance macOS CI Work

Status: Accepted for measured trial
Date: 2026-11-30

## Context

The first consolidated Posix run spent 85 seconds executing Debug and 468 seconds executing
Release. Debug waited 711 seconds for a runner and determined when the required gates could run.
With prompt runner assignment, the large difference in execution times would leave one runner idle
while Release continued.

## Decision

Move the required Release build fixtures, package caches, diagnostics, and conditional real-QEMU
check to the runner that executes the shorter Debug suite. Keep the fixture build and tests in
Release mode. Move the fixture timeout allowance with the work, giving the two jobs 60 and
40 minutes respectively. Keep the existing gate names, test configurations, and two macOS
runner assignments.

## Consequences

The new split allows more overlap when both runners start promptly. The queue delay of the job
that runs Debug now also delays the Release fixtures.

## Confirmation

Verify both macOS jobs and all required gates. Compare the two jobs' assignment delays and
execution times separately from the number of cancellations and the full Posix elapsed time.
