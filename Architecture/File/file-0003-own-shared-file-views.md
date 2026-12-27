# FILE-0003 - Own shared file views separately from descriptors

Status: Accepted
Date: 2026-12-26

## Context

Two processes exchanging frames need access to the same file contents after closing
their individual descriptors. The mapping lifetime can exceed the descriptor lifetime.

## Decision

FileMapping owns one shared, read/write view of a whole nonempty file. Borrow the
descriptor during map and expose a bounded byte span. Release the view explicitly
with unmap or during destruction. Use MAP_SHARED on POSIX. On Windows close the
section handle after MapViewOfFile, as the view holds its own reference.

## Consequences

The caller chooses the file, sizes it before mapping, coordinates access and keeps
its size fixed until all mappings are gone. File provides no publication protocol
or durability guarantee. A failed unmap retains the view for a retry.

## Validation

FileTest exercises invalid inputs, shared writes after descriptor close, the final
byte of a non-page-sized file, nested ownership, duplicate map and remapping.
