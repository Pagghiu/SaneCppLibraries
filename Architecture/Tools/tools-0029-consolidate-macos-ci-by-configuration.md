# TOOLS-0029 - Consolidate macOS CI by Configuration

Status: Accepted
Date: 2026-11-30

Fixture placement revised by [TOOLS-0030](tools-0030-balance-macos-ci-work.md).
Runner acquisition failure policy revised by [TOOLS-0031](tools-0031-tolerate-macos-runner-unavailability.md).

## Context

Two consecutive development pushes lost two of their five macOS workload jobs before runner
assignment. Different jobs were affected in each run. The aggregate Posix gate failed both runs.
The later run's three assigned macOS jobs ran serially, and the runner data do not establish why
the remaining jobs stayed unassigned.

## Decision

Use two macOS ARM64 workload jobs. Debug runs native core and auxiliary checks. Release runs
Xcode core, auxiliary checks, and the existing build fixtures, including the conditional real-QEMU
check. Each job shares checkout and build-tool setup across its steps. Keep the combined timeout
budgets of 40 minutes for Debug and 60 minutes for Release.

Keep the existing `build` check names and require both the Linux and macOS workload matrices to
succeed. Run the macOS configurations independently of one another and isolate them from Ubuntu
matrix cancellation. Give each pull request its own Posix concurrency group and each push,
scheduled run, or manual dispatch its own group.

## Consequences

Release runs its coverage sequentially on one runner. When all five old jobs could start promptly,
this may increase elapsed time. A failing step skips later ordinary steps in its configuration and
still fails the required gate. A failure in one macOS configuration leaves the other eligible to finish.

## Confirmation

Compare the per-configuration commands, cache identities, artifact contents, and required checks
with the previous workflow. Compare hosted runner assignment delay, unassigned cancellations,
time on runners, and whole-run elapsed time separately. Review any Release slowdown before
reconsidering required fixture coverage.
