# Sane Wire

An experimental single-user instrument panel designer. All native C++ builds use FTLC,
including the compiler extension, the HTTP host and the replaceable document worker.
The browser renders SVG. Orbit 04 is a visual front panel with no audio engine.

## Try it

Tested with FTLC 0.5.9 on Apple Silicon and Ubuntu ARM64. Set `FTLC_SOURCE` to an FTLC Git
checkout (defaults to `$HOME/Developer/Github/ftlc`) and `FTLC` to the matching compiler
(defaults to `_Build/ftlc/ftlc-a64-macos` or `_Build/ftlc/ftlc-a64-linux`).

```sh
Extra/Experimental/Wire/run.sh
```

Open [the local editor](http://127.0.0.1:17890/) and [Panel.h](Panel.h) side by side.

1. Move a control, change its label and choose another color. Inspect the JSON or binary.
2. Inside `Control`, add the following member and save in your IDE.

   ```cpp
   [[wire::id(9), wire::range(0, 360)]] int rotation = 0;
   ```

3. The inspector gains a Rotation slider. Try it on a fader. Give another new integer
   field a unique ID and a range to get a slider automatically. The renderer knows about
   rotation. Other custom fields are editable and serialized but need rendering code to
   affect the SVG.
4. Introduce a syntax error. Check the diagnostics and keep editing the old panel.
   Fix the error and save again. The new build picks up those edits too.
5. Remove rotation after changing it. The round-trip check should reject that migration.
   Restore the member to resume. To intentionally remove a field, first reset all its
   values to their original C++ default.

Keep binary IDs stable and unique within each record. Reordering members is supported.
When renaming a member, keep its original JSON key with a second argument, for example
`[[wire::id(6, "value"), wire::range(0, 100)]] int amount = 50;`.
Keep the existing panel shape and the built-in control keys, types and bounds.
Position uses a nested Vec2. Scale is a float in half-percent steps. Additional sliders
use signed 32-bit integers with ranges.
Only Panel.h is watched. Changes to other files require restarting the launcher.

## How it works

The launcher builds a custom compiler in a private archive of FTLC HEAD. [Plugin.cpp](Plugin.cpp)
generates Sane reflection visitors, field descriptions and range checks from the annotated records.

[Host.cpp](Host.cpp) keeps SC::HttpAsyncServer running on loopback. A 200 ms SC::AsyncLoopTimeout
checks for stable file contents, including atomic IDE saves. SC::AsyncLoopWork and SC::Process
compile an immutable snapshot into a separate candidate executable in the background. Only
trusted local C++ sources are compiled. HTTP accepts document edits and activation requests.

The browser requests activation after pending edits finish. [Worker.cpp](Worker.cpp) uses
SC::SerializationBinary::loadVersionedWithSchema on the latest saved bytes. The old executable
reads the candidate binary and serializes it back to JSON. The host compares that projection
with the prior document before switching executables. This protects existing values, not the
semantics of reused IDs. The server rejects stale schema revisions within a session.

The host starts a short-lived worker synchronously for each completed edit and during handoff.
Compilation failures leave the active executable usable. This is a trusted local experiment
without worker timeouts or crash isolation for arbitrary source changes. Undo history resets
on a successful schema change. Use one tab and one server per port.

Stop with Ctrl+C. A different WIRE_PORT gives a separate panel. The current executable and
panel.bin persist in `_Build/SaneWire/vec2-<port>` alongside previous and previous.bin after a swap.
The nested position uses a fresh preset, separate from the earlier flat x/y layout. Export important
work before cleaning the build tree. The displayed version counts builds within the host session.

## Integration test

Run `Extra/Experimental/Wire/run.sh --test` with curl installed. This uses a fresh directory
and a private header on port 17896 by default. It checks compiler failure, continued editing,
range rejection, migration with a new default, stale writes and destructive field removal.
