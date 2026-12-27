# Minimum design specification: Roadrunner 0.1.0

| | |
|---|---|
| Identifier | GH-ROADRUNNER-001 |
| Date | 2026-12-22 |
| Stakes | Moderate: public, and it speaks upon the soundness of others' work |
| Language | C++17; Python 3 for the tests alone |
| Audited by a human | Not yet |

## Purpose

To judge AnTT's exported proofs by a program that shares no code with AnTT, so
that an error in the one may be exposed by the other.

## Requirements

| No. | Requirement | Evidence |
|---|---|---|
| R1 | No item is `verified` unless every rule used is implemented here and all that it mentions is verified | `partial` in `tests/check.py` |
| R2 | An ill-typed item within the fragment is refused, though its digests be true | `unlawful` |
| R3 | A departure from the format is reported as malformed | `malformed` |
| R4 | No input crashes the program or runs without bound | `hostile`; `make check-sanitized` |
| R5 | A partial result cannot be mistaken for success | exit status 3 |
| R6 | The sample that Rattle publishes is read whole | `genuine` |

## Decisions

- **A line, not a circle.** Checkers that vouch for one another in a ring prove
  nothing; this one answers to a human reader, and is kept short for that reason.
- **It never repairs.** A disagreement shows that something is wrong, not which
  party is wrong. The remedy is a person's to choose.
- **Deferral over approximation.** A form not understood is never passed over.
- **C++**, for its difference from AnTT's Rust, and the firm's balance of
  languages.
- **The tests' writer is separate**, in another language, so that a misreading of
  the format must be made twice to go unseen.

## Limits

2,000,000 steps to an item, and 5,000 levels of nesting, both by default; the
first may be set. Beyond either an item is deferred, or a file refused.

## Known hazards

- The checker and the checked were drafted by models of one maker.
- No whole library has yet been audited; the fragment is exercised chiefly by
  tests of our own making.

## Next

1. Export `std` upon a capable machine, and audit it.
2. Human review of `src/`.
3. Eliminators and the derivation of data declarations.
4. Paths.
