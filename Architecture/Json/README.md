# Json Architecture Decisions

`Libraries/Json` ADRs use the `JSON-NNNN` identifier scope. These decisions apply to the standalone Json library, its reader and writer APIs.

## Decision Log

- [JSON-0001 - Create a standalone Json library separate from SerializationText](json-0001-standalone-json-library.md)
- [JSON-0002 - Make v1 a read-only token document](json-0002-read-only-token-document-v1.md)
- [JSON-0003 - Use caller-owned token and stack storage](json-0003-caller-owned-reader-storage.md)
- [JSON-0004 - Strictly validate JSON while preserving raw source slices](json-0004-strict-validation-raw-slices.md)
- [JSON-0005 - Store tokens as public preorder POD records](json-0005-public-preorder-token-records.md)
- [JSON-0006 - Support incremental parsing over a growing contiguous source prefix](json-0006-growing-prefix-incremental-parser.md)
- [JSON-0007 - Provide an ergonomic path query layer over token traversal](json-0007-path-query-layer.md)
- [JSON-0008 - Split Json into reader, writer, and tree modules](json-0008-reader-writer-tree-modules.md)
- [JSON-0009 - Keep JsonWriter independent from JsonTree](json-0009-writer-independent-from-tree.md)
- [JSON-0011 - Use fixed storage with rollback-safe recovery hooks](json-0011-fixed-storage-rollback-recovery.md)
- [JSON-0015 - Gate the external conformance corpus through Package](json-0015-package-gated-conformance-corpus.md)
- [JSON-0018 - Address special object keys with quoted path segments](json-0018-quoted-path-keys.md)
- [JSON-0019 - Format doubles for exact round trips](json-0019-round-trip-double-format.md)
- [JSON-0020 - Report retry capacity and derive source locations](json-0020-capacity-and-location-diagnostics.md)
