# WIRE-0001 - Validate document migration before replacing the worker

Status: Experimental
Date: 2026-12-31

## Context

An IDE save can leave the panel definition incomplete or change its layout. The browser
must still accept edits during compilation and retain the latest saved values after a change.

## Decision

Keep the loopback HTTP host independent of the panel layout. Compile a snapshot of the
trusted local header in the background. The FTLC plugin derives Sane reflection visitors,
validation and inspector metadata from the same fields. Stable IDs identify binary fields.

After pending browser edits finish, the candidate worker reads the latest binary document
and its embedded schema. The active worker reads the candidate output using the old layout.
Compare that JSON with the current document before activating the new executable.
Keep the active version on compilation failure or a failed comparison.

## Consequences

The host needs no exported plugin symbols. Each committed edit pays for a short-lived
worker. Round-tripping detects lost values but cannot detect a change in meaning when
an ID is reused. Keep IDs stable. Run only trusted local code.

## Confirmation

Run `Extra/Experimental/Wire/run.sh --test` to exercise failed compilation, continued edits,
migration, stale revisions and rejection of destructive changes.
