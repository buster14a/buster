# Deterministic output

The output order belongs to the input, not to a lane or an intern table.
Issue [#153](https://github.com/buster14a/buster/issues/153) applies this rule
to objects and executables. Its diagnostic groups (`diagnostic.c`), preprocessed
text, literal pools and C emission went with the C compile path (#5156); this
page keeps what applies to the link representation, the executable writer and
the foreign linker (and the object writer's, until #5396 deleted it).

## IDs and placed output

`NameId` identifies spellings. It does not set emission order.

The link representation's atom, symbol and fixup arrays are already placed
input ranges. Their indices express that canonical placement, rather than
an arbitrary intern insertion order. Tests permute `NameId`, update all
symbol-name references, rebuild preparation that caches those IDs, and preserve
those ranges. The object tests freeze the reference bytes before any
permutation, for both section modes.

Jobs producing symbols, sections and relocations count, place and fill
canonical ranges before those records reach the writer. Content equality and
hashes can deduplicate; they cannot determine placement.

Foreign resolution keeps hash-partition name IDs for lookup. Its separate
publication permutation orders each name by its first ordinary object symbol:
round, then item in that round's symbol columns (objects in input order and
symbols in symbol-table order). Command-line `-u` records precede the objects.
A name seen only in shared-library references follows all ordinary object
records, in its own first-record order. Unloaded archive index entries do not
publish names or choose output positions.

The winners pass retains the minimum key while it reads each record. The
already checked cumulative global-symbol ordinal represents `(round, item)`
without truncation; ordinary and library-only keys form separate ranges, so
the class does not consume an ordinal bit. A four-byte stable radix sort of
each range orders it. The resulting immutable permutation lives with
`Foreign`; temporary sorting storage is released before conversion, and an
allocation failure rejects the resolution.

Conversion walks that permutation. Lane conversion counts and fills
consecutive ranges of it, retaining hash IDs only for maps and translating a
failure position back to its name. Common atoms, copy-relocation groups and
representatives, linker-generated section-bound groups, and executable/shared
library export lists likewise follow canonical order. This includes placement
that occurs after the initial global symbols have been created.

## Property tests

- `test-object-writer`: both section modes at every lane count, with permuted
  names, compared with bytes captured before permutation, including an empty
  trailing unit.
- `test-executable`: permuted names between writes at different lane counts,
  compared with the original-ID executable and build ID. Existing execution,
  ELF structure and independent linker checks still apply, including static
  PIEs.
- `test-foreign`: dedicated `foreign_order_test.c` coverage varies
  `partition_records` and adds thousands of unused archive-index symbols.
  Original C objects, an assembly entry and a DSO exercise conversion at
  1/2/3/8 lanes. Complete static/PIE bytes, `.symtab`, `.dynsym`, GOT slots
  and execution must agree. Independent symbol-table walks require
  first-record order, and the real driver repeats unused-index/lane changes
  without an environment override. Guarded radix tails, high ordinal bits,
  unsigned IDs above `INT32_MAX` and allocation refusals cover the ordering
  kernel's bounds.

## Integration boundary

link-foreign (#86, #594) resolves, converts and writes on lanes:
`test-foreign` and `test-foreign-corpus` compare its outputs at 1, 2, 3 and 8
lanes. Foreign-input conversion has its own first-record publication order
and partition/ID perturbation property checks in `test-foreign`
([#734](https://github.com/buster14a/buster/issues/734)). Hash partitioning
and lookup IDs do not determine emitted globals, GOT slots or export order.

These checks belong to the stages' normal commands in the shared correctness
inventory, which hosted builds and main/scheduled 9700X correctness runs use.

## Boundary audit #298

Audit pin: `42630114aeb0553c3e2fabfd7fe9bc84b0ce6126`;
[scope and evidence](simd-boundary-audit.md). Shared side consumers at that
pin included
[diagnostics](https://github.com/buster14a/buster/blob/42630114aeb0553c3e2fabfd7fe9bc84b0ce6126/src/buster/compiler/diagnostic.c#L1),
[per-file publication](https://github.com/buster14a/buster/blob/42630114aeb0553c3e2fabfd7fe9bc84b0ce6126/src/buster/compiler/c_files.c#L4)
and [ordered output tests](https://github.com/buster14a/buster/blob/42630114aeb0553c3e2fabfd7fe9bc84b0ce6126/src/buster/compiler/link_order_test.c#L1).
They are actual constraints on every attempted regrouping, not a final sort
that can repair arbitrary semantic reordering.

Native output preserves source/input identity, symbol/atom order and required
init/fini order while lanes complete at different times. Output tests vary
1/2/3/8 lanes and delayed completion; a new handoff must carry its identity and
ownership metadata through any permutation.
