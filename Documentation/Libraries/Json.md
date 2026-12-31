@page library_json Json

@brief 🟨 Read and write JSON in caller-owned buffers

[TOC]

Suppose a service sends you a player profile. You need the latest score, a short reply for the scoreboard,
or a way to change the player's name while keeping every other field.

```json
{"name":"Ada","scores":[12,18],"active":true}
```

| What you want to do | Where to start | What you keep in memory |
| --- | --- | --- |
| Read a score | `JsonDocument` | The original bytes and an array of tokens |
| Write a reply | `JsonWriter` | An output buffer and a stack for open objects and arrays |
| Change a name and keep the rest | `JsonTree` (experimental) | A separate copy in node and text buffers |

The core API is 🟨 **MVP** on macOS, Windows and Linux. It covers one-shot reads with `JsonDocument`,
incremental validation with `JsonParser` and output with `JsonWriter`. The reader and writer work
independently and use caller-owned storage. The optional editor in `Extra/Experimental/JsonTree`
remains experimental. For automatic mapping to a reflected C++ type, start with
[Serialization Text](@ref library_serialization_text).

## Limits

- Budget for the entire input, one token per value and a stack entry per level. Incremental parsing
  still retains the complete prefix. Token offsets, lengths and indexes are 32-bit unsigned values.
- Parsing validates number syntax. Conversion happens on demand. For example, `asInt64` rejects
  `18.0` and `18e0` even though both represent 18. An integer outside the target range returns
  `IntegerOverflow`. Keep the raw number when you need its exact spelling.
- Storage layouts may change. Rebuild consumers when updating headers and implementation together.

# Read a value

Include `Includes/SaneCppJson.h`. The examples use names from namespace `SC` inside functions that return
`ResultJson` (or `ResultJsonTree` for the extension). `SC_TRY` returns immediately if an operation fails.

```cpp
const char source[] = R"({"name":"Ada","scores":[12,18],"active":true})";

JsonToken       tokens[6];
JsonParserStack stack[3];
JsonDocument    document;
SC_TRY(JsonDocument::parse(source, tokens, stack, document));

int64_t score = 0;
SC_TRY(document.asInt64("scores[1]", score)); // 18
```

Parsing checks the whole input, even if you only read one field. It accepts a single JSON value in ASCII
or UTF-8. A scalar such as `42` is a complete document. Comments, trailing commas and a second value
after the first are errors.

**Why six tokens and three stack entries?** Each value gets one token. Count the outer object, the name
string, the scores array, its two numbers and the boolean. Each key belongs to its value's token.
The parser counts depth from the root, including the value being read. The object is at depth 1,
the array at depth 2 and each score at depth 3. Adding a score costs one token and no extra stack space.

You can reuse `stack` as soon as parsing finishes. Keep `source` and `tokens` alive and unchanged while
using `document`. Copying a document copies the view. Any raw text you take from it still points into
the original input.

## Read a profile over HTTP

