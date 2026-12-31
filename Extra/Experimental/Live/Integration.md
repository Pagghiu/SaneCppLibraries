# How Live uses Sane C++ Libraries

## Requests and generated source

The host borrows request fields from the input buffer with SC::StringView. Header names
use ASCII case-insensitive comparison. Host and Origin values must match the loopback
endpoint exactly. The host copies the current edit into persistent storage before reusing
the input buffer.

Expression.h validates the grammar, parses individual numbers with StringView::parseDouble
and emits new C++ tokens. The format `{:.9e}f` writes a scientific literal with a decimal
point and a float suffix. Only validated tokens enter the worker source.

StringBuilder::formatTo reserves one byte for termination and returns a borrowed UTF-8
view excluding that byte. The host copies small dynamic responses into per-connection storage before queuing writes. This keeps the size limit explicit. SmallString can grow past inline storage.
For native paths, Live uses StringPath with Path::join.

## Worker handoff

The host alternates two workers. After a successful replacement it closes the previous
worker’s input, waits for exit and unmaps the two frame slots. The next edit can launch
that same SC::Process with a new path.

SC::TemporaryFile keeps a name available until the new worker signals
readiness. SC::FileMapping keeps each view alive after the descriptors close. SharedFrames
checks that the view fits one WorkerState and two PackedFrame slots. A command hands a slot to the
worker. Its eight-byte reply tells the host when it can read the slot. The worker uses FileDescriptor::readExact for commands.
The host reactivates SC::AsyncFileRead on the remaining span until it has the complete
reply. A disconnect cancels queued jobs for that client. The host still consumes any reply
already in flight to keep the next command aligned.

SC::AsyncLoopWork prepares the replacement while the active worker continues serving
frames. The event loop records the prepared seed count between frame commands. Those
batches are immutable, so the host can copy them during process startup. A one-byte
readiness signal follows mapping and thread pool initialization in the new worker.

Once ready, the host drains the active frame and both borrowed slots before activation.
It copies any newly prepared batches, the generator cursor and the latest live Float32
positions. A benchmark can prepare more seeds than the current live count. The Restore
command publishes this state to the replacement, which returns an eight-byte header
without advancing time. The old worker remains available until this succeeds.

The first five lines of the build response retain their original meaning. The sixth
reports activation time in milliseconds. Subtracting it from the third line gives
preparation time including startup and waiting for borrowed slots to drain.

## Frame ownership

SC::Span::reinterpret_object exposes a command or frame as bytes. The protocol helpers
bound the view to the active coordinates or the shared acknowledgement. The writable
stream borrows the payload through SC::AsyncBufferView. Its write callback releases
that slot while the next frame may still be queued. On cancellation the stream releases
the buffer first and the close listener recovers any remaining slots for that client.
Worker replacement waits for both slots before unmapping the old view.

## Remaining platform code

SC::FileSystem::Operations::getCurrentWorkingDirectory supplies the working directory.
The launcher uses a POSIX shell. The host reads environment variables and ignores SIGPIPE.
A native Windows launcher and platform-specific startup would need separate validation.

- [Process reuse](../../../Architecture/Process/process-0006-reuse-after-synchronous-wait.md)
- [Shared file views](../../../Architecture/File/file-0003-own-shared-file-views.md)
- [Temporary files](../../../Architecture/File/file-0004-own-reopenable-temporary-files.md)
