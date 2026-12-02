# TLS-0029 - Limit the Draft to implemented transports

Status: Accepted
Date: 2026-12-13

## Context

The kernel TLS handoff always failed. Its options and capability probes made callers
handle a path no provider could use. Network.framework moved to Extra while the Draft
still exposed the experiment's errors.

## Decision

Remove the handoff API and its tests before the first release. Keep TLS records in
the existing provider paths. Remove the corresponding errors and move Network.framework
errors to the prototype. Reserve their numeric values in the original Result categories.
The Draft formatters report unknown errors for those gaps. Retain every other code,
including historical failures that current providers no longer emit.

Each library lists its error names, explicit values and messages once in an internal
`.def.inl` file. The enum ignores the message argument. Only the optional formatter
expands it. Both single-file generators expand definition lists at every inclusion.

Select a complete operations table on successful backend load. A connection holds the
backend alive through native resource release. The common close path then resets the
connection and releases the borrow. Provider methods can rely on the selected backend.

## Consequences

Callers of the pre-release acceleration API must remove those options and calls.
Rebuild callers because the layout changed. Future handoff proposals need an actual
provider and tests covering the transition with pending records.
