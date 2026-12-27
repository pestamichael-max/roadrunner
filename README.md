# Roadrunner

**A second opinion upon Rattle's proofs.** The roadrunner is a bird that eats
rattlesnakes.

[Rattle](https://github.com/anthropics/rattle) is Anthropic's language for
machine-checked programs, and AnTT is the proof assistant beneath it. AnTT can
write its finished proofs to a file, that programs outside it may examine them.
Roadrunner is such a program: a small auditor in C++17, with no dependency but
the standard library, which reads that file and judges what it understands.

It is early, and it is partial. **It does not verify Rattle.** What it declines
to judge, it says that it has not judged.

## What it does

1. **It recomputes every digest**, and refuses a file altered beneath them.
2. **It holds the file to the published format**: scope, references, levels,
   canonical sharing, and the list of what each item rests upon.
3. **It type-checks a fragment afresh**: functions, universes, records,
   definitions, and the formation and point constructors of data types.

Each item receives one of five verdicts.

| verdict | meaning |
|---|---|
| `verified` | checked here, as is everything that it rests upon |
| `conditional` | checked here, but it rests upon something that was not |
| `deferred` | not judged: beyond the fragment, or beyond a limit |
| `assumed` | an axiom |
| `REFUSED` | found to be ill typed |

The exit status is 0 only if *every* item is verified, 1 if any is refused, 2 if
the file is unreadable or malformed, and 3 if nothing was refused but something
remains unjudged.

## What it has shown thus far

Upon the sample export that Rattle publishes for authors of readers (16 items),
all 27 digests agree; 3 items are verified, 3 conditional, 10 deferred, and none
refused. It has **not yet been run upon Rattle's standard library**, nor upon any
proof of a Rattle program. Reports of such runs are welcome.

## What it cannot do

- **Paths, and every other cubical form, are deferred.** Since AnTT states its
  equations as paths, most of its theorems lie beyond this version.
- **Eliminators are deferred**, and the derived rules of data declarations are
  not derived again; hence whatever uses a data type is at best conditional.
- **It believes what no digest covers**: that the file came from the session it
  claims, and that each name belongs to the item beside it. See "What is
  believed" in Rattle's `antt/docs/export-format.md`.
- **It cannot tell whether a theorem says what its author meant.** That is the
  reader's office.
- A refusal is a reason to look, not a proof of a fault in AnTT. The fault may be
  ours.

## Whose work this is

Griswold & Hamilton directs and audits it. The first version was drafted by
Claude, which is made by Anthropic, as Rattle is. It was written from Rattle's
published pages, without consulting the source of AnTT's kernels; but the two may
yet share a blind spot, and the reader should weigh its independence accordingly.
Human review of the four files in `src/` is the contribution we value most.

AnTT itself ships two kernels. Its authors report a machine-checked soundness
proof for the slower, stated in `antt/docs/kernel/proved.md`; at the commit named
below, that proof was unpublished.

## Building and use

    make
    make check
    ./roadrunner FILE

To obtain a FILE, build Rattle's own exporter, from the folder `antt` of its
repository (this step is taken from its documentation, and we have not yet run
it ourselves):

    cargo run --release -p antt-export -- -o ~/std.export lib/src

## Contributing

Issues and changes are open to all. The most useful are, in order:

1. a file that Roadrunner calls `verified` and ought not to: the gravest fault;
2. a review of `src/kernel.cc`;
3. a genuine export that it refuses or calls malformed;
4. eliminators, then paths.

Every rule added to the kernel must bring a test that fails without it. Code
follows the GNU Coding Standards in its layout.

## Sources and license

Written against Rattle at commit `3237c1496bb7566637d2bacf51c67d8c984d4e56`:
`antt/docs/export-format.md` for the format, `antt/docs/kernel/core.md` for the
rules. The digest follows NIST FIPS 180-4. Licensed under Apache-2.0; see
`LICENSE` and `NOTICE`. Not affiliated with Anthropic.