[HttpClientJson](https://github.com/Pagghiu/SaneCppLibraries/tree/main/Examples/HttpClientJson)
uses [HttpClient](@ref library_http_client) to fetch the profile above. Try it offline from the repository root
with Python 3 and the project build tool. On Windows use `SC.bat` in place of `./SC.sh`.

```shell
./SC.sh build configure HttpClientJson
./SC.sh build compile HttpClientJson Debug
python3 Examples/HttpClientJson/test.py Debug
```

The script serves fixed replies on a free loopback port and checks the program's output and exit status.
The first request prints `Second score: 18, active: yes`. To query your own endpoint, run
`./SC.sh build run HttpClientJson Debug -- http://127.0.0.1:8080/profile` with its URL.

The example requires a complete HTTP 200 response. It passes exactly the received UTF-8 bytes to
`JsonDocument::parse`, then calls `asInt64("scores[1]", score)` and `asBool("active", active)`.
A 4096-byte body fits exactly. One extra byte fails the request, so the parser never sees a truncated
profile. The example budgets 64 tokens and eight levels of nesting. It reports capacity failures
separately from malformed JSON, missing fields and invalid values.

## Look up a field or visit every element

Use a path when you know which field you want. Array indexes start at zero.

| Path | Meaning |
| --- | --- |
| `scores[1]` | The second score |
| `players[0].name` | The name of the first player in a list |
| `settings["build.mode"]` | A single key named `build.mode` inside `settings` |
| `scores[{0}]` | Use the first index argument, as in `document.asInt64("scores[{0}]", score, 1)` |

A missing field and a field with the wrong type are different errors. For example, reading `rank`
as an integer returns `PathNotFound` for this profile. Reading `active` as an integer returns
`WrongTokenType`. Use `findPath` to get a token when you need to inspect the type yourself.

Looking up a key or indexing an array takes a linear scan. To count scores above 15, find the array once
and walk its children in order.

```cpp
JsonToken scores;
SC_TRY(document.findPath("scores", scores));
if (scores.type != JsonToken::Array)
    return ResultJson(ResultJson::WrongTokenType, scores.sourceStart);

JsonChildIterator it;
SC_TRY(document.iterate(scores, it));
JsonToken item;
size_t    count = 0;
while (it.next(item))
{
    int64_t points = 0;
    SC_TRY(document.asInt64(item, points));
    if (points > 15)
        ++count;
}
// count == 1
```

The same iterator visits object members in source order. `document.rawKey(item)` gives you the
member's key. If a key occurs twice, iteration visits both entries and `find` returns the first.

## Choose raw or decoded text

For the JSON string `"A\u0064a"`, `document.rawString(token)` gives you the characters `A\u0064a`
without the surrounding quotes. To display the name or pass it to `writer.string`, decode the escapes
first. Otherwise the writer will escape the backslash again.

```cpp
JsonToken name;
SC_TRY(document.findPath("name", name));

char       buffer[64];
StringSpan decoded;
SC_TRY(document.unescapeString(name, buffer, decoded)); // Ada
```

The decoded text lives in `buffer`. For numbers, `document.rawNumber(token)` lets you keep the original
spelling, including trailing zeros and any exponent.

# Write a reply

The scoreboard only needs the name and the latest score. With `decoded` and `score` from above,
write those two fields straight into a buffer. The writer needs one stack entry per open container.
It adds punctuation and escapes keys and strings.

```cpp
char            output[128];
JsonWriterStack writerStack[1];
JsonWriter      writer;
SC_TRY(writer.init(output, writerStack));

SC_TRY(writer.beginObject());
SC_TRY(writer.key("name"));
SC_TRY(writer.string(decoded));
SC_TRY(writer.key("score"));
SC_TRY(writer.int64(score));
SC_TRY(writer.endObject());

StringSpan reply = writer.written();
```

`reply` now points to these bytes in `output`.

```json
{"name":"Ada","score":18}
```

Use the span's length when sending the reply. There is no terminating zero. During construction,
`written()` exposes the prefix so far. Check `isComplete()` before handing off output if different
parts of your program contribute to the same writer.

- For an array, call `beginArray()`, write each value directly and finish with `endArray()`.
- For readable output, call `setPretty()` after initialization. Keep custom indentation and newline
  strings alive until writing finishes.
- To preserve a number such as `1.20`, use `writer.number("1.20")`. It validates the spelling.
  `doubleValue` uses up to 17 significant digits for round trips through `asDouble`. It can produce
  a longer spelling, writes negative zero as `0.0` and rejects NaN and infinity.

# Edit a document with JsonTree (experimental)

Now suppose you need to rename Ada to Grace. Rebuilding the profile field by field would lose any
fields the service adds later. Importing the document into `JsonTree` lets you change just the name.

Include `Extra/Experimental/JsonTree/JsonTree.h` and compile `Extra/Experimental/JsonTree/JsonTree.cpp`
alongside the core Json sources. The extension uses private Json helpers, so keep both at the same
revision. This example starts from the original `document` and uses a fresh writer.

```cpp
JsonTreeNode  nodes[8];
char          strings[128];
JsonTreeStack traversal[4];
JsonTree      tree;
SC_TRY(tree.init(nodes, strings));
SC_TRY(tree.import(document, traversal));

JsonValueRef root;
SC_TRY(tree.root(root));
SC_TRY(tree.setMember(root, "name", JsonValue::string("Grace")));

char            output[128];
JsonWriterStack writerStack[2];
JsonWriter      writer;
SC_TRY(writer.init(output, writerStack));
SC_TRY(tree.writeJson(writer, traversal));
```

The original document still says `Ada`. The new `writer.written()` contains the entire updated profile.

```json
{"name":"Grace","scores":[12,18],"active":true}
```

After import, the tree can outlive the source and tokens. Keep `nodes` and `strings` alive.
You can reuse `traversal` between operations.
The tree stores decoded keys and strings and copies numbers as validated text. It preserves member order,
duplicate keys and number spelling. Whitespace and string escapes can change when you write it back.

## Choose how to edit

| Operation | Effect |
| --- | --- |
| `setMember` | Replace the first matching member or add it if missing |
| `appendMember` | Add a member even if the key already exists |
| `setPath` with `JsonPath_ExistingOnly` | Require the target to exist |
| `setPath` with `JsonPath_CreateLeaf` | Allow a missing final object key under an existing parent |
| `appendElement`, `insertElement`, `setElement`, `removeAt` | Edit array elements by position |

For example, to add a score, use these lines before `writeJson` in the previous example.

```cpp
JsonValueRef scoreArray;
SC_TRY(tree.findPath("scores", scoreArray));
SC_TRY(tree.appendElement(scoreArray, JsonValue::int64(21)));
```

A `JsonValueRef` identifies a node in its tree. Replacing or removing a subtree invalidates references
to the affected nodes. Calling `clear()` invalidates all of them. Live references survive storage moves
and `compactStrings()`, which reclaims text left behind by edits. Fetch spans from `key`, `asString`
and `rawNumber` again after moving or compacting text storage.

# Handle larger inputs and outputs

## When input arrives in pieces

Use `JsonParser` if you want to start validating before all the bytes arrive. Accumulate the bytes in
one contiguous buffer. Each call to `process` takes **everything received so far**. Notice how the
second input below repeats the first four bytes.

@snippet Tests/Libraries/Json/JsonTest.cpp jsonIncrementalParserSnippet

The buffer may move as it grows. Preserve the previous bytes and encoding. Call `finalize` at the
end of the message, then `getDocument`. For example, a chunk ending in `1` might still be the start
of `18`. Only the sender's message boundary tells you when to finish.

## When storage runs out

Keep the result of a call when you want to recover locally. For example, the seven-byte output below
fits the opening bracket or the quoted word `"first"`, but cannot hold both.

@snippet Tests/Libraries/Json/JsonTest.cpp jsonWriterRetrySnippet

The failed `string` call leaves the writer just after `[`. `moveOutput` copies that prefix, so retrying
only the failed call produces `["first",2,false]` without a second opening bracket.

| Failure | How to recover |
| --- | --- |
| Parser runs out of tokens or nesting space | Grow the relevant buffer and parse again from the beginning |
| Writer runs out of output bytes | Call `moveOutput` and retry the failed writer operation |
| Writer runs out of nesting space | Initialize a new writer with a larger stack and start over |
| Tree import runs out of space | Supply larger storage with `moveNodeStorage` or `moveStringStorage`, or enlarge the traversal stack, then retry import |
| `tree.writeJson` fails partway through | Start the export again with a fresh writer because earlier writer calls may have succeeded |

`ResultJson` reports `error` and, when available, `requiredTokens`, `requiredDepth` or `requiredBytes`.
These are minimums for the current failure point. A later operation may need more. For a syntax error,
`offset` is a byte position. Call `result.sourceLocation(source, line, column)` for a one-based line
and column measured in Unicode code points.

On a successful parse, `tokensUsed` and `maxDepthUsed` tell you how much storage this input needed.
For a tree, `JsonTree::estimateImportExact` gives the node and text counts before import. Leave room for
edits. Import checks capacity before replacing the old tree, so a capacity failure preserves its contents
and references. `ResultJsonTree` also reports `requiredNodes` for node storage failures.

# Examples and tests

- `Tests/Libraries/Json/JsonTest.cpp` covers paths, conversions, incremental input and writer recovery.
- `Extra/Experimental/JsonTree/Tests/JsonTreeTest.cpp` exercises editing and reference lifetimes in the
  separate `SCJsonTreeTest` target.
- `Examples/JsonBenchmark/JsonBenchmark.cpp` measures throughput and storage use.

To include the optional JSONTestSuite corpus in `JsonTest`, run these commands from the repository root.

```shell
./SC.sh package install json-test-suite
./SC.sh build compile SCTest Debug
./SC.sh build run SCTest Debug -- --test JsonTest
./SC.sh build run SCTest Debug -- --test JsonFuzzTest
```

The [corpus policy](https://github.com/Pagghiu/SaneCppLibraries/tree/main/Tests/Libraries/Json/JsonTestSuite)
covers all 318 cases, including explicit expectations for implementation-defined inputs. The tests
compare the token graph at every split of the 107 accepted inputs. `JsonFuzzTest` runs without the
package and compares one-shot and incremental parsing on 1024 deterministic byte sequences and
1024 mutations of valid inputs.

# Dependencies

- Dependencies: *(none)*
- All dependencies: *(none)*

![Dependency Graph](Json.svg)

# Blog

- [December 2026 Update](https://pagghiu.github.io/site/blog/2026-12-31-SaneCppLibrariesUpdate.html)

# Statistics
LOC counts exclude comments. Library counts files physically under `Libraries/Json`.
Single File counts
`SaneCppJson.h`.
Standalone counts `SaneCppJsonStandalone.h` and intentionally includes dependency
payloads.

| Metric      | Header | Source | Sum   |
|-------------|--------|--------|-------|
| Library     | 2076		| 910		| 2986	|
| Single File | 2945		| 906		| 3851	|
| Standalone  | 2945		| 906		| 3851	|
