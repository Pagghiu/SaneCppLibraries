# HTTPCLIENT-0011 - Publish final headers and finish workers before reuse

Status: Accepted
Date: 2026-12-29

## Context

The poll queue contains event descriptors. A head event refers to one caller-owned response.
A later status block cannot safely replace its headers after publication. A terminal event may
also become visible while its producer still holds native resources.

## Decision

Publish one final origin head. Suppress proxy tunnel headers and informational responses.
When following redirects, retain only the last header block. Never append trailers to a
published head. Deliver late Apple protocol metrics on the polling thread at terminal delivery.

The polling thread joins the Windows or libcurl worker before clearing the in-flight flag and
calling the terminal listener. Only the worker accesses synchronous WinHTTP request and connection
handles. Cancellation requests a stop. Closing wakes blocked producers, waits for backend access
to end and discards queued notifications. The async adapter signals upload shutdown before closing
the core and retains referenced input until that close returns.

## Consequences

The application must keep its storage alive through terminal delivery or close. Backend wake-up
notifications must return promptly, since a worker may be joined by the polling thread.
A native blocking call can delay cancellation until its timeout. Backpressure consumes no extra
SC queue storage. Reusing an operation invalidates the previous response views.

## Confirmation

Exercise a one-slot queue through truncated responses, redirects and ordinary HTTP error statuses.
Check the head inside the listener, verify it remains unchanged after trailers, and restart on
the same operation. Exercise a waiting upload during cancellation and timeout.

## Related

- [HTTPCLIENT-0002 - Poll-driven core](httpclient-0002-make-the-core-api-poll-driven-with-asyncstreams-as-an-adapter.md)
- [HTTPCLIENT-0003 - Operation memory](httpclient-0003-keep-operation-memory-caller-owned-and-view-based.md)
