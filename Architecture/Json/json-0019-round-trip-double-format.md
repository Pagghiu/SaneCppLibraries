# JSON-0019 - Format Doubles for Exact Round Trips

Status: Accepted
Date: 2026-08-10

## Context

The arithmetic double formatter in the prototype could emit a different value for inputs near the integer precision
boundary. A shortest-decimal implementation would add substantial specialized code or an external dependency. Json
must remain standalone, allocation-free, and small enough to maintain across the supported C runtimes.

## Decision

Write finite doubles in normalized scientific notation with 17 significant decimal digits, trimming trailing
fractional zeroes while retaining a decimal point. Normalize negative zero to `0.0`, use a lowercase exponent without a
plus sign or leading zeroes, and reject NaN and infinity.

Use the C runtime for correctly rounded decimal/binary conversion. The writer parses the returned digits and emits
punctuation and the exponent itself; the reader converts a bounded integer-plus-exponent lexeme. Locale-specific decimal
separators therefore do not enter either conversion. Require emitted values to compare equal after parsing through
`JsonDocument::asDouble`.

On NetBSD ARM64 a thread may start in flush-to-zero mode. A subnormal can then compare equal to zero
before formatting, and the runtime can parse its decimal representation as zero. Use the standard
floating-point environment during conversion on that target and restore the caller's environment on
exit. Verify subnormal round trips by comparing their stored bytes.

The reader retains 768 significant digits, enough to represent every binary64 rounding midpoint exactly. A nonzero
tail beyond that limit adds one digit to distinguish a value above the midpoint from an exact tie.

## Consequences

Output is valid, normalized, and round-trippable, but not necessarily the shortest equivalent JSON spelling. For
example, `0.1` may be written as `1.0000000000000001e-1`. Integer overloads remain the concise way to write integral
values. Adding a shortest formatter remains unjustified until output size or interoperability measurements show that
the extra implementation burden pays for itself.

## Confirmation

A change preserves this decision when every finite double in the supported range can be written and read back exactly,
non-finite values are rejected, punctuation is locale-independent, and tests cover zero, precision boundaries,
subnormal values, finite range limits, and a deterministic spread of finite bit patterns.

## Related

- [JSON-0009 - Keep JsonWriter independent from JsonTree](json-0009-writer-independent-from-tree.md)
- [JSON-0013 - Store JsonTree numbers as one raw JSON number representation](../../Extra/Experimental/JsonTree/Architecture/json-0013-unified-tree-number-representation.md)
