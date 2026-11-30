# parser

Run commands and resolve source paths from the repository root. Follow the
[shared agent rules](../../AGENTS.md), including the 9700X lock and `cores`
requirements. [Command index](README.md).

## Module overview

- `src/buster/compiler/c_parser.c` is the parser's shared interface (#127):
  token and tree types, entry-point declarations, diagnostic formatting,
  resource release and the tree's columns
  (`parse_tree_columns`, #186/#544: each token's position in the postorder,
  subtree end, first child and next sibling; with `ParseOptions.sizes` each
  subtree's size), which the checker's reader derives itself from the C
  driver's `tree_only` parse. It includes `c_parser_impl.c` in the FRONTEND
  unity unit and standalone parser consumers; other unity units call the
  same external entry points without reading their implementation.
- `src/buster/compiler/c_parser_impl.c` turns the preprocessor's token
  stream into a tree, a parent, a role and a node depth for every token,
  and for a unit without errors its postorder and the tree's columns. The
  vector path uses kernels in AVX-512 and a pass of checks that flags what C's
  grammar doesn't allow, whose top-level declarations go to the scalar parser;
  a unit with an error goes to the scalar parser whole, which gives the
  diagnostics, at clang's places with clang's messages. The kernels' scalar
  twins are gone (#2924); what stays scalar is the vector path's fallbacks:
  K2's per-block loop for a block its rounds don't settle, K4 for nesting
  deeper than its 16-bit keys, K5 for a unit only its stack decides, and K6
  for a block its vector kernel can't take. It also holds the driver. `docs/c-parser.md`
  explains the design and its 9700X measurements. `c_parser_test.c` holds its
  tests (`main.c` includes it; `./build/compiler test-parser` runs them) and
  `c_parser_benchmark.c` provides `benchmark-parser`. Salter's operator
  fragments, the alternative to the postorder that #104–#107 measured end to
  end beside the checker's tree walk, lost and were removed: [the
  decision](../../docs/c-parser-fragments.md).

- **Tiles (#2536).** `ParseOptions.tile_tokens` (the C driver's
  `--parse-tile=N`) runs the vector path a run of top-level declarations of
  about N tokens at a time (`parse_vector_tiles`), each tile through every
  kernel before the next, in a workspace a tile long; 0 parses the unit as
  one. The tree is the unit's either way: [the design](../../docs/c-parser.md#tiles-2536).

Implementation edits rebuild FRONTEND alone on a scalar host and FRONTEND
plus the standalone parser benchmark on a vector host. Shared interface
edits still rebuild every consumer. The standalone vector benchmark retains
its own static parser so that its kernel measurements use the same code.

## Parser tests

`./build/compiler test-parser [--clang [PATH] [--clang-server PATH [--differential]]]
[--mutations N] [--seed N] [--streams N] [--reports N] [--keep] [--files-only] [options]
[file or directory...]` (about 9 s on the 9700X without files, with `--clang`, on one CPU)
checks the parser interface and implementation; `--clang` needs
clang 23 on `PATH`, or the one PATH names. Each unit is also parsed by tiles of
a token and of 64 (`ParseOptions.tile_tokens`), which must give the unit's
tokens, outcome, diagnostics and tree, and `tiles:` checks where
`parse_tile_end` ends each tile of units given by their top-level
declarations. `--clang-server PATH` sends that
clang's `-fsyntax-only` runs (`parse_test_clang`, a file each through the oracle
cache's runs) to `tools/clang-server`, and `--differential` also runs each as
before and fails on a difference ([Served runs](oracle-cache.md#served-runs)). Each unit is parsed in full and
tree-only, which must give the same tokens, outcome and tree. On a unit without
errors the tree must keep its invariants (every parent another token or the
root, at no greater depth; every opener's parent its closer, after it; no
cycle), and its postorder and subtree sizes must be a depth-first walk's, whose
in-order walk gives the tokens back in order, and so must the tree's columns
and those `parse_tree_links` derives: each token's position, subtree end, first
child and next sibling, and the sentinels. Then the kernels' own checks, as
`parse_vector` runs them, each from the kernels' outputs before it, on a unit
whose brackets balance (the vector path keeps nothing of the kernels on another,
#528): K2 from random roles and with every block in its per-block loop must end
at the roles, flags, typed states and statement contexts its kinds' guesses
gave; K4 with windows of 1, 3 and 8 lanes and by its token-at-a-time fallback
must give the parents of the stack's top in registers; K5 in AVX-512 must give
`parse_statements`' verdict and parents; and K6 with every second and every
third block through its block fallback must give the flags and classes of every
block in AVX-512. Those checks put every array in an arena followed by 4 GB and
its own size of address space that may not be touched, so that a load past an
array, or through a 32-bit index that wrapped below 0, faults.

Each generated batch (the streams at the default seed and count, the snippets
at every alignment without a file, and the deep nesting) also sums its units'
digests: the vector path's tokens, outcome, tree and postorder
(`parse_test_unit_digest`), and what `parse_vector` leaves on the unit
(`parse_test_vector_digest`): the kernels' verdicts and counts, and on a unit
they keep, every array a later stage reads, from K1's depths to K6's classes and
groups, after the fallback. The sum must be the batch's in
`tests/parser-kernels/digests.tsv`, keyed by the batch and its language,
recorded where the vector path and its kernels agreed with the scalar parser and
their twins, before #2924 deleted the twins. `BUSTER_PARSE_RECORD_DIGESTS=FILE` writes the lines
instead; the preprocessor's digests (`tests/preprocessor-kernels`) share the
table's code (`test_digest_matches`). Each batch prints what reached the
fallbacks the vector path keeps: the scalar parser's top-level declarations,
K4's units past its depth, K5's units and K6's blocks left to their scalar
code.

The generated inputs, the files and the mutations take that check unit after
unit (`parse_test_check_unit`), with state kept from one unit to the next
(#2078):

- **Intern table:** one, reset to its predefined names before each unit
  (`intern_reset`), so that each name gets a fresh table's id.
- **Parsers:** one, full and tree-only, each parsing unit after unit in the scratch the units before left, as a
  lane's parsers do. Until each parse wrote its group stacks' entries below
  depth 0, the vector path read some that an earlier unit left there, so each
  scratch was zeroed before a unit (#2087, `parse_test_units_clear`, which the
  reused scratch check below keeps for its fresh parser's; #2086). Without
  it, the repository's 33 units ran 200 ms (3%) faster on the 9700X, less
  system time, at a 1.80 GB peak against 1.43 GB. Its release of scratch over
  1 MB is gone too: those pages came back zero, as a fresh parser's, which is
  what hid #2086.
- **Arenas:** an arena pool (`arena_pool`), as a units lane has, takes the
  arenas each unit's preprocessor and the parsers' columns release.
- **Preprocessor:** each unit's own. The alignments and the streams
  preprocess their text from memory (`pp_run_source`), under the name a file
  of theirs would have, rather than from a file written for each.

Against fresh state for every unit, a per-unit digest matched on all 36,634
generated units. It covered the tokens with their intern ids, both trees,
postorders and columns, the diagnostics, the statistics and the kernel tallies.
The setup and release this saves were most of the command's time: the 34,624
alignments took 66–70 s, and now take 15 s, on a 4-CPU Xeon container. On the
9700X, on one CPU, the command without files took 12.1 s and now takes 5.9 s;
with `--clang`, 15.2 s and now 9.1 s. [The
record](https://github.com/buster14a/buster-performance/tree/d9cb41a7a9b888d919a75adfb018803b893bc566/docs/measurements/test-parser-units-2078-2026-11-11)
has those runs and the hosted runners' (#2078). On:

- snippets: 541 of valid and invalid code, each with the first error clang gives
  (or none), which the parser must give at the same line and column with the
  same message; `--clang` checks each expectation against clang too, which
  must be a parse issue but for the snippets marked as the errors clang's
  semantic analysis gives where its parser took a declaration as ours does (an
  unknown type name, a missing type specifier, a type name where an operand
  would be), or as code only its semantic analysis rejects, which the parser
  takes; and the oracle itself: clang given an option it doesn't know must
  count as no answer, and an error in a header a file includes must reject the
  file;
- fixtures: six trees checked by hand, parent by parent, among them #127's
  comma case (`f(a ? b, c : d, e)` has two arguments), its cast case (`(T) * p`
  is a cast where `T` names a type and a product where it doesn't), a
  declarator's spine (`(*a[3])(double)`: array, pointer, function), computed
  gotos (`goto *p ? p : p`: the `*` the goto's child and the whole expression
  its own), which the vector path must build without its fallback, and GNU's
  array designators without their `=` (`{ [1] -f(1) }`: the `]` and the value
  siblings, the value's tree its own), through the fallback;
- generated inputs, without files: `--streams N` random streams of C's tokens
  (2,000; half with balanced brackets), the snippets after 0 to 63 file-scope
  `;`, at every block alignment (34,624 units), and nine kinds of nesting 100,000 levels deep
  (commas in nested ternaries among them) and a run of 100,000 attributes, which
  mustn't grow the native stack, nor make a token cost more for what is open
  around it; and each again 1,000 levels deep, within the vector K4's depth,
  whose blocks must reach its 16-bit lanes;
- a borrowed scratch (`ParseOptions.scratch`, #528), without files: units in
  turn on one parser, whose arena holds the caller's data below
  its length and dirty pages above it (each parse's temporaries, and a pattern
  before each parse): the fixtures' sources, valid code of which the vector
  path sends some declarations to the scalar parser, an error, an unclosed
  brace, an empty unit and 64 random streams. Each must parse as on a fresh
  parser, tokens, tree, postorder, diagnostics and statistics alike, and leave the arena's
  length and the caller's data as they were. A valid unit must go through the
  fallback;
- a reused scratch (#2086), without files: one parser with a scratch of its
  own, which nothing clears or dirties between units, parses two random streams
  (seed 1, streams 20 and 1485) and then the first 256 of the `--streams`
  streams in turn (all 2,000 took 5% of test-parser's time). Each
  must parse as on a parser whose scratch is zeroed first, as a fresh one's,
  tokens, tree, postorder, diagnostics and statistics alike. The first
  stream's brackets don't balance, and its groups went below depth 0 on K2's
  group stacks, where the second's top-level tokens read theirs: until each
  parse wrote those entries itself, K5 settled the second's statements, and K6
  flagged 77 of its tokens, where a fresh parser's K5 sends it whole to the
  scalar parser;
- the driver, without files: seventeen cases' exit statuses and exact messages
  (a valid, an empty and an invalid file, a refusal of the retired `--scalar` option, an
  `#error`, a missing header, a missing file, a directory, a sparse file past
  the preprocessor's size limit, no file, an unknown option, GNU's keywords
  turned off two ways, two errors after a macro's expansion, which the
  expansion history places and the driver records only for its diagnostics,
  and a warning with code after it and alone, which the driver prints by
  preprocessing the unit again), 16 runs of each, after which the address
  space and the descriptors must be as they were; an invalid
  `SOURCE_DATE_EPOCH` for `parse` and for `-E`, which must print the
  preprocessor's setup's fatal error alone;
  then every reservation and mapping of a run on a valid and on an invalid file
  and on the two warnings' files (whose replays' reservations among them)
  failed in turn, in children whose address space may grow a page less than a
  run reached: the last fails, then, a page below the peak that run reached,
  the one before it, down to the first. Each run must exit with status 1 having
  said why in a fatal error, and leave nothing behind: the child's `VmSize`
  must be its parent's exactly, and so must its lowest free descriptor. The
  parent first runs each file through the children's own frame
  (`parse_test_probe`), so that its stack has grown as far as theirs. Before
  that, a child's run reached 64 bytes deeper than any of the parent's, and as
  the kernel places the stack's top at random within a page, it grew the stack
  by a page in about one run in 64 of each file that went deeper than the
  files before it (#2089). A child that leaves something behind prints the
  mappings and the descriptors that differ from its parent's;
- files: every `.c` file under each path, preprocessed with -E's options, must
  parse; with `--clang`, the parser must accept exactly what `clang
  -fsyntax-only` with the same options accepts (our side reads clang's
  predefines for target options from `--predefines`). A run with files also
  runs the checks that take no input (the snippets, the oracle, the fixtures,
  the workspace, K6's tables and the handoff's streams), but with
  `--files-only`: they read only `--seed` and the language (`-std` and the
  keywords' and digraphs' `-f` options), so the correctness list's runs of
  files, beside its run without, leave them to that one;
- mutations (`--mutations N`, with files): N copies of the files' -E text with
  a token deleted, duplicated or swapped with the next. With `--clang`, a copy
  clang accepts must parse, and one whose first error is a parse issue must fail
  with the same first error, at its line and column with its message (#1127;
  `--reports N` prints that many of the mismatches); without, each copy takes
  the unit's checks, as any file.

`--explain` tallies instead why the checks sent valid code to the scalar parser,
by signature, with an example of each (the vector kernels up to K5, then K6 by
its block fallback, which records each token's mode and failed checks), and
`--print-tree FILE [FIRST LAST]` prints each token's role, node depth and
parent. `--seed N` changes the random inputs and the mutations,
`--reports N` how many differences are printed (200), and `--keep` keeps the
files in the directory the command makes under `$TMPDIR` (or `/tmp`). On the
9700X, `sqlite3.c`, the 733 files of the libc corpus that clang accepts and the
repository's translation units pass with `--clang`, and so does Lua 5.4.8
locally; `docs/c-parser.md` has the corpora and the mutations' counts. The 9700X job runs
it without files with `--clang`, and on the repository's translation units without:
the build has compiled each with clang, with `-Wall -Werror`, so clang accepts them.

## Parser benchmark

`./build/compiler benchmark-parser [--passes N] [--only NAME|stages] [--repeat N]
[--counters pipeline|branches|memory|stalls] [options] file...` preprocesses
each file with -E's options and turns its tokens into the parser's outside the
timing, checks that the handoff gives the drivers' tokens, and times
`--passes` interleaved passes (21) after a warm-up: the whole paths over every
file (the input's conversion, the keyword pass with it, and the vector path),
then each stage per file on shared arrays, after the stages before it (each
kernel, K4's three loops, the fallback, the tree's columns with and without the
subtree sizes, their links from that postorder, and the postorder by a walk). It reports
medians per token of time, cycles (with the fastest and slowest pass) and
instructions, the events of the `--counters` set, and the share of top-level
declarations and tokens the fallback took. `--only` times one path or stage
(`stages` for every stage), and a stage named alone runs `--repeat` times per
file, for perf. Run it under the 9700X's lock with `taskset -c 2`;
`docs/c-parser.md` has the numbers for `sqlite3.c`, the libc corpus and `main.c`.
The default 9700X job runs it on `main.c`, pinned to one allowed CPU; like the
others, its measurements are informational.
