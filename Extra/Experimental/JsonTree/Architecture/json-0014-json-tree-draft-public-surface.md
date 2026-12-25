# JSON-0014 - Keep retained editing experimental

Status: Accepted

## Context

The retained model exposes mutable references, node reuse and compaction. These contracts need independent evaluation.

## Decision

Place the tree under `Extra/Experimental/JsonTree` with its own tests and documentation. The Draft Json library
provides the reader and writer. The experiment uses shared internal helpers in one direction and writes retained
numbers through the validated public writer operation. Tree errors and node requirements belong to `ResultJsonTree`.

## Confirmation

Core builds, tests, documentation and single-file distributions work without the experiment. Run `SCJsonTreeTest`
separately to evaluate retained editing.
