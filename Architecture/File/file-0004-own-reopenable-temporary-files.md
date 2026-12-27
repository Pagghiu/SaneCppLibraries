# FILE-0004 - Own reopenable temporary files

Status: Accepted
Date: 2026-12-27

## Context

A worker must open a shared file by name before its parent can release the name. An early
return during setup can otherwise leave a file behind.

## Decision

TemporaryFile owns one descriptor and its absolute native path in inline StringPath storage.
Require a caller-selected trusted directory. Use mkstemp on POSIX and CREATE_NEW with
FILE_FLAG_DELETE_ON_CLOSE on Windows. The name is a rendezvous point, never a secret.
Callers reopening on Windows opt into delete sharing through FileOpen::shareDelete.

## Consequences

The application decides when its peer is ready. Explicit close reports errors and destruction
provides fallback cleanup. POSIX removes the directory entry immediately on close. Windows
can defer final deletion until the last handle or mapping goes away. Keep the directory
and name under application control until cleanup. POSIX cleanup requires normal unwinding.

## Validation

FileTest reopens the file, maps it, closes the owner, writes through the surviving view and
checks removal after unmapping. It also checks duplicate creation, reuse and scope cleanup.
