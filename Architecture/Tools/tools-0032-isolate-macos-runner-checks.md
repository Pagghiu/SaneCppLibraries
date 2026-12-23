# TOOLS-0032 - Isolate macOS Runner Checks

Status: Accepted for trial
Date: 2026-12-23

## Context

GitHub marks a workflow failed if its hosted macOS jobs are cancelled before acquiring a
runner, even when the jobs have `continue-on-error` and the required result gate succeeds.
Posix and Package Cache both encountered this on main after TOOLS-0031.

## Decision

For pushes, scheduled Package Cache runs and manual dispatches, run macOS jobs using
the `ci/macos-worker` ref with an explicit source commit SHA. A Linux controller
on the source commit dispatches the worker, waits for completion and applies the
qualification policy in TOOLS-0031. The worker's native checks attach to its own ref.
Keep the required Posix build check names and propagate all actual job failures.

Keep the worker workflows on a stable ref so Posix and Package Cache share the macOS
cache scope. When changing either workflow, deploy the exact updated workflow file(s)
to `ci/macos-worker` before starting source CI. The controller checks the workflow
blob and worker run's commit before accepting its results. The worker ref carries
workflow files only, and all macOS workloads check out the requested source SHA.

Pull request runs retain direct macOS jobs because fork pull requests receive read-only
GitHub tokens. They retain the existing required gate policy of TOOLS-0031.

## Confirmation

Verify the Linux controller and the commit check rollup with a successful worker, a
worker that starts and fails, and a hosted runner acquisition cancellation. Verify
both workflows with normal package caches and exact source checkouts.
