# preprocessor

## Numeric constants in conditional directives

Malformed numeric constants in evaluated `#if` and `#elif` expressions use the
checker's cold `check_literal_diagnose` classifier. The error names the fault
and points at its character, including across LF and CRLF line splices.
Well-formed floating constants retain the preprocessor-specific rejection;
integer overflow retains its existing diagnostic. Valid integer evaluation
does not run the extra diagnostic scan.

Evaluated arithmetic in `#if` and `#elif` diagnoses signed overflow, and shifts
diagnose a result or shift amount outside their representable range, as Clang
does (#4307). Unsigned arithmetic wrap stays quiet. A comma operator in an
evaluated operand is a pedantic extension (#4308). Both use the operator's
source location and macro provenance and the ordinary warning policy, including
`-Werror`, `-pedantic-errors`, `-w` and system headers. Short-circuited `&&`,
`||` and conditional arms retain syntax checks without evaluation warnings.

The directive diagnostic fixtures in `c_preprocessor_directives_test.c` check
exact messages and columns with both kernels, independently of Clang.
`test-preprocessor --clang` also compares them with Clang's complete diagnostic
text. They cover malformed digits, suffixes, exponents and separators, floating
and overflow controls, splices, selected and skipped conditionals, and syntax
errors in short-circuited expressions.

## Four default warnings (#4744)

Clang warns by default, and buster now does too, on these shapes found by the
tape hunt: a macro expansion producing `defined` in an evaluated `#if` or
`#elif` line (`-Wexpansion-to-defined`), an undefined `true` evaluated there
before C23 (`-Wundef-true`), an empty character constant (`''`, `L''`, `u''`,
`U''`, `u8''`) anywhere its token is read actively (`-Winvalid-pp-token`), and
`__VA_OPT__` as a `#define`'s or `#undef`'s name (`-Wvariadic-macros`, whose
body cases predate this). All four are on by default, shown in system headers,
and follow the ordinary warning policy (`-w`, `-Wno-<name>`, `-Werror`,
`#pragma clang diagnostic`); `-pedantic-errors` promotes only the latter two,
which are Clang extensions. Neither `-Wall` nor `-Wextra` gates any of them.

Expansion-to-defined warns where the `defined` its evaluation reads came from
a macro expansion other than the body token of the function-like macro being
rescanned: an object-like macro's body, a nested expansion, a definition
produced through an argument, or an argument's own `defined` after
substitution all warn, with Clang's expansion notes; a function-like macro's
own body token and a paste-formed `defined` do not. The decision reads the
producing buffer context and its body's token starts, so a deferred-history
unit's first run and its replay decide alike. Undef-true warns only where the
evaluation reads `true` live (a short-circuited or untaken arm is quiet).
An empty character constant is a raw-error record (`BUSTER_PP_EMPTY_CHARACTER`)
read once where its token is read actively: a definition diagnoses it once,
never per expansion, and skipped groups, opaque spans and `#error` text
suppress it.

The tape front (`c_tape_front.c`) has its own preprocessor: it leaves each of
these shapes to the full pipeline where the command can print its family
(`front_bail_quiet`'s `BUSTER_C_TAPE_QUIET_*` for the four, from
`pp_tape_quiet_warnings`' reading of the options), and keeps the unit silent
where the command turns the family off. Its sites are the ones that consume
the shape: an empty character constant in `front_lex_literal` (a directive's
line read once, as the full path reads a definition; skipped groups never
lex it), `__VA_OPT__` as a name in `front_define_from` and the `#undef`
handler (the lazy define paths refuse a `__VA_` line's bytes and so reach
`front_define_from` too), an undefined `true` in `front_evaluate` where it
is read live and, wider, where the simple and token condition paths resolve
a name to it (a dead operand's token is built there, so the unit leaves and
the full pipeline decides), and a macro expansion producing `defined` in the
token condition path's object-like body copy and in `front_substitute`'s
in-line scans of a non-function-like macro's body and of a substituted
argument's tokens (a paste's operand is paste-formed, as clang's).
Cases 0439-0448, the definitions/raw-errors/structure fixtures and the
carets cases check the shapes, their suppressions and their exact text.

Run commands and resolve source paths from the repository root. Follow the
[shared agent rules](../../AGENTS.md), including the 9700X lock and `cores`
requirements. [Command index](README.md).

## Module overview

- `src/buster/compiler/c_preprocessor.c` supplies the shared preprocessor state,
  declarations, feature tables and reader helpers; `c_preprocessor_impl.c`
  contains its private implementation and generated predefines. Together they
  produce one translation unit's token stream from its files' refined tokens
  (C23's `#embed` among its directives), and supply `./build/compiler -E` output
  (as `clang -E`, with `-dM` and `--embed-dir=`).
  `src/buster/include` holds the compiler's own freestanding headers, which
  `--buster-headers` puts where clang's resource directory goes (the default),
  with clang's after them for the headers they don't supply (never for a name
  they have, so their `#include_next` reaches the C library's), and
  `-nobuiltininc` leaves out the compiler's headers, whichever they are.
  `-I-` is rejected (`please use -iquote instead`); a directory named `-` is `-I./-`.
  A newline in `-D` is kept out of the directive and warned about. An `-include`
  path containing `"` or a newline is not pasted into `#include "..."`.
  A raw forced include skipped by `#pragma once` or an include guard leaves the synthetic include depth balanced;
  the following ordinary forced header still observes level 1, its child level 2, and the main file level 0 (#1616).
  `-E -fpreprocessed` is rejected; a `.i` input is already preprocessed.
  `-C` and `-CC` keep comments, and `-dD` and `-dI` print the definitions and
  includes among the tokens, as clang's `-E` does; `-dN` is taken and reported
  unused, as clang's driver reports it (#1380; `docs/c-preprocessor.md`,
  "`-E`'s output modes").
  Comments are tokens under `-C` (`C_TOKENIZER_KEEP_COMMENTS`, the scalar
  lexer's; `pp_drop_directive_comments`), and the directives `PPOutputEvent`
  records, which the printer prints (`pp_print_events`).
  Unknown command-line warning names are diagnosed before the prelude, with
  the complete command's ordered suppression and promotion policy and the
  ordinary diagnostic counters/replay. Driver aliases and valued spellings
  stay separate from warning-group names; see
  [Warning option names](driver.md#warning-option-names).
  `docs/c-preprocessor.md` explains the design, the `clang -E`
  oracle and the 9700X measurements. `c_preprocessor_test.c` holds its tests
  (`main.c` includes it; `./build/compiler test-preprocessor` runs them),
  `c_preprocessor_fuzz.c` its differential fuzzing (#109; `main.c` includes
  it after the tests) and `c_preprocessor_benchmark.c` provides
  `benchmark-preprocessor`. Its `FileCache` holds what is prepared from each
  file (by identity) and every path looked up, for every translation unit that
  preprocesses with it (`PPOptions.files`; a unit without one makes its own).
  `c_predefines.c` gives the predefined macros the target and the options decide,
  as clang does (`-march`, the `-m` feature flags, `-march=native` from CPUID,
  `-O`, `-f...`, `-g`), from tables generated from clang 23; `c_predefines_test.c`
  checks them against clang under `test-preprocessor --clang` and regenerates the
  tables (`test-preprocessor --generate-targets`). Of the `-f` options that
  change clang's keywords, lexing or `-E` output (#281), `-E` models GNU's
  keywords (`-f[no-]gnu-keywords`, `-f[no-]asm`), `$` in identifiers, and char's
  signedness and `wchar_t`'s width in `#if` (from `c_predefines.c`'s options),
  and refuses the others where their last option turns them on
  (`pp_take_family`, `pp_settle_families`).
- `src/buster/compiler/c_preprocessor_history.c`, included by `c_preprocessor.c`,
  holds the shared history reader and diagnostic declarations.
  `c_preprocessor_history_impl.c`, included by `c_preprocessor_impl.c`, records
  macro expansion history in cold records and compressed output runs and
  renders diagnostics; `pp_diagnose_output` accepts an output-token index.
  With `PPOptions.defer_history` a unit records none while it runs: its
  diagnostics, and `pp_history_ensure` for a later reader, record it by
  preprocessing the unit again (`docs/c-preprocessor.md`, "Deferred history").
  `-E`, `parse` and the checker's driver defer it (but with `--scalar` and
  `-flazy-system-headers`). A reader of a unit whose history may be deferred
  calls `pp_history_ensure` first. `check_input_system_tokens` judges system
  headers' tokens from runs the main loop keeps (`pp_system_levels`, "System
  levels"), with the history's judgment (`pp_system_levels_history`) as twin.
  The checker's driver gives the files' token columns back after the run
  (`pp_release_file_columns`), and a replay prepares the files again; and
  the output's columns before the backend (`pp_release_output`), which a
  replay gives back to a reader that asks (`pp_output_ensure`).
  `pp_test_compile_kernels` releases both and replays after that release,
  comparing the output it gives back with the recorded run's. `-Wempty-body` places
  a lone invocation from the file's bytes (`pp_output_invocation_place`),
  which `test-preprocessor` checks against the history's place in every file
  it compiles (`pp_test_invocation_places`) and in a fixture
  (`pp_test_history_invocation_places`).
  `c_preprocessor_history_test.c` is part of `test-preprocessor`, including its
  Clang diagnostic comparisons. `benchmark-preprocessor --history-cost`
  compares recording it with deferring it and reports retained and temporary
  history bytes.
## Preprocessor tests

Optional macro bodies keep their complete recipe span (#4311). `PPItem` remains
eight bytes: bodies through 65,535 items use the existing 16-bit span; larger
bodies have one `PP_ITEM_VA_OPT_LENGTH` record before their content, marked by
`BUSTER_PP_ITEM_VA_OPT_LARGE` on the operator. Its 32-bit span includes the
length record. Recipe compilation inserts it once within the source-token
reservation, using one of the removed parentheses' slots. Argument marking,
argument prescan, substitution and GNU comma lookahead read that same span and
skip the metadata; the operator retains its original source token for history
and diagnostics. Other recipe layouts and their token-run batching stay the
same. This corrects the span representation without introducing another scalar
or vector implementation.

The generated macro-batch checks cover 65,535, 65,536 and 65,537 items in GNU17
and C23, with omitted, macro-expanded empty and present variadic arguments,
first/last argument substitution, pastes on both ends, stringization, another
small optional body, counter ordering and GNU comma lookahead past an empty
named argument. They check explicit expected tokens, ordinary and deferred
expansion history with diagnostics, and Clang's output under `--clang`.

`./build/compiler test-preprocessor --compare-clang [--clang PATH] [options]
corpus...` is #125's real-source oracle. It accepts directories or
`--files-from LIST --root DIR`, compares lexical kinds, spellings and locations,
and reports every Clang rejection as an explicit skip. Process/configuration
failures fail the run. `--report NEW.tsv` records every file's result and skip
reason. It refuses `--buster-headers`: both sides search as clang does, which
leaves ours no headers of its own to select. `c_preprocessor_oracle.c`
implements this interface;
[the frozen oracle guide](../../docs/preprocessor-oracle.md) records the pinned
headers/corpora, manifest identities, CI subset and on-demand commands.

`./build/compiler test-preprocessor [--clang] [--clang-server PATH [--differential]]
[--keep] [--seed N] [--count N] [--part K/N] [--fixtures DIR] [options] [file...]`,
or `test-preprocessor --tables path...`:

- Auxiliary suites use the same fixture root and keep their existing section and
  oracle. Under `preprocessor/`, each suite's `catalog.tsv` starts with
  `buster-fixtures v1 preprocessor-<kind>`. Every row starts with a unique ID.
  The remaining tab-separated fields are:
  - `system-levels`: exactness and name, with `ID.c`, `ID.h` and the token levels
    in `ID.expected` (`u`, `s`, `e`).
  - `include-classification`: warnings with system warnings hidden/shown, the
    header's dependency classification (`user` or `system`) and name, with
    `ID.c` and `ID.h`. The system-warning suite compares diagnostics and the
    complete `-MM` rule with Clang, including cached paths, guard/once skips,
    successful `__has_include` probes and repeated system-header pragmas.
    `BUSTER_TEST_ABSOLUTE_HEADER` names the staged header's absolute path, whose
    lookups retain the previous classification instead of refreshing it.
  - `history`: flags (`header`, `parser`, both, or `-`) and name, with `ID.c` and
    an optional `ID.h`.
  - `raw-errors`, `structure`, `messages` and `definitions` (kind `directives`):
    standard (or `-`), flags (`header`, `expected`, both, or `-`) and name.
    `ID.c` is staged as `structure.c`. The flags select `ID.h` and the exact
    diagnostic in `ID.expected`. A leading `:` continues the staged main file
    path. A full transcript can use `%d/structure.c` and `%d/structure.h`
    for locations at the start of a diagnostic line or after `In file included from `.
    The message itself is compared byte for byte, including `%d/` and `%%`.
    An empty golden expects silence.
  - `guards`: tree ID, expected guard skips, expected pragma-once skips and
    name. `ID.c` runs as `guard.c` beside that tree's files and links.
    A new display name also needs its `guards/NAME` entry in the frozen
    `tests/preprocessor-kernels/digests.tsv` using the recording procedure
    below. The catalog, files and digest are all runtime data.
  - `option-refusals`: the expected refusal substring (or `-` for acceptance)
    and space-separated option arguments, with `%d` for the temporary directory.
    All rows preprocess the same `probe.c`.
  - `named-ucns`: standard, flags (`warnings` or `-`), option arguments (or
    `-`) and name. `ID.c` supplies the exact input bytes and `ID.expected` the
    normalized diagnostic lines, including an empty file when none is expected.
    The runner rejects more than 30 option arguments or expanded argument text
    that does not fit its 16 KiB buffer; it never truncates option metadata.
    The original 15 cases retain their order, `case.c` staging name and Clang
    comparison. Generated Unicode boundary and scaling checks remain in C.
    `test-preprocessor --named-ucns-only [--clang] [--fixtures DIR]` runs this
    catalog through the same oracle loop for focused data and loader controls.
  Add ordinary cases to these catalogs. Generated stress inputs, lifetime tests
  and kernel comparisons stay in their C runners.

  Frozen preprocessor expectations are read from
  `preprocessor-kernels/digests.tsv` under the same selected fixture root.
  An absolute `--fixtures` root therefore selects both cases and frozen
  expectations outside the checkout. A later in-process run reloads its data;
  it cannot reuse the previous root's catalog or digest cache.

- without files, the 438 built-in cases (`pp_test_cases`), runtime data
  (#2053): `tests/preprocessor/cases/catalog.tsv` (`buster-fixtures v1
  preprocessor-cases`: ID, STANDARD, FLAGS, OPTIONS and NAME a line; FLAGS
  `fails`, `warnings=N`, `errors=N`, `other`, `markers` and `files=TREE`)
  with each case's `ID.c` and `ID.expected`, and `ID.other.h` and
  `ID.markers` where its flags say; and `tests/preprocessor/trees/catalog.tsv`
  (`buster-fixtures v1 preprocessor-trees`: TREE, KIND, SOURCE and PATH a
  line), the files a case writes beside `case.c`: a text file's bytes, a
  symbolic link or a hard link, each at its PATH, as the case's directory
  has it. Both are read from `tests/` under the working directory, or
  `--fixtures DIR`, before the checks are dealt; a malformed catalog, a
  missing file, a repeated ID, an unknown flag or tree, a file no line names
  or no case at all fails the run, and no check runs. A new case is its files
  and its line, and rebuilds nothing. Each case runs with its recorded outputs and expected diagnostics. They run in 32 parts, the
  header sets below (`--clang`) in 16 and the files (below) a part each (a
  range each past 64), each part in a child process with a directory of its
  own, at most `test_process_cpus()` at once, the output in their order
  (`pp_test_children`, #465). In file mode, any completed part frees a CPU
  for the next part while the parent collects results in input order. The fixtures check
  token spellings and diagnostic counts. The stream and directive tables must give their digests in
  `tests/preprocessor-kernels/digests.tsv` (`pp_kernel_digest`: the stream, the
  expansion history, the directive tables and the diagnostics' counts), a line
  per kernel comparison of the built-in cases (`test-x86-target`'s `-march`
  cases among them) and the fuzz batch's sum at its default seed and count,
  recorded where the scalar twins gave the same outputs before #2924 deleted
  them. The `print/` lines are the digests of the text `-E -P` prints for each
  built-in case and the printer tests' runs, recorded where both printers gave
  it. `BUSTER_PP_RECORD_DIGESTS=FILE` writes the lines instead; record twice,
  with `$TMPDIR` of two lengths, and mark a case whose digests differ `-` (its
  outputs hold its directory's name, or follow the host's CPU, as
  `-march=native`'s do). The
  cases are of our own:
  - on the topics of the C standard's examples;
  - the behaviors probed against GCC and clang;
  - inputs past the vectorized kernels' limits;
  - directives and builtins that nest through the main loop's frames;
  - #193's review fixes, line markers among them;
  - the `-f` options it models (#281): GNU's keywords, `$` (what follows it
    joining the tokens after it, as clang lexes them), char's signedness and
    `-f[no-]short-wchar`'s width and signedness in `#if`;
  - c89's and C94's lexing without `//` comments, and c89's without digraphs,
    pasted and stringized too, and `-f[no-]digraphs` in four modes (#288);
    a compile's first `//` in those modes and its `-Wcomment` warning, once
    a file, none where it is in a skipped group, and `#endif // GUARD` at a
    file's end (`pp_test_line_comment_warnings`, #4791);
  - each difference from clang that #109's fuzzing found, minimized, and the
    ones probing around it found;
  - raw-string errors in active text, definitions and unused macro arguments,
    suppressed in excluded group bodies and opaque headers/messages (an
    untaken `#elif` line still diagnoses); exact Clang
    diagnostic/location comparisons; contextual recovery beyond 8/64/256
    repairs with earlier macro snapshots retained, and failure injection for
    allocation, data-index exhaustion and an unchanged recovery mask (#285);
  - named UCNs (`\N{...}`, #1447), their characters in identifiers (a macro's
    name too), whose `-E` text is the character's UTF-8, and in `#if`'s
    character constants; where one starts a token, a name not Unicode's is an
    error with clang's note of a loose match, and a basic or control
    character's an error; in active text, a macro's definition once and an
    unused argument, `#if` and `#elif` lines, after line splices and as a
    trigraph, beside `\u`, `\U` and UTF-8 spellings; a skipped group keeps
    an exact name's basic or control character error, and a numeric UCN's
    basic, control or surrogate character error, with no malformed-name or
    incomplete-UCN diagnostics or extension warnings. Literals and comments
    stay quiet. The raw-error
    fixtures check their source order beside nested conditional diagnostics,
    included files, presumed line numbers, splices and trigraphs. Semantic
    consumers retain decoded non-whitespace UCNs inside rejected identifiers
    and pp-numbers and report each character with its removal fix-it (#1447
    C8 item 8). Directive lines, generated pastes and `-E` keep raw boundaries;
    skipped groups suppress these recovery errors. The sparse raw-error
    records retain recovered spelling extents after token columns are released.
    The `identifier-ucns` driver catalog checks continued semantic errors,
    direct-path fallback, 64-byte preparation windows and preserved outputs;
    `test-carets` compares complete diagnostics, ranges and fix-its with Clang;
  - `#embed`: its data, parameters, errors and files, and where `-E` prints it;
  - `-E`'s output modes (#1380): `-C`'s comments where clang keeps them and the
    semantics they change, `-CC`'s in replacement lists and arguments, `-dD`'s
    definitions and `-dI`'s includes at their lines, the modes together, and
    `-dN`, each with its text with line markers; with `--clang`, comments compare
    as tokens and `-dD`'s and `-dI`'s lines with their presumed places
    (`pp_test_dumped_directives`), for files given with these options too;
  - #119's includes, in files and links the case makes: header names written out
    and computed, `#include_next` through three directories, an inactive group's
    includes, a cycle at the depth limit, one file through a symbolic link and a
    hard link, and clang's recoveries and diagnostics' places; and #254's
    review's: a header name written out that is too long for a path (and an
    `#embed` one longer than its buffer), `__has_include`'s and `__has_embed`'s
    operands as their `#if` line writes them, and the header the depth limit
    refuses.

  A case can also give extra files and options for both sides, and the exact
  text `-E` prints with line markers. Then `__TIMESTAMP__` in two files with
  modification times of their own must give each file's time (in UTC), and
  `SOURCE_DATE_EPOCH`'s when it is set; the `-m` options buster refuses
  though clang takes them (another target's, which clang ignores with a
  warning, and those that change the target) must be refused, and each `-m`
  flag that changes no macro taken; and each of `pp_test_option_sets` must be
  refused, its message naming the option, or taken without one: the `-f`
  options that change clang's keywords, lexing or `-E` output, which
  `pp_parse_options` models or refuses where their family's last option turns
  them on (docs/c-preprocessor.md, "The `-f` options"); the expansion history's checks; #embed's text (against `snprintf`) and lookup checks;
  the search directories' listings (`pp_test_directory_listings`, #653): the opens a listed directory saves after its
  32nd failed probe, the names it can't rule out still opened (another case, a subdirectory, a dangling link,
  `.` and `..`, a name past ASCII or past `NAME_MAX`), a cache another unit shares, a directory with a name past
  ASCII never listed, one of 64 names put off by its first look and listed at its 256th, and every path, file and
  error the same as with listings off;
  the search directories' answers about a subdirectory (`pp_test_directory_asks`, #2873): a directory asked for a
  path's first component at the component's third failed probe there, once, and the opens its answer saves; what it
  can't rule out still opened (a component the directory has, a regular file by its name, another spelling, a name
  it begins with, `.` and `..`, a component past `NAME_MAX`); a dangling link and a name past ASCII asked as any other, and a name without a
  `/` never; a cache another unit shares; a listed directory asked nothing; and every path, file and error the same
  as with the asks off, whose unit opens exactly the candidates the answers spared;
  with no descriptor left after a listing (`pp_test_listing_descriptors`), a ruled-out name's ENOENT and the next
  directory's EMFILE, reported there, against the first directory's EMFILE without listings, and the answers a unit
  sharing the cache then gets;
  the directory-read boundary (`pp_test_directory_reads`, #1604): exact returned-byte MSan shadow, untouched
  guards and unread tails, short reads, EOF and failed calls, plus guarded malformed/truncated records. The generic
  raw `getdents64` syscall wrapper unpoisons only a positive returned range; no listing semantic or EMFILE-policy
  change is implied by that instrumentation boundary;
  the named UCNs' errors and notes (`pp_test_named_ucns`, #1447): each case's lines as written for it, by both
  kernels, and with `--clang` as clang's (clang reads one within an identifier silently); 40,000 in one identifier,
  no error, and 40,000 misspelled ones in a row, each an error found by a loose binary search, each
  within 10 s ordinarily (30 s under ThreadSanitizer or MemorySanitizer, to account for instrumentation overhead)
  (`pp_test_named_ucn_scaling`); and a name no character has, or its trigraph's `??/`, across the edges of the
  64-byte chunks, the 4 KB words of refinement's backslash bitmap and 4 KB windows, by both kernels, whole and a
  window at a time (`pp_test_named_ucn_boundaries`);
  the prelude's failures (#361): the command line's arena push and its `-D`/`-U` and
  `-include` files each failed in turn (the arena cut short, the data table full), each
  a fatal error that stops the prelude and fails the run, beside controls that
  succeed (no `-include` file made without one). `c_preprocessor_forced_include_test.c` checks raw entry's
  synthetic/real range failures, successful cleanup and fatal live-context depth ownership on both kernels;
  the CC compatibility fixtures repeat quote-named once/guarded/plain headers before an ordinary forced header,
  through preprocessing and syntax-only actions on both kernels. Clang cannot spell these quote-named
  command-line includes, so its six oracle routes use safe hard links whose device and inode match the raw
  headers, each included twice. The oracle checks the same header semantics and include levels; the Buster
  routes retain the exact quote-containing operands. The fuzz batch: its isolation rules checked on small sources (what a case
  leaves open makes clang read it alone), its comparison on pairs of texts
  (whitespace between tokens doesn't count, a literal's contents and joined
  tokens do, and our tokens that don't lex back, as an unterminated literal,
  end where ours do in both texts), with `--clang` its emulation of clang's
  -P printer checked on fixtures of its own, then 1,500 cases of the
  independent harness's generator in each of C17 and C23
  (`c_preprocessor_fuzz.c`), which default and 64-byte window preparations must give
  alike (streams, directive tables, diagnostics' counts, history and both
  printers' bytes), with -P text that lexes back into the stream. Then the directive tables (#118,
  `c_preprocessor_directives_test.c`): 2,000 random sources (`--count N`,
  `--seed N`) of directives, `%:`, `#` alone, line markers, unknown names,
  `#`s inside lines, literals and comments and after line splices, and
  conditionals nested to many levels, balanced and not, and nests past the
  vectorized pairing's depth limit, each prepared by both kernels, whose tables
  (directives, line ends, kinds, pairing, notes and include guard) must be the
  oracle's: a walk of the tokens one at a time, of the test's own. And 17
  fixtures of a file's conditional structure (`#else` and `#elif` after
  `#else`, a directive without `#if`, groups left open, in skipped groups and in
  an included file, extra tokens, `#elifdef` before C23), whose diagnostics
  both kernels must give alike, and ten of `#define`'s and `#undef`'s
  constraints and redefinitions (#121). And 20 fixtures of include guards and
  `#pragma once` (#120): the guard's shapes clang's multiple-include
  optimization takes and those it doesn't, `#undef` between inclusions, an
  inclusion from inside the file, the macro defined before the first, links to
  a `#pragma once` file, `#import`. Each run must skip as many inclusions by
  guards and by `#pragma once` as expected, by both kernels. Then a location
  space shrunk to end where an inclusion, and then the first pasted spelling,
  would start (`--location-limit N`, #124): both kernels must stop there, with
  the output before it, and report the inclusion at its `#include` and the
  spelling without a place. And `test-preprocessor` with a file and
  `benchmark-preprocessor` (with `--clang`, and `--compare-clang`), run as
  children on a small file, must take `--location-limit N` with its value as
  ours, kept from clang, succeeding in a space the file fits in and running
  out of one of a byte. Then the windows (#116, `c_preprocessor_windows_test.c`):
  240 generated sources of up to 96 KB, of what a window's end can cut (comments
  and raw string literals over many lines, macros continued over hundreds of
  lines by splices, line splices, `\r\n`, long lines, a byte order mark,
  constructs left open at the end), each prepared whole by both kernels and a
  window at a time (`pp_prepare_windows`) in windows of 1 byte to 8 KB, in five
  language modes: every record must be the whole file's, byte for byte; and
  where a window is cut before a long line (`pp_window_cut`), against a byte at
  a time, on random bytes ending at a `PROT_NONE` page and starting at the end
  of one, and on 9 windows worked out by hand, one faulting if the scan passes
  its last line end. For the directives' places (`pp_directive_places`), tests cover every density from
  0 to 64 set bits per word. The output must enumerate all set bits in order and fit before a
  `PROT_NONE` page. The line-end tests also use 11 files made by hand ending at a `PROT_NONE` page (#441: a `\r\n` in a block, across
  64-byte blocks, inside a 4 KB line page and across pages, a `\r` and a `\n`
  alone, a `\r` last), whose line ends `pp_count_lines` must count from many
  starts to every end, as a count a byte at a time does (a `\r\n` at its `\n`,
  so not by a query that ends at the `\n`), the line pages counted whole and in
  two windows cut around each line end, `pp_page_line` at every byte, and
  `pp_line_of`'s lines and columns near each line end from the cursor and from
  the pages;
- with files, each file with `-E`'s options (`-I`, `-isystem`, `-D`, `-std=`,
  `-ffreestanding`, `-target TRIPLE`, ...), with the requested preparation and a second window size, which must agree;
  `--window-bytes N` (ours alone, like `--location-limit`) sends every file of
  two windows or more through windows of N bytes, so that the vectorized side's
  windowed preparation of a whole unit is compared too;
- with `--tables`, the directive tables of every `.c` and `.h` file under each
  path, with `PPOptions.scalar` off and on, against the oracle (about 0.02 s for
  `src`, 0.6 s for the C library corpus).

In both, the printed text, with line markers and without, must lex back into
the stream's spellings, and a built-in case's `-P` text must give its recorded
digest.

Every case and file runs with clang's answers to the feature queries
(`--clang-features`, the oracle's mode), and a check runs a line of queries both
ways: by default they answer what buster implements.

`--clang-server PATH` sends the runs of `clang` to `tools/clang-server`: the
oracle cache's (`pp_test_clang_process`'s, for the cases and for the files
given to it, and the predefines' jobs'), the fuzz batch's, which start clang
outside the cache (`preprocessor_fuzz_clang_process`: its seeds, batches and
checks as before, its standard input a file, and its 30 s limit kept by the
client, which stops a server past it), and the other checks' that start clang
themselves (`oracle_serve_child`: the history's and the system warnings'
diagnostics, `pp_test_clang_diagnostics` and `pp_test_system_warning_clang`,
and the directives' commands, `pp_directive_test_command`: their diagnostics,
`-o /dev/null`, and the guards' text). Those run in the test's directory with
its environment without `CPATH` and `C_INCLUDE_PATH`, their standard input
`/dev/null`, and the streams they read captured, the others discarded, served
or as children alike. A part that started a server stops it as it ends
(`test_process_exit`), so that the server's CPU time is the command's.
`--differential` also runs each as before
and fails on a difference ([Served runs](oracle-cache.md#served-runs)).
These run as before:

- the library-builtin release fixture's 17 runs (`pp_test_builtin_release`),
  through a wrapper script, another program: it has a `--version` of its own,
  it reaches clang through its trampoline's `exec`, the awkward path the
  fixture checks, and `/bin/sh` sets `PWD` where the environment's is missing
  or stale, which LLVM reads for its working directory. A served run would
  stand for clang, not for the script;
- the predefines' shell commands (`predefines_test_shell`: `env -u CPATH -u
  C_INCLUDE_PATH clang ... 2>&1` and `clang --version | head -1`), through
  `/bin/sh` and `env`, with both streams in one pipe, and `clang --version` for
  the reference report (`clang_reference_output`), both streams in one pipe
  too: the server captures each stream apart, so their order within the pipe
  isn't its to give;
- the location option's checks, nested runs of this executable
  (`pp_directive_test_location_option`'s `/proc/self/exe` commands), whose
  clang runs are theirs: children of a command line the check fixes, with no
  server, and `benchmark-preprocessor --clang`'s `-E -P -o`, which writes a
  file;
- the guard counts of the directives' fixtures and of the files
  (`pp_directive_test_clang_guards`), whose `-Xclang -print-stats` prints
  LLVM's statistics, the process's counters, which a server's runs add up: they
  don't fit (`oracle_server_fits`), and run as children;
- the client's `clang -dumpversion`, its check of the server's release.

`--clang` also compares every case and file with `clang -E` and the same
options (but `--predefines`, `--location-limit` and `--window-bytes`, ours alone), token spelling by token spelling, and then where clang's line markers
put each token (its presumed line and include stack) with where ours put it. It
prints the first difference with the tokens around it. For files, our side
reads clang's own predefines for the options through `--predefines`, and clang
gets `--buster-headers`, which it hasn't, as ours' whole search
(`pp_clang_arguments`): after `-nobuiltininc`, each directory ours keeps, by
identity and a system directory over a user's (`pp_dedupe_directories`), with
its option, and in clang's resource directory's place a directory of links to
its headers but buster's; or nothing with `-nostdinc` or `-nobuiltininc`. The
files it finds through the links are compared under their names in clang's
resource directory, escaped as clang writes them, as ours names them. The macros at the file's end also compare against `clang -dM -E` with our own predefines. Without
files, `--clang` also checks the built-in predefines, the keywords and the
features:
- in 26 option sets (the ten modes from `c89` to `gnu23`, C94 as
  `-std=iso9899:199409` and as `-std=c89 -fdigraphs`, C94 and `gnu89` without
  digraphs, `-ffreestanding`, `-O2`, two combinations, the six ISA profiles of
  `docs/x86-target.md` and two with `-mtune`), `pp_predefines` must give
  `clang -dM -E` line for line, but for the patch release's three macros;
- `c_predefines.c`'s generated tables (each x86-64 feature's flag, closures and
  macros, each `-march` CPU's macro name and features, the `-mtune` names) must
  be what `c_predefines_test.c`'s generator learns from clang now;
- about 2,200 option sets must give `clang -dM -E`'s macros, and be accepted or
  refused alike: every `-march` CPU and `native`, every feature flag on and off
  on x86-64 and on the CPUs with the most features, each `-O`, `-f`, `-g` and
  `-m` option `c_predefines.c` reads, alone and in the orders that matter (an
  invalid value before the last of an option clang reads only the last of among
  them), each `-m` option that changes no macro (each flag alone, the hardening
  flags against each other, and each value option's rule at its edges), each of
  clang's `-m` aliases alone and against its option in either order, `-m`
  options clang refuses too (`-mavx512`), the 16 sanitizers with a macro or in clang's incompatible pairs, alone,
  in pairs and in pairs with either one turned off after them, each of them and
  each other group with `-fno-sanitize=all` after it and before it, and 400
  random combinations, some with those `-m` flags and aliases (`--seed N`
  changes them);
- `-E -dM` of a file with every kind of definition must be clang's byte for byte
  (but `__BUSTER__`), and `__FLT_EVAL_METHOD__` clang's under
  `-ffp-eval-method=` and without SSE;
- in each mode (the ten and C94), `__is_identifier` of every predefined name, and of clang's
  keyword candidates chosen apart from them (`pp_test_keyword_candidates`),
  must give clang's answer, and so must it in 25 sets of `-f` options
  (`pp_test_keyword_sets`: GNU's keywords on and off, in each order of
  `-f[no-]gnu-keywords` and `-f[no-]asm`, and the refused families turned off
  again);
- each refused option set must change clang's `-E` of a probe (from the set's
  `-std=` alone, or no options), and each taken one must give clang's tokens;
- in each mode, `__has_feature` and `__has_extension` of every name in clang
  23's `Features.def` must give clang's answers, including 45 sanitizer option sets and target queries;
- each of clang's 3,775 builtin names in 17 target, language and `-f` option
  configurations must give clang's `__has_builtin`, and `__has_constexpr_builtin`
  wherever its constant evaluator folds, and buster's table's gates must match
  clang's (the builtin targets check). Its plain library names are pinned to
  Clang 23.1.4's official build, CI's reference: a different build prints
  `expected clang 23.1.4, found …`, and only the plain names that build's
  vendor is known to classify differently (the named list
  `cbuiltin_library_table_differences`: Debian's and Ubuntu's packages drop
  `strlcat` and `strlcpy`) are skipped, so every version-independent answer and
  every difference no named build explains is still checked, and a fixture
  reruns the check under a fake Ubuntu clang 23.1.6 so the skip path is exercised under the reference too,
  reaching the real clang through a path with a space, quotes and `$;*`
  (`clang_release_wrapper`);
- buster's own headers (`src/buster/include`) against clang's, for each header,
  8 modes, hosted and freestanding (176 sets): with each set, clang's run must
  define the same macros (but the guards and helpers each names its own way),
  expand each to the same tokens, make the same declarations and give the same
  diagnostics; and our preprocessor with `--buster-headers` must give clang's
  tokens on all of them, with no warnings from the headers. Then, in each mode,
  hosted and freestanding, two units (32) include them with the C library's
  headers that define some of their macros or ask them for parts and clang's
  headers they don't supply (`<immintrin.h>` and others), buster's last and
  first: clang with them, searched as `--buster-headers` searches
  (`-Wsystem-headers`), must add no header warnings beyond clang's own-header
  run of the same unit/options and expand every macro as clang's own headers
  do. Warning subtraction matches the complete file, line, column, message and
  warning group, preserving duplicate counts; reference-only warnings may
  disappear. Include stacks and notes are not warning identities. Both runs
  must succeed, and the unit's own diagnostics still compare independently.
  `c_preprocessor_header_diagnostics_test.c` checks inherited, removed, new and
  duplicate warnings and rejected runs with synthetic system headers in C89
  and GNU17, hosted and freestanding, without depending on the host libc's
  warnings. Our preprocessor must still give clang's tokens,
  with no warnings from the headers; `-nobuiltininc` and `-nostdinc` must
  leave out buster's headers and clang's after them alike; a quoted name
  beside one of clang's headers must come from buster's when buster's has it;
  the files' comparison with `--buster-headers` must agree with clang on a
  unit of buster's and clang's headers (`<inttypes.h>`, which reaches buster's
  `<stdint.h>` through glibc's) and an `-isystem` directory's `<limits.h>`
  given after the flag, also with clang's links in directories whose names it
  escapes (a quote, a backslash, a byte past ASCII), on `__has_include` with
  the flag alone, with `-nobuiltininc` and with `-nostdinc`, and with clang's
  resource directory and buster's given again as `-I`, `-isystem` and
  `-idirafter` (13 ways, through a symbolic link, a trailing slash and `/./`
  too); and the benchmark's clang command, with 300 `-D` options and the
  search, must reach clang whole;
- the fuzz batch's cases must give clang's acceptance, and an accepted case's
  stream, printed with clang's -P spacing, must lex into clang's tokens (with
  a comment's `/` and a line splice's `\` as tokens, which only tokens printed
  next to each other make, and our tokens that don't lex back whole:
  `preprocessor_fuzz_lex_printed`). Where clang's text can't show where such a
  token ends (an unterminated literal off a pragma's line), clang's own tokens
  for the case alone (`clang -Xclang -dump-tokens`) must confirm ours; on a
  pragma's line that goes on past one (`#pragma omp` expands its tokens),
  which clang's tokens don't have, the case counts as unverified; a
  comparison that can't be made leaves its case without a result. With
  `--clang`, the batch first checks these on fixtures of its own, among them
  #263's second review's probes.

- the structure and definition fixtures' diagnostics must be clang's, byte for byte, and the
  guard fixtures' output and skips by guards clang's (`-Xclang -print-stats`),
  as every file's skips by guards must be. `sqlite3.c`, musl 1.2.5's 1,357 sources,
Lua 5.4.8 and this repository's translation units are token-identical;
`docs/c-preprocessor.md` has the configurations. The 9700X job's test step runs the cases
and the repository's translation units with `--clang`, and `--tables src`.

`--part K/N` (without files) runs the checks above that the deal gives part K of
N (`pp_test_sections`), so that the correctness list runs them as 4 commands of
one CPU, which its runner packs beside the others: whole, on 2 CPUs, they took
295 s on a hosted runner and 44 s on the 9700X, the list's longest command. Each
check weighs about its time on one CPU (the cases' parts and the fuzz batch's
workers counted whole; the option sets' check against `clang -dM` runs as 4
slices of its sets, and the fuzz batch as its own checks and each mode), and the
deal gives each, the heaviest first, to the part that weighs the least so far,
as the runner deals its shards. The N parts together run every check once; the
weights only balance them. A part fails if its pass that runs the checks meets
another sequence of them than the pass that weighed them (a check at another
place or past them), so that a check whose guard came to depend on another
check's work can't move between the parts unseen. The first line names the part
and its checks (`test-preprocessor: part K of N: C of T checks`). K and N are
digits alone, 1 ≤ K ≤ N ≤ 128; anything else, a missing value or a second
`--part` prints the usage before any check runs, which the list's part 1 checks.

The fuzz batch's options: `--fuzz N` cases per mode (0 for none), `--first N`
the first case's id, `--seed N` (1 by default), `--std c17|c23` one mode,
`--jobs N` worker processes (1 by default; the cases don't depend on it), and
`--print-case N`, which prints case N as clang reads it alone. Each
difference from clang is confirmed on the case alone; the first 4 that each
worker finds in a mode are minimized and saved as `fuzz_failure_N.c` in the
current directory. One block of 64 cases in 128 has every case read alone
too, which must give its batch's result, and a batch clang gives no result
for has its cases read alone. It exits with status 1 on any difference, a
batch that differs from its cases alone, or a case without a result. For a
qualification run (a million cases in each mode take about 7 minutes on the
9700X's 15 threads, and 15 to 24 on a 7940HS's 16, mostly clang's processes):

```sh
./build/compiler test-preprocessor --clang --fuzz 1000000 --seed 11 --jobs 16
```

`docs/preprocessor-fuzz.md` has the comparison's rules, the generator's
constructs and the qualification runs.
`./build/compiler test-preprocessor --generate-targets` prints `c_predefines.c`'s
generated block from clang 23 (on `PATH`), to paste over the old one when clang
changes; `docs/c-preprocessor.md` ("The predefined macros") has the procedure.

## Caret display (#2376)

`pp_render_diagnostic` writes clang's caret display (`TextDiagnostic`'s
`emitSnippetAndCaret`) under each located line it prints: the primary's, each
"expanded from" note's and an attached note's (`pp_diagnostic_snippet`, in
`c_preprocessor_history_impl.c`). Every diagnostic of the front end and of
code generation goes through it, at `-E`, `parse`, `-fsyntax-only` and `-c`:

```text
t.c:3:2: warning: hi [-W#warnings]
    3 | #warning hi
      |  ^
```

- **Default.** On, as clang's driver has it: `pp_parse_options` turns it on.
  `PPOptions.carets` zero, the API's default, which tests and benchmarks that
  build their options themselves take, leaves it off.
- **The line.** The place's physical line, from the file's line table
  (`pp_diagnostic_lines`, built once a file on its first diagnostic; no
  rescan a diagnostic), up to its first `\n` or `\r`; none at the file's end
  (a place past its last line end). Its characters as clang prints them:
  printable ASCII a column each; a tab, spaces to the next stop of 8, counted in
  bytes since the previous tab or the line's start (clang counts bytes, not
  columns); a well-formed UTF-8 character LLVM calls printable, itself, in LLVM's
  columns (`unicode_column_width`: 0 for a combining mark, 2 for a wide
  character; `c_unicode_widths.inc`); another well-formed one, `<U+XXXX>`; a byte
  of no well-formed character, `<XX>`. Its trailing NUL bytes past the caret are
  dropped. The plain runs and the line's end are found 64 bytes at a time; a
  special character, rare and cold, takes a step of its own, since its size and
  width come from its bytes and LLVM's range tables.
- **The gutter.** The place's presumed line (`#line`'s), right-aligned in
  `max(4, digits(line + N))` columns, `N` 16 or `-fcaret-diagnostics-max-lines=N`
  in 32-bit arithmetic, as clang's. Where a sum that wraps makes it narrower
  than the line's own digits, clang indents by a count that wraps too
  (gigabytes of spaces, which [the fuzzing](../preprocessor-fuzz.md) avoids);
  ours indents by none.
- **The caret.** Under the column that holds the place's byte (clang's
  `byteToContainingColumn`).
- **Highlighted ranges.** A diagnostic's ranges (`PPDiagnosticRange`, at most
  `BUSTER_PP_DIAGNOSTIC_RANGES`), which its producer adds just before it and
  clears just after it (`pp_diagnostic_range_tokens` for output tokens, clang's
  token range; `pp_diagnostic_range_characters` and
  `pp_diagnostic_range_offsets` for characters, clang's character range; as
  `diagnostic_spans` is set), are copied into its collected record and marked
  with `~` under its columns, but the spaces and tabs at their ends, the caret
  over them (`highlightRange`). Each is first mapped into the expansion the
  caret's line is in, as clang's `mapDiagnosticRanges` does on the expansion
  history (`pp_diagnostic_map_range`): an argument's substitution is clang's
  macro argument expansion, an expansion's invocation its expansion range; a
  range inside one macro's argument keeps its own spelling, one across a
  macro's body maps to its invocation, from its name to its `)`. The primary's
  maps into its file, each "expanded from macro" note's into that macro's
  expansion, as spellings in its body. The walks are iterative and bounded.
  A range's lines widen the snippet around the caret's, as clang's
  `maybeAddRange` does, to at most the line limit; the gutter then numbers
  them from the presumed line of the first range's start where it is earlier.
  A diagnostic with ranges shows its lines at the last one's place too.
- **Fix-its.** A primary or attached note owns up to four `PPDiagnosticFixIt`
  records: a removed character range and replacement text. Empty ranges
  insert; empty text removes. `pp_diagnostic_fixit_tokens`,
  `pp_diagnostic_fixit_insert` and `pp_diagnostic_fixit_characters` set a
  primary's pending hints, cleared by `pp_diagnostic_fixits_clear` after it.
  Notes carry their own ranges and hints. Output-token coordinates resolve
  only after their diagnostic path has ensured expansion history; lexical
  collection never starts a replay. Collected records own copies of all
  replacement strings, including each note's, so producer scratch may be
  reused before publication. Removed spans contribute the same highlighted
  ranges and snippet lines as Clang's; nonempty single-line text appears on
  an insertion line at its original display column. Tabs and Unicode source
  columns use the source line's existing column map. A note's replacement can
  therefore appear on another line of its snippet, as a typo correction's
  declaration note does. Hints are never printed with carets disabled.
  Caller-written macro arguments remain editable, and complete expansion
  boundaries map to their invocations. An interior replacement-list token
  has no editable caller occurrence and its hint is omitted. Header repairs
  replace editable names with their delimiters; trailing directive tokens
  receive line-comment insertions only in language modes permitting them.
  Named Unicode escapes retain canonical suggestion text for independent
  correction-note ranges and edits, including unevaluated strings.
- **Generated spellings.** Pasted tokens, stringification, builtin strings and
  `_Pragma` notes show their scratch spelling, with the generated token's
  ranges. Computed angled headers record a generated spelling only when a
  diagnostic needs it. `_Pragma` keeps its leading space and diagnostic byte offset.
  Paste records retain both replacement-list operands, including the ends
  of a chain, so the macro note highlights the whole paste. Scratch line
  numbers identify generated buffers and are allocation-dependent; they
  are not presumed source-file lines.
- **Which diagnostics have them** (clang's, diagnostic by diagnostic): a name
  that names nothing and its corrections (the name); a header not found (its
  name, quotes or brackets and all); an unknown or nonstandard escape (its
  backslash and character); an indirection of a non-pointer (its operand); a
  shift count past the width or negative (the count); a division or remainder
  by zero (the divisor); an assignment to what isn't assignable, an array or a
  const (the expression assigned to and the "declared const here" note's
  declaration); a register variable's address (its operand, without its
  parentheses); and an incompatible conversion's initializing, assigning,
  passing or returning (its source expression); an unknown attribute (its
  name, from its scope); a member of no such member, of a pointer or of no
  record (the base, and for no record the member's name too); and an
  assignment as a condition (the assignment); unused binary operands,
  uninitialized reads, array indexes, returned local expressions, and
  nonconstant initializers. An expression's range is its
  subtree's tokens, with the parentheses around it unless the diagnostic looks
  through them (`check_semantic_range`).
- **None again.** A diagnostic without ranges or fix-its at the last one's place shows no
  line, unless the last was a note and this one isn't (clang's `LastLoc` rule;
  `Preprocessor.diagnostic_caret_location`). A diagnostic counts once its notes
  are printed, an "expanded from" note once it is; the published diagnostics'
  owners pass the state on, as they do the include stack's.
- **Limits.** No line where the caret is past the line's 4,096th byte or the
  line is longer than 4,096 bytes (`MaxLineLengthToPrint`).
- **Options.** `-fcaret-diagnostics` and `-fno-caret-diagnostics` (the last
  wins; off drops the "N warnings generated." line too, as clang's);
  `-fdiagnostics-show-line-numbers` and `-fno-diagnostics-show-line-numbers`
  (no gutter); `-fcaret-diagnostics-max-lines=N`, clang's unsigned grammar
  (decimal, `0x`, `0b`, `0o`, leading-zero octal) on its last occurrence, a
  malformed value an error.
- **Other display controls.** `-fmessage-length`, `-ftabstop` and colors are
  not implemented. The standalone assembler's diagnostics
  (`assembler_driver.c`) do not use this C frontend renderer.
  `test-checker-driver --carets` measures what is left over the oracle suite
  ([the checker guide](checker.md)).

`./build/compiler test-carets [--clang PATH] [--fixtures DIRECTORY]` checks it
against clang, whole output (`c_caret_test.c`). Its cases are runtime data,
`tests/carets/catalog.tsv` (header `buster-fixtures v1 carets`), each line ID,
FILE, FLAGS, OPTIONS and NAME, tab-separated; every `.c` file of the directory
must be a case's. Each case's command line (OPTIONS, then the file) runs as
ours, a child of `/proc/self/exe`, and as clang's, both with carets on by
default, and their exit statuses and standard errors must be the same bytes
apart from scratch-buffer allocation line numbers. Cases flagged `scratch-lines` compare those numbers too. The normalizer replaces
only the line number in a complete
`<scratch space>:LINE:COLUMN: note: expanded from here` heading and its
immediately following matching source-gutter number. It preserves gutter width,
diagnostic columns, source bytes, carets, ranges, fix-its and all real-file line numbers;
FLAGS `prefix` marks a command line both refuse for its options, where ours
prints its usage after clang's error, which must start ours. The cases cover
the preprocessor's and checker's located diagnostics at a line's start,
middle and end, under `-fsyntax-only`, `-E` and `-c`; tabs; wide, combining,
control, zero-width, malformed and draft characters; the same place twice;
gutters from 4 digits to 10 and every option and value; an include stack; a
last line without a newline; CR LF and lone CR line ends; NUL bytes; and the
4,096-byte limits; and ranges: names through macros' bodies and arguments,
operands, counts and divisors with their parentheses, a mixed-sign
comparison's operands inside theirs (#4675), through a macro, over
lines and cut to the line limit, escapes in literals and header names not
found; independent primary and note fix-its, inserted parentheses and
operators, replacements and removals, multiline snippets, macro invocation
boundaries and caller arguments, const declaration notes, generated scratch
spellings, and declaration-visible `NULL`/`false` macro state for initializer
suggestions; repaired header names, directive-token comments across C90 and
GNU modes, and named Unicode escape corrections on attached notes. The
preprocessor's private ownership regression mutates producer
scratch after collection, and checks immediate and queued rendering, disabled
carets, suppressed warnings and hint isolation. Parser hints retain the completed
type boundary for missing `sizeof` and alignment parentheses. The other oracle
suites still compare with `-fno-caret-diagnostics` on both sides.

## Preprocessor benchmark

The exact commands, pinned inputs and raw reports for the #117 acceptance
refresh are in [the measurement record](https://github.com/buster14a/buster-performance/blob/a00d16e47b6f1090b8a0424ab0dd8cb4e6016713/docs/measurements/preprocessor-117-2026-10-23/README.md).
Its invocation scripts take a separate normal shared-host lock for each command.

`./build/compiler benchmark-preprocessor [--clang] [--markers] [--only
vectorized|control] [--read-limit N,...] [--listing-misses N,...] [options] file...` preprocesses each file with a new intern table and preprocessor. It measures 21 passes after a warm-up and reports median time, cycles
and instructions per input token and per output token, IPC, each phase's share
and time (read, lex, refine, directive tables, main loop/setup), the release after the
run (the files' mappings among it), `-E -P`'s throughput with its printing
(input bytes and output tokens per second, #124) and what a run did
(directives, runs, expansions, invocations, pastes, the `#if` lines and their
lengths, and the inclusions skipped by guards and by `#pragma once`).
It also reports explicit file-probe `open`/`fstat` attempts, including failed
opens and uncached aliases, the subset made by include searches, and the
`stat` attempts for embed lookup and search-directory setup. Repeated cached
include hits and misses make no file-probe calls. These are the preprocessor's
explicit calls, excluding the benchmark harness and libc's directory
enumeration internals. Include lookup time includes path construction, cache
lookup and first byte acquisition; embed lookup time includes its search and
`stat` calls. Both are inclusive intervals that overlap the phase breakdown;
never add them to it or subtract them again. Preparation and execution of the
found header are outside include lookup. The main-loop remainder also contains
initialization, as it did before this label made that boundary explicit.
The final-output copy shares count file runs, buffer runs and direct
object-like copies only when they write to the final stream; intermediate
captures do not enter the numerator. Their denominator is the final output's
tokens, including pragma records and one record per embed resource. The
remaining tokens are emitted individually or lifted from captured pragmas.
The older per-pass run totals still include intermediate captures and must
not be divided by the final output count to claim a share of that output.
`--read-limit` gives a list of the largest files a run reads rather than maps
(16 KB by default; 0 maps every file), each run in turn in every pass, which
must all give the same output. `--listing-misses` does the same for the failed
probes after which a search directory's names are first looked at (32 by default; 0 never
reads them: `docs/c-files.md`, "Search directories' listings"), each with each
read limit, so that one executable compares listings on and off, in turns.
The probe counts then also give the directories listed, the directories asked
for a subdirectory (`docs/c-files.md`, "A search directory asked for a
subdirectory") and the opens they saved.
`--clang` also times `clang -E -P` with the same options, a process per file, with `--buster-headers` translated to ours' search and every argument passed (`pp_clang_preprocess`). A failed clang run fails the benchmark and reports no timing.
Our predefines follow the target options as clang's do; `--predefines FILE`
still replaces them (the benchmark leaves it out of clang's command line). The
runs answer the feature queries as clang does (`--clang-features`), so that they
do the work `clang -E` does. The
default 9700X job runs the smoke command above on `main.c`, pinned to one allowed
CPU, with `--clang` on the daily and dispatched runs and on pull requests that
change `c_preprocessor_benchmark.c` (the `changes` job's `preprocessor_clang`),
and without it on every other run that measures the preprocessor: clang's times,
about 6 s of the step's 12, measure clang rather than this compiler. Like the
others, its measurements are informational.

`./build/compiler benchmark-preprocessor --defines [--only vectorized]
path...` times definitions and lookups alone (#121): every `.c` and `.h` file
under the paths is read and prepared once, then each of 21 passes after a
warm-up, file by file, defines its `#define`s, compiles its macros and looks up
its identifiers as the main loop does. Each pass must reproduce the same macro digest. It reports the medians in cycles per `#define`, per macro
compiled and per lookup. `docs/c-preprocessor.md` has the numbers for the C
library corpus.

`--guard-cost` times the vectorized kernels with the skip of guarded files and
without it (`PPOptions.no_guard_skip`). In this control, the
output's tokens must be the same (#120).

`--markers` runs and prints as `-E` without `-P` does: with the expansion starts
the line markers read and the history deferred (`PPOptions.expansion_starts` and
`defer_history`, as the `-E` driver sets them), the printing timed with its line
markers and reported as `-E with printing`; of the controls it takes
`--spelling-cost` alone, and refuses `--clang`. `--spelling-cost` times the
vectorized kernels with the printer's spellings by `pp_print_spellings`
(`spellings`) and by its general loop for every chunk (`per-token`,
`PPOptions.print_per_token`) (#649). Every run's
warm-up print, with markers or without, must give the same bytes, whatever the
implementation and the read limit. Both take the printer's own copies, its
line markers' batches among them, so the two rows differ in the spellings
alone, and each row's history in the job is its before. The 9700X job runs
both, with and without `--markers`, on `main.c` and the frozen `sqlite3.c`
where it measures the preprocessor, about 13 s.

`./build/compiler benchmark-preprocessor --tables path...` times the directive
tables alone (#118): every `.c` and `.h` file under the paths is read and
prepared once, then each of 21 passes after a warm-up builds every file's
table, which must be the same in every pass, and it
reports the medians per input token and per directive, IPC, and the scan's
share. Run it under the 9700X's lock with `taskset -c 2`;
`docs/c-preprocessor.md` has the numbers for the C library corpus. The default
9700X job runs it on `src`, pinned to one allowed CPU.

`./build/compiler benchmark-preprocessor --embed N` measures instead the text
`-E` prints for an `#embed`'s N bytes (random, from a fixed seed), by
`pp_embed_text_vector` in the printers' pieces, 21 passes after a warm-up:
medians per input byte, and the text's throughput. Every pass's text must be
the same. Run it pinned to one CPU; `docs/c-preprocessor.md` has
the 9700X's numbers.

## Preparation's request (#1369)

Preparation always runs the vector kernels: the lexer and the 512-bit
chunk/window refinement. A caller's request for scalar execution selected
whole-file scalar refinement until #2924 deleted it, and the scalar host, whose
builds took the scalar preparation always, went with #2924 too. Shared file
caches share one preparation. The window tests compare each windowed
preparation with the whole file's, and each windowed unit with the unit
prepared whole.
