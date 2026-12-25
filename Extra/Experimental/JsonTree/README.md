# JsonTree

Experimental retained editing on top of Json. Compile `JsonTree.cpp` alongside the core Json sources and include
`JsonTree.h`. The experiment uses private Json helpers for conversion and path handling. Its public operations
return `ResultJsonTree`, which carries node capacity and forwards reader and writer errors.

## Evaluation

From the repository root, run the dedicated target for both configurations.

```sh
./SC.sh build compile SCJsonTreeTest Debug
./SC.sh build run SCJsonTreeTest Debug
./SC.sh build compile SCJsonTreeTest Release
./SC.sh build run SCJsonTreeTest Release
```

The tests cover import, editing, reference invalidation, storage recovery, string compaction and writing.

## Edit: `JsonTree`

The tree is the retained option. It copies keys and strings, stores numbers as validated JSON number text, preserves
member order and duplicates, and writes through `JsonWriter`.

```cpp
const char source[] = "{\"name\":\"Ada\",\"active\":true}";

JsonToken       tokens[8];
JsonParserStack parserStack[4];
JsonDocument    document;
SC_TRY(JsonDocument::parse(source, tokens, parserStack, document));

JsonTreeNode  nodes[8];
char          strings[64];
JsonTreeStack treeStack[4];
JsonTree      tree;
SC_TRY(tree.init(nodes, strings));
SC_TRY(tree.import(document, treeStack));

JsonValueRef root;
SC_TRY(tree.root(root));
SC_TRY(tree.setMember(root, "name", JsonValue::string("Grace")));

char            output[64];
JsonWriterStack writerStack[4];
JsonWriter      writer;
SC_TRY(writer.init(output, writerStack));
SC_TRY(tree.writeJson(writer, treeStack));
```

Key behavior:

- `JsonValue` factories describe root values, object members, array elements, and replacements;
- `setMember` replaces the first matching key or appends; `appendMember` always appends;
- arrays support append, insert, replace, and remove;
- failed placement operations leave the logical tree unchanged;
- `moveNodeStorage`, `moveStringStorage`, and `moveStorage` adopt larger spans while preserving live references;
- removals can leave dead string bytes; `compactStrings` reclaims them;

`JsonValueRef` remains valid across storage moves and string compaction. Removal, node reuse, replacement, and
`clear` invalidate affected references. Spans returned by `key`, `asString`, and `rawNumber` must be reacquired after
string storage moves or compaction.

`import` preflights exact node, string, and nesting requirements before replacing the destination. Capacity failure
leaves the existing tree and its references unchanged, so callers can move larger storage and retry.


See the [design decisions](Architecture/README.md).
