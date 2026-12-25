# Optional JSONTestSuite tests

This folder contains only the SC test harness. The third-party corpus is not stored in this repository.

Install the upstream [JSONTestSuite](https://github.com/nst/JSONTestSuite) corpus manually through `SC::Package`.
`SC-build.cpp` detects the installed package receipt and compiles these optional sections into `JsonTest`. The
integration pins commit `1ef36fa01286573e846ac449e8683f8833c5b26a`; it does not silently follow upstream changes.

```shell
./SC.sh package install json-test-suite
./SC.sh build compile SCTest Debug
./SC.sh build run SCTest Debug -- --test "JsonTest" --test-section "JSONTestSuite corpus"
./SC.sh build run SCTest Debug -- --test "JsonTest" --test-section "JSONTestSuite incremental split points"
```

Builds without the installed package neither download the corpus nor compile the optional sections.

## Acceptance policy

The harness makes the implementation-defined `i_` cases explicit instead of treating them as a portable pass/fail
oracle.

| JSONTestSuite group | Json policy |
|---|---|
| `y_` (95 cases) | Accept |
| `n_` (188 cases) | Reject |
| `i_number_` (10 cases) | Accept according to Json's current number conversion behavior |
| `i_structure_500_nested_arrays.json` | Accept; caller-provided parser storage is large enough |
| `i_structure_UTF-8_BOM_empty_object.json` | Accept; the incremental parser deliberately skips an initial UTF-8 BOM |
| Remaining `i_` cases (23 cases) | Reject; they contain invalid Unicode or unsupported encodings |

The corpus section checks all 318 files. The incremental section reparses all 107 accepted files at every possible
input split and compares their complete token graphs with the one-shot result.
