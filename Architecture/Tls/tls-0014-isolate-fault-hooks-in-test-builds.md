# TLS-0014 - Isolate Fault Hooks In Test Builds

Status: Accepted for experimental implementation; publication acceptance remains open
Date: 2026-10-15

## Context

TLS fault regressions override provider symbols, inject failures and observe write attempts. The hooks
currently compile into ordinary library builds, including global borrowed test pointers. They are not
part of the public TLS contract and must not affect production connections.

## Decision

Compile the helpers, their state, private access and injection/observation call sites only when
`SC_TLS_ENABLE_TEST_HOOKS=1`. The default is disabled. Enable it for the complete SCTest target only,
not examples, ordinary consumers or standalone amalgamation targets. Use the same definition for all
translation units in a test binary. Do not add runtime controls or change provider behavior when disabled.

This gate does not establish lifetime or concurrency safety when hooks are enabled. Tests must still
retire borrowed observation pointers and provider overrides before their owners are reclaimed. Keep
those regressions and the Apple ownership acceptance work as separate requirements.

## Confirmation

Compile and run the enabled test target in Debug and Release. Compile ordinary and amalgamated builds
on each platform; inspect their symbols and preprocessed implementation to prove the hook functions,
borrowed globals and Schannel injection flags are absent. Confirm enabled tests still contain and
exercise the intended fault paths. Record exact-candidate results in the ignored release plan.

Ordinary macOS, Linux and Windows object/preprocessor checks confirm the disabled boundary. The
enabled macOS and Windows Debug/Release suites pass, and Linux's enabled TLS suite plus explicit
OpenSSL missing-symbol regressions pass. A Linux full-suite HTTP timeout remains unexplained;
an instrumented diagnostic run passing does not resolve it. Do not treat this build isolation decision
as release acceptance or as proof that enabled test-pointer lifetimes are safe.

## Consequences

Production TLS has no fault-injection entry points or borrowed test state. Repository test builds
retain deterministic provider-failure coverage. Enabling this internal test-only switch is not a
supported deployment configuration or a publication/security acceptance event.
