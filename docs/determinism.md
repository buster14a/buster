# Deterministic output

The output order belongs to the input, not to a lane or an intern table.
Issue [#153](https://github.com/buster14a/buster/issues/153) applies this rule
to diagnostics, preprocessed text, literal pools, objects and executables.

## Diagnostic groups

`src/buster/compiler/diagnostic.c` supplies bounded lane buffers. Before a
phase starts, its caller assigns each job its translation-unit ordinal and
its unique source-order job ordinal within that unit. A job has one writer
and its own diagnostic sequence counter; jobs may move between lanes before
they start.

`diagnostic_append` copies a rendered group into the lane's text arena. A
group contains a primary diagnostic and all of its notes, including include
and macro-expansion notes. Its display text is independent of the ordering
key. Rendering while the job still owns its source and arguments avoids
retaining a `va_list`, pointers into temporary argument buffers, or a mutable
preprocessor just to print later. The severity is retained separately.

After all jobs finish, `diagnostic_merge` orders the groups by:

1. Translation-unit ordinal, in command-line input order.
2. Canonical source position within that unit.
3. Job ordinal, for jobs reporting at the same position.
4. Sequence within that job.

Canonical positions must be assigned from the source traversal before
scheduling. A presumed line number from `#line`, a file-cache record number,
an intern ID and the number of a completing job are not source positions.
Notes stay attached to the primary, even if they describe an earlier location.

Two 64-bit keys pack the four full-width 32-bit fields without truncation.
The stable LSD radix sort runs eight byte passes on each key. It takes 16
digits at a time: AVX-512 conflict masks and population counts give each
duplicate digit its rank, and the last copy advances the bucket count once.
Placement uses those ranks and scalar stores, avoiding gathers and scatters.
Inactive tail lanes cannot enter the histogram. The block's digits and ranks
are 64-byte stack lines: the ranks' one 64-byte store, read back four bytes
at a time, split across two lines in some processes and not others, and the
sort ran at 62 ns/key rather than 43 by where the stack fell (#2959).

Counts up to 512 (`BUSTER_DIAGNOSTIC_SMALL_COUNT`) count each record's place
instead (`diagnostic_sort_small`): the records before it in the order, those
of a smaller (source, sequence) and those of equal keys and a smaller index,
which keeps the sort stable. Two permutes take 8 records' sources and
sequences from three registers into columns, with the largest key past the
end, and each record's count runs 8 keys at a time: `<=` on the sequence in
the blocks before its own, `<` after, and its own block's lanes below it
count ties. O(n²/8) compares, branch-free; each record then goes to its place
in the scratch, which `diagnostic_merge` always provides. It replaced an
insertion sort (#2924) whose speed moved with where the compiler put its
loop.

A fatal stops its own job. Further appends from that job return false without
marking the buffer as failed. It does not cancel another job on whichever lane
happens to observe it first. The merge retains the canonical prefix through
the earliest fatal group, including its notes. Earlier jobs must finish;
later results may be discarded. Resource failures are separate: a full record
buffer, exhausted text arena, sequence overflow or failed merge allocation
rejects the whole result before printing. A caller requiring reproducible
resource-limit diagnostics must budget by job, not by whichever jobs share a
lane. `diagnostic_write` reports write failures; the caller owns stream flush
and close errors.

The caller owns record storage and arenas. Each lane writes only its own
buffer. The merger runs after the workers join and uses a separate arena;
both the lane text and the merged records remain alive through printing.

## IDs and placed output

`IdentId` and `NameId` identify spellings. They do not set emission order.
The intern table reserves fixed IDs for keywords and directive/builtin names;
the property tests preserve this API contract and change every other name's
assignment by priming the table with unused names and a reordered vocabulary.

The link representation's atom, symbol and fixup arrays are already placed
input ranges. Their indices express that canonical placement, rather than
an arbitrary intern insertion order. Tests permute `NameId`, update all
symbol-name references, rebuild preparation that caches those IDs, and preserve
those ranges. The object tests freeze the reference bytes before any
permutation, for both section modes.

Literal pooling must first find each value's earliest source use and
place distinct values by that position, with an explicit source-order tie
break. Content equality and hashes can deduplicate; they cannot determine
placement. Jobs producing symbols, sections and relocations likewise count,
place and fill canonical ranges before those records reach the writer. The
generated-program tests cover string-pool bytes and their fixups. The source
programs in `test-check-lanes` and `test-check-units` additionally cover actual
C emission, including each multi-file unit's object compared with its own
standalone compile, across lane counts and changed identifier assignments.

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
each range has exact scalar and vector paths. The resulting immutable
permutation lives with `Foreign`; temporary sorting storage is released before
conversion, and an allocation failure rejects the resolution.

Scalar conversion walks that permutation. Lane conversion counts and fills
consecutive ranges of it, retaining hash IDs only for maps and translating a
failure position back to its name. Common atoms, copy-relocation groups and
representatives, linker-generated section-bound groups, and executable/shared
library export lists likewise follow canonical order. This includes placement
that occurs after the initial global symbols have been created.

## Property tests

- `test-diagnostics`: the sort against its definition (every record once,
  with its keys, ordered by source then sequence, and equal keys in input
  order) on counts 0–319, 504–519 (around the count sort's cutoff) and
  4,095–4,097, every tail ending against a guard
  page, repeated keys, forward/reverse/random orders and high key bits. Lane
  tests compare rendered groups at 1, 2, 3 and 8 lanes with reversed jobs and
  delayed completions. Limits include empty input and record, text and
  merge exhaustion.
- `test-preprocessor`: every built-in fixture is also an independent lane
  job. Both kernel paths, both job orders and 1/2/3/8 lanes must reproduce a
  fixed baseline's `-E` bytes, with and without markers, diagnostic bytes,
  status, warnings, errors and fatal state after reseeding the intern table.
  The test checks that the IDs actually change. This harness uses the callable
  preprocessor; it is not a production multi-file driver or a shared cache.
- `test-object-writer`: both section modes at every lane count, with permuted
  names, compared with bytes captured before permutation, including an empty
  trailing unit.
- `test-executable`, `test-dynamic`, `test-static`: permuted names between
  writes at different lane counts, compared with the original-ID executable
  and build ID. Existing execution, ELF structure and independent linker
  checks still apply, including static PIEs.
- `test-files`: #150's shared file cache, filled on lanes from a walk. Every
  check runs again on 1/2/3/8 lanes with the shared table primed before the
  walk, with unused names and every other name of a first run's table in
  another order, so that the merge finds those and numbers the rest after them.
  Every translation unit's `-E` bytes, with and without markers, diagnostic
  bytes, errors, warnings and stream locations must equal the first run's, each
  ID in its stream and in every cached file's tokens spelled the same. The
  first run's names must all be there, and both those primed and those the walk
  adds must have changed IDs. This covers the tree, the generated spellings,
  the contexts and special paths, and in the workflow the repository's units
  and `--flat src`.
- `test-foreign`: dedicated `foreign_order_test.c` coverage varies
  `partition_records` and adds thousands of unused archive-index symbols.
  Original C objects, an assembly entry and a DSO exercise scalar/vector
  conversion at 1/2/3/8 lanes. Complete static/PIE bytes, `.symtab`, `.dynsym`,
  GOT slots and execution must agree. Independent symbol-table walks require
  first-record order, and the real driver repeats unused-index/lane changes
  without an environment override. Guarded radix tails, high ordinal bits,
  unsigned IDs above `INT32_MAX` and allocation refusals cover the ordering
  kernel's bounds.
- `test-check-lanes`: #151's per-function emission. Each generated and failing
  program is compiled again by the same path with its identifiers' IDs in
  another order (the driver's `--id-order`, below) and emitted on one lane and
  on eight, with `-g`'s rows and unwind tables and without: every object or
  failure must be the first compile's on one lane, byte for byte. The second
  compile's table must have every name of the first, most of them at other IDs.
  Through the driver, four programs' objects and executables by
  `--lanes 8 --id-order N`, by each path, must be `--lanes 1`'s, and run alike,
  and the failing programs' exit statuses and diagnostics too.
- `test-c-testsuite`: the scalar twins' compile of each program runs with
  `--id-order` (the Nth test's from 153 on) and must write the vector path's
  executable, or its diagnostics, byte for byte.
- `test-checker-deferred`: #113's deferred reader, which reads function bodies
  on lanes. Every fixture runs again with the IDs in another order, on 8 lanes
  through each binding resolution: the scalar path, the vector path and the
  deferred reader must still give the same results, column by column, and the
  reader must merge each fixture as before. `test-checker-corpus --id-order N`
  checks a corpus so, which the workflow does for c-testsuite's programs with
  `--deferred 8`.
- `test-check-units`: #152's multi-file driver. Generated programs' objects
  and executables at 1/2/3/8 lanes, by each kernel path, must match their
  one-lane or standalone bytes; debug sections and unwind tables are included.
  The poisoned repeats and debug-object compile also use `--id-order 153`.
  A slow earlier warning, two fatal units and a trailing warning test the
  canonical diagnostic order for syntax checking, objects and linking, by
  both paths at 1/2/3/8 lanes with changed IDs and poisoned arenas. Missing
  nested includes and `-Wfatal-errors` must retain every unit's complete
  notes and summary in input order, even when source-size scheduling runs the
  later fatal first: a fatal suppresses no later unit (#4744). An injected
  type-table reservation failure also
  checks driver-level fatals, which do not set the preprocessor's fatal flag;
  that case runs the reusable driver in a child with its failure target fixed
  before any workers start. Multi-input `-E` is currently sequential; both
  marker modes and kernels must concatenate the valid units' standalone
  output and diagnostics, preserving macro isolation.
- `tests/driver/multicore.c`: the shared correctness suite compiles single-
  and multi-file mixed Tier 1/Tier 0 programs at every available count 1–8.
  Each kernel path has its own one-lane byte reference and must report the
  requested/actual command team and unchanged Tier 1 outcomes, then execute
  against an independent arithmetic result. Every repeat changes identifier
  assignments; multi-file repeats also poison reusable arenas.

The C driver's `--id-order N` (`check_driver_id_order`) is the test option for
a whole compile: it preprocesses the unit once, printing nothing, into a table
of its own, whose names then prime the unit's table as `test-files` primes its
(`intern_prime_reordered`: 17 to 47 names no unit has, then every other name
of the first table, in reverse from a place N picks). The compile finds those
and numbers the others after them, so that its IDs are neither the ones it
gives alone nor in their first occurrences' order. Nothing it writes may
change.

Multi-file commands accept the same option: each unit primes its lane-owned
table before compiling, without sharing the preparatory table's cache. The
predefined IDs remain fixed and any names retained from earlier units keep
their lane's existing IDs. This tests both reordered priming and the naturally
different table histories produced by scheduling units on different lanes.

The four output test commands, `test-preprocessor`, `test-files`,
`test-check-lanes`, `test-checker-deferred` and `test-c-testsuite` accept
`--id-order N` (default 153) to choose another permutation, independently of
fixture seeds. The default 9700X workflow runs these property checks in their
stage commands and runs `test-diagnostics` explicitly.

`benchmark-diagnostics [--after-scalar MS]` times `diagnostic_sort` on the
frozen random keys, including the input copy, and checks every sample's
result against the sort's definition (`diagnostic_test_sorted`). It prints
medians of 21 samples after one warm-up, in nanoseconds and invariant-TSC
ticks per key; TSC ticks are not hardware core-cycle counts. Run it on CPU 2
under the shared lock. Back to back, the large radix sort runs in longer
batches; `--after-scalar 100` conditions each short timed batch with 100 ms of
scalar integer work over the keys. Repeat each in several processes. Until
#2924 the benchmark also timed the insertion sort at every count
(`--only scalar|selected`), which the measurements below compare.

## 9700X measurements

On 2026-11-18 (#2959, buster-performance's
[`c-diagnostics-fix-2959`](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/scalar-paths-removal-2924-2026-11-17/c-diagnostics-fix-2959)),
against the insertion sort at every count (the twin #2924 removed), three
processes interleaved, Release with an experiment patch's extra counts:

| Records | Insertion | Selected | Insertion / selected (medians) |
| ---: | ---: | ---: | ---: |
| 32 | 4.47–4.50 | 4.45–4.52 | 1.00 |
| 64 | 7.51–7.52 | 7.21–7.22 | 1.04 |
| 128 | 16.96–17.45 | 13.41–13.42 | 1.27 |
| 256 | 29.28–30.70 | 21.21–21.22 | 1.38 |
| 512 | 60.18–60.28 | 36.51–36.87 | 1.65 |
| 513 | 62.44–62.53 | 43.74–43.86 | 1.43 |
| 1,024 | 124.06–124.20 | 43.06–43.16 | 2.88 |
| 4,096 | 473.01–473.77 | 43.10–43.19 | 10.96 |

The count sort through 512, the radix sort above; with the cutoff at 1,024,
the count sort took 51.7 ns/key at 768 records and 67.2 at 1,024 against the
radix sort's 43.6. Before #2959 the selected path lost to the insertion twin
from 32 records to about 512, in insertion's own code (the same loop, placed
otherwise) and by the radix sort's slower state.

Measured on 2026-10-22 with Clang 23.1.1, `build.sh`'s `-O3 -march=native`,
CPU 2 and the shared exclusive lock. Inputs are the benchmark's frozen seed
153 keys; copying the input is included. Each number below is the range of
21-sample medians from three fresh processes, in nanoseconds per key.

The cutoff experiment at `b1b1168fd4fe5d058b6c01ded14a152aee1b989e`
selected radix above 32 records, allowing both algorithms to be measured at
64 and 256. The two paths alternate within each process. Conditioning, when
enabled, precedes each timed sample.

| Records | Insertion, default | Radix, default | Insertion, after 100 ms scalar | Radix, after 100 ms scalar |
| ---: | ---: | ---: | ---: | ---: |
| 64 | 8.93–8.97 | 51.81–53.61 | 8.97–8.98 | 51.98–53.71 |
| 256 | 43.59–43.74 | 43.41–44.14 | 43.02–43.83 | 43.61–44.21 |
| 4,096 | 614.48–614.67 | 43.26–43.44 | 614.84–616.10 | 43.34–43.37 |

Insertion clearly wins at 64, the paths overlap at 256, and radix wins at
4,096. The selected path then used insertion through 256. These are
sorting measurements on random keys, not whole-compiler throughput claims
or a claim that radix wins on every already ordered input.

## Integration boundary

The property tests above cover the currently callable preprocessor and
output writers, and `diagnostic.c` supplies the diagnostic buffer API. The
source drivers are now implemented, with these integration checks:

- #150's shared file cache must exercise its own `test-files` output with
  changed intern assignments, preserving the same spellings and locations.
  Done: `test-files` runs every check again with the shared table primed
  before its walk ("Property tests").
- #151's per-function frontend/backend must assign canonical job positions,
  literal first uses and output ranges, then compare actual compilation
  results at every lane count. Done for the backend's emission
  (`check_program_emit_lanes`, [the lanes guide](function-lanes.md)): its
  parts are consecutive bodies in source order, the runtime's functions and
  the label symbols each part numbers are numbered in source order after the
  lanes, the link's atoms, symbols and fixups are added in source order, and
  the failure reported is source order's. `test-check-lanes` compares objects,
  `-g`'s rows, unwind tables, executables and failures at 1, 2, 3 and 8
  lanes, with a slow lane, against one lane's, and at 1 and 8 lanes with the
  identifiers' IDs in another order, in-process and through the driver's
  `--id-order`; `test-c-testsuite` compiles each program's scalar build so.
- #113's deferred reader, which checks function bodies on lanes:
  `test-checker-deferred` compares its results with source order's reader at
  1, 2, 3 and 8 lanes, and at 8 with the IDs in another order.
- link-foreign (#86, #594), which resolves, converts and writes on lanes:
  `test-foreign` and `test-foreign-corpus` compare its outputs at 1, 2, 3 and
  8 lanes. Done: foreign-input conversion has its own first-record publication
  order and partition/ID perturbation property checks in `test-foreign`
  ([#734](https://github.com/buster14a/buster/issues/734)). Hash partitioning
  and lookup IDs do not determine emitted globals, GOT slots or export order.
- #152's multi-file driver: done in `test-check-units` and the mixed-tier
  driver matrix above. Each unit renders its source-ordered groups into its
  own stream; after every job finishes, the driver concatenates those streams
  in command-line input order, every unit's included. This preserves
  the lexicographic unit/source/job order without sorting already ordered
  unit streams again. A unit's fatal state is retained explicitly before the
  preprocessor is released and includes direct driver capacity/setup failures
  and failure to retain a unit's link; diagnostic text is never parsed to
  discover it. It ends that unit only: it neither cancels an earlier unit nor
  suppresses a later one (#4744), as clang's per-file invocations do.
  Final objects, executables, debug information, preprocessed text and
  diagnostics have their actual driver checks, including changed IDs.

These checks belong to the stages' normal commands in the shared correctness
inventory, which hosted builds and main/scheduled 9700X correctness runs use.
The mixed-tier matrix reports its actual maximum lane count; a smaller hosted
runner does not establish an eight-core native result. Performance curves and
serial-share qualification remain the separate acceptance work of #149.

## Boundary audit #298

Audit pin: `42630114aeb0553c3e2fabfd7fe9bc84b0ce6126`;
[scope and evidence](simd-boundary-audit.md). Shared side consumers include
[diagnostics](https://github.com/buster14a/buster/blob/42630114aeb0553c3e2fabfd7fe9bc84b0ce6126/src/buster/compiler/diagnostic.c#L1),
[per-file publication](https://github.com/buster14a/buster/blob/42630114aeb0553c3e2fabfd7fe9bc84b0ce6126/src/buster/compiler/c_files.c#L4)
and [ordered output tests](https://github.com/buster14a/buster/blob/42630114aeb0553c3e2fabfd7fe9bc84b0ce6126/src/buster/compiler/link_order_test.c#L1).
They are actual constraints on every attempted regrouping, not a final sort
that can repair arbitrary semantic reordering.

Per-file preparation publishes global intern IDs in file/first-occurrence
order after count/place/fill and remap. PP history preserves distinct expanded
occurrences even when spellings/locations are reused. Parser source indices and
checker report sorting preserve diagnostic order through grouping. Native output
preserves source/input identity, symbol/atom order and required init/fini order
while lanes complete at different times. File-cache and output tests vary
1/2/3/8 lanes and delayed completion; a new handoff must carry its identity and
ownership metadata through any permutation.

The diagnostic module's actual edges are rendered groups → `diagnostic_append`
→ lane buffers → `diagnostic_merge` → `diagnostic_write`. Append copies the
primary and notes together into a lane-owned text arena. Records retain two
u64 keys packing four u32 fields (unit, source location, job, sequence), a text
slice and severity; counts/capacities are explicit. The caller joins all jobs
before merge sorts bounded order records using separate scratch: counting
each record's place 8 keys at a time through 512 records, otherwise 16-key
radix work with initialized local tails. It retains
the prefix through the first fatal group. Any append/merge failure rejects the
whole result before printing. A source job has exactly one writer.

PP/cache/spelling storage must survive rendering; after append copies rendered
text, that diagnostic no longer borrows those tables. Lane text, merged records
and their order array survive through `diagnostic_write`. Code/data bytes
remain alive through patch/hash/write. Borrowed data
cannot be reclaimed merely because its producing lane returned. Publication
requires all participating lanes to agree on success. Per-lane scratch and
output ranges are disjoint; barrier state is not permission for two lanes to
mutate the same append-only table. Count/overflow/failure handling stays part of
the producing stage's contract.

Disposition at the audit pin: retain explicit identity and publication rules.
`test-diagnostics` checks this standalone buffer/merge API; it was not a connected
multi-unit source driver at the pin. No new global sorting/batching layer was
proposed. [#151](https://github.com/buster14a/buster/issues/151)/[#152](https://github.com/buster14a/buster/issues/152)/[#153](https://github.com/buster14a/buster/issues/153) then retained the complete
per-function/multi-unit source driver, ordered diagnostics and final binary
comparison. Existing generated-link/per-file schedule tests establish their
own paths only; they do not measure absent source compilation, nor justify
charging synchronization or output reordering outside a future benchmark.
The current source-driver integration and its tests are recorded above; this
historical audit does not describe the current implementation boundary.
