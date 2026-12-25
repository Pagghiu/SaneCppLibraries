# JSON-0015 - Gate the external conformance corpus through Package

Status: Accepted
Date: 2026-07-19

## Context

Json needs conformance evidence against JSONTestSuite, but the upstream corpus is third-party data and should not live
in the repository or be downloaded implicitly by ordinary builds. The previous prototype exposed a dedicated
`SC-build` command-line switch, which made build configuration own package acquisition and added Json-specific state to
generic build parameters.

## Decision

Install the pinned JSONTestSuite checkout as an explicit `SC::Package` asset named `json-test-suite`. The package
receipt exports the `test_parsing` directory. `SC-build.cpp` may detect that installed receipt while configuring the
repository `SCTest` project and, when present, add `SC_JSON_TEST_SUITE_ROOT` so the optional Json conformance sections
are compiled.

`SC-build` must not download this corpus, and the public Build CLI must not grow a Json-specific flag for it. CI jobs
that should exercise the corpus install the package before configuring `SCTest`.

## Consequences

Ordinary local builds stay offline and do not compile the corpus sections unless the package was installed first.
Conformance runs become a two-step workflow: install through `SC::Package`, then compile or configure `SCTest`.

The build definition still knows the narrow package name and export required by Json tests. If more libraries need this
pattern, promote a general installed-package lookup only after coordinating with the Package owner.

## Confirmation

- `SC-build` has no `--json-test-suite` option and no Json-specific field in `Build::Parameters`.
- `SC::Package` lists `json-test-suite` as an asset and exposes `json-test-suite.test-parsing`.
- Configuring `SCTest` with an installed `json-test-suite` receipt emits `SC_JSON_TEST_SUITE_ROOT`.
- CI installs `json-test-suite` before configuring `SCTest`.
