# TOOLS-0031 - Tolerate macOS Runner Unavailability

Status: Accepted for trial
Date: 2026-12-22

Worker isolation revised by [TOOLS-0032](tools-0032-isolate-macos-runner-checks.md).

## Context

Both macOS configurations in Posix run 51188513278 were cancelled before executing any
steps. Linux and Fil-C passed, but the required Posix gates failed. The recurring hosted
runner acquisition problem is tracked in [actions/runner #4833](https://github.com/actions/runner/issues/4833).

## Decision

Allow the macOS workload jobs to continue on error and evaluate their actual job results
in a Linux job. Accept a successful macOS workload or a cancellation with no assigned
runner, no executed steps and GitHub's hosted runner acquisition failure annotation.
Report missing macOS coverage as a warning. Require successful Linux workloads and a
successful macOS result gate under the existing required Posix check names.

All other macOS outcomes, including a failure or timeout after runner assignment,
fail the gate. Use the latest result of each configuration across workflow attempts.

## Consequences

Required checks can pass without macOS coverage during a hosted runner shortage.
The gate requires read access to workflow jobs and check annotations. GitHub controls
the underlying job cancellation and displayed workflow conclusion.

## Confirmation

Verify successful jobs, acquisition cancellations, build failures, started job timeouts,
and re-runs of individual configurations. Confirm hosted workflow and required check
conclusions during the next acquisition failure.
