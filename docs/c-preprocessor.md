# The C preprocessor

`src/buster/compiler/c_preprocessor.c` is translation phase 4 for one
translation unit. It reads the refined tokens of each file it includes
(`c_lexer.c`, then `c_refine.c`, `docs/c-refinement.md`) and produces one token
stream, plus `-E`'s text from that stream. It is #15's stage 2 and roadmap
item 2, tracked in #117 and its parts #118 to #125. This document records the
design, how it is checked against clang, the Zen 5 measurements, and what comes
next.

`c_preprocessor.c` keeps shared state, declarations, feature tables and reader
helpers; `c_preprocessor_impl.c` contains the private bodies, private tables
and generated predefines. `c_preprocessor_history.c` supplies the shared
history reader and diagnostic declarations, with recording and rendering in
`c_preprocessor_history_impl.c`. The implementation includes the private
literal evaluator in `c_preprocessor_literal.c`. FRONTEND reads these bodies
in ordinary unity builds; standalone consumers and the configured fuzz DRIVER
retain the complete module. Entry-point homes and runtime algorithms are
unchanged. The [build guide](commands/build.md#production-parsing-and-implementation-dependencies)
describes the dependency boundary.

The [2026-10-23 acceptance refresh](https://github.com/buster14a/buster-performance/blob/a00d16e47b6f1090b8a0424ab0dd8cb4e6016713/docs/measurements/preprocessor-117-2026-10-23/README.md)
records frozen source and corpus identities, the independent scalar reference (deleted with #2924),
lookup and final-output accounting, and the evidence for #118 through #124.
The earlier results below retain their original revisions and input scope.

## Results

**Token-identical to `clang -E`** (clang 23.1.1 on the 9700X, 23.1.3 locally),
under the configuration `test-preprocessor --clang` defines (see "The oracle"):

| Input | Translation units | Output tokens |
| --- | ---: | ---: |
| `sqlite3.c` 3.53, with glibc's headers | 1 | 707,153 |
| musl 1.2.5, every source of `src/*/*.c` and `src/*/x86_64/*.c`, as its Makefile builds them | 1,357 | 5,124,927 |
| This repository's translation units (at fbddd2e, with `main` at e71d7fd), with `-march=native` (AVX-512 intrinsic headers) | 19 | 12,070,090 |
| Lua 5.4.8 (`-DLUA_USE_LINUX -DLUA_COMPAT_5_3`) | 34 | 588,066 |
| The built-in cases (`pp_test_cases`, `tests/preprocessor/cases`) | 419 | |
| #109's generated cases in C17 and C23, against `clang -E -P`: the last campaign's and those after it, but for 4 that #247 fixes ([the fuzzing](preprocessor-fuzz.md), "Qualification") | 42,800,000 | |

The line markers agree too: where clang's `-E` markers put each token (its
presumed line, and its file and the files that include it), ours put it, on the
cases, `sqlite3.c`, musl, this repository's translation units and Lua.

**Speed**, measured on 2026-10-20 on the Ryzen 7 9700X (clang 23.1.1,
`build.sh`'s `-O3 -march=native`), pinned to CPU 2 and under the
`exclusive.sh` lock. Each run starts from nothing, as a compile of one
translation unit does: a new intern table and preprocessor, with every file
read, lexed, refined and indexed. Figures are medians of 21 passes;
`clang -E -P` was timed by the benchmark's fork-and-exec harness, writing to
`/dev/null`.

| Translation unit | Input tokens | Output tokens | Vectorized | Scalar twins | `clang -E` |
| --- | ---: | ---: | ---: | ---: | ---: |
| `sqlite3.c` | 1,243,768 | 707,153 | **12.00 ms** | 22.51 ms | 59.34 ms |
| `main.c` (this compiler, on top of `main` at 75261db) | 759,671 | 953,361 | **15.82 ms** | 24.13 ms | 89.83 ms |

| Translation unit | Cycles/input token | Cycles/output token | Instructions/input token | IPC |
| --- | ---: | ---: | ---: | ---: |
| `sqlite3.c` | 42.54 | 74.83 | 125.26 | 2.94 |
| `main.c` | 93.19 | 74.26 | 350.22 | 3.76 |

#193's review fixes (spacing through empty expansions, `__VA_OPT__` pastes and
the others in "Directives and `#if`") add 0.5% to 0.6% instructions and no
measurable time. In an A/B against the reviewed commit, medians of five
interleaved rounds:

| Translation unit | Reviewed commit | With the fixes |
| --- | ---: | ---: |
| `sqlite3.c` | 12.09 ms | 12.03 ms |
| `main.c` | 15.65 ms | 15.67 ms |

The second review's fixes (the inclusion's search position, the
`#__VA_OPT__` and `#line` spacing and anchors, `__BASE_FILE__`, and #192's new
hash) were also within noise against their reviewed commit:

| Translation unit | Reviewed commit | With the fixes | Instructions/input token |
| --- | ---: | ---: | ---: |
| `sqlite3.c` | 11.99 ms | 11.97 ms | 127.04 → 127.07 |
| `main.c` | 15.63 ms | 15.66 ms | 354.05 → 354.17 |

The third review's fixes come with #192's keyword list from clang:
- comma elision;
- `#__VA_OPT__`'s space;
- definitions checked where they are made;
- the signedness of character constants;
- `__TIMESTAMP__`;
- the features by mode;
- `#line`'s operands;
- the line markers' presumed positions.

Together they add 0.6% to 0.7% instructions and 1.1% to 1.4% time against their
reviewed commit (this branch's `main.c`, which has grown since the first table):

| Translation unit | Reviewed commit | With the fixes | Instructions/input token |
| --- | ---: | ---: | ---: |
| `sqlite3.c` | 11.99 ms | 12.12 ms | 127.07 → 127.99 |
| `main.c` | 18.74 ms | 19.00 ms | 358.03 → 360.01 |

`-E` costs about the same, timed as whole processes with `perf stat -r 21` over
four rounds on `sqlite3.c`:
- with markers, 19.34 → 19.41 ms;
- with `-P`, 17.75 → 17.65 ms.

That is 4.9 times `clang -E` on `sqlite3.c` and 5.7 times on `main.c`. clang's
time includes starting a process, which ours doesn't. With printing, as whole
processes (`perf stat -r 21`), `-E` takes 19.08 ms on `sqlite3.c` (17.59 ms with
`-P`) against `clang -E`'s 57.43 ms (57.18): 3.0 and 3.3 times. On `main.c` it
takes 23.33 ms (22.57). Where the preprocessing time goes, per phase:

| Translation unit | Read | Lex | Refine | Directive tables | Main loop (with directives) |
| --- | ---: | ---: | ---: | ---: | ---: |
| `sqlite3.c` | 2.8% | 20.0% | 29.8% | 1.9% | 45.4% |
| `main.c` | 2.9% | 8.9% | 16.2% | 1.0% | 71.0% |

`sqlite3.c` is mostly text: 79% of its output comes from runs of tokens copied
straight from the files. `main.c` is mostly expansion: the encoder's form
tables and the name lists are X-macros, so 100,629 object-like expansions,
21,730 invocations with 162,318 arguments, and 66,530 pastes make more output
tokens than there are input tokens.

**#109's cost.** The fixes for what #109's fuzzing found cost more. In an
A/B on the 9700X against `main` (e71d7fd), with this branch merged into it
(4c6160f), medians of two interleaved rounds (each round's figures within
0.4% of the other's):

| Translation unit | `main` | With #109's fixes | Instructions/input token |
| --- | ---: | ---: | ---: |
| `sqlite3.c` | 11.21 ms | 11.90 ms | 123.28 → 133.31 |
| `main.c` (`main`'s) | 25.23 ms | 26.37 ms | 340.41 → 372.80 |

At `4c6160f`, before #264, `sqlite3.c`'s lexing takes 0.36 ms more (the digit
separators, below) and
the main loop 0.38 ms more. On `main.c`, the main loop takes 0.79 ms more.

What they pay for, each a difference from clang that the fuzzing found:
- the spaces in a substitution, which follow clang's `NextTokGetsSpace` item
  by item, and the checks `## ##` and GNU's comma make at every paste;
- arguments expanded in the order of their parameters' first uses: a macro
  without `__VA_OPT__` lists that order when it is compiled, and one with it
  walks its body;
- before C23, the search for digit separators, which read every number's
  bytes (until #264, below), and the prefixes the mode lacks on unknown
  tokens (`u8''`);
- a paste's check of its operands for bytes past 0x7F, 64 at a time: an
  identifier written with UCNs pastes as written.

Their first versions cost 21% more instructions on `main.c` and 7.5% on
`sqlite3.c` than the branch's base did (on the 7940HS). Listing the arguments'
order and checking pastes 64 bytes at a time took back more than half of
`main.c`'s.

**#264's digit separators.** The lexer now ends a number before a `'` itself
before C23 (`C_TOKENIZER_NO_DIGIT_SEPARATORS`, in "Lexing by the language
mode" below), and the search is gone. `pp_prepare_options` sets it in
`PPPrepare.refine_flags`, which the lanes that prepare a cache's files take
too; the lexer's own default keeps C23's numbers. In an A/B on the 9700X of
`main` (f8e4834), #109's branch (7d5779b) and #264's merged with it
(e9f86d6), medians of two interleaved rounds:

| Translation unit | `main` | #109's fixes | With #264 | Lex phase | Instructions/input token |
| --- | ---: | ---: | ---: | ---: | ---: |
| `sqlite3.c` | 11.35 ms | 12.00 ms | 11.71 ms | 2.39 → 2.76 → 2.40 ms | 123.22 → 132.59 → 130.79 |
| `main.c` (`main`'s) | 26.15 ms | 27.40 ms | 27.27 ms | 2.30 → 2.57 → 2.35 ms | 320.23 → 346.71 → 344.59 |

The lex phase is `main`'s again, within 0.01 ms on `sqlite3.c` and 0.05 ms on
`main.c`: the chunk loop without separators is the C23 one with another table
(`docs/c-lexer.md`, "Numbers without digit separators"). The scalar twins'
lex phase goes from 3.84 to 3.21 ms on `sqlite3.c` and from 3.70 to 2.89 ms on
`main.c`. What remains above `main`'s (2.43 and 2.36 ms) is their count of the
prefixes the mode lacks, which tests every token for an unknown one (`u8''`):
about 12 instructions per token, where the vectorized count takes one.

**Budget.** The front-end plan (#115) proposed 2 ms to preprocess `sqlite3.c`,
about 16 cycles per output token, next to 2 ms for lexing every input and
1.5 ms for refinement. Measured: 12.00 ms in all, of which lexing is 2.4 ms,
refinement 3.6 ms, and directive tables and the main loop 5.7 ms, 2.8 times
the 2 ms proposed. Each phase's time includes the kernel clearing the fresh
pages it writes, 13% of the samples (see "Where the time goes"). "Next steps"
lists what would close the gap. Since then, #116's budget work has brought
refinement to 1.67 ms and the whole run to 10.0 ms (measured on 2026-10-22,
`docs/c-refinement.md`).

**Small files read.** Since #261, a unit reads its files of up to 16 KB rather
than mapping them ("Files"). Measured on 2026-10-22, that takes 1.9% to 2.3% off
a run and its release on `sqlite3.c`, `main.c` and musl's units, and 1.2% and
1.4% off whole `-E` processes on `sqlite3.c` (17.96 to 17.74 ms) and `main.c`
(37.60 to 37.08 ms).

## Object-macro eligibility cache experiment (#110)

The cheap first step of [#110](https://github.com/buster14a/buster/issues/110)
was measured on October 21, 2026 and **rejected**: caching whether an
object-like macro's body needs rescanning did not save more time than the
measured spread. No cache state, switch or benchmark overhead from this
experiment is retained in the compiler.

The reproducible prototype is
[`d8109dd8f40c03db6c0288056154308ca552ecc5`](https://github.com/buster14a/buster/commit/d8109dd8f40c03db6c0288056154308ca552ecc5),
on `codex/preprocessor-cache-110`, based on
`ea83392b5b7d0dbef35441c2b96a1eadd407da0c`. It adds a definition epoch,
advanced by definitions, undefinitions and macro push/pop, and an epoch-tagged
eligibility flag per macro. It caches both answers to "the body contains no
currently defined macro and no paste", leaving the existing body-copy,
spacing, location and rescan paths intact. Disabled macro names still prevent
direct copying; changing the disabled set does not invalidate this conservative
classification. Epoch wrap clears the tags. `PPMacro` grows from 56 to 64 bytes.

The classification has an exact scalar twin. Its vector path checks kind
bytes with bounded masked AVX-512 loads, then tests the macro bitset with
scalar loads for the selected identifiers; it uses no gather. Target assembly
was inspected. Both measured variants use this classifier, so their difference
isolates the epoch lookup and reuse within the instrumented prototype.

### Inputs and method

All target builds, tests and measurements took the shared 9700X lock, separately
per command. `build.sh` used Clang 23.1.1, `-O3 -march=native`, on the Ryzen 7
9700X. Timings were pinned to CPU 2. Each process ran one warm-up and 21 measured
passes per variant, rotating their order, with a fresh preprocessor and intern
table for each translation unit. Initialization, file reads, lexing, refinement,
directives and expansion are included; teardown, printing and external Clang
are outside the timed interval.
The table gives the median and the 10th/90th percentile samples. These are
end-to-end interleaved measurements, not isolated vector-kernel conditioning
experiments or a claim about a particular power-cap state.

The frozen inputs are under
`~/buster-fast-bench/preprocessor-corpora-astra-01a158dd/` on the 9700X:

- SQLite 3.53.2's `sqlite/sqlite3.c`, with the frozen Clang 23 and glibc headers:
  1,242,079 input tokens and 706,237 output tokens. Its SHA-256 is
  `0a409f1633283fa31a9126b11fbfd64a1991c5d30defad07e5745d4667f5e23d`.
- The libc workload is the 1,587 sources in `config/musl-ordinary.txt`, from
  Zig 0.14.1's patched musl 1.2.5, with the frozen generated-header overlay:
  18,698,194 input tokens and 6,005,081 output tokens per pass. This partition
  includes foreign-architecture sources and excludes four CRT/loader sources
  that require different flags. It is a preprocessing workload, not a musl
  build or a claim to cover all 8,983 C/header inputs in the mixed libc corpus.
  The input-list SHA-256 is
  `bf47f8562fd1df039a81464164df642c0efb7653e7cb91b0be964978929bb4dc`;
  `manifests/libc.sha256` hashes to
  `bf593a94954f3ed9431dd12e60233ec0229f7226a1fc270a701614a20f86baeb`.

These inputs differ from the earlier measurements above, so compare cache on
and off within this experiment rather than comparing their absolute times or
token counts with the earlier tables. The corpus README and manifests retain
the upstream versions, headers, generated overlay and licenses. No corpus
source is imported into this repository.

### Measurements and decision

| Input / process | Cache off, ms | Off p10–p90, ms | Cache on, ms | On p10–p90, ms |
| --- | ---: | ---: | ---: | ---: |
| SQLite, round 2 | 12.169 | 12.122–12.261 | 12.212 | 12.120–12.292 |
| SQLite, round 3 | 12.199 | 12.100–12.333 | 12.159 | 12.076–12.274 |
| SQLite, round 4 | 12.175 | 12.087–12.281 | 12.119 | 12.062–12.208 |
| SQLite, round 5 | 12.254 | 12.168–12.523 | 12.213 | 12.099–12.327 |
| musl, round 1 | 582.319 | 576.483–589.217 | 584.071 | 574.638–588.091 |
| musl, round 2 | 574.152 | 572.050–582.799 | 576.499 | 572.525–584.839 |
| musl, round 3 | 576.837 | 573.781–586.469 | 576.376 | 571.776–585.285 |

SQLite round 1 was a pilot with the same expansion/benchmark implementation
but an earlier test/main layout; it is excluded from the table. The unchanged
base compiler also took 12.126 ms on the same SQLite input. This control is
consistent with no demonstrated gain, but lacks the prototype's added scan
counters and is not an isolated measurement of their cost.

| Per pass | SQLite | musl |
| --- | ---: | ---: |
| Cache hits | 24,265 | 144,118 |
| Cache misses | 7,302 | 48,471 |
| Body tokens inspected, cache off → on | 56,561 → 10,731 | 542,337 → 103,197 |
| Instructions/input token, cache off → on | 129.64 → 128.82 | 227.65 → 227.21 |
| Object expansions already copied directly | 28,180 / 31,567 | 182,990 / 192,589 |

The scan counts fall by about 81%, but the uncached scan already inspects only
1.79 tokens per object expansion on SQLite and 2.82 on musl. Instruction counts
fall by 0.63% and 0.19%, respectively, including instrumentation. The time
difference changes sign on both corpora and is smaller than the pass spread.
Neither corpus demonstrates a repeatable gain. The added epoch checks and
macro-table field therefore do not earn their place under #110's acceptance
rule. Across processes, the medians themselves span 0.085/0.094 ms on SQLite
and 8.167/7.695 ms on musl (cache off/on), also exceeding the paired changes.

This result covers the eligibility cache only. Fully rescanned output replay
and argument-keyed function-like caching were not implemented or measured.
They remain separate hypotheses, requiring a profile that identifies enough
repeated expansion work to repay storage, lookup and provenance replay. An
epoch alone is insufficient for arbitrary output replay: with `A` expanding
to `B` and `B` to `A`, the painted result depends on which macro is disabled,
without a definition change. Dynamic builtins, `_Pragma`, function-like tails
and #108's expansion histories also have to be handled. This negative result
does not establish that every possible expansion cache would lose.

### Correctness and reproduction

The prototype runs every test with caching on and off, in vector and scalar
modes. On the 9700X the 88 existing Clang-compared fixtures, six cache fixtures,
guarded classifier tails (lengths 0–129, identifiers in every position), forced
epoch wrap, predefined-macro/keyword/feature checks and 432 generated cases
passed with zero cache mismatches. Generated cases use the unchanged #109
generator: 72 case IDs, seeds 1/7/99, C17 and C23. This is a cache equivalence
check, not #109's larger independent-oracle qualification. SQLite and all
1,587 musl sources also matched Clang in their 706,237 and 6,005,081 output
tokens, respectively, with zero cache mismatches.

For provenance composition, the prototype's core and tests were applied to
#108's draft at `42fbc1ed7654cd10420bfcfbc1636e1c6432968e`, preserving its
history hooks. Local tests passed the same cases, all 26 Clang diagnostic
checks and history run/lifetime checks; `main.c` matched in 1,482,336 tokens.
`pp_same_streams` compared expansions, substitutions, generated tokens, source
records and output runs as well as tokens and locations, with zero cache
mismatches. This composition is correctness evidence, not a 9700X performance
measurement. The standalone prototype also passed the local no-recursion
call-graph check (17 translation units, 6,234 functions, zero cycles).

Logs, source checksums and target assembly are retained on the 9700X under
`~/buster-fast-bench/cache-110/`. Every tracked prototype source matched the
`d8109dd` checkout. The tested/timed candidate binary SHA-256 is
`c64180d9476601c67c18f43c04a8266fed85a452123e9f46a17b9adf1a708a18`;
the unchanged control is
`f449cef953cff2ed28c44e79ceda3214b3bd6279d8b5784a1d6b95d990e57f65`.
To reproduce, use a separate checkout of `d8109dd` on the 9700X, build through
the shared lock, and run from that checkout (Bash):

```sh
EXCLUSIVE_OWNER=cache-110-repro ~/buster-fast-bench/exclusive.sh ./build.sh --config Release
EXCLUSIVE_OWNER=cache-110-repro ~/buster-fast-bench/exclusive.sh ./build/compiler test-preprocessor --clang
corpus="$HOME/buster-fast-bench/preprocessor-corpora-astra-01a158dd"
EXCLUSIVE_OWNER=cache-110-repro ~/buster-fast-bench/exclusive.sh taskset -c 2 ./build/compiler benchmark-preprocessor \
    -nostdinc -isystem "$corpus/headers/usr/lib/clang/23/include" -isystem "$corpus/headers/usr/include" "$corpus/sqlite/sqlite3.c"
mapfile -t units < "$corpus/config/musl-ordinary.txt"
for i in "${!units[@]}"; do units[$i]="$corpus/libc/musl/${units[$i]}"; done
EXCLUSIVE_OWNER=cache-110-repro ~/buster-fast-bench/exclusive.sh taskset -c 2 ./build/compiler benchmark-preprocessor \
    -std=c99 -ffreestanding -nostdinc -D_XOPEN_SOURCE=700 -Os \
    -I "$corpus/libc/musl/arch/x86_64" -I "$corpus/libc/musl/arch/generic" \
    -I "$corpus/musl-generated/obj/src/internal" -I "$corpus/libc/musl/src/include" \
    -I "$corpus/libc/musl/src/internal" -I "$corpus/musl-generated/obj/include" \
    -I "$corpus/libc/musl/include" "${units[@]}"
```

The prototype's default benchmark compares `vectorized` (cache off) with
`cached`; `--only all` adds both scalar variants. For corpus correctness,
replace `benchmark-preprocessor` with `test-preprocessor --clang`, keeping
the same input list and preprocessing flags.

## Design

### What is data-parallel, and what is ordered

Each piece is designed vectorized and branch-free first, with an exact scalar
path for its rare cases. Each had a scalar twin (`--scalar`, `PPOptions.scalar`)
that `test-preprocessor` compared on every case and file, until #2924 deleted
them; `pp_define`'s body scan keeps its twin for now ("Vectorized kernels",
below). The ordered part is C's macro
state: definitions, the disabled macros, and the invocations in progress.
That part steps from one event to the next (a macro name, a directive, the end
of a buffer), never from one token to the next. On `sqlite3.c` it handles
176,000 events for 707,153 output tokens. "Data-parallel design, piece by
piece" below gives each piece's design, its rare cases and its 9700X
comparison against the scalar twin it had.

### Files

Every file is read once per process: a file of up to 16 KB into an arena of the
file cache's, by a unit and by the lanes alike, and a larger one mapped (with
`MAP_POPULATE` when a unit or one lane maps it; "Small files read" below). It is
lexed, refined and given a directive table (`pp_prepare_into`), and it stays as
long as the file cache that holds it, because macro definitions point into the
tokens of the file that defines them. The cache (`FileCache`) keeps a record per
file identity (device and inode), so that two paths to one file are one file,
and a path entry per path looked up, with the file there or none, so that a
search makes no system call for a path the cache knows. A translation unit finds
files by path in a table of its own (`pp_lookup_path`, which starts at 1,024
slots and doubles) and asks the cache the first time; it copies a record's
prepared fields when it first enters the file, and keeps its own state about it
(`#pragma once`, the line cursor). Without a cache in `PPOptions.files`, a unit
makes its own; with one, the units and lanes that share it read each file once
(`docs/c-files.md`, #150).

- **Lexing by the language mode.** The lexer takes some of clang's rules as
  flags, and the others are applied around it:
  - clang's `c89` (`c90`, `iso9899:1990`) has neither digraphs nor `//`
    comments under `-E`, and its `iso9899:199409` (C94) is c89 with digraphs;
    `-f[no-]digraphs` sets digraphs in any mode ("The `-f` options"). The lexer
    lexes them so with `C_TOKENIZER_NO_DIGRAPHS` (`<:`, `:>`, `<%`, `%>` and `%:`
    are two punctuators each, so `%:define` is no directive and `<%=` is `<` and
    `%=`) and `C_TOKENIZER_NO_LINE_COMMENTS` (`//` is two slashes, so
    `a //* c */ b` is `a`, `/` and `b`), which `c_language_lexer_flags` gives
    for the mode (#288). A compile (a semantic consumer, `pp_line_comment_flags`)
    lexes `//` as clang's compiler does instead, with
    `C_TOKENIZER_LATE_LINE_COMMENTS` (#4751): a comment, but for a `//*` before
    the file's first one, which is `/` and a block comment. They are among the prepare flags, so files, `_Pragma`'s
    text, pastes (`<` `##` `:` and `/` `##` `/` form no token in c89) and the
    file cache's key follow them. The vectorized lexer has a chunk loop for
    each mode: without digraphs it is the default loop with another table of
    first-character channels (the same instructions), and without `//` comments
    its line-comment marks are empty (`docs/c-lexer.md`). clang compiles c89
    otherwise: there `//` starts a comment, with a warning, but for a `//*`
    before a file's first line comment, which is `/` and a block comment. That
    warning (#4791, clang's `ext_line_comment` in `-Wcomment`, which `-Wall`,
    `-Wmost`, `-pedantic` and `-Wcomment` give and `-Wextra` alone does not)
    is carried as a `BUSTER_PP_LINE_COMMENT` raw error at the token after the
    file's first `//` (`PPFileData.line_comment`), read once an inclusion
    where that token, or a range spanning the comment on its token's line, is
    read actively (`pp_read_raw_errors`); a skipped range that spans it takes
    it silently, as clang's raw lexer does, and the file's end gives it where
    no token follows (`#endif // GUARD`). The tape front leaves a c89 or C94
    file with a `//` to the full pipeline where the warning is given
    (`BUSTER_PP_TAPE_LINE_COMMENT`).
  - Digit separators are C23's. Before it, a `'` ends a pp-number and starts a
    character constant: clang lexes `1'000` as `1` and the unterminated
    `'000`. The lexer does that itself with `C_TOKENIZER_NO_DIGIT_SEPARATORS`,
    which `pp_prepare_options` sets in those modes, in both of its paths (the
    chunk loop's copy for it classifies with a table in which no character
    follows a separator, and is otherwise the same code), so files, scratch
    text and pastes are all lexed so, at no cost. Until #264 a pass after the
    lexer read every number's bytes for a `'` and lexed the rest of the file
    again from each one (#109's cost, above).
  - The `u`, `U` and `u8` prefixes are C11's, and `u8` on a character constant
    is C23's (`L` is every mode's). Before those modes, clang lexes `u'a'` as
    the identifier `u` and the constant `'a'`, so a macro named `u` expands
    there. After lexing, `pp_count_splits_vector` looks the kinds up 64 at a
    time (one `vpermi2b` over the mode's mask), and the rare literal it finds
    is split in place into the prefix and the literal from its quote
    (`pp_split_prefixes`), before refinement interns the prefix. The prefix
    ends after its last `u`, `U` or `8`, so a line splice before the quote stays
    between the two, where refinement reads it as no whitespace. Scratch text
    (`_Pragma`, pastes) is lexed the same way, and a paste that would form such
    a literal is an error, as in clang.
  - Trigraphs are replaced in the ISO modes before C23 (`-std=c89` to
    `-std=c17`), clang's default, and wherever `-trigraphs` or `-ftrigraphs`
    asks for them (`-fno-trigraphs` turns them off). The lexer, refinement and
    the printer read them with `C_TOKENIZER_TRIGRAPHS`.
  - Spellings the preprocessor makes are read again as clang reads them. Some
    are final, as clang's clean tokens are: stringized strings, and the
    builtins' strings and numbers. Their scratch arena (`pp_scratch_clean`)
    tells `pp_without_splices` to leave them alone, so `S(??\`, a line
    splice, then `=)` stays `"??="`. Pastes and `_Pragma`'s text are lexed
    again, so their line splices and trigraphs still come out (`pp_scratch`).
  - `pp_remove_splices` copies a spelling only when the printer's rule
    (`pp_print_unspliced`, below) says it may hold a splice: a backslash
    before a byte up to `' '` or at its end, or with trigraphs any `?`
    (`pp_splice_possible_vector`, 64 bytes at a time). The scalar lexer's
    characters give any other backslash back as written, so a literal with
    escapes keeps its bytes rather than a copy (#1388). `test-preprocessor`
    checks the rule against a count of its splices, and the cleaning against
    the bytes wherever the rule finds no splice, on 40,000
    random spellings ending at a `PROT_NONE` page.

- **Directive tables** (#118). A vectorized scan (`pp_scan_directives_vector`)
  finds every `#` that starts a line (the lexer's start-of-line bit), with its
  kind and the token where its line ends. `pp_finish_directives` pairs the
  conditionals (`pp_pair_conditionals_vector`, or the stack): each conditional
  points to the next directive of its group (`#elif`, `#else` or `#endif`), so
  skipping a group that isn't taken is a jump. An unterminated group points
  nowhere, and the error comes when the file ends.
- **The structure's notes** (#118). The table also keeps what a skip must
  still report, since clang reports it while it skips: an `#elif`, `#elifdef`,
  `#elifndef` or `#else` after its group's `#else`, a group without its
  `#endif` (when the skip goes to the end of the file, innermost first), and
  `#elifdef` and `#elifndef`, a C23 extension before C23 (`pp_note_directives`,
  `pp_report_skipped`). The vectorized pairing tells whether a file has any
  (a group whose `#else` isn't last or whose answer is missing), and only then
  are they built: none of the C library corpus's 8,983 files has any, and a
  skip over a file without notes checks one count.
- **Include guards and `#pragma once`** (#120). A file's guard is the one
  clang's multiple-include optimization finds (`pp_find_guard`). The file is
  null directives (`#` alone), then `#ifndef X`, with extra tokens or not, or a
  `#if` whose line is `defined X` or `defined(X)` under an odd number of `!`
  and any parentheses (`#if ((!(defined(X))))`). The group has no other
  branch, and only null directives follow its `#endif`'s line. Comments don't
  count; any other directive or token does. Like clang, the guard skips the
  file only once an inclusion that took the guard's group has ended
  (`PPContext.guard_taken`, `PPFileData.guarded`). So a file included from
  inside itself is entered again (`xmmintrin.h` through `emmintrin.h`), and so
  is every inclusion while `X` was defined before the first. After
  `#pragma once` or `#import` no inclusion reads the file. The skips are
  counted apart (`PPStatistics.skipped_guards` and `skipped_once`):
  `sqlite3.c` skips 98 inclusions by guards and `main.c` 497, clang's counts
  exactly. The skip saves little, since entering a guarded file again is
  already a jump from its `#ifndef` to its `#endif`.
  `benchmark-preprocessor --guard-cost` measures it against runs that enter
  the files (`PPOptions.no_guard_skip`). On the 9700X (medians of three runs
  of 21 passes, CPU 2) it saves 0.2%: `sqlite3.c` takes 13.33 ms against
  13.36 ms, with 98 skips, and `main.c` 26.45 ms against 26.50 ms, with 512.
- **Lines.** `pp_line_of` counts newlines (64 bytes at a time, with popcounts)
  from a per-file cursor, because the preprocessor asks about later places as it
  goes (`__LINE__`, diagnostics, line markers). Each file's lines are counted
  about once. For a file prepared a window at a time (two windows or more), the
  lexer read those bytes long before, so `pp_prepare_windows` counts its line
  ends while each window is in the caches, right after the window's directive
  scan (`pp_count_page_lines`). It keeps the count before each 4 KB page
  (`PPFileData.line_pages`), which a unit's data copies from the file cache's
  record. A `\r\n` counts once, at its `\n`, also where a page or a window ends
  between the two. The whole 64-byte blocks up to a page's end go by a popcount
  of their `\n`s, a few instructions each; when one of them has a `\r`, they are
  counted again exactly, a block at a time (`pp_count_block_lines`), and so is a
  block that two windows share, in two parts. `pp_line_of` then counts from the
  cursor when the cursor is on the place's page before the place, and from the
  page's start otherwise: at most 4 KB per question. A count of the bytes up to
  a place (`pp_count_lines`) reads the file's byte after its last one, within
  the file's length: a `\r` there that a `\n` follows ends no line before the
  `\n`, so that a question about the `\n` itself gets the `\r`'s line, and
  counts from the cursor and from a page add up alike (#441). Its column walks
  back to the line's start by the same rule.
- **Memory.** Each column of the files' tokens has an arena of its own: kinds,
  starts and values. A file's columns are pushed for the lexer's bound, one
  token per byte, then trimmed to the tokens it has. Before this, the columns
  of every file shared one arena, and the unused room between them was cleared
  too wherever a huge page held a used byte: 9 bytes per input byte.
- **Tables of a fixed size** (#652). The records' tables (ranges, files,
  macros, items and the rest), the three stacks' token columns and a unit's
  own file cache are pushed whole as the unit starts, as the tables of one
  arena (`arena_reserve_tables`, #1128), all of it base pages: `pp_tokens_plan`
  lays out a stack's columns as `pp_tokens_reserve` lays out the output's in an
  arena of tables of its own. The stacks' columns and the file cache had four
  arenas of their own. An arena costs 2 to 3.4 µs on the 9700X with its
  teardown, in its mapping, its protection change and, once touched, its own
  page tables, though a small unit touches a page of each or none (a benchmark
  of 90 reservations in a forked process, each committing 64 KB and touching a
  page: 3.35 µs each at 64 GB, 2.11 at 2 MB, 1.36 as ranges of one mapping,
  0.49 for the page's fault alone; [the
  record](https://github.com/buster14a/buster-performance/tree/d4352c81c89636292dff9b35be12a958b0e75223/docs/measurements/fewer-arenas-652-2026-11-03)).
  Huge pages past each table's first pages took an advice call for each table
  and split the mapping around them: an empty file's `-fsyntax-only` makes 12
  `madvise` calls rather than 54, and 186 system calls rather than 237, on the
  9700X. None of the tables grows large enough for base pages to cost the large
  units much: on `sqlite3.c` the macros touch the most, 368 KB, and on this
  compiler's `main.c` the items 1.9 MB and the macros 1.1 MB. The output's
  columns keep an arena of tables of their own, whose huge pages pay on large
  units, and a history table that outgrows its slice still moves to an arena of
  its own. On the 9700X, `time-runs --copies 3` against main (with #1203's
  arena of tables) in three rounds, with main again as the floor (within
  1.3%): an empty file's `-fsyntax-only` took 6.4% to 7.1% less wall time, its
  `-E -P` 8.0% to 8.3% less and a one-line `-c` 4.5% to 5.1% less, the
  kernel's time (the empty file's kernel instructions went from 3.27 to 2.84
  M, while its user cycles read 1% to 2% over their floor). This compiler's
  `main.c` took 0.8% to 0.9% less for `-E -P`, `sqlite3.c`'s `-E -P` 0.2% to
  2.1% less (the floor −0.9% to +0.5%), and its `-fsyntax-only` and `-c` were
  within the floor's spread. Putting the stacks' columns and the cache among
  the tables alone, each table with its huge pages, was no faster than main.
  A unit's own file cache keeps its four arrays among the unit's tables too
  (records, identity slots, paths and path slots, `file_cache_start`), as
  zero as the cache itself, so a unit neither writes the cache's 120 KB
  (`file_cache_initialize`'s `*cache = (FileCache){ 0 }`, 30 pages of it the
  lanes' arenas) nor reserves an arena for each array. A cache that units
  share (`PPOptions.files`) is still made with `file_cache_initialize`, its
  arrays in arenas of their own. What walks the lanes' arenas
  (`pp_release_file_columns` after the run, `file_cache_release`) walks only
  the lanes whose arenas were reserved (`FileCache.lanes_reserved`, a bit a
  lane, #1444): a walk of all 256 read and then wrote every one of those
  pages, 63 of an empty file's 98 faults in the unit's tables on the 9700X,
  and a release that cleared the whole cache wrote them again.
- **Small files read** (#261). A unit reads each file of up to 16 KB that it
  opens into its lane's bytes arena in the cache
  (`BUSTER_FILE_CACHE_READ_LIMIT`), as `c_files.c`'s lanes read theirs, and maps
  the larger ones. A mapping costs an `mmap` and, when the unit is released, an
  `munmap`; a read costs a copy into the arena, whose pages the kernel clears
  when they are first touched. `benchmark-preprocessor --read-limit` measured
  the limits against each other on the 9700X on 2026-10-22, each limit in turn
  in every pass of one process, pinned to CPU 2. Each figure is in ms, the
  median of three processes' medians of 21 passes: the run, then the release
  after it (`pp_release` and `intern_release`), which the run's time leaves out:

  | Files read | `sqlite3.c` | Release | `main.c` | Release | musl's 1,357 units in all | Release |
  | --- | ---: | ---: | ---: | ---: | ---: | ---: |
  | None (every file mapped) | 11.40 | 0.66 | 25.54 | 1.02 | 450.3 | 176.8 |
  | Up to 4 KB | 11.38 | 0.50 | 25.48 | 0.75 | 444.9 | 166.3 |
  | Up to 16 KB (the default) | 11.35 | 0.45 | 25.45 | 0.60 | 449.3 | 163.6 |
  | Up to 64 KB | 11.37 | 0.42 | 25.60 | 0.49 | 451.8 | 162.5 |
  | Up to 256 KB | 11.54 | 0.44 | 26.02 | 0.38 | 452.8 | 164.0 |
  | Every file | 12.04 | 0.28 | 26.20 | 0.35 | not run | not run |

  With 16 KB, the run and its release take 2.2% less on `sqlite3.c` (12.07 to
  11.81 ms), 1.9% on `main.c` (26.55 to 26.06) and 2.3% on musl's units (627.1
  to 612.6). Most of it is the release, which no longer unmaps the small files:
  `sqlite3.c`'s unit reads 159 of the 175 files it opens, and `main.c`'s unit
  293 of the 397 it opens. The run gains 0.2% to 0.4%, in its probes: 0.69 to
  0.66 ms on `sqlite3.c`, 1.55 to 1.47 on `main.c` and 65.2 to 61.9 on musl.
  Reading larger files loses: `sqlite3.c` itself is 9.5 MB, which a read copies
  into fresh huge pages where a mapping takes the page cache's own (its probes
  take 1.40 ms). On musl, 4 KB runs 1.0% faster than 16 KB and releases 1.7%
  slower, 0.2% less in all: at 16 KB, 228 of the 1,357 units read more than the
  arena's first 64 KB, which are base pages, and touch a huge page that the
  kernel clears whole (15 µs; at 4 KB, a unit reads 12 KB on average, and none
  does). On `sqlite3.c` and `main.c`, 16 KB is 0.8% and 0.7% better than 4 KB.

  As whole `-E` processes (`perf stat -r 21` of `-E -P` into `/dev/null`, pinned
  to CPU 2, three rounds by turns with `main`'s compiler at 7b1b0ce; the median
  round's mean), `sqlite3.c` took 17.74 ms against 17.96 (1.2% less), and
  `main.c` 37.08 ms against 37.60 (1.4%). musl's 1,357 units, a process each,
  one after another, took 1.914 s either way: the 11 µs a unit saves is within
  that loop's noise (0.7%), since a unit's run and release are 0.45 ms of each
  process's 1.41 ms.

### Macros

The macro table is indexed by `IdentId` (`macro_of`). The vectorized main loop
tests a bitset of the names that have macro records (`is_macro`). It includes
the sentinel records for poisoned names and `defined`, which must stop a run
even though `#ifdef` does not consider them definitions. A definition records
where its replacement list is in the defining file's tokens, and nothing is
copied (#121). A redefinition that differs (C 6.10.4p2: the same form,
parameters, replacement list, and whitespace in the same places) is diagnosed,
and replaces the old definition either way.

Complete empty and one-name parameter lists take a direct definition path;
variadics and malformed lists keep the ordered reader. Parameter validation
keeps a bounded source-list scan for up to 16 names (#615). The seventeenth
parameter materializes a temporary name-to-ordinal
index, with a geometrically grown, half-full hash table in scratch memory.
Its descriptor also lives in scratch memory, so ordinary macros carry no
inline index arrays in their stack frame.
Duplicate checks stay in source order, and the same index validates every
`#parameter` in a large replacement list. The count stays 32-bit until the
4,096-parameter limit has been checked, including malformed longer lists.
Allocation failure is fatal and releases the temporary index.

A function-like macro is compiled at its first expansion (`pp_compile_macro`)
into body items: tokens, parameters (by index), `#` with its parameter, `##`,
and `__VA_OPT__` with its content. Each parameter gets a bit saying whether it
is ever substituted expanded, so arguments only `#` or `##` use are never
expanded.

That first expansion stores the parameter ids as before. Small lists look
them up in place through a cached id view and count: 0--4 names use a bounded
scalar lookup, and 5--16 a masked AVX-512 comparison.
Larger lists rebuild the temporary
index to resolve replacement identifiers and stringizing operands. The
implicit `__VA_ARGS__` keeps an earlier explicit parameter's ordinal;
GNU named variadics use their own name. The index is released after each
definition or first expansion. Unused definitions retain no extra table, and
later invocations consume the already compiled parameter ordinals.

The [locked 9700X qualification](https://github.com/buster14a/buster-performance/blob/e062c126339b017b5bec5d24f7413eec3a0d9708/docs/measurements/macro-parameters-615-2026-10-27/README.md)
compares `92c025e7` with implementation `ef1300a3` over six frontend code
placements and fresh executable copies. At 4,000 parameters, invoked macros
take 5.399 to 0.980 ms and 161.32 to 8.32 million instructions; unused
definitions take 3.613 to 0.691 ms and 115.84 to 2.40 million instructions.
The 10,000 four-parameter macro control retains a 0.032 ms wall cost (+0.88%)
and +1.60% user cycles. Empty/one-name instruction counts stay near baseline;
SQLite does not establish a whole-compiler timing gain. The record retains
all samples, memory observations, comparison floors and earlier candidates.

The producer `pp_compile_macro` also records literal runs for the consumer
`pp_substitute`. A `PP_ITEM_TOKEN` uses its otherwise unused 16-bit
`parameter` field for the number of consecutive literal items after it,
capped at 65,535; `PPItem` remains eight bytes. A backwards pass computes
every suffix once, including suffixes that substitution can enter after a
paste. Items must be adjacent both in the recipe and in the defining file's
token indices. Removing a `__VA_OPT__` closing parenthesis therefore ends a
run, and substitution additionally checks its active optional-content bound.
The metadata is immutable after successful compilation and lives with the
macro's recipe; a failed compilation discards its items as before. Longer
runs become copies of at most 65,536 tokens, without a new allocation or
changing the scalar substitution loop. Measurements include this one-time
producer cost as well as repeated substitution.

### The main loop

The main loop (`pp_run_contexts`) reads from a stack of contexts. A context is
either a file (its tokens up to its next directive) or a buffer of tokens (a
macro's expansion, an argument being expanded, or a directive's line):

- **Runs.** Tokens that name no macro go straight to the output, 64 at a time.
  `pp_copy_file_run_vector` finds a run's identifiers with one compare and tests
  their ids against `is_macro` one by one; on Zen 5 a gather is 64 uops. It
  then stores every column with whole-vector stores: kinds without the
  start-of-line bit, flags from the leading-space and start-of-line bits, and
  values and locations offset into the translation unit's location space.
  `pp_copy_buffer_run_vector` does the same for buffers, and paints a name of a
  disabled macro (`BUSTER_PP_NO_EXPAND`). A painted name never expands again, as
  in clang.
- **Object-like macros.** One whose body names no macro and has no `##` is
  copied to the output directly, the commonest expansion (a constant: 28,197 of
  `sqlite3.c`'s 31,587). Any other is built in a buffer and pushed as a context,
  with the macro disabled until that context is popped.
- **A file's text** (#117's budget). When nothing would take a file's tokens
  elsewhere or count them (no capture, stream, limit, poisoned name, pending
  flags, `-E` markers or raw-string error), `pp_step_file` copies a run with
  `pp_copy_file_text_vector`. It writes an object-like macro whose body is one
  token that names no macro in the name's place in the run's block, and goes on
  (`sqlite3.c`'s 12,431 of 13,197 such expansions in its text), with the
  record, history and statistics `pp_expand_file_direct` would leave. At any
  other name the run stops, and the step tries `pp_expand_file_direct` (a body
  that names no macro and has no `##`, written into the target), then
  `pp_invoke_file` (below), then `pp_expand_current`, and goes on with the
  next run without going back to the main loop.
- **Simple invocations.** A macro whose body has only tokens and parameters is
  `BUSTER_PP_MACRO_SIMPLE`. An invocation of one, given as many arguments as it
  has parameters, none of the used ones naming an enabled macro, is finished at
  once (`pp_finish_simple`), without the invocation stack. When every name in
  its expansion is a disabled macro's (painted) or one `pp_expand_file_direct`
  would write, `pp_emit_simple` writes the expansion into the output, its body's
  runs and arguments 64 tokens at a time. It leaves the history, statistics and
  state that the substitution, its buffer, the buffer's steps and its pop would
  leave. In a file's text, `pp_invoke_file` finds the arguments in the file's
  tokens (`pp_scan_arguments`) and writes them from there, never copying them
  into `pp->arguments`. Everything is checked before anything changes, and an
  invocation that isn't simple goes to `pp_expand_current`.
- **Templates** (#117). In a vectorized run whose history is deferred, a simple
  macro whose body has at most 16 tokens gets a template when it is compiled
  (`PPTemplate`, `pp_compile_macro`): its tokens as the output stores them, each
  parameter's index, and masks of its parameters, its names and the spaces
  before its items. An expansion of at most 16 tokens is then built in registers
  and stored at once (`pp_template_write`). Each segment (a run of the body, an
  argument, or the body of a name that goes straight in) moves to its place with
  one masked permute, and the spacing rules apply to the whole expansion as
  masks. It goes into the output (`pp_emit_template`), or into the expansions
  when a name in it must be read again (`pp_substitute_template`). Which of a
  template's names are painted or go straight in is found once, and kept while
  no macro is defined or undefined (`Preprocessor.macro_epoch`) and the names'
  macros stay enabled (`pp_template_names`). A plan with a painted name isn't
  kept, since it depends on the expansions under way. An expansion's size comes
  from the template and its arguments' lengths (`pp_template_size`). A run
  that records the history goes item by item as before, and makes no
  templates: that path is the templates' twin. `test-preprocessor` compares
  each case's deferred run with its recorded one, and each fuzz case's deferred
  run with its recorded runs.
- **Templates with `##` and `#`** (#117). A function-like macro of at most 16
  items of tokens, parameters, `##` and `#`, without `__VA_OPT__`, each `##`
  between a token or a parameter and not before the variadic parameter (GNU's
  comma), gets a template too, with masks of its `##`s, of each chain of pastes'
  first and last operands and of its `#`s. Its invocations, collected
  (`pp_finish_simple`) or in a file's text without `#` (`pp_invoke_file`), are
  planned first and change nothing until the plan holds
  (`pp_template_operators`, `pp_plan_operators`): each operand of a chain must
  have at most one token, and where two or more have one, they must be
  identifiers and numbers spelled in at most 64 ASCII letters, digits and `_`,
  an identifier or a number first. Each paste then makes an identifier or a
  pp-number without lexing it, as `pp_paste`'s own test finds; anything else
  takes `pp_substitute`. Then the pastes and strings are made in the items'
  order, as `pp_substitute` makes them, into the scratch text and the intern
  table with their statistics and poisoned names' errors (`pp_template_make`),
  and `pp_template_write` writes each chain's token or `#`'s string, if any, as
  one more segment: it takes the space pending before it (with its first item's
  own), and its flags are an argument's placed first, moved past empty operands
  or pasted onto, as `pp_substitute` gives them. A name a paste makes of a macro
  that expands (but the invoked one) is read again from the expansions; any
  other macro's is painted where the expansion goes straight out. An empty
  expansion's trailing space is any of its items' but a `##`'s, which
  `pp_substitute` doesn't read.
- **Arguments expanded in place** (#117). An argument of a simple macro's
  collected invocation whose enabled macros' names are all direct objects
  (object-like, not builtins, with a body without `##` that names no macro:
  `pp_direct_object`) or names of invocations whose expansions are final (below)
  has the expansion the main loop would give it behind its barrier, made in
  place without a capture (`pp_argument_in_place`, then
  `pp_expand_argument_in_place`, from `pp_finish_simple`, in the general path's
  order). Its other tokens are copied in runs, each with the flags pending
  before it on its first token, and each direct object's body takes its name's
  place under an expansion record of its own, its first token with the name's
  flags, as `pp_expand_object` gives them. A disabled macro's name isn't painted
  there, where the main loop paints it: the expansion's rescan or
  `pp_emit_simple` paints it as surely, as for an argument that needs no
  expansion. The tokens go at the end of `pp->arguments`, where the argument's
  record then points, so the templates and `pp_substitute_simple` take them as
  they take an argument written so. The statistics are the main loop's: the
  expanded argument, its direct expansions, and a buffer run where the argument
  starts and after each name or invocation it expands, while tokens are left.
  An argument without room to expand in (its tokens, or its origins as the
  history records them) is a fatal error that ends the run before anything is
  substituted, as the main loop stops before it substitutes.

  An invocation in such an argument (`pp_nested_invocation`) is taken in a run
  with templates (its history deferred) when its macro has one, simple or with
  `##` and `#`, its `(` follows its name and its `)` is in the argument, it is
  given as many arguments as it takes, none naming an enabled macro, and its
  expansion has 1 to 16 tokens (none, for pastes that make nothing) and names no
  macro its rescan would expand: its body's names and the names its pastes make
  are the invoked macro's, a disabled macro's, or no macro's. Its arguments'
  records point into the argument, and its plan (`pp_template_operators`) is kept
  for the expansion (`Preprocessor.nested`, 8 for one invocation's arguments).
  Its expansion (`pp_expand_nested`) is what the general path's substitution
  writes into the expansions, behind the barrier where nothing goes straight out
  (`pp_template_make`, `pp_template_write`), read back as the main loop reads it:
  its first token with the name's flags (with what was pending before the
  name), the names of the invoked macro and of disabled macros painted, which
  the rescan of the outer expansion would otherwise find enabled, and its
  trailing space pending for the next token as the buffer's pop leaves it, or
  for an empty expansion the name's flags pending, as `pp_finish_simple` leaves
  them. It counts the invocation, its arguments and the buffer run that reads
  it. On `sqlite3.c`, the invocations in arguments are mostly glibc's
  `math.h` declarations (`__MATHDECL_1 (type, __CONCAT (__, function), ...)`,
  `__SIMD_DECL (__MATH_PRECNAME (function, suffix))`); one whose expansion names
  a macro that expands (`__MATH_PRECNAME` as `__CONCAT (name, r)`) takes the
  main loop.
- **Function-like macros** (`pp_invoke`). When the `(` and `)` are both in the
  top context, which is the common case, `pp_collect_arguments` finds the `)`
  and the separating commas 64 kinds at a time and copies the arguments in one
  go. At depth zero, if no opener precedes the first closer in a block, its
  comma and closer masks already identify the separators and end; no depth
  prefix scan is needed. A block with no parentheses at positive depth also
  needs no prefix scan. Blocks containing nested transitions use the existing
  scan, and the same masked input bounds, separator limits and fallback rules
  apply to all paths. Otherwise the main loop collects them a token at a time
  (`pp_collect_step`), from the contexts below (popping the ones they exhaust,
  which enables their macros again), and runs any directive on the way. A
  directive among a macro's arguments is undefined behavior that clang accepts
  (and warns about only with `-pedantic`), so we accept it too. Clang refuses
  `#include`, `#pragma` and the like there while one flag says arguments are
  being collected (`InMacroArgs`, `Preprocessor.in_macro_arguments`); any
  macro's collection clears it when it ends, so after an invocation with
  arguments in a `#if` line among them, clang takes those directives, and the
  collection goes on past an included file's end into the includer (#109's
  seed 2106). If collection leaves the file where an expansion started, -E
  replays that exit before printing the expansion, as clang does (#370).
- **Nested raw argument slices** (#616). During an argument's prescan,
  `pp_collect_argument_slice` lets a nested invocation name slices of the same
  `pp->arguments` buffer. Its argument barrier retains the owning invocation's
  tokens until substitution; the nested invocation saves the current stack
  count and frees only what it appends. Kinds, flags, locations and origins
  remain unchanged. A call crossing a context boundary keeps the ordinary
  collectors, including their handling of disabled macros and directives.
  Prescan, substitution, rescan and expansion-history recording use the
  existing invocation and capture machinery.

  At 128 remaining tokens, `pp_index_arguments` lazily reserves one 32-bit
  delimiter-link column. It classifies 64 kinds with bounded masked loads
  Openers and commas form
  an explicit stack within that column; closing a level reverses its comma
  links once, recording its closer and separators. Each newly appended token
  is indexed once. Writes after a stack rewind invalidate the overwritten
  suffix; live contexts retain bounded, unchanged prefixes. Allocation failure
  is fatal. Small buffers retain the existing collectors until indexed.

  Each indexed suffix comes from a completed argument collection; it is not a
  continuation of an unmatched opener in an earlier suffix. Collection closes
  before its argument barrier is prescanned. Rewinding keeps the live owner's
  complete prefix, and later collections append separate complete segments.
  The pairing stack therefore starts empty at each appended segment. Only
  complete invocations within the consuming context can be borrowed, even if
  other argument tokens contain unmatched delimiters.

  An identity nest consequently retains one outer argument copy and a linear
  number of invocation records, without scanning or copying each suffix.
  `c_preprocessor_arguments_test.c` checks depths through 8,000 with a linear
  raw-token budget, real token-limit failures, partial stack reuse with a live
  owner prefix, allocation failure through `pp_invoke`,
  protected tails, independent delimiter pairing and semantic fixtures against
  Clang, both kernels and deferred history replay.
- **Nothing nests through calls.** An argument that names an enabled macro is
  expanded before substitution by pushing it as a barrier context with a
  capture. The main loop fills the capture until the barrier ends, and then
  `pp_finish_argument` goes on with the invocation (`PPInvocation` keeps the
  state of each invocation in progress). A `#if`, `#elif`, computed `#include`
  or `#line` line, and a builtin's operand (collected like arguments), are
  expanded the same way, each with a capture whose continuation takes it when
  its barrier ends (`pp_finish_capture`: `pp_finish_condition`,
  `pp_finish_include`, `pp_finish_line`, `pp_finish_builtin`). So a directive
  among a macro's arguments whose line needs expanding, or a builtin's operand
  inside a `#if` line, is one more frame on an explicit stack. There is no
  recursion, which `./build.sh check-call-graph` (#112) checks.
- **Substitution** (`pp_substitute`, C 6.10.4) copies runs of body tokens in one
  go and substitutes each parameter: by its expanded argument, or the raw one
  next to `##`. It also handles `#` (`pp_stringize`), `##` (`pp_paste`, with
  placemarkers for empty arguments), `__VA_OPT__`, and GNU's
  `, ## __VA_ARGS__`, which drops the comma when the variadic argument is
  omitted.
- **`__VA_OPT__` next to `##`** (C 6.10.5.2) is a placemarker when the
  variadic argument is absent or the content gives no tokens. Otherwise `##`
  pastes the content's first token (`##` on its left) or its last (`##` on its
  right). As in clang:
  - an empty argument at either end of the content is a placemarker for that
    end's `##`: `__VA_OPT__(a x) ## y` gives `a y` for an empty `x`;
  - content made only of placemarkers gives no tokens.

  GCC differs in one case: `a ## __VA_OPT__(x y) ## b`, with both arguments
  empty, is `ab` in clang and `a b` in GCC.
- **Spacing.** An expansion that gives no tokens passes its macro name's
  leading space and start of line to the next token read from the same context.
  So does an empty argument, and so does a `__VA_OPT__` to the first token after
  it. A context's `pending_flags` and `trailing_flags` carry these, as clang's
  token lexers do. The spacing is visible in strings: with `#define EMPTY`,
  stringizing `a EMPTY+b` gives `"a +b"`.

The three stacks of tokens (arguments, captures and expansions) are LIFO
arenas. Popping a context gives its tokens back when they are on top.

### Directives and `#if`

- **Directives** run in their file's order (`pp_directive`), even among a
  macro's arguments, as clang runs them there. The exceptions are the ones
  clang rejects there: `#include`, `#include_next`, `#import`, `#pragma` and
  `#embed` are an error, and the invocation goes on without them. `#if` lines
  are expanded first (#123): with `#define BAD(x,y) x`, `#if 0 && BAD(1)` is an
  error, as in clang, while `#if 0 && (1/0)` is not. They are then evaluated by
  `pp_evaluate` with an explicit stack, over C23's integer constants: binary,
  digit separators, `true` and `false` in C23 mode, and character constants
  with clang's values (unsigned with `-funsigned-char`: "The `-f` options").
  A name left before `(` is diagnosed at that name as Clang 23's undefined
  function-like macro, including disabled recursive names and short-circuited
  operands. Names alone still become zero; numeric and parenthesized values
  followed by `(` retain the invalid-binary-operator diagnostic (#706).
  A line is copied to `pp->arguments` (64 tokens at a time, but for a line of
  up to three) and expanded through a barrier and a capture. A line whose
  expansion would only write its tokens into the capture is expanded straight
  into it by `pp_condition_direct`, with the records and statistics the
  capture's steps leave. Such a line holds only tokens but names, `defined`
  with its operand, names of no macro, and names of object-like macros that
  expand, through bodies of one token each, to a number or a name of no macro.
  That is `sqlite3.c`'s 1,409 lines of 1,737.
- **The conditionals' structure** is reported as clang reports it: `#else` and
  `#elif` after `#else`, a directive without `#if` and a group left open, also
  where a skip passes over them (the notes above), and in an included file as
  unterminated there, the includer's `#endif` then without `#if`. Each is at
  the directive's name, where clang's lexer starts it (a line splice right
  before it included: `pp_token_location`), `#elifdef` and `#elifndef` are
  named as such, before C23 with the C23 extension warning, and the extra
  tokens of `#else`, `#endif` and `#elifdef` come in clang's order: before the
  structure in a group it reads, after it where it enters an `#else` from a
  skip, and not at all where it skips past a taken group (`PPConditional`'s
  `skipping`).
- **Definitions** (#121) are checked as clang checks them, in its order, and
  each error is reported in its words and at its place (`pp_define`,
  `pp_define_parameters`, `pp_check_replacement_list`):
  - the parameter list as clang reads it: expected identifier, expected
    comma, invalid token, missing `)`, a duplicate parameter by name, and
    `__VA_ARGS__` allowed as a name;
  - `##` at the start of the list, then `#` without a parameter and
    `__VA_OPT__`'s errors (missing `(`, nested, `##` at either end of its
    argument, left open), then `##` at the end. An unterminated `__VA_OPT__`
    names the list's last token as clang does (`'+'`, `int`, `identifier`,
    `<numeric_constant>`), with a note at its `(`;
  - warnings for:
    - an object-like macro's name without whitespace after it (C99's, or
      C90's two);
    - `__VA_OPT__` outside a variadic macro;
    - redefining or undefining a builtin, `__STDC_*` from the predefines
      among them (`pp_language_defined`);
    - `#undef`'s extra tokens;
    - a redefinition, with a note at the previous definition;
  - a missing name, at the line's end (`pp_line_end_location`).
- **Includes** (#119) are searched as clang searches them. A quoted name looks
  in the includer's directory, then the `-iquote` directories. Both forms then
  look in `-I`, `-isystem`, clang's resource directory
  (`BUSTER_CLANG_RESOURCE_DIR`'s `include`; or else the highest version under
  `/usr/lib/clang`; or else, as `clang -print-resource-dir` finds it, the
  highest under `lib/clang` beside the real path of the first `clang` on
  `PATH`, a staged release's own headers, #4202; with `--buster-headers`,
  buster's own headers and then that directory without their names, as "The
  compiler's own headers" says), `/usr/local/include`, `/usr/include` and
  `-idirafter`. `#include_next`
  resumes after the directory that found the includer: this inclusion of it,
  which each file context keeps, since a file can be found through two entries
  (`-iquote d` and `-I d`). `__has_include` and `__has_include_next` use the
  same search.
  - As in clang, directories that don't exist are dropped, and so are later
    copies of a directory (by device and inode). A non-system directory that is
    also a system one is dropped in favor of the system one. Otherwise a
    repeated `-I` would make `#include_next` find the same file again.
  - A header name is read without its line splices, whether it is written out,
    comes from a macro, or is `__has_include`'s operand.
  - `<...>` is read from the source up to the first `>` on the line that no
    backslash escapes, so `//` and `/*...*/` there are part of the name, as in
    clang: `<a//b.h>` and `<a/*x*/b.h>` (#119). A backslash takes the
    character after it into the name, a `>` too, as clang's
    `LexAngledStringLiteral` reads it: `<a\>b.h>` names `a\>b.h`. The rest of
    the line is what clang lexes on from the `>`. The file was lexed before the
    name was known, so where one of its tokens or comments runs past the `>`
    (a `//` in the name began a comment to the line's end, or the `>` starts a
    `>>` or a `>=`), the rest of the line is lexed again from there
    (`pp_header_name_tail`), on past a block comment's newlines as clang's
    line goes, and the file goes on after that line (`pp_resume_after`):
    `#include <a//b.h> x` warns about `x`, and in
    `#if __has_include(<a//b.h>) && X` the `&& X` counts. Without a `>` on the
    line, the line's tokens up to a
    `>` make the name, as clang's `LexHeaderName` joins them: a space for each
    one that had whitespace before it, the `>` too. So with a comment that runs
    on to the next line, `<a/*x` then `*/b.h>` names `a b.h`, and `< c.h >`
    from macros names ` c.h `.
  - A `<...>` with its `>` on the line is a name written out however long it
    is, never a computed one: its identifiers aren't expanded (#254's review).
    `#include` reads the whole name, so one too long for a path gets clang's
    error about the path; `#embed` reads up to `PATH_MAX` bytes, and refuses
    a longer name.
  - `__has_include`'s and `__has_embed`'s operand, when its `#if` line writes
    it (with the `(` before it), is read as `#include` reads a name: `<...>` up
    to the first `>` on the line, as clang's `LexHeaderName` lexes it from its
    file. So `__has_include(<  x.h>)` names `  x.h`, as `#include <  x.h>`
    does. The same operand from a macro or a macro's argument is joined from
    its tokens and names ` x.h` (#254's review). When the rest of the line is
    lexed again from the `>`, its source is read in pieces before the line's
    own tokens, which are left (`pp_continue_relex`). Each piece ends after a
    `(`, so a later query can read its own header raw too: several `//` names
    and a later `<  x.h>` keep their meanings. Geometrically growing windows
    retain complete token prefixes, withholding the last three tokens at an
    unfinished window's edge; each byte is lexed a bounded number of times.
    `__has_include(<x.h>>)` keeps a `>` in the operand, an error, as clang's
    does. If the corrected source hides directives in a comment, conditional
    navigation and skipped structural diagnostics count from the first
    unconsumed directive, using the corrected nesting instead of stale links
    or notes (`pp_skip_relexed_group`).
  - A block-comment opener inside a literal name can make the ordinary lexer
    hide the following source, as in `<dir/*x.h>`. After an executing direct
    directive or expanded query confirms that name, `pp_recover_header_comment`
    masks its interior in this inclusion's private lexical view and prepares
    the file again. Original source offsets and macro snapshots remain valid;
    other inclusions and the shared cache keep their own data. Only an
    unterminated comment or one crossing the name's logical newline needs this
    full repair; same-line and `//` suffixes keep the piecewise path. Gap
    detection uses the current lexical bytes and advances a token cursor once
    per view, so repeated names cannot rescan preceding tokens or masks.
    Evaluated `#if`/`#elif` lines read their own trailing-comment diagnostic
    after confirmed names are restored, immediately before evaluation.
  - The checks and their diagnostics go in clang's order
    (`HandleHeaderIncludeOrImport`):
    - an empty name is an error;
    - a name that ends in a space or a dot gets a nonportable-path warning;
    - a place the search can't look in is fatal: a path too long for one, or a
      file that can't be opened for another reason than there being none, as
      clang's `getFileAndSuggestModule` reports them ("cannot open file
      './...': File name too long"), in `__has_include`'s search too. Nothing
      is reported after it;
    - a file not found is fatal, unless one of clang's two recoveries finds it.
      Each is an error that still includes the file: an angled name found as a
      quoted one, and a name found once the characters other than letters and
      digits at its ends are dropped ("did you mean");
    - an `#include` in the 199th file below the main one is an error, as in
      clang, and the run goes on. Then a file included before isn't entered
      again, which stops a cycle. The file that `#include` named counts as
      included, since clang marks a file included before its depth check: its
      other inclusions are left out, without errors (#254's review).

    Each diagnostic is at the name's token (for a name a macro made, at the
    expansion, with its notes; the depth limit's too), or at the line's end
    for what the line lacks.
  - `__has_include` also works inside a macro's argument in a `#if` line.
- **Pragmas** are acted on when they are `once`, `GCC system_header`,
  `push_macro`/`pop_macro` and `GCC poison`. Every other pragma, and `#ident`,
  goes to the output as `#`, its name and its line's tokens (never expanded),
  followed by a `BUSTER_PP_KIND_PRAGMA_END`, and `-E` prints it on a line of its
  own as clang does. So `#pragma pack` reaches the parser at its place in the
  stream (#124). `_Pragma` from an expansion is destringized and handled the
  same way. An operand that isn't a string literal is expanded first, as in
  clang and GCC, and must then be one.
- **`#line` and line markers** set presumed lines and files apart from the
  physical ones. One without a file name keeps the presumed name. The number and
  the file name are read as translation phase 2 leaves them (a line splice inside
  `1\` and `00` makes `100`), and the name's escapes are decoded as a string
  literal's; clang rejects numeric escapes there, and so do we. Each `#line`
  adds a line note to its inclusion's range (`PPLineDirective`), as does
  `#pragma GCC system_header`, after which the file is a system header.
  Diagnostics, `__LINE__`, `__FILE__` and `-E`'s line markers give the presumed
  file and line. `__LINE__` in a macro's expansion is the line of the end of the
  outermost expansion, as in clang. Where clang and GCC differ, we follow clang:
  - The lines after a `#line` count from the line where clang lexes its
    number. For digits right after a line splice, clang reads the splice as part
    of the token, so that is the splice's line: `#line \` then `100` on the next
    line counts from the `#` line. With blanks between the splice and the digits,
    it is the digits' line.
  - `__BASE_FILE__` is the presumed name at the root of the include stack:
    - a `#line` with a name in the main file renames it;
    - a forced include's root is the `<built-in>` file that holds the
      `-include` lines.

### The compiler's own headers

`src/buster/include` holds buster's own freestanding headers (#117's item 6, as
#156 decided): `<float.h>`, `<iso646.h>`, `<limits.h>`, `<stdalign.h>`,
`<stdarg.h>`, `<stdatomic.h>`, `<stdbool.h>`, `<stdckdint.h>`, `<stddef.h>`,
`<stdint.h>` and `<stdnoreturn.h>`. They are written from C23 and from what
clang 23's resource headers give, and carry the project's license
([LICENSING.md](../LICENSING.md) has the decision).

- **Selecting them.** `--buster-headers` puts them where clang's resource
  directory goes in the search. They are found from the executable: the tree
  whose `build/` holds it. Clang's resource directory stays the default.
- **Clang's other headers.** Not among buster's: the intrinsics' headers
  (`<immintrin.h>` and the rest, the larger part of #156's own-headers work),
  `<cpuid.h>`, `<unwind.h>`, and clang's wrappers of the C library's
  `<inttypes.h>`, `<tgmath.h>` and `<endian.h>`. With `--buster-headers`,
  clang's resource directory follows buster's for them, and supplies no name
  buster's directory has, to the search or to a quoted include beside one of
  clang's headers (`pp_find_include`), so:
  - buster's headers' `#include_next` goes on to the C library's, past clang's
    header of the same name: hosted, `<limits.h>` and `<stdint.h>` include
    glibc's, and `<stdatomic.h>` and `<stdckdint.h>`, which glibc doesn't
    have, keep their own definitions;
  - every other name is found as without the flag.

  Clang's options can't place it so. Right after buster's directory
  (`-isystem`), the four headers' `#include_next` would reach clang's copies.
  After the system directories (`-idirafter`), `<limits.h>` and `<stdint.h>`
  would reach glibc's, but `<stdatomic.h>` and `<stdckdint.h>` would still
  reach clang's, and `<inttypes.h>`, `<tgmath.h>` and `<endian.h>` would be
  glibc's, not clang's wrappers of them. Freestanding, buster's headers include
  nothing next.
- **Leaving them out.** `-nobuiltininc`, clang's flag, leaves out the
  compiler's headers, whichever they are: with `--buster-headers`, buster's and
  clang's after them alike. `-nostdinc` leaves out both with the other standard
  directories.
- **What they give.** Like clang's, each gives what its language mode has, and
  takes the target's types and limits from the predefined macros.
- **Working with glibc.**
  - Hosted, `<limits.h>`, `<stdint.h>`, `<stdckdint.h>` and `<stdatomic.h>`
    use the C library's own first, through `#include_next`.
  - `<stddef.h>` and `<stdarg.h>` answer the `__need_*` requests that glibc's
    headers make.
  - The guards other headers test (`_SIZE_T`, `__int8_t_defined`,
    `_GCC_LIMITS_H_` and the like) keep clang's and GCC's names.
  - A macro that another header may define first is kept, or replaced, without
    a warning. `<stdint.h>` keeps `<wchar.h>`'s `WCHAR_MAX` and `WCHAR_MIN`,
    and `<float.h>` replaces the signaling NaNs, as clang's do. `<limits.h>`
    replaces the C23 widths that glibc's `<limits.h>` defines before it, where
    clang's redefines them with a warning (shown with `-Wsystem-headers`).
- **`__FLT_EVAL_METHOD__`** is now a builtin, as in clang (0 on x86-64): both
  headers' `<float.h>` define `FLT_EVAL_METHOD` with it.

`test-preprocessor --clang` checks them against clang's: 11 headers, 8 language
modes, hosted and freestanding, 176 sets in all. Each mode and hosting's sets
(`pp_test_header_set`) run in a child process with a directory of its own, at
most `test_process_cpus()` at once (the CPUs, divided among the parallel runner's
commands), their output printed in the sets' order (#465). For
each set, clang preprocesses the header with its own set and with ours
(`-nobuiltininc -isystem`), and:

- the two must define the same macros. Guards and helpers reserved to the
  implementation are exempt, as each names them its own way, but the ones other
  headers test are compared too;
- each macro must expand to the same tokens;
- the declarations must be the same, in any order;
- clang's primary diagnostics must be the same.

Then our preprocessor with `--buster-headers` must give clang's tokens on all
the headers and their macros in each mode, and warn no more than clang does in
the unit itself. Ordinary preprocessing warnings in system headers are hidden
and not counted unless `-Wsystem-headers` enables them; `-Wno-system-headers`
restores suppression. System directories and `#pragma GCC system_header` use
the same expansion-location judgment as the checker. `#warning` remains visible
there, and errors are never hidden. Macro-redefinition notes follow their primary
warning's visibility. In strict C89,
clang's own `<stdint.h>` and `<stdckdint.h>` put their `//` comments in the
output as tokens; the check drops those lines from clang's side.

For deferred history, exact source-level runs classify the preprocessing
warnings without constructing expansion history. A warning whose run crosses a
system-level boundary requests the existing replay, which supplies its canonical
visibility and count, including for quiet clients. The system-warning tests cover
both kernels, immediate/deferred history, quiet counting, both option states,
macro uses in both directions, nested headers, predefined-macro whitespace and
invocations spanning header exits. Destringized `_Pragma` tokens retain their
scratch-spelling step and column as a shared generated source, including when
the checker later diagnoses a retained pragma. Messages reuse that source;
its parent is the operator's enclosing expansion, without a duplicate builtin
note. Leading whitespace in the string remains part of the relative column.

Then the headers among others (#255's review), in each mode, hosted and
freestanding: two units include buster's 11, the C library's headers that
define some of their macros or ask them for parts (`<wchar.h>`, `<math.h>`,
`<unistd.h>`, `<stdio.h>` and others), and clang's headers that buster doesn't
supply (`<immintrin.h>`, `<x86intrin.h>`, `<cpuid.h>`, `<mm_malloc.h>`,
`<unwind.h>`, `<inttypes.h>`, `<tgmath.h>` and `<endian.h>`), buster's last in
one and first in the other, then name every compared macro. Clang
preprocesses each with its own headers, and with buster's in the search
`--buster-headers` makes (`-nobuiltininc -isystem src/buster/include -isystem
DIR`, where DIR links to clang's resource headers but those buster has), both
with `-Wsystem-headers`, and:

- with buster's, clang must warn about nothing in the headers, and give the
  unit itself the diagnostics it gives with its own (`ATOMIC_VAR_INIT` is
  deprecated in C17);
- each macro must expand to the same tokens with either. The declarations
  aren't compared: clang's own freestanding `<stdint.h>` leaves helper macros
  defined (`__int_least16_t` and the like) that rename glibc's typedefs of
  those names in the headers after it, and buster's leaves none;
- our preprocessor with `--buster-headers` must give clang's tokens with
  buster's, and no warnings in the headers.

In strict C89 the units leave clang's other headers out. They are full of `//`
comments, which clang reads as tokens in that mode, and our lexer as comments.

Last, `-nobuiltininc` and `-nostdinc` must leave out buster's headers and
clang's after them alike: which headers `__has_include` finds with
`--buster-headers` and each must be what clang finds with it alone. And a
quoted name beside one of clang's headers must come from buster's when
buster's has it, and from beside it otherwise; no header of clang 23's
includes one of buster's names so, so the check asks the search itself.

The files' comparison (`test-preprocessor --clang --buster-headers file...`)
must work in that mode too (#255's review): a unit that includes clang's
`<inttypes.h>`, whose `#include_next` reaches glibc's, which includes buster's
`<stdint.h>`, then more of buster's headers and clang's `<cpuid.h>`, with an
`-isystem` directory's `<limits.h>` given after the flag, whose token's include
stack shows that it comes before buster's; and `__has_include` of buster's,
clang's and glibc's headers with the flag alone, with `-nobuiltininc` and with
`-nostdinc`. Each run has an `-iquote` whose value spells `-nostdinc`, which
must stay a directory's name. The unit compares too with clang's links in
directories whose names clang escapes in its line markers (a quote, a
backslash, a byte past ASCII), as `$TMPDIR` can give them, and a unit of
`<stdint.h>`, `<stdatomic.h>` and `<inttypes.h>` with clang's resource
directory and buster's given again, 13 ways: as `-I`, `-isystem` and
`-idirafter`, through a symbolic link, with a trailing slash and with `/./`,
freestanding too. `benchmark-preprocessor --clang` times clang with the same
search, in a command that holds every argument (`pp_clang_preprocess`, checked
with 300 `-D` options), and fails rather than report a time when a clang run
fails.

With these headers, `sqlite3.c` (also in C23) and Lua 5.4.8 preprocess token
for token as clang does, and compile with clang.

### `#embed`

`#embed` (C23 6.10.3) works as clang 23's does (#117).

The checker accepts a resource as a complete initializer-list item in ordinary
`char`, `signed char` and `unsigned char` arrays, for static and automatic
storage (#621). The parser retains one operand and the initializer planner
borrows the immutable byte span. Inferred bounds count every resource byte;
explicit bounds retain the fitting prefix and diagnose excess elements as for
an ordinary list. Designated starting indices and brace elision use the same
subobject cursor. `prefix` and `suffix` retain their ordinary tokens and must
supply any separators; a resource adds neither a separator nor a terminating
zero. An empty resource or `limit(0)` retains only `if_empty`'s tokens.

Multi-byte resources currently require character subobjects without volatile
or bit-field access, and cannot be the value of a GNU range designator. A
resource inside a call or expression, including a `prefix` or `suffix` operator
that binds to its first or last byte, is refused instead of being treated as
one scalar. A one-byte resource is an ordinary `int` constant and follows the
normal expression and conversion rules. Wider arrays and general expression
sequences need a separate compact conversion representation.

- **The header name** is read as an `#include`'s (`pp_read_header_name`, which
  `pp_include` shares): `<...>` or a string literal as written, or a computed
  one from the line's expanded tokens. The file was lexed before the name was
  known, so after a written `<...>` one of its tokens or comments may run past
  the `>`: in `<a//b.bin> limit(1)`, the `//` began a comment to the line's
  end. Then the rest of the line is lexed again from the `>`, as clang lexes on
  after the name (`pp_header_name_tail`, `pp_copy_relexed`). That is when the
  first token clang lexes past the `>` isn't the file's next one, or, with
  none of the file's tokens past the name on its line, when the two lines end
  at different newlines: a block comment right after the name carries clang's
  on. The line lexed again runs to its first newline outside a block comment,
  which carries the line on past its newlines (`pp_relex_end`, which lexes
  each piece of the line once, from where the comment before it ended), with
  no space where only a line splice was. An unterminated block comment at its
  end is clang's error. Its poisoned names are errors, once: `pp_directive`
  leaves the line past an angled name to `pp_embed`, which checks the line
  lexed again, or else the file's tokens past the name. The file goes on after
  that line, past what its own tokens held there, a directive in the comment
  among them (`pp_resume_after`). The file's conditional pairing counted such
  a directive, so a context that hid one counts the nesting again when it
  skips a group (`pp_skip_group`).
- **The parameters** are read expanded, as clang reads them. When a macro's
  name is among them, or the name is computed, the line goes through a capture
  (`BUSTER_PP_CAPTURE_EMBED`, `pp_finish_embed`); otherwise it is read as it is.
  `pp_embed_parameters` follows clang's `LexEmbedParameters`, which
  `__has_embed` shares:
  - A name is an identifier that isn't a keyword, or `scope::name`. `__` around
    the whole spelling doesn't change it: `__limit__` is `limit`, and
    `__clang::offset__` is `clang::offset`.
  - `limit` and `clang::offset` take a `#if` expression, which must be at least
    0 and can't contain `defined`. Clang's ends at a `)` that closes no `(` of
    its own.
  - `prefix`, `suffix` and `if_empty` take tokens whose closing brackets must
    match. They end at a `)` unless a `(` came since the last `)`: clang keeps a
    flag there, not a depth, so `prefix(((a)b)c)` ends after `b`, and
    `prefix({)` is accepted.
  - An unknown parameter is an error, and for `__has_embed` an answer of 0. One
    given twice is an error, and its later value counts.

  Each error has clang's message at clang's column. A fixture checks all 18
  kinds, and that the line is dropped and the run goes on.
- **The file** is found as clang's `LookupEmbedFile` finds it (`pp_find_embed`).
  An absolute name is used as it is. A quoted name is looked for in the
  directory of the file the directive is in, then in the working directory,
  then in the `--embed-dir=` directories; an angled one in those alone. An
  empty `--embed-dir=` is the working directory: the name gets no `/` before
  it. The file is only looked at: `#embed` reads it (through the file cache),
  and `__has_embed` needs its size alone. A missing file is fatal, and a device
  file an error.
- **The data** is one output token, `BUSTER_PP_KIND_EMBED`, as clang's is one
  `annot_embed`. A file of N bytes doesn't become 2N - 1 numbers and commas,
  which would take about 28 bytes of output columns per byte. Its value indexes
  `Preprocessor.embeds` (`PPEmbed`: the file's data, an offset and a length),
  and its location is the directive's `#`. It comes after `prefix`'s tokens and
  before `suffix`'s. When no bytes are left after `clang::offset` and then
  `limit`, `if_empty`'s tokens come alone. They go in as a buffer whose tokens
  never expand, as clang enters them with macro expansion off, having read them
  expanded.
- **`__has_embed`** answers as clang 23's does, from the file's size without
  reading it (clang's `LookupEmbedFile` without opening the file), so that a
  file too big or unreadable for `#embed` is there. A `limit` past the bytes
  left gives 2 (empty), not 1, and a device file's size is 0.
- **`-E`** prints the data as clang does: the values, separated by `, `.
  `pp_embed_text_vector` formats 16 bytes per iteration:
  - each value's tens and hundreds by multiplications in 16-bit lanes
    (`v * 205 >> 11` is `v / 10` below 1029);
  - a leading zero as a zero byte;
  - each byte's `, ` and three digits put in an 8-byte slot by one `vpermb`
    per 8 bytes;
  - the slots' nonzero bytes packed by `vpcompressb`, and stored whole.

  `pp_embed_text_scalar`, its twin until #2924, formatted a byte at a time.
  `test-preprocessor` checks the kernel against `snprintf` on every count to
  300, random and every value in turn, at the end of a readable page before a
  `PROT_NONE` one. `benchmark-preprocessor --embed N` times it (see below).
  The text is the only part of `#embed` that grows with the file. The rest is
  scalar: reading the parameters, looking up the file and the join's scan of the
  bytes after the line. It costs a line's worth of work once per directive.

  On the 9700X (CPU 2, `benchmark-preprocessor --embed 16777216`, 16 MB of
  random bytes, medians of 21 passes):

  | kernel | cycles/byte | ns/byte | instructions/byte | IPC | text, GB/s |
  | --- | ---: | ---: | ---: | ---: | ---: |
  | `pp_embed_text_vector` | 1.12 | 0.202 | 3.70 | 3.31 | 22.7 |
  | `pp_embed_text_scalar` | 17.6 | 3.167 | 30.7 | 1.75 | 1.44 |

  The vector kernel is 15.7 times as fast. On 4 KB formatted again and again,
  the scalar twin reads 6.8 cycles a byte, since the predictor learns its
  branches on the digit counts, as it can't on a real file's bytes; the vector
  kernel reads 1.13 there too. What `#embed` adds to the main loop costs
  nothing measurable: the pending join and the file-change records. On
  `main.c`, the vectorized kernels take 29.5 and 29.7 ms (428.1 instructions
  per input token), against 30.1 and 29.7 ms (429.3) on #109's branch before
  it.
- **Where `-E` prints it.** No token of an `#embed` starts a line, so the data
  goes on the line of the output before it. After its tokens, the file's next
  token joins their line too (`pp_embed_joins`, `BUSTER_PP_JOIN_LINE`),
  counted from the line's end as clang lexes it. Clang's
  lexer starts no line there, because the end of the token stream that the
  directive entered passes no line start on. The join holds unless a newline
  outside comments comes before the token, or the token is a directive's `#`.
  The scans between tokens read comment delimiters as the lexer does, through
  line splices (`pp_skip_blanks`): `*\` with a `/` on the next line closes a
  comment. A change of file or of presumed position starts a line in clang's
  printer (`FileChanged`): an included file entered or left, a `#line`, or
  `#pragma GCC system_header`. An `#embed`'s first tokens after one, with no
  output since, go at the place the change left the printer: the file's first
  line, the line after the `#include` or the pragma, or `#line`'s number. That
  is where clang prints them, though the `#embed` may be further down
  (`Preprocessor.file_change_token`). So the pragma's note of a system header
  starts there, at the line after it, before blanks and lines without tokens.

### Built-in macros and the predefines

`__FILE__`, `__LINE__`, `__COUNTER__`, `__INCLUDE_LEVEL__`, `__BASE_FILE__`,
`__FILE_NAME__` (the presumed name's last component, as clang's
`llvm::sys::path::filename` takes it: `pp_path_file_name`), `__FLT_EVAL_METHOD__`
(0 on x86-64, as clang gives it), and
`__DATE__`, `__TIME__` and `__TIMESTAMP__` (from
`SOURCE_DATE_EPOCH` when it is set) are built in. So are the feature queries:
`__has_attribute`, `__has_builtin`, `__has_constexpr_builtin`, `__has_feature`,
`__has_extension`, `__has_c_attribute`, `__has_declspec_attribute`,
`__has_warning`, `__is_identifier` and the `__is_target_*` queries. Without `SOURCE_DATE_EPOCH`,
`__TIMESTAMP__` is the modification time of the file being read, in local time,
as clang's is.

`SOURCE_DATE_EPOCH` must contain only decimal digits and fit a nonnegative
signed 64-bit value; signs, whitespace, empty values and suffixes are fatal
errors, a unit's only error at `-c` and `-fsyntax-only` too, where the checker
reports no memory failure after a preprocessor that refused to start (#2996).
Its time is UTC. All three macros require a successful libc calendar
conversion and a year from 0000 through 9999, so their fixed spellings fit
without truncation. Unrepresentable `time_t` values, a failed current-time read,
failed calendar conversions and out-of-range calendar fields produce fatal
preprocessor diagnostics. An invalid file modification time is diagnosed at
the `__TIMESTAMP__` expansion; an epoch overrides that file time.

`__is_identifier(x)` is 1 when `x` is an identifier that isn't a keyword in the
language mode (`c_name_is_keyword`, with GNU's keywords as the `-f` options
below set them), as clang answers. Its operand isn't expanded, so a macro's name
is an identifier.

The feature queries about the compiler have two sets of answers (the owner's
decisions in #154 and on #117's configuration):

- **By default, what buster implements** (`pp_implemented_*`, #806). GNU
  attributes advertise verified declaration/type, control and native consumers:
  `aligned`, `cleanup`, `constructor`, `destructor`, `ext_vector_type`,
  `fallthrough`, `gnu_inline`, `mode`, `naked`, `overloadable`, `packed`,
  `section`, `target`, `transparent_union`, `used`, `vector_size`, `visibility`
  and `weak`. Since #3306 so do the attributes whose consumers came later:
  `always_inline` and `noinline` (Tier 0's inlining), `noreturn` (the return
  flow), `format` (`-Wformat`), `deprecated` and `unavailable` (the use
  warnings and errors, with the attribute's message), `unused`,
  `warn_unused_result`, and `const` and `pure` (the ignored-result warning).
  An attribute the checker accepts with no consumer (`cold`, `nonnull`,
  `sentinel`, `returns_nonnull`, `alloc_align`, `format_arg`, `error`,
  `flatten`, ...) still answers 0, so glibc's `sys/cdefs.h` leaves macros such
  as `__COLD` and `__returns_nonnull` empty where clang's `-E` gives them.
  Paired underscores are normalized. C attribute queries accept
  the corresponding `gnu::` names (`ext_vector_type` and `overloadable` use
  `clang::`) and return **201910** for standard `fallthrough`. Standard
  `deprecated`, `maybe_unused` and `nodiscard` return **201904**, **202106**
  and **202003** now that the checker implements their diagnostics (#1475), including their paired
  underscore spellings and their extension use in earlier C modes; `noreturn`
  and `_Noreturn` return **202202** (#3306).
  `c_alignas`, `c_alignof`, `c_atomic`, `c_generic_selections`, `c_static_assert`
  and `c_thread_local` are features from C11; `c_fixed_enum` from C23.
  `attribute_deprecated_with_message` and `attribute_unavailable_with_message`
  are features in every mode (#3306), as clang's are.
  `__has_extension` also exposes these implemented constructs in older modes.
  Builtins use the shared catalog's explicit source and constant-expression
  capabilities, plus the preprocessor's four `__is_target_*` builtins. Native
  intrinsic names come from the actual x86 lowering rows/leaves, intersected
  with the checker's source scope (the frozen inventory and its sorted
  supplementary names, `c_builtin_supplementary_scope.inc`); the full Clang
  recognition catalog is not an implementation list. The fourteen fortified libc builtins reuse
  the checker's separate exact-name admission table and ordinary native call
  path (#803); none has a source constant-expression capability. The library
  builtins (#148, `c_builtin_library.c`) answer 1 where they compile: the 352
  `__builtin_X` that are calls of their functions and `powi`'s three, and the
  354 plain names of C's library (`sin`, `strlen`, `printf`) that clang makes
  builtins of the unit: not with `-fno-builtin` (the last of it and
  `-fbuiltin`), `-ffreestanding` or `-fno-builtin-NAME` for the name, and those
  of GNU's languages (`alloca`, `bzero`, `strdup`) in GNU's modes alone
  (`pp_library_builtin`). `__has_constexpr_builtin` answers 1 for the catalog's
  constant capability and the library builtins this folds as clang does
  (`strcmp`, `strlen`, `memcmp` and their kin, `abs`, the `fmax` family,
  `copysignl`; the [builtin integration guide](c-builtins-integration.md)'s
  "Library builtins"), the plain ones where the name is a builtin. An
  implemented builtin answers 1 only where clang 23 makes it one, as clang's
  `__has_builtin` decides (#148): the language modes of its row in clang's
  table (`__builtin_c23_va_start` in C23 alone; a GNU mode's, Microsoft's and
  the other languages' rows; `pp_builtin_language`) and its required target
  features, the row's expression of clang's feature names evaluated against
  the unit's features as clang resolves them from `-march` and the `-m` flags
  (`pp_builtin_features`, with `c_builtin_intrinsic_features.c`'s evaluator).
  So `__builtin_ia32_aadd32` answers 0 at `-march=znver5`, which lacks
  RAO-INT, as clang's does. `test-preprocessor --clang` compares every one of
  clang's 3,775 builtin names with `clang -E`'s answers in seventeen target,
  language and `-f` option configurations (`-fno-builtin`, `-fbuiltin`,
  `-fno-builtin-NAME`, `-ffreestanding` and `-fhosted` among them): its
  `__has_builtin` for every builtin buster implements, and 0 for the others,
  and its `__has_constexpr_builtin` wherever buster's answers 1; and the gates'
  facts with clang's table. The plain library names are pinned to Clang
  23.1.4's official build, CI's reference, whose GNU library builtins include
  `strlcat` and `strlcpy`, as every upstream 23.x release's do (Debian's and
  Ubuntu's packages drop them with
  `debian/patches/23-strlcpy_strlcat_warning_removed.diff`): the oracle
  compares `clang --version` with it, prints `expected clang 23.1.4, found …`
  when the build differs, and skips only the plain names the found build's
  vendor is known to classify differently (`cbuiltin_library_table_differences`:
  Debian's and Ubuntu's `strlcat` and `strlcpy`), a difference no named build
  explains still failing. A fixture reruns the check under a fake Ubuntu clang
  23.1.6, so CI's reference build exercises the skip path too.
- **In the oracle's mode, clang's** (`--clang-features`, #125). That is
  `__has_builtin`, `__has_constexpr_builtin`, `__has_attribute`,
  `__has_c_attribute`, `__has_feature` and `__has_extension`.
  `test-preprocessor` turns it on for every case and file it compares with
  clang, and `benchmark-preprocessor` for its runs, so that they do the work
  `clang -E` does on the same headers.

Source capability means a checked implementation through the shipped Tier 0
source pipeline, not the experimental Tier 1 action API. It does not enable
instruction-set features or waive argument/type/ABI restrictions: native
lowering still refuses unsupported cases. `__has_constexpr_builtin` has its
own narrower source-evaluation qualification, not the standalone fold bit.

The cleanup, startup/shutdown, weak-symbol, alias, ifunc, weakref and
retain (#147) consumers are described in the [checker guide](c-checker.md).
Overloadable calls and contextual addresses use
the checker's selected object and its emitted ABI name (#821); local/anonymous
tag names, variable array bounds and unsupported calling conventions still
refuse by name unless an explicit asm label supplies the ABI name. Advertising
these implemented paths does not remove their argument, subject or ABI limits.

Standard `nodiscard` answers **202003**, as clang does (#1475), now that its
discarded-result diagnostics exist (#1447, `c_check_ignored_result.c`: a
discarded call of a `nodiscard` function, or of one returning a `nodiscard`
type, warns as clang's does; the [checker guide](c-checker.md) has the rules).
The `deprecated`, `maybe_unused` and `nodiscard` query fix does not enable
other attribute spellings.
Generic GNU atomic load/store/exchange/compare-exchange, GNU lock-free queries
and test-and-set/clear remain unadvertised; scalar GNU atomics and implemented
C11 atomics are advertised.
The query fix does not implement these outstanding semantics.

`test-preprocessor` checks an independent 233-name generic builtin inventory,
the fourteen fortified names and their source/constexpr/refusal boundaries, old and
new language modes, scoped/underscore/macro spellings, oracle isolation and
protected input tails. `test-checker` compares intrinsic answers against the
actual source-scope/lowering intersection, and compiles, links and executes
query-selected layout, constant, memory, atomic, TLS, arithmetic, cleanup and
overloadable call/address behavior against Clang. The driver symbol fixture
selects constructor/destructor entries and weak binding through their queries,
then checks actual startup/shutdown output and strong-symbol overrides against
Clang on both checker paths. The fortified driver fixtures also select the
implemented branch through all fourteen queries, with checked memory and
formatted-call effects compared against Clang; existing overflow, security-flag
and invalid-signature controls remain. Adding source lowering must update its explicit capability;
adding an x86 row or leaf automatically updates the shared inventory.

`__has_warning` and `__has_declspec_attribute` answer as clang does in both
modes, and so do the queries that aren't about the compiler (`__has_include`,
`__has_embed`, `__is_identifier`, `__is_target_*`).

In the oracle's mode, clang's sanitizer features (`address_sanitizer`,
`undefined_behavior_sanitizer`, `coverage_sanitizer` and the rest of
`Features.def`'s) follow the sanitizers the options leave on, which the
predefines read too ("The sanitizers" below). `__is_target_vendor` answers for the
target triple's vendor: the explicit target's own, or the build Clang driver's
default when no target is given. `build.sh` records that driver's `-dumpmachine`
as `BUSTER_CLANG_DEFAULT_TARGET`; direct builds that leave it undefined retain
`x86_64-pc-linux-gnu`. A target that names no vendor answers `unknown`. The
four `__is_target_*` compare a name as clang does, ASCII case aside, and read an
operating system or an environment as clang's triple parser does (`linux2` is
Linux, and `gnu2` is GNU but `gnux32` isn't).

clang's answers come from tables of what clang 23 answers nonzero, for x86-64
Linux in C. They were generated by asking clang about every name the corpora
query:

1. Collect the arguments of every `__has_attribute(...)`, `__has_builtin(...)`,
   `__has_feature(...)`, `__has_extension(...)`, `__has_c_attribute(...)` and
   `__has_warning("-W...")` that is an identifier (or `ns::name`, or a warning
   option). Take them from `/usr/include`, clang's resource directory,
   musl, `sqlite3.c` and Zig 0.14.1's `lib/libc`. Add the common GNU attribute
   names, with their `gnu::` spellings for `__has_c_attribute`.
2. For each kind, write one line `@@ __has_KIND(NAME)` per name and run
   `clang -E -P -undef -x c -std=gnu17 -` with `CPATH` unset. Repeat with
   `-std=c23`; the answers were the same. Read the values back in order.
3. Keep the nonzero answers, sorted, as the `PPFeature` tables. Attribute names
   are stored without leading and trailing `__`, because clang normalizes them.
   An earlier version kept `__x__` spellings, and `sqlite3.c` differed from
   clang at glibc's `sys/cdefs.h`.
4. For `__has_feature` and `__has_extension`, ask about every `FEATURE` and
   `EXTENSION` name of clang 23's `Features.def` (251 names), in each of the ten
   modes from `c89` to `gnu23`. Only `__has_feature` depends on the mode: C11's
   features hold from C11 on, and `c_fixed_enum` from C23. `PPFeature.standard`
   keeps the first standard of each, while `__has_extension` answers 1 in every
   mode.
5. For `__has_constexpr_builtin`, ask about every name of `__has_builtin`'s table
   (no corpus queries it). 38 answer 1, in gnu17 and c23 alike.

The configuration is clang's (the owner's decision in #117): `-std=gnu17` by
default, clang's include search, and clang's predefined macros for the same
options plus `__BUSTER__` defined to 1, `__GCC_ASM_FLAG_OUTPUTS__` among
them, since the C driver lowers inline assembly's flag outputs (#147).
`pp_predefines` writes them in three parts:

- the fixed part, `pp_predefines_base`: clang 23.1.3's for
  `x86_64-pc-linux-gnu` in gnu17 (`clang -dM -E -x c /dev/null`), without the
  ones the language mode and the options decide, and clang's two
  `#pragma push_macro` of `__GCC_DESTRUCTIVE_SIZE` and
  `__GCC_CONSTRUCTIVE_SIZE`, so that `#pragma pop_macro` gets them back;
- the language mode's: `__STDC_VERSION__` (`199409L` for
  `-std=iso9899:199409`), `__STRICT_ANSI__` or `linux` and `unix`,
  `__STDC_HOSTED__` and C23's additions (the difference between that command's
  output under `-std=c23` and under the default);
- the target's and the other options', from `c_predefines.c`
  (`predefines_text`, "The predefined macros" below), and `__BUSTER__`.

`--predefines FILE` still replaces all of them (`__BUSTER__` too) with a file of
`#define` lines, such as `clang -dM -E` gives for the same options. The oracle's
file runs use it, so that they start from clang's macros alone and compare only
preprocessing: the 9700X's clang is 23.1.1, whose `__clang_patchlevel__` and
`__clang_version__` differ from the generator's.
`-D` and `-U` keep their usual order after the chosen predefines.

`__FLT_EVAL_METHOD__` is a builtin, as in clang: 0, or 1 and 2 with
`-ffp-eval-method=double` and `extended`, and 2 when SSE is off (x87 math).
Under `-E`, clang's `#pragma clang fp eval_method` doesn't change it, and it
doesn't here.

Semantic preprocessing retains each expansion's original location and macro
origin, output boundary and preceding pragma ordinal. The checker joins these
cold records to its lexical evaluation history: expansion is an error inside
a scope containing an accepted evaluation pragma, even when the expansion is
consumed by `#if` or follows `eval_method(source)`. Adjacent pragmas and uses
can share a C-token position without losing their order. Closing the compound
restores permission from its enclosing scope. The numeric expansion remains
available for parsing; diagnostics are published after constructing the
ordinary semantic graph, with their original preprocessing provenance.

`-E -dM` prints every macro defined at the end instead of the tokens, as
`clang -dM -E` does (`pp_print_macros`): sorted by name, the parameters as
written without spaces (`__VA_ARGS__` as `...`, GNU's `x...`), one space before
the replacement list and one before each token that had whitespace before it,
each token spelled as clang spells it (an identifier's interned name, or its
spelling as written when it has a UCN). On an empty file it prints clang's
output byte for byte, apart from `__BUSTER__` and the omitted flag-output macro.

`-H` (#1380), with `-E`, `-fsyntax-only`, `-c` or a link, prints each header the
unit enters as clang 23 does (`pp_show_include`), on the diagnostics' stream: a
dot per level below the main file, a space, and the path as the line markers
spell it. A header that its guard or `#pragma once` skips isn't shown again, and
neither are the `-include` files nor the headers they include, which clang reads
from its predefines buffer and doesn't show either. `-H` records the expansion
history as the unit runs rather than deferring it, so `-E`'s header lines and
diagnostics interleave as clang's do. The checker's driver collects the
preprocessor's diagnostics to publish them with its own, so there the header
lines come before every diagnostic of the unit, where clang interleaves them.
`c_driver_compatibility_test.c` (`test-checker-driver`) compares the lines with
clang's byte for byte.

### `-E`'s output modes: `-C`, `-CC`, `-dD`, `-dI` and `-dN` (#1380)

`-C` keeps the files' comments in `-E`'s output, `-CC` keeps those of macros'
replacement lists and arguments too, `-dD` prints each `#define` and `#undef`
where it runs, and `-dI` each `#include`, `#include_next` and `#import` before
what it includes, as clang 23 does. `-C` and `-CC` need `-E`, as clang's driver
has it (`invalid argument '-C' only allowed with '-E'`, even with `-M`);
`-dD` and `-dI` are taken with any action and change only `-E`'s output; `-dM`
turns all four off, as clang's `-dM` does. `-dN` is taken and reported as
clang's driver reports it, `argument unused during compilation: '-dN'`, once
for each, under `-Wunused-command-line-argument`'s policy: `-w` and
`-Wno-unused-command-line-argument` silence it, `-Werror` makes it an error
and `-Wno-error=unused-command-line-argument` a warning again
(`pp_unused_arguments_diagnose`, beside the unknown warning options' check,
whose policy it shares).

**Comments are tokens.** Clang's lexer returns a comment as a token under `-C`
everywhere but in a directive's line, and that changes preprocessing, as GCC's
documentation says of its `-C`: `/* c */ #define X 1` is text, as the comment
takes the line's start (in a group a skip passes over too, so `/* c */ #endif`
ends no group), `F /* c */ (1)` doesn't invoke `F`, whose name the comment
follows rather than a `(`, and `_Pragma(/* c */ "x")` is an error. So under
`-C` the files' comments are tokens here too:

- The scalar lexer makes them, with `C_TOKENIZER_KEEP_COMMENTS`: a
  `C_TOKEN_UNKNOWN` token from the comment's `/` to past its `*/`, or to the
  newline that ends a `//` one, which takes the start-of-line bit where it
  starts its logical line. No other unknown token starts with `/` (a `/` alone is
  a slash), so that is what marks one (`pp_comment_token`). Only the scalar
  lexer has the flag, as only it has `C_TOKENIZER_NO_DOLLARS`, and such a file is
  prepared whole, not by windows; `PPPrepare.comments` is part of the file
  cache's key. `test-lexer` checks the tokens against the lexer's own without the
  flag on 20,000 random inputs and fixtures, in both number modes, with and
  without trigraphs (`check_kept_comments`): the same tokens but the comments,
  the start of each line where one of its comments or its first token has it,
  and nothing but blanks and splices between the kept tokens.
- Before refinement, `pp_drop_directive_comments` drops the comments a
  directive's line holds, as clang's lexer keeps none there, but with `-CC` those
  of a `#define`'s replacement list: from the token after the macro's name, or
  after the `)` of its parameters when a `(` follows the name with only line
  splices between them, as clang turns comments on again there. The token after
  a dropped comment keeps its gap, which refinement reads as whitespace.
- A file's include guard counts its comments as nothing (`pp_guard_tokens`), as
  clang's multiple-include optimization doesn't count them: a header with a
  comment before its `#ifndef` is still skipped, its comments not printed again.
- In the main loop a comment is an unknown token: it goes to the output as any
  token does, stops a function-like macro's name from taking a `(` after it, and
  is a token that `_Pragma` refuses. `-C` drops it from a macro's arguments, as
  clang's `ReadMacroCallArgumentList` does: those are collected a token at a time
  (`pp_collect_step`, `Preprocessor.drop_argument_comments`), with
  `pp_invoke_file` and the arguments' bulk collectors standing aside, and a
  builtin's operands keep it. `-CC` keeps it there and in replacement lists, from
  which it reaches stringizing (`"5 /* c */ 6"`) and pasting: a comment pasted on
  the left is skipped, as clang's raw lexer skips it in the joined text
  (`/* c */ ## b` is `b`). A directive's line expanded into a capture (`#if`,
  `#elif`, a computed `#include`, `#line`, `#embed`) drops the comments the
  replacement lists put in it (`pp_capture_drop_comments`), as clang's readers of
  those lines skip them (`LexNonComment`).
- A comment's spelling is clang's: as written, line splices and trigraphs and
  all, as clang's lexer skips its body without marking it for cleaning, but where
  a splice splits its opener or, in a `//` comment, escapes a newline, which
  makes clang clean it (`pp_without_splices`).
- The printer counts a comment's line breaks into the line, as clang's
  `HandleNewlinesInToken` does, and after a `//` comment the next token starts a
  line, as after clang's `setEmittedDirectiveOnThisLine`. Under `-CC` a `//`
  comment of a replacement list prints as clang's lexer made it there,
  `/* x*/` (`pp_comment_in_directive`), and a `//` comment among a macro's
  arguments ends the expansion's line.

**Directives among the tokens.** With `-dD` or `-dI`, `pp_define`, `#undef`
and `pp_include_file` record a `PPOutputEvent` as they run: the output token it
goes before, the include exits recorded before it, and its place (the macro's
name, or the directive's `#`). A definition refers to its macro's record, which
no later definition changes (`pp_new_macro`). `pp_print_events` prints each at
its line as a token that starts a line is placed (`pp_print_place`), after the
include exits that go first, and the next token starts a line after it: a
`#define` as `-dM` prints its macro (`pp_print_macro_definition`, which both
share), an `#undef` whether the name was defined or not, and an include as
`#include "name" /* clang -E -dI */` with its directive's name and the name it
gives, after any expansion, whether the file is entered or skipped. The
predefines' and the command line's definitions print under `<built-in>` and
`<command line>`; such a root's includer is the main file at its first line
(`pp_print_includer`), as clang includes its `<built-in>` buffer there. A
history replay records none: the run's records are the printer's.

**The printer.** `-E`'s one printer (`pp_print_vector_mode`, #2924) prints
these modes too. A comment is an unknown token, which it takes as any other;
under `-C` and `-CC` step 2 makes the token after a `//` comment start a line
(`line_comments`, carried to the next chunk by `force_line`). `-CC`'s chunks
that hold an unknown token go through the general loop, which spells a
replacement list's `//` comment as a block comment: the rarest of these modes.
`-dD`'s and `-dI`'s directives stop the batches at a chunk that holds one, as
an include exit does, and `pp_print_events` prints it through stdio before the
token it precedes.

**The default path does none of this** (#2925). `pp_print` gives these modes
an instance of the loop of their own (`pp_print_modes`, its `modes`
argument), so that `-E`'s default instances test none of them. In those
instances the `-CC` mask, the line starts after `//` comments and the
directives' tests had cost `-E -P`'s printing of `main.c` 3.8% on the 9700X.
The helpers that the default instances inline are `BUSTER_INLINE`, since the
second caller made the compiler call some of them out of line instead, which
cost the printing with line markers 1.6%. Elsewhere the modes' work is out of
line, behind a test of the option: `pp_collect_step` (`pp_argument_comment`),
`pp_paste` (`pp_paste_comments`), `pp_without_splices`
(`pp_comment_as_written`), the include guard (`pp_guard_comments`) and
preparation (`pp_drop_directive_comments`, `pp_comment_closed`). The options'
and the preprocessor's new fields sit in what were holes, or at the end,
so that the other fields keep their offsets.

**Cost** (the 9700X, CPU 2, the frozen `sqlite3.c` with its pinned headers; [the
record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/e-output-modes-1380-2026-11-17),
buster-performance `59c2b612`). Without these options a run is main's: `-E -P`,
`-E` and `-c` of `sqlite3.c` within main's own repeat (11.435 against 11.450 ms,
13.878 against 13.878, 120.220 against 120.586), with 0.05% fewer, 0.08% and
0.02% more instructions. With them, `-E -P -C` takes 28.8 ms against `-E -P`'s
11.5, and `-E -C` 34.7 against 13.9: the scalar lexer takes 15.7 ms where the
vectorized one takes 2.4 without comments, refinement 4.6 against 1.5 (the
comments' bytes are tokens'), and the main loop 6.9 against 5.4 (`-C`'s arguments
a token at a time). `-E -P -CC` took 39.4 ms, its printing by the scalar printer
13.5 against 2.1, before #2924 removed that printer and `-CC` moved to the
vector printer's general loop (not measured on the 9700X since). `-E -dD -dI`
takes 15.4 ms against `-E`'s 13.9 (26.5 before the vector printer printed them).
These modes are `-E`'s opt-in output for tools and small inputs (a linker
script's `$(CPP) -P -C`), which no compile reads: the comments' lexer stays the
scalar one, and a vectorized lexer's comment tokens would be the next step if a
corpus needed them fast.

**Where clang's output differs.** Line markers differ in form, as `-E`'s do.
The predefines under `<built-in>` are buster's, in its order. After each `-dI`
line clang writes a marker back to that line (`# 3 "a.c"`), which a reader
takes as the same place; we don't. Clang's `-dD -CC` doesn't count the line
breaks of a comment it prints in a definition, so what follows a definition
whose comment spans lines is a line late on clang's side until its next marker;
ours is on its line. `-P`'s blank lines and indentation differ as `-E -P`'s do.

**Tests.** `test-preprocessor`'s cases run each mode as the other cases run,
with their digests (`tests/preprocessor-kernels/digests.tsv`) and the exact
text with markers: comments where clang keeps them, a comment before a
skipped group's `#endif`, `-CC`'s replacement lists, arguments, stringizing and
pasting, `-dD`'s definitions (a redefinition, an undefined name's `#undef`),
`-dI`'s guarded, computed and `#include_next` includes, the modes together, and
`-dN`. With `--clang` they are compared with clang's output: comments as tokens
(`pp_test_lex_flags` keeps them), and `-dD`'s and `-dI`'s lines one by one with
their presumed places, but those under `<built-in>`, `<command line>` and
`--predefines`' file, then blanked for the tokens' comparison
(`pp_test_dumped_directives`); files given with these options too.
`test-preprocessor --clang -E -C` and `-E -CC` of this compiler's `main.c`, with
both sides given the same system directories, match clang's tokens, comments
and places (2.48 million tokens), with and without `-trigraphs`, and so do
`-dD`'s and `-dI`'s lines (about 15,000), but for `-dD -CC`'s line after a
definition whose comment spans lines, above.


### The predefined macros

`c_predefines.c` gives the macros that the target and the command-line options
decide, as clang 23 gives them for x86-64 Linux: `-march`, the `-m` feature
flags, `-march=native`, and `-O`, `-f...`, `-g`, `-pthread`, `-mcmodel` and
`-mlong-double`.

**The target.** clang's model, read from its driver and LLVM's
`X86TargetParser`:

- A CPU has a set of features. `-march` picks it (x86-64 by default), and
  x86-64 always has `sse2`.
- The `-m` flags turn features on and off, in command-line order. The driver
  keeps only each feature's last flag (a later `-mavx2` drops an earlier
  `-mno-avx2`, so `-mavx2 -mno-avx2` leaves `avx` as the CPU has it).
- Turning a feature on turns on everything it implies (its `implies` closure).
  Turning it off turns off everything that implies it (`implied_by`).
- Then four soft rules: `popcnt` and `crc32` come with `sse4.2`, `mmx` with
  `sse` and `xsave` with `avx`, unless the list turned them off.
- Special flags:
  - `-msse4` is `-msse4.2`, and `-mno-sse4` is `-mno-sse4.1`;
  - `-m80387` is `-mx87`;
  - `-mgeneral-regs-only` is `-mno-x87 -mno-mmx -mno-sse` in its place;
  - `-mapxf` turns on APX's features but `cf`, and `-mapx-features=` and
    `-mno-apx-features=` name them one by one; a target attribute's `apxf`
    and `no-apxf` stand for the same list (#1919);
  - `-mapx-inline-asm-use-gpr32` comes after the others.
- Each feature has its own macros (`avx512f` has `__AVX512F__`, `sse2` has
  `__SSE2__`, `__SSE2_MATH__` and the `__FLT16_*` macros, `cx16` has
  `__GCC_HAVE_SYNC_COMPARE_AND_SWAP_16`), but two need several:
  - `__APX_F__` needs the eight features `-mapxf` turns on;
  - `__APX_INLINE_ASM_USE_GPR32__` needs `egpr` and
    `-mapx-inline-asm-use-gpr32`.
- A CPU has macros of its own (`__znver5`, `__znver5__`, `__tune_znver5__`;
  most Intel CPUs are `corei7`), which `-mtune` doesn't change.

**The generated tables.** The CPUs, the features and their closures and macros
are clang's answers, and `./build/compiler test-preprocessor --generate-targets`
prints them as `c_predefines.c`'s generated block (`predefines_features`,
`predefines_cpus`, `predefines_tunes`, and `PredefinesFeatureIndex`, each
feature's index as `PREDEFINES_FEATURE_` and its name in capitals with `.` and
`-` as `_`, by which the compiler's own code names a feature without looking its
name up, #1444). It asks clang 23 (on `PATH`, with
`CPATH` unset) these questions:

- The CPUs: from its errors for an unknown `-march` (the 79 of x86-64) and an
  unknown `-mtune` (105).
- The features: the IR's `"target-features"` of a function, which lists the
  whole feature map. That is every CPU's features, the names `-march=native`
  passes, `x87` and `inline-asm-use-gpr32` (117 in all).
- Each feature's closures: its `implies` from a configuration that turns
  nothing else on, then `-mFEATURE` (or `-mapx-features=`); its `implied_by`
  from `-mno-FEATURE`'s list. The two must agree.
- Each CPU's features, without what only a soft rule adds. That is checked by
  turning each rule's trigger off: none of clang 23's CPUs needs it.
- Each feature's own macros: those that `config(implies)` defines and
  `config(implies without it)` doesn't. config(T) is `-march=x86-64` with
  exactly the features T: `-mno-` of x86-64's features and of the soft rules'
  features outside T, then T's flags. The macros that no feature owns, in the
  configuration with every feature, must be the two above.

**`-march=native`** finds the host's CPU and features from CPUID and XCR0, by
LLVM 23's rules (`Host.cpp`'s `getHostCPUName` and `getHostCPUFeatures`, read
for their rules and written again here):

- the CPU from the vendor, family and model, with LLVM's guesses from the
  features for unknown Intel models;
- each feature from its CPUID bit, with AVX's, AVX-512's, AMX's and APX's
  state saved by the OS (XCR0).

The driver passes the host's features before the `-m` flags, so a later flag
for one of them wins. An unknown host is x86-64, as in clang's driver.

**The other options**, each read as clang's driver reads it:

| Options | Macros |
| --- | --- |
| `-O0` to `-O3` (higher is 3), `-O`, `-Og`, `-Os`, `-Oz`, `-Ofast`; `-fno-inline`, `-finline`, `-f[no-]inline-functions`, `-finline-hint-functions` | `__OPTIMIZE__`, `__OPTIMIZE_SIZE__`, `__NO_INLINE__` (at -O0, or when only always-inline functions inline) |
| The floating-point options, through clang's state machine (`RenderFloatingPointOptions`): `-f[no-]fast-math`, `-ffp-model=`, `-f[no-]finite-math-only`, `-f[no-]math-errno`, `-f[no-]honor-infinities`, `-f[no-]honor-nans`, `-f[no-]signed-zeros`, `-f[no-]associative-math`, `-f[no-]reciprocal-math`, `-f[no-]approx-func`, `-f[no-]trapping-math`, `-ffp-exception-behavior=`, `-f[no-]rounding-math`, `-f[no-]unsafe-math-optimizations`, `-Ofast` (when it is the last `-O`, which ignores every `-ffp-model=` but `aggressive` without checking its value) | `__FAST_MATH__`, `__FINITE_MATH_ONLY__`, `__NO_MATH_ERRNO__` |
| `-ffp-eval-method=` | `__FLT_EVAL_METHOD__`'s value |
| `-f[no-]signed-char`, `-f[no-]unsigned-char` | `__CHAR_UNSIGNED__` |
| `-f[no-]short-wchar` | the `wchar_t` macros |
| `-f[no-]pic`, `-f[no-]PIC`, `-f[no-]pie`, `-f[no-]PIE` (level 2 PIE by default) | `__pic__`, `__PIC__`, `__pie__`, `__PIE__` |
| `-f[no-]stack-protector[-strong\|-all]` (`-fstack-protector` keeps a stronger configured default) | `__SSP__`, `__SSP_STRONG__`, `__SSP_ALL__` |
| `-f[no-]asynchronous-unwind-tables`, `-f[no-]unwind-tables`, `-f[no-]dwarf2-cfi-asm`, `-f[no-]exceptions`, the `-g` options (the last of clang's `g_Group`, `-gcodeview` among them; `-gmodules` turns debug information on unless `-gno-modules` follows it), `-ffreestanding` | `__GCC_HAVE_DWARF2_CFI_ASM` |
| `-f[no-]exceptions`; `-fsjlj-exceptions`, `-fseh-exceptions`, `-fdwarf-exceptions`, `-fwasm-exceptions` | `__EXCEPTIONS`; `__USING_SJLJ_EXCEPTIONS__`, `__SEH__` |
| `-fgnuc-version=` (0 turns them off); `-f[no-]gnu89-inline` | `__GNUC__` and the others, GCC's atomics; `__GNUC_GNU_INLINE__` or `__GNUC_STDC_INLINE__` |
| `-pthread` | `_REENTRANT` |
| `-fcf-protection[=]` | `__CET__` |
| `-f[no-]sanitize=` and the options its rules read (below) | `__SANITIZE_*__` (address, hwaddress, thread and alloc-token, a kernel form sharing its user space form's) |
| `-f[no-]blocks`; `-f[no-]openmp[=]`, `-fopenmp-version=`; `-fopenacc` | `__block`, `__BLOCKS__`; `_OPENMP`; `_OPENACC` |
| `-f[no-]define-target-os-macros`, `-f[no-]pascal-strings`, `-f[no-]constant-cfstrings` and `-m[no-]constant-cfstrings` (two families, each by its last: either's `no-` drops the macro), the profile-generating options | `TARGET_OS_*`, `__PASCAL_STRINGS__`, `__CONSTANT_CFSTRINGS__`, `__LLVM_INSTR_PROFILE_GENERATE` |
| `-municode` (joined: `-municodeANYTHING` too) | `UNICODE`, in `<command line>` before the command line's `-D` and `-U`, as clang's driver adds it |
| `-mcmodel=`, `-mlong-double-64`/`80`/`128` | `__code_model_*__`, the `long double` macros |
| `-mfpmath=` | none, but it must agree with SSE |

The stack-protection default follows the compiler building Buster:
`__SSP_ALL__`, `__SSP_STRONG__` or `__SSP__` selects all, strong or ordinary
protection, and no such macro selects off. The supported build passes
`-fno-stack-protector` to the compiler's own sources (#916), which would hide
that driver's configured default, so `build.sh` probes it first and passes it
as `BUSTER_HOST_SSP_DEFAULT`; these macros still record the host driver's
default. Explicit `-fstack-protector` takes the stronger of that default and
its own level.

The options that would make clang predefine or compile something buster doesn't
follow are refused by name: `-m32`, `-mx32`, `-m16`, `-miamcu`, `-mcpu=`, `-mkernel`,
`-fapple-kext`,
`-foffload-via-llvm`, the profile-using and pointer-field-protection options,
and the CUDA, HIP, SYCL and pointer-authentication ones. So are a `--target`
other than x86-64 Linux with glibc (`x86_64` or `amd64`, any vendor or none,
`linux-gnu`: clang's predefines are the same for every vendor), and values clang
refuses (an unknown CPU, a bad `-fcf-protection=`, `-fsanitize=address,thread`,
...). Where clang's driver reads only an option's last value (`-target`,
`-march`, `-mtune`, `-mfpmath=`, `-mcmodel=`, `-mabi=`, `-fveclib=`, `-O`,
`-fgnuc-version=`, `-fcf-protection=`, `-fopenmp=`'s runtime, `-flto=`,
`-fvisibility=` and `-std=`), `predefines_finish` checks that one after every
option, so an earlier invalid one doesn't count. Any other `-f` option changes
no macro and is accepted.

**The `-m` options** are taken only where clang 23.1.3 uses them for x86-64
Linux: those above, and those that change no macro (`predefines_neutral`, found
by trying each option `clang --autocomplete=-m` lists): 41 flags, the Spectre,
LVI and SESES hardening flags, and 19 options with a value. `predefines_finish`
checks them as clang does: the hardening flags against each other, as its
driver weighs them (one of Spectre's and one of LVI's not together, and SESES
with neither but LVI's CFI), `-mfunction-return=thunk-extern` against
`-mcmodel=large`, and each value option's last value as clang's driver and then
cc1 read it (cc1 reads a number in any radix: `0x10`, or `010` in octal),
`-mlarge-data-threshold=`'s only under `-mcmodel=medium` or `large`, and
`-mrecip=`'s estimates as `parseMRecipOption` does. clang's `-m` aliases of
other options (`Options.td`'s `Alias`) are read as those options
(`predefines_alias`, before anything else reads the argument), so the last of
either spelling wins: `-m[no-]pascal-strings` as `-f[no-]pascal-strings`,
`-m[no-]zvector` and `-m[no-]unsafe-fp-atomics` as their `-f` options
(`-mzvector` is refused outside assembly, like `-fzvector`, even before
`-mno-zvector`),
`-mno-fp-ret-in-387` as `-mno-x87`, and `-mips1` to `-mips64r6` as
`-march=mips1` and so on (an unknown CPU, unless a later `-march` wins).
`-msse4`, `-m80387`, `-mapxf` and `-mpure-code` keep branches of their own.
Every other `-m` option is refused, so that no switch silently leaves the
baseline's macros: one clang doesn't know (`-mavx512`, for `-mavx512f`) or
refuses for the target, another target's, which clang takes with a warning that
it ignores it (`-mthumb`, `-moutline-atomics`), and `-mcpu=help` and
`-mtune=help`, which ask clang for its CPUs instead of compiling.

**The sanitizers.** `predefines_finish` reads the sanitizer options after every
option, as clang 23's driver does (`SanitizerArgs`): from the last back, so a
later `-fno-sanitize=` turns off what an earlier `-fsanitize=` turned on and
resolves a pair the whole set wouldn't allow. Each of clang's 63 sanitizers keeps
its own state (`address` and `kernel-address` share `__SANITIZE_ADDRESS__`, not
their state), and a group (`undefined`, `integer`, `cfi`, ...) gives its members.
`-fno-sanitize=all` turns off every sanitizer and every group, as clang's `all`
holds every bit, a group's own too: an earlier `-fsanitize=memtag`, which x86-64
doesn't support, is then no error.
`-fsanitize=object-size` is off without `-O` or with `-O0` (`-O00` keeps it, as
clang's does), `-fwrapv` (or `-fno-strict-overflow`) keeps `undefined` from
checking signed overflow and `-fwrapv-pointer` pointer overflow,
`-mexecute-only` drops `function` and `kcfi`, and `-fsanitize-cfi-cross-dso`
drops `cfi-mfcall`. Then the rules that need the whole set, in clang's order and
words: its incompatible pairs (each dropping the others), the sanitizers x86-64
Linux doesn't support (MTE's and `objc-cast`), `-flto` for CFI, `-fvisibility=`
for CFI's class checks, `address` for the pointer pairs, `-mcmodel=small` for an
explicit `function`, `-frtti` for `vptr`, and `kcfi` beside CFI.
`-fsanitize-coverage=` and `-fno-sanitize-coverage=` (and `fuzzer`) decide
`coverage_sanitizer`, and `-fsanitize-ignore-for-ubsan-feature=` the checks
`undefined_behavior_sanitizer` leaves out. clang's rules that read
`-fsanitize-trap=`, `-fsanitize-minimal-runtime` and `-fsanitize-recover=`
aren't followed: they only refuse `vptr` or a recovery mode, and change no macro
or feature. `test-preprocessor --clang` compares every sanitizer that has a macro
or appears in clang's incompatible pairs alone, in pairs and in pairs with
either one turned off after them (376 sets), each of them and each other group
with `-fno-sanitize=all` after it and before it, and beside `memtag` (81), and
the features under 46 option sets.

This is cold code: it runs once per translation unit, on a few dozen options
and two-word feature sets, so it has no vector path. Generating the text costs
about 13,000 instructions (an empty file's `-E` run is 1.6 million, mostly
preprocessing the 470 `#define` lines), and `-march=native`'s CPUID adds a few
microseconds.

**The generated code's instruction set.** `predefines_target` gives
`x86_target.c`'s `X86Target` from the same resolution
([Generated-code instruction set](x86-target.md)): the features it knows by
name, with RDTSCP and CLFLUSH, which clang has no feature for, from its profile
where `-march` names one of its six (`native`'s from CPUID), and the profile's
architecture (`X86_ARCH_OTHER` for clang's other CPUs). The assembler's forms
and `__has_builtin`'s target builtins follow it, and the test checks the map
against the generated tables (each name a feature, with `x86_target.c`'s macro).

### The `-f` options

Most `-f` options change only macros, which `predefines_option` models as
described above, or nothing `-E` shows. #281 has the audit
of clang 23.1.3's 1,246 `-f` options that found the others: each was run through
`clang -E` on a probe in `gnu17`, `c17`, `c89` and `assembler-with-cpp`, and its
output compared with the run without it. Those come in families of an option
and its `-fno-` form, of which clang's driver reads only the last.
`pp_take_family` records each family's last option, and `pp_settle_families`
decides after every argument:

- **Modeled.**
  - GNU's keywords (`asm`, `typeof`, and `inline` before C99: TokenKinds.def's
    `KEYGNU`), which GNU modes have, follow the last `-fgnu-keywords` or
    `-fno-gnu-keywords`, or else the last of GCC's `-fasm` and `-fno-asm`.
    clang's driver passes those on as `-f[no-]gnu-keywords` before the explicit
    one, so `-fno-gnu-keywords -fasm` turns them off. `CLanguage.gnu_keywords`
    holds the choice (`c_language_gnu_keywords`), which `__is_identifier` and the
    output's keyword kinds read. C23 keeps `typeof` without them.
  - Raw strings follow the last `-fraw-string-literals` or
    `-fno-raw-string-literals`, or the mode: on in GNU modes from C99,
    including assembly. `R` and `LR` work in every mode with raw strings;
    `uR`, `UR` and `u8R` need C11. Files, cache entries, pastes and scratch
    text share these flags. Raw bodies keep line splices and trigraphs when
    printed or stringized; `_Pragma`, line file names and `__has_warning`
    read their bodies. Raw strings cannot supply header names.
  - `$` in identifiers and pp-numbers: `-fno-dollars-in-identifiers` makes it
    punctuation in C, as it is in assembly, and `-fdollars-in-identifiers` gives
    assembly's identifiers it back (`pp_dollar_punctuation`, which the file
    cache and pasting follow). The scalar lexer lexes `$` as punctuation itself
    (`C_TOKENIZER_NO_DOLLARS`), which pastes use. The vectorized lexer takes it
    into identifiers and pp-numbers, so `pp_split_dollars` lexes again, with the
    scalar lexer, each run of tokens that holds one (tokens with nothing but
    line splices between them): what follows a `$` then joins the tokens after
    it as in clang (`$L"x"` is `$` and a wide string literal, and `x$1.5` is
    `x`, `$` and `1.5`). A run that ends in an unknown token other than `$` (an
    unterminated literal: C23's digit separators can free a quote, as in
    `$1'2'`) has the whole file lexed so instead, since the literal takes the
    rest of the line. The literal prefixes the mode doesn't have are split after
    that.
  - Digraphs follow the last of `-fdigraphs` and `-fno-digraphs`, or else the
    mode, which has them but in `c89` (#288). So `-std=c89 -fdigraphs` is C94,
    whose `__STDC_VERSION__` is `199409L` (clang's `LangOptions::getCLangStd`
    gives it to any C89 mode that isn't GNU and has digraphs), and
    `-std=iso9899:199409 -fno-digraphs` is c89, without `__STDC_VERSION__`.
    `CLanguage.digraphs` holds the choice (`c_language_digraphs`), and
    `-std=iso9899:199409` sets it. No option changes `//` comments.
  - Character constants in `#if` follow the last of `-funsigned-char` and
    `-fno-signed-char` (unsigned) and `-fsigned-char` and `-fno-unsigned-char`
    (signed, the default), from `predefines_option`'s `char_unsigned`. With unsigned char, `'\xff'` is 255 and an ordinary
    character constant is an unsigned value, so `'a' - 'b' > 0`, as in clang's
    `#if`. A multi-character constant is its bytes' concatenation as an int, as
    clang has it: its first byte isn't sign-extended (`'\377\377'` is 65535),
    and the int is, unless char is unsigned (`'\377abc' < 0`).
  - Wide character constants follow `predefines_option`'s `short_wchar`:
    `-fshort-wchar` makes them 16-bit unsigned values in `#if`, so
    `(L'\0' - 1) > 0` and `L'\xffff' - 65536 > 0`. A later
    `-fno-short-wchar` restores the default 32-bit signed values.
- **Refused**, with an error that names the option, where the family's last
  option turns it on (its `-fno-` form, alone or last, is taken):
  - keyword sets buster doesn't have: `-fms-extensions` and `-fms-compatibility`
    (which also change lexing, pasting, pragmas and includes),
    `-fborland-extensions`, `-fdeclspec`, `-fzos-extensions`, `-ffixed-point`,
    `-fdefer-ts`, and `-fzvector` whatever follows it (clang's driver never
    passes `-fno-zvector` on), but in assembly, where clang ignores it;
  - `-E`'s other modes (`-fdirectives-only`, `-fkeep-system-includes`,
    `-fminimize-whitespace`, `-fuse-line-directives`, `-frewrite-includes` and
    `-frewrite-imports`) and modules (`-fmodules` and
    `-fimplicit-module-maps`); and, wherever they come, `-fbuiltin-module-map`,
    `-fmodule-name=`, `-fmodule-map-file=`, `-fdriver-only`,
    `-fproc-stat-report[=]`, and `__FILE__`'s remappings `-fmacro-prefix-map=`
    and `-ffile-prefix-map=`;
  - a last `-fexec-charset=` or `-finput-charset=` other than UTF-8 in any case,
    which clang refuses too.

The feature queries that some of the other options change (`-fblocks`,
`-fno-builtin`, `-fno-gnu-inline-asm`, `-fxray-instrument`, `-fenable-matrix`
and others) answer from clang's default table ("Not yet").

### Tokens, locations and the output

A token in a buffer or the output has four parts:

- a kind: `C_TOKEN_*`, or a keyword's kind in the final output, or one of the
  output's own: `BUSTER_PP_KIND_PRAGMA_END` after a pragma's tokens, and
  `BUSTER_PP_KIND_EMBED` for an `#embed`'s data;
- flags: `BUSTER_PP_SPACE`, `BUSTER_PP_START_OF_LINE`, `BUSTER_PP_NO_EXPAND`
  and `BUSTER_PP_FROM_MACRO`;
- a value: an identifier's `IdentId`, else the location of its end;
- a location.

Locations are offsets in the translation unit's location space. Each inclusion
of a file gets a range of its own, as do the scratch spellings that pasting,
stringizing and the builtins make (`PPRange`), so any token's spelling is the
bytes from its location to its end. A pp-number stays a pp-number:
`int x = 1e+;` inside `#if 0` is fine.

At the end, `pp_resolve_keywords_range` gives identifiers their keyword kinds
for the language mode, 64 tokens at a time. A keyword stayed an identifier
until then, because it can be a macro name.

`pp_print` writes `-E`'s text. A token gets a space where whitespace was before
it, or where it would otherwise lex together with the token before
(`pp_separation_table`). Each source line goes on a line of its own, and
pragmas on lines of their own.

Unless `-P`, line markers give every line its presumed position, as clang's
printer does. Both printers share the code (`pp_print_place`), which starts
with `# 1 "main.c"` and then marks:

- the file and line that `#line` gives;
- flag 1 for each file the include stack goes into, and 2 for each it goes back
  to. The main file roots the stack: clang includes its `<built-in>` buffer,
  and with it the forced includes, from the main file;
- 3 on every marker in a system header, or 3 and 4 in the standard
  directories, which clang wraps in `extern "C"` for C++. A system header is a
  file from `-isystem`, `-idirafter` or the resource directory, a file that a
  system header includes, or the rest of a file after `#pragma GCC
  system_header`;
- names escaped as clang writes them (`\\`, `\"`, and octal for other bytes).

A line that a macro's expansion starts goes on the line of the macro's name, as
clang places a token by its expansion location. A `_Pragma`'s pragma goes on
that line too, and the line after a pragma gets a marker when it is the pragma's
own line. A jump forward of up to 8 lines is blank lines, and any other jump is
a marker.

`PPExpansionStart` records where such an expansion read from a file starts in
the output: one whose name starts a line, or a `_Pragma`. The records are kept
only when `-E` prints markers (`PPOptions.expansion_starts`). On `sqlite3.c`,
most expansions start lines (`assert`, `testcase`), and the records cost 0.4
instructions per input token. The common line start (the same file, no new
line note, and a jump of up to 8 lines) is decided inline. With that, `-E`
costs fewer instructions than before markers gave presumed positions.

When argument collection reaches an included file's end, `pp_collect_step`
records a `PPIncludeExit` for the marker printers: the current output boundary,
the inclusion's range and the includer's resume location. This is an ordered,
arena-owned list, allocated only for these exceptional exits and only with
`expansion_starts`. There is at most one record per inclusion. An empty list
allocates nothing; allocation failure is fatal, and `pp_release` releases the
records with their arena. `PPRange.collected_exit` holds the output boundary
plus one (zero means no such exit), within the output's existing u32 limit.
The records and source ranges remain valid through printing, including a
boundary at the output's end when an expansion produces no tokens.

Both printers replay these exits through `pp_print_include_exits` before the
next token. The vector printer keeps its 64-token spelling and separation
batches, flushing buffered bytes only when it reaches an exit. A header with
no earlier output gets an entry marker before the exit. Subsequent expansion
tokens keep their original presumed line number, but use the printer's current
file after the exit, matching clang's `FileChanged` followed by `MoveToLine`.
This metadata changes neither token locations nor expansion history, and `-P`
ignores it. The #370 fixtures cover both printers, nested exits, earlier output,
empty expansions including EOF, system headers, `#line`/builtin locations and
an expansion crossing a printer batch. Target-host performance remains subject
to the normal 9700X checks; this change makes no throughput claim.

### Expansion history and diagnostics

`c_preprocessor_history.c` and `c_preprocessor_history_impl.c` implement #108:
shared readers and declarations in the former, recording and diagnostic
rendering in the latter. The four output columns stay the
same: `kinds`, `flags`, `values`, and spelling `locations`. Origin handles live
only in temporary argument, capture and expansion buffers. Completed output
keeps sorted, maximal eight-byte `(token index, origin)` runs. Ordinary file
copies write no history; the preceding expansion records its closing boundary.
Buffer copies build the runs outside their token-copy loop, comparing adjacent
origins in groups of eight and compressing packed run records directly into the
table (register compression, then a masked store). `pp_history_at` finds one
token's origin; `pp_history_lookup` runs 16 binary searches together, with
scalar record loads to avoid Zen 5's expensive gathers.

The append-only tables belong to the translation unit:

- `PPExpansion` (28 bytes) snapshots the macro name and definition, the name
  and closing token of this invocation, and both endpoints' parent origins.
  Redefining a macro cannot change an earlier expansion's definition.
- `PPSubstitution` (12 bytes) retains the expansion, parameter occurrence and
  source origin for each argument run. Reusing an expanded argument retains
  its original expansion and creates distinct substitution occurrences.
- `PPGenerated` (24 bytes) distinguishes pastes, stringifications and
  destringized pragma spellings.
  A paste retains both operand locations and origins; a stringification keeps
  its raw argument's token locations and origins in `PPSource` records (eight
  bytes each). These survive reuse of the temporary argument buffers. Other builtins
  retain their identity through the expansion record, even when `0` and `1`
  reuse the same scratch spelling; they need no duplicate generated record.

Tagged handles distinguish these records from plain file tokens. Every table
has a checked limit; exhausting it is a fatal diagnostic. The final stream has
no per-token origin allocation. Temporary origin columns are released with
their token buffers; all retained tables are released with `pp_release`.
The eight tables/columns start with four-kilobyte slices in one 32 KiB arena
of base pages. A slice that fills moves once to its own large reservation;
origins are indices, so the move preserves links. The initial arena lives until
release, including the old slices. Small translation units avoid reserving and
advising eight separate mappings. Argument substitution writes its final
origin wrappers directly, without first copying origins it would overwrite.

`pp_diagnose_output` is the later parser's entry point: it takes an output token
index. It uses the same renderer as preprocessor errors. The renderer walks
history iteratively, prints the include stack, the presumed primary location,
and expansion notes from outermost to innermost. Plain argument forwarding
points through to the argument; a macro name expanded after substitution also
shows the parameter it passed through, matching Clang. Generated spellings get
an additional scratch-space note. Per-file physical line tables are built only
when a diagnostic needs them, 64 bytes at a time; `#line` remains
scoped to each inclusion. Source bytes, definition locations and scratch
spellings remain alive for the whole unit. Under each located line, the
primary's and each note's, the renderer writes clang's caret display
(`pp_diagnostic_snippet`, #2376): the source line with its gutter of presumed
line numbers and a caret under the column ([the preprocessor
guide](commands/preprocessor.md#caret-display-2376)), with the highlighted
ranges a diagnostic's producer gives it, mapped through the expansion history
as clang maps them. Primary and attached-note fix-its own their replacement
text through collection and publication, and contribute removal ranges and
insertion lines. Generated spellings have scratch-space excerpts. Pasted and
destringized tokens carry virtual line numbers in the order of generated
spellings, with the oracle's buffer boundaries. A paste retains its
replacement-list endpoints for the macro note's range. A computed
angled header records its generated spelling only on a diagnostic path.
Named Unicode escape corrections keep their suggestion text through the same
ownership path, including character-offset notes in unevaluated strings.

The renderer assembles one diagnostic, its include stack and all expansion or
definition notes in a 2 KiB stack buffer, growing into temporary scratch only
for longer text (#636). It publishes the complete bytes with one `fwrite` to
`PPOptions.diagnostics`, or `stderr` by default. It changes no stream buffering
mode and retains the existing diagnostic/output ordering. Scratch exhaustion
flushes the complete prefix and resumes direct printing, preserving the full
message rather than truncating it. Rendering follows the required note order;
the optimization removes the per-piece system calls without changing how
source locations and note identities are computed.

The checker source command enables `PPOptions.collect_diagnostics` only after
setup succeeds (#698). Visible diagnostic messages, locations, origin identities
and explicit notes are retained lazily; a clean unit allocates no queue.
Preprocessing uses expansion-output insertion boundaries, including interior
positions for copied file runs' raw errors. Later stages use
`pp_diagnose_output_at` when a semantic completion boundary differs from the
located output token. A stable allocation-free merge orders these sparse
records before `pp_diagnostic_publish` applies the ordinary gate and renders
each complete group. Include-stack suppression therefore follows publication
order. The immediate `pp_diagnose_output` API and standalone `-E` behavior
remain available.

Deferred-history replay groups keep their recording preprocessor alive through
publication, including a rejected reporting replay. A silent failed replay
still receives one replacement fatal; first-capture exhaustion cannot lose that
fatal. Rejection state remains distinct from final published counts, so a
hidden error or failed diagnostic allocation never permits object publication.

[The frozen #636 record](https://github.com/buster14a/buster-performance/tree/4df43f7d7a685133b6beade655d9e9a306947081/docs/measurements/unclaimed-perf-2026-10-28/issue-636/target)
compares `60ff4b25` with `bc1b4861` on the locked 9700X, with exact bytes,
file/pipe write counts and diagnostic-heavy compile timings. These numbers
describe those revisions, rather than a timing qualification of later ports.

`test-preprocessor --clang` compares 36 original diagnostic fixtures with
Clang, including preprocessor failures and calls to the later-token renderer.
It checks object/function expansions, arguments, nested and cross-context
invocations, pastes, stringification, builtins, redefinition, `#line`, CRLF,
include stacks, and #254's review's include errors: header names too long for
a path, and the depth limit's error, at a name a macro made too. Each
fixture's directory is an `-I` directory as well. Only scratch-buffer line
numbers are normalized, since they depend on each compiler's allocation order.
Real and presumed locations, columns, note order and text are compared
exactly. Every built-in case's comparison also checks the complete history
tables against their recorded digest.
Separate checks cover guarded input tails, maximal runs across split copies,
batched lookups, generated-input lifetimes, growth of all eight initial slices,
and recording-on/off token equality.
The diagnostic buffer checks compare 135 combinations of buffer/message sizes
against independent piecewise printing, including boundary lengths, repeated
growth, unavailable scratch and bytes written before and after the diagnostic.

`benchmark-preprocessor --history-cost [options] file...` interleaves the same
vectorized preprocessor with recording enabled and with the history deferred
(`PPOptions.defer_history`, which records none for a unit without diagnostics;
until 2026-10-25 the control was `PPOptions.no_history`), reversing order
each pass. It checks an output digest including spelling locations outside the
timed interval. It reports retained record bytes per unit (mean and maximum)
and temporary-origin high-water bytes separately. These are used bytes, not
RSS or virtual reservations; unused/retired space in the initial 32 KiB arena,
allocator page rounding and existing source/token storage are not included.

Measured on 2026-10-21 UTC on the approved Ryzen 7 9700X, Clang 23.1.1,
`./build.sh` (`-O3 -march=native`), CPU 2, with each run holding the shared
exclusive lock. The measured source is `ffedfd316e4ddc6918272fbf97fffe8d60ff5856`.
The later lookup-loop pragmas only prevent Clang from turning diagnostic
record loads into gathers; those loops are not called by the benchmark.

Each row below is a separate process, with one warmup and 21 measured pairs.
Elapsed time includes initialization, file reads and preprocessing; release
and the four-column digest check are outside the timed interval. Hardware
cycles/instructions exclude the kernel. Both variants use the vectorized
preprocessor; the control is `PPOptions.no_history`, not the scalar compiler.

| Corpus | Run | Recording | No recording | Recording cost |
| --- | ---: | ---: | ---: | ---: |
| SQLite 3.53.2 amalgamation, frozen GNU17 headers | 1 | 13.306 ms | 12.297 ms | +8.21% |
| Same | 2 | 13.459 ms | 12.417 ms | +8.39% |
| Same | 3 | 13.303 ms | 12.317 ms | +8.01% |
| Zig 0.14.1 libc corpus: 1,587 ordinary musl C99 units | 1 | 612.994 ms | 586.330 ms | +4.55% |
| Same | 2 | 604.719 ms | 578.853 ms | +4.47% |
| Same | 3 | 616.932 ms | 590.376 ms | +4.50% |

The under-5% target is met on this musl partition, **not on SQLite**. SQLite's
8.0–8.4% remains a performance limitation. Reporting the cost does not imply
that the target was achieved on both corpora. Output digests agree in every
recording/control pass. SQLite has 1,242,311 input and 706,237 output tokens;
musl has 19,068,706 input and 6,000,225 output tokens across its 1,587 units.

| Corpus | Retained record payload, total | Mean per TU | Maximum per TU | Temporary origins, maximum per TU |
| --- | ---: | ---: | ---: | ---: |
| SQLite | 2,933,720 B | 2,933,720 B | 2,933,720 B | 2,004 B |
| Musl | 40,805,452 B | 25,712.3 B | 113,452 B | 1,988 B |

These are logical payload sizes, with the allocation exclusions above. The
initial arena has 32 KiB capacity per active unit, shared by the eight slices;
some live payload counted above occupies it, while unused and retired slices
add allocation overhead. SQLite retains 55,530 expansions, 44,280 argument runs, 3,573
paste/stringification records, and 88,382 output runs. Musl retains 1,078,679
expansions, 311,310 argument runs, 9,807 paste/stringification records, and
809,597 output runs in total. Builtin identity is already in the expansion
record, saving a second record for each builtin result.

The frozen corpus is `~/buster-fast-bench/preprocessor-corpora-astra-01a158dd`.
Its `MANIFESTS.sha256` hashes to
`391e729af6587355050881752558e790299cfe638c7dc7803bd028a8535ebcbd`;
`sqlite/sqlite3.c` hashes to
`0a409f1633283fa31a9126b11fbfd64a1991c5d30defad07e5745d4667f5e23d`;
`config/musl-ordinary.txt` hashes to
`bf47f8562fd1df039a81464164df642c0efb7653e7cb91b0be964978929bb4dc`.
The full 5,129-file Clang-accepted C/header subset was also attempted, but
stopped at the existing `__is_target_arch` handling in
`include/any-macos-any/TargetConditionals.h`; it produced no valid timing.
The table therefore covers the explicit musl partition, excluding the four
separately configured crt/loader sources, not every libc file.

Reproduce one process per corpus (repeat three times, releasing the lock each
time). The frozen predefines and include directories are part of the input:

```sh
corpus="$HOME/buster-fast-bench/preprocessor-corpora-astra-01a158dd"
history_binary="$PWD/build/compiler"
EXCLUSIVE_OWNER=history-sqlite ~/buster-fast-bench/exclusive.sh \
    env SOURCE_DATE_EPOCH=1792454400 taskset -c 2 "$history_binary" benchmark-preprocessor --history-cost \
    -nostdinc --predefines "$corpus/provenance/gnu17-pinned-predefines.txt" \
    -isystem "$corpus/headers/usr/lib/clang/23/include" -isystem "$corpus/headers/usr/local/include" \
    -isystem "$corpus/headers/usr/include" "$corpus/sqlite/sqlite3.c"

mapfile -t history_inputs < "$corpus/config/musl-ordinary.txt"
cd "$corpus/libc/musl"
EXCLUSIVE_OWNER=history-musl ~/buster-fast-bench/exclusive.sh \
    env SOURCE_DATE_EPOCH=1792454400 taskset -c 2 "$history_binary" benchmark-preprocessor --history-cost \
    -std=c99 -ffreestanding -nostdinc -D_XOPEN_SOURCE=700 -Os \
    --predefines "$corpus/provenance/musl-c99-predefines.txt" \
    -I "$corpus/libc/musl/arch/x86_64" -I "$corpus/libc/musl/arch/generic" \
    -I "$corpus/musl-generated/obj/src/internal" -I "$corpus/libc/musl/src/include" \
    -I "$corpus/libc/musl/src/internal" -I "$corpus/musl-generated/obj/include" \
    -I "$corpus/libc/musl/include" "${history_inputs[@]}"
```

### Deferred history

A unit whose history only its diagnostics read records none while it runs.
With `PPOptions.defer_history`, `pp_run` and `pp_run_source` run with recording
off and their own diagnostics counted but not printed. A unit without
diagnostics never needs its history. A unit with any is preprocessed again at
its end, with history, into a preprocessor of its own (in an arena of its own)
that shares the unit's options, file cache, intern table and time (`__DATE__`,
`__TIME__`, `__TIMESTAMP__`). That replay prints the diagnostics, notes and
all, as the unit's own run would have, and the unit takes its history, which
lives until `pp_release`. `pp_history_ensure` records it the same way, quietly,
when a reader asks for it later: `pp_diagnose_output` and the parser's
diagnostics (`parse_print_diagnostics`) call it. The replay must be the run
again: its result, its errors, warnings and fatal error, and its output, token
for token. One that isn't (it ran out of memory for its history, say, which an
empty output wouldn't show), or can't be made, leaves the unit without history;
a fatal error says so, and `pp_run` and `pp_run_source` return false, as do
the drivers' statuses (`parse` checks the preprocessor's fatal error after its
own diagnostics, which may have recorded the history). It takes the files the
run read from the cache the run filled, as a later unit with that cache does.
The unit preprocesses nothing more after its run.

Nothing reads the files' token columns after the run either: the parser, the
checker and the diagnostics read the output, the ranges, and the files' bytes
and line tables. So the checker's driver gives them back once the run is over
(`pp_release_file_columns`, #628): a unit with a file cache of its own empties
the columns' arenas (the kinds, starts and values, 9 bytes a token, and the
leading-space words: 11.5 MB of `sqlite3.c`'s, which stayed to the backend)
and marks its records unprepared. A replay then prepares each file again
through the same cache, as the first unit to read it would. A unit whose replay
ran with the run (its own diagnostics) keeps them, since the replay's files
read them, and so does a cache that units share (`PPOptions.files`). With the
driver's `--poison-arenas` the pages stay mapped but unreadable, and later
pushes go past them, so that a reader left behind faults.

The output goes back too, before the backend (`pp_release_output`, #628).
Once the checker has checked the program and given its warnings, the backend
reads the program; only a diagnostic (a token's place and spelling) and `-g`'s
line table read the output, 10 bytes a token (12.5 MB of `sqlite3.c`'s, which
were the backend's peak). A unit whose history is still deferred, without
errors, that goes on to its object or executable and doesn't link with other
units, empties the output's columns and keeps its count. A reader asks for the
output first (`pp_output_ensure`), as `pp_diagnose_output` and the checker's
token spellings do: the history's replay, which is the run again, then gives
it back, its count checked against the unit's rather than its tokens
(`pp_output_adopt`). A replay that fails leaves columns of zeros, so that the
diagnostics after its fatal error are unlocated. A unit whose history is
recorded keeps its output, as only a replay gives it back: one with
diagnostics, `--scalar`, `-flazy-system-headers` and `-g`, whose line table
reads the output's places. With `--poison-arenas` the columns stay mapped but
unreadable.

A reader that needs only where an output token's outermost invocation starts
can often have it without the history. `pp_output_invocation_place` finds
the file tokens that the output has before and after the token's run of
tokens from macros, and lexes the file's bytes between them (at most 2 KB, 256
tokens each way). If they hold one invocation alone, a plainly spelled name
(no `_Pragma`) with at most one balanced argument list, and no directive, all
of the run's tokens are that invocation's, and it starts at the name, as
clang's `getExpansionLoc` puts it. Anything else returns 0, and the history
answers. `-Wempty-body`'s indentation check asks it first: on `sqlite3.c`,
an `assert` after a `for (...);` replayed the whole unit only for that.
`test-preprocessor` checks it against `pp_output_expansion_begin` at the
edges of every run of tokens from macros in each file it compiles, and with a
fixture of the invocations it places and those it leaves to the history.

`-E`, `parse` and the checker's driver defer the history. The checker judges
whether a token is in a system header by where its expansion is, as clang
does, from runs the main loop keeps ("System levels" below); it records the
history only for `--scalar`, whose judgment is the history's, for a unit whose
runs can't say, and with `-flazy-system-headers`, which reads every
declaration's history.

`test-preprocessor` runs every case and file once more as the drivers run it,
with the vectorized kernels, no expansion starts and the history deferred
(`pp_test_compile_kernels`). The stream, the counts of errors and warnings and
the printed diagnostics must be the recording run's, byte for byte; once
`pp_history_ensure` records the history, it must be the recording run's too,
with nothing more printed. In the fuzz batch, the vectorized run as a compile
runs it defers its history, which `pp_fuzz_kernels` records through
`pp_run_source`'s replay and compares with the history of the batch's
recording run.
`test-parser`'s driver checks fail every reservation of `parse` and of `-E`
in turn on two files with a warning, whose replays print it: one with code,
and one of directives alone, whose output is empty, where the replay's history
grows while it runs. Each failure must end with status 1 and a fatal error.

Measured on the 9700X ([record](https://github.com/buster14a/buster-performance/blob/09c8fc3597bc310da2bea0fbc5ed1d6bde0ac63c/docs/measurements/preprocessor-history-replay-117-2026-10-25/README.md)), main at `7c428ce` against the
replay's `a964539`. `benchmark-preprocessor --history-cost` on `sqlite3.c` gives
5.761-5.797 ms of main loop and setup recording the history and 4.983-5.015 ms
deferring it, 0.78 ms less, with 118.21 against 109.70 instructions per input
token; on `main.c`, 25.548-25.690 against 21.144-21.207 ms. As whole processes
(`time-runs` under `ab`), `-E` of `sqlite3.c` takes 19.653-19.707 ms where
main's took 20.717-20.877, with 797 minor faults where main's had 1,012-1,014,
and `parse -fsyntax-only` 18.671-18.965 ms where main's took 19.631-20.123.
Recording the history costs what it did: both builds record the same history,
and their times agree within two builds' placement noise.

### System levels

clang suppresses some warnings in system headers, judging each token by its
expansion location: the place of the outermost macro invocation it came from,
or for a token no macro made, its own. The checker needs that judgment for
every token of a unit with a system header (`check_input_system_tokens`). The
expansion history gives it: the walk from a token's origin to the place
(`pp_expansion_location`), then the level of that place's range and its line
notes (`pp_system_level_next`). Without the history, the main loop keeps runs of
where the output comes from (`PPSystemRun`): from an output token on, the range
it reads, the level there, and the location the range's part starts at. A run
starts when a file is entered, when one ends, back in the file that included
it, and at each line note (`#line`, a line marker, `#pragma GCC
system_header`). A unit has a few hundred.

The main loop reads an invocation in the file it writes the invocation's tokens
from, so a token a macro made (`BUSTER_PP_FROM_MACRO`) has its run's level.
Another token has its own location's: its run's when the location is in the
run's part of its range, as the file's text is, and otherwise looked up.
`pp_system_levels` does it 64 tokens at a time: a compare finds the tokens a
macro made, four the locations in the run's part, the run's level is stored to
all, and the few others are looked up. A run that changes the level while an
invocation is collecting its arguments, or while an expansion read before the
run is still being read, would give those tokens the wrong level. That needs a
line note or a file's end among a macro's arguments, or a `_Pragma("GCC
system_header")` from an expansion. The main loop then marks the runs inexact
(`Preprocessor.system_runs_inexact`), and the checker records the history and
judges by it.

`pp_system_levels_history` keeps the history's judgment, which the checker made
before the runs, as the twin. `test-preprocessor` compares the two paths on
every output token of every case and file and of the fuzz batch, after checking
that both kernels keep the same runs. On the repository's 53 translation units,
10,194,926 output tokens are at a system level, 3,454,990 of them made by
macros, and no unit is inexact. `sqlite3.c` has 53,292 at a system level and
Lua's 34 files 187,066, all judged alike. The cases have one inexact unit, a
system header that ends while an invocation collects its arguments. Five cases
written by hand fix the levels of each output token for both paths: a system
header's macros, pastes and stringifications in a user file and a user macro
in the header, line markers, an `extern "C"` header's marker, `#pragma GCC
system_header`, and a line marker among an invocation's arguments, whose runs
must be inexact. A copy that judges macros' tokens by their own locations, one
that never marks the runs inexact, one without the runs at a file's end, and
one without the runs at line notes each fail `test-preprocessor`. The
checker's corpus comparisons judge with the history on the scalar path and
with the runs on the vector one, which must give the same tokens.

Measured on the 9700X ([record](https://github.com/buster14a/buster-performance/blob/a9998a456d968efb525551703f7547e84b9e5a88/docs/measurements/preprocessor-system-levels-133-2026-10-25/README.md)) on `sqlite3.c`, which the checker
accepts without a diagnostic:

- **The checker's whole compile:** `-fsyntax-only` takes 147.310-147.784 ms
  with the runs and the history deferred. #412's head, which records the
  history, takes 149.530-149.954 ms. The peak resident set falls by about
  2 MB, and the minor faults from about 1,780 to 1,415.
- **`-E` and `parse`, which keep the runs too:** within noise of #412's
  head, at 19.674-19.801 and 18.657-18.807 ms.
- **The main loop:** 5.786-5.852 ms with the history recorded, against
  #412's 5.817-5.865 ms, with 118.16 instructions per input token where
  #412 has 118.21.

### Vectorized kernels

Every kernel below had a scalar twin that `PPOptions.scalar` selected, and
`test-preprocessor` required the two to give the same stream, token for token
(kind, flags, value and location), the same history and directive tables, and
the same printed bytes:

- refinement;
- the directive scan, and the conditionals' pairing;
- the file and buffer runs;
- macro-name lookup, through `macro_of` instead of the cached name bitset;
- the bulk copies (arguments, body runs, object-like bodies), and the
  argument scan;
- temporary expansion-origin copies and output-history compression;
- identifier pastes, which the vectorized kernels intern without lexing;
- the keyword pass;
- the printer.

#2924 deleted the twins, but refinement's (`refine_tokens_scalar`, which
`test-refinement` and its benchmark still run) and the keyword pass's (the
parser's handoff test runs it). Each vectorized kernel is its piece's one
implementation, and preparation always runs them. `test-preprocessor` checks
their outputs against digests recorded where the twins gave the same outputs
(`tests/preprocessor-kernels/digests.tsv`, `pp_kernel_digest`): every
comparison of a built-in case, the fuzz batch's sum, and the text `-E -P`
prints. Clang checks the printed text and the expected spellings, and the
printed text must lex back into the stream.

`PPOptions.scalar` (`--scalar`) now selects one scalar twin: `pp_define`'s
scan of a body for `##`, `#` and `__VA_OPT__` (`pp_scan_body_scalar`). Its
vector arm loses to it on musl's headers, mostly short constant definitions,
and wins on `sqlite3.c` (#2924's preprocessor gate). The tests' runs that set
`PPOptions.scalar` compare the two arms.

Macro updates keep `macro_of` and the cached name bitset current; `-dM`
enumerates the bitset. Separate history-copy cases cover both overlap
directions and empty copies.

## Data-parallel design, piece by piece

Measured on the 9700X as in "Results". An A/B ran each pair of builds by
turns, four rounds of 21 passes each, because two builds of the same code
differ by up to 1% from code placement alone.

| Piece | Vectorized design | Scalar twin (deleted by #2924 but where named) and rare cases | 9700X comparison |
| --- | --- | --- | --- |
| Refinement (#116) | Pass A per 64 tokens; pass B batches of 64 identifiers (`docs/c-refinement.md`) | `refine_tokens_scalar`; spliced, UCN and long identifiers | 6.2 times the scalar twin on `sqlite3.c` (4.2 before #116's budget work) |
| Directive scan (#118) | A compare of 64 kinds with `#` and the start-of-line bit | Token at a time | Part of the directive tables' 1.9%; 0.62 cycles per token on the C library corpus, against 3.99 |
| Directive tables (#118) | The scan, the kinds and line ends, the pairing below, and the notes only where the pairing finds a file can have any | The stack, and the notes for every file | 2.31 cycles per token and 51 per directive on the C library corpus (`benchmark-preprocessor --tables`), against 6.50 and 143 |
| Conditional pairing (#118) | Depth as a prefix sum, pairing as nearest smaller values by pointer jumping, 32 conditionals at a time | The stack; files with a continuation too many | 16% faster on a file of 36,868 conditionals; within noise on `sqlite3.c` |
| File and buffer runs (#122) | 64 tokens per step: one compare finds the identifiers, whole-vector stores | Token at a time | Earlier scalar twins, still sharing the macro-name bitset: 22.8 ms against 12.0 ms in all |
| Argument scan (#122) | Paren depth as a byte prefix sum; the `)` and the top-level commas from compares | Token at a time, through the contexts below | Equal on `sqlite3.c`; 0.4% faster on `main.c`, 1.5% fewer instructions |
| Macro-name test (#122) | A scalar bitset load per identifier a run's compare finds (a gather is 64 uops) | `macro_of[id] != 0`, independent of the bitset | 1.5% of the vector run's `sqlite3.c` time; a postings index costs more to build |
| Pastes (#122) | Two identifiers, or an identifier and a number, interned without lexing | Lexing every paste | `main.c` (66,520 pastes) 16.5 to 15.2 ms |
| `#if` (#123) | Scalar: the lines are short (below) | Precedence parser with explicit stacks | Under 0.3% of `sqlite3.c`'s time |
| Keyword pass (#124) | 64 kinds at a time against a table of the language mode's keywords | Token at a time | Not measured on its own |
| Printer (#124, #649) | Spellings a range at a time and identifiers by their bits, without a branch per token; then spaces for 64 tokens from class tables (`vpermi2b`), then masked 64-byte copies into one buffer at prefix-sum offsets, which check for splices, with line markers' breaks as gaps up to each line start that needs a marker | `pp_print_scalar`, through stdio; the general loop for pragma lines, integers, embeds and possible splices; token by token, a line start that needs a marker and chunks with a pragma end, an embed or a spelling past 64 bytes | `-E` on `sqlite3.c` 25.5 to 18.9 ms; `-E -P` on `main.c` 29.3 to 22.1 ms, before #649's spellings; with them, `-E -P`'s printing of `main.c` 5.54–5.59 to 2.71 ns an output token, and `-E`'s with line markers 59.2 to 43.4 ms on `main.c` and 7.30 to 5.63 ms on `sqlite3.c` against the general loop (below); the line markers' batches print `main.c` in 27.1 against 43.4 ms and `sqlite3.c` in 3.5 against 5.6 ms on the 9700X, and on the Xeon in about 56 against 93 ms and 7.0 against 11.5 ms |

**The directive tables alone** (`benchmark-preprocessor --tables`, the 9700X,
CPU 2, three runs of 21 passes on the C library corpus: 8,983 files, 13,152,141
tokens, 598,310 directives, one per 22 tokens):

| Kernels | Time | Cycles/token | Cycles/directive | Instructions/token | IPC | The scan, cycles/token |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Vectorized | 5.47–5.55 ms | 2.31–2.34 | 50.7–51.4 | 4.58 | 1.97 | 0.62 |
| Scalar twins | 15.43–15.50 ms | 6.50–6.53 | 142.9–143.5 | 30.31 | 4.65 | 3.99 |

The scan is a quarter of the vectorized tables; the rest is per directive:
its kind, its line's end (`pp_next_line`), the pairing and the guard, about
38 cycles each, at an IPC near 2. The notes cost nothing measurable: the same
runs' `sqlite3.c` took 13.42 ms against main's 13.40 ms, and `main.c` 26.62
against 26.60 (medians of five interleaved rounds).

**Conditional pairing.** A conditional's level is the number of groups open
before it, less one for a continuation (`#elif`, `#else`, `#endif`). The
directive after `d` in `d`'s group is then the nearest continuation after `d`
at `d`'s level or lower: a nearest-smaller-values problem.

`pp_pair_conditionals_vector` works in four steps:

1. It compresses the conditionals out of the directive table, 16 at a time
   (`vpcompressd`).
2. It computes their levels 32 at a time, as an exclusive prefix sum of +1 at
   an opener and −1 at an `#endif`. Five `vpermw` shift-and-add steps do this
   (`vpermw`: one uop, latency 4 on Zen 5).
3. Each lane follows a pointer from the next lane. A lane whose candidate is an
   opener, or is deeper, takes over that candidate's own pointer. In a
   balanced file this never passes the lane's answer, and about five rounds
   settle 32 lanes.
4. Lanes still unanswered at a block's end are the open groups, as many as the
   nesting depth. Each later block answers them with one compare of its levels
   against theirs.

A continuation without an open group (an `#endif` too many) sends the file to
the stack, whose pairing the directives' error messages need. On a synthetic
file of 60,000 directives, 36,868 of them conditionals, the directive tables
took 0.326 ms against the stack's 0.387 ms (−16%; the whole run −2.3%). On
`sqlite3.c`, where the headers' conditionals are sparse, the directive tables
stay at 1.9% of the time either way.

**The argument scan.** For 64 kinds at a time, `pp_collect_arguments` works
without a branch per token:

- The depth of parentheses after each token is the prefix sum of +1 at `(` and
  −1 at `)` on the depth before. Six `vpermb` steps compute it
  (`pp_prefix_sum_bytes`).
- The invocation's `)` is the first token after which the depth is −1 (a
  compare and a `tzcnt`).
- The separating commas are those at depth 0 before it. In a variadic macro,
  `pdep` keeps the commas the named parameters take, and the variadic argument
  keeps the rest.

The remaining loop runs per argument, not per token. Depths past 63
(8-bit lanes), more than 64 arguments, or a `)` beyond the top context send
the invocation to the token-at-a-time path. Cases for each are in the tests.
The A/B against the previous scan, which branched on each parenthesis and
comma, gave:

- `sqlite3.c`: 12.03 and 12.08 ms, within noise;
- `main.c`, whose invocations average 7.5 arguments: 15.35 and 15.29 ms
  (−0.4%), with 1.5% fewer instructions.

**The macro-name test.** A run's identifiers come from one compare of 64 kinds.
Each one's id is then tested in the `is_macro` bitset with a scalar load: a
gather (`vpgatherdd zmm`) is 64 uops on Zen 5. In the profile of `sqlite3.c`,
that loop's lines account for 1.5% of the time (0.18 ms).

The alternative removes the per-token test. Per file, it would keep the token
positions of each distinct id (postings), so that entering a file and each
`#define` or `#undef` could set a per-token macro bitset that runs read 64 bits
at a time. Building postings means bucketing every identifier occurrence by
its id: two passes over `sqlite3.c`'s 450,000 identifiers with a counter
increment each. That already costs about what the test does, before the bitset
updates. So the scalar loads stay. Postings would pay where files are cached
across translation units (#150, #152), where building them is amortized.

**`#if` expressions.** A vector evaluator would build each line's expression
tree as the parser research does. Precedence, with the depth of parentheses
folded in, gives each operator's parent as the nearer of its nearest
lower-precedence operators (nearest smaller values). The tree is then
evaluated bottom-up by level, with table lookups, marking the operands that
`&&`, `||` and `?:` leave unevaluated, so that `0 && (1/0)` raises no error.
It was not built, for two reasons:

- `sqlite3.c` evaluates 1,738 lines of 5.3 tokens on average after expansion
  (34 longer than 32 tokens, the longest 105), and `main.c` 790 lines of 7.4.
- All the evaluation together is under 0.3% of the run, so no line is long
  enough to pay for the setup.

`pp_evaluate` stays a precedence parser with explicit stacks, and the
benchmark reports the line lengths, so generated code with long conditions
would show.

**The printer.** `pp_print_vector` prints 64 tokens at a time into a 1 MB
buffer, written with `fwrite` as it fills, in three steps:

1. Each token's spelling: an identifier's from the intern table, any other
   token's bytes at its location (`pp_print_spellings`, #649), with no branch
   on each token's kind. The identifiers' spans come from a loop over their
   bits. The other tokens' ranges are found a range at a time. The printer's
   directory of 256-location pages gives the range of the first token not
   placed yet, and four compares of the chunk's 64 locations with that range's
   bounds place every token inside it. A chunk holds 1.5 (`sqlite3.c`) to 1.8
   (`main.c`) ranges on average, and at most 7. Each spelling's address is its
   range's bytes less its base plus its location, eight to a vector, and its
   length is its value less its location. A chunk with a pragma line's
   identifiers (spelled as written), a generated integer or an `#embed`, a
   token outside every range, an empty spelling, or other tokens (not
   identifiers, whose spellings are interned) in more than 8 ranges
   (`BUSTER_PP_PRINT_RANGES`) goes through the general loop instead, token by
   token. Each range costs compares of all 64 locations: on the Xeon
   below, a chunk in 8 ranges took 180 ns against 220–250 ns for the general
   loop's lookups, one in 16 330–360 ns against 245–265, and one in 64
   1,200–1,320 ns against 270–290. Step 2 reads only the classes of each
   token's first and last characters, which mostly follow from its kind
   (`pp_print_kind_firsts`, `pp_print_kind_lasts`, two `vpermi2b` lookups of
   the chunk's kinds): an identifier's are a word character's, a punctuator's
   its own characters', a literal's its prefix's or quote's and its quote's.
   The bytes are read, in a loop over their bits, only for an unknown token,
   a pp-number (a digit or `.` first), a string literal without a prefix (a
   quote, or a raw one's `R`), a bracket or a brace longer than a byte (a
   digraph) and, where `$` is punctuation, every identifier. Both classes'
   characters go out as two whole 64-byte stores, which step 2's loads
   forward from.
2. The spaces of all 64 tokens at once. A token at the start of a line gets
   none. Any other token gets one if whitespace was before it, or if its first
   character would lex together with the previous token's last. That is a
   lookup in a 5 × 8 table of character classes, with the classes from
   `vpermi2b` lookups and the previous token's class moved up a lane by one
   `vpermb`.
3. The copies, in batches at offsets from prefix sums (`pp_print_offsets`),
   so that no store waits for the one before: spaces over the batch's bytes,
   each line start's breaks, then one masked 64-byte load and store per
   spelling. A batch runs up to the first spelling longer than 64 bytes and,
   with line markers, up to the first line start that needs a marker (below);
   that token goes token by token, and the next batch starts after it. Every
   token of a chunk with a pragma end or an `#embed`, and with markers what
   `pp_print_moves`, an include exit or an unknown token's line breaks need,
   goes token by token.

A fast spelling is its bytes as written unless a line splice or, with
trigraphs, a trigraph is in it. A splice is a backslash, blanks and a line
break, so only a backslash followed by a blank (any byte up to `' '`), or at a
token's end, can start one; with trigraphs, so can any `?`. A backslash in an
escape sequence (`"\n"`) can't, so literals with escapes stay on the fast
path. A batch looks for a backslash, or with trigraphs a `?`, in the bytes its
copies load anyway: one `vpermb` gives each byte back for those two and
something else for any other, and a running byte minimum of the differences
is zero once one was found. Only then does it check the rule, on its tokens
other than identifiers (`pp_print_unspliced`, 64 bytes at a time; the zeros
past a spelling of less than 64 bytes count as blanks, and so does a backslash
in a block's last lane). The tokens that go token by token are checked before
their copies the same way. A chunk that may hold a splice is made again by
the general loop: its spellings and spaces, and the copies of the tokens not
printed yet, over the batch's bytes, which aren't counted yet. With `-P`,
before the batches ended at a spelling past 64 bytes, 376 of `main.c`'s
103,935 chunks were made again (11 after the batch's copies, 365 of the 5,219
with a spelling past 64 bytes after `pp_print_unspliced`, most of them for a
backslash in a block's last lane), and 76 went to the general loop at once for
a pragma line or an integer; 4 of `sqlite3.c`'s 11,035 were made again.

A batch whose spellings each have 1–64 bytes computes all output offsets
first (#649). Two 32-word SIMD prefix sums include each spelling and its gap:
a byte for a space or `-P`'s break (a bit each), and with line markers a line
start's breaks, 1 to 8 (`BUSTER_PP_PRINT_GAP`, a byte each); each offset is
where its spelling starts, after its gap. The resulting copy addresses are
independent; a batch needs at most 4,672 bytes and is flushed as a whole when
necessary. Its gaps are spaces, stored over the whole batch by stores masked
to it (which also keeps clang from making them a call to `memset`), and a
line start's breaks are written over its gap; loads and stores remain masked
to each spelling's logical length, including a final partial batch. No new
output metadata is retained by the preprocessor, and the spelling and
separation rules are unchanged.

With `-P`, `pp_print_spellings` also prefetches the spellings of the tokens
that aren't identifiers. Their bytes are in the source, which nothing may have
read since its file was prepared: the copies would be the first to load them
and wait for them. With line markers, `pp_print_place_lines` has read them
already, counting the lines up to each line start, and the prefetches only
cost instructions.

**The line markers' batches.** With line markers (`-E` without `-P`), a line
start's place is its own location, or a macro's token's expansion start, or a
`#pragma`'s directive, moved back over the line splices right before it; its
line is counted from the last line the printer asked about (`pp_print_line`).
In the same range as the line before, past the same line note, a jump of 1 to
8 lines is that many breaks and no marker (`pp_print_place_common`); anything
else prints markers (`pp_print_place_marking`). `pp_print_place_lines` places
a chunk's line starts from the batch's first token in order, in that common
case only, into their gaps, and stops at the first line start that isn't
common: the batch prints the tokens before it, that token goes token by token,
through `pp_print_place`, which writes its markers, and the next batch starts
after it. A batch that doesn't print, for a spelling past 64 bytes or a
possible splice, puts the markers' state and the printer's lines back as they
were before it; the pass's steps for the line start it stopped at (its
expansion, its line) are ones the token-by-token copy takes again alike. A
chunk with a pragma end, an `#embed`, an unknown token (whose line breaks the
printer counts), a token `pp_print_moves` may move or an include exit or a
silent pragma before its end goes token by token, as before. Of `main.c`'s
105,167 chunks with markers, 102,997 batches printed, 3,440 line starts went
token by token for their markers, and 5,879 chunks' rest (for a spelling past
64 bytes, mostly): 354,486 tokens of 6.73 million. Of `sqlite3.c`'s 11,035,
13,640 batches printed, 2,783 line starts and 72 chunks' rest went token by
token: 7,082 tokens of 706,237.

`pp_print_vector` compiles the printer for each value of `markers`
(`pp_print_vector_mode`): in one copy for both, the line markers' batch cost
`-P` 8–12% of its printing on the Xeon below, in register pressure and the
batch's gap counts; compiled apart, `-P`'s code is what it was before.

[The frozen #649 record](https://github.com/buster14a/buster-performance/tree/4df43f7d7a685133b6beade655d9e9a306947081/docs/measurements/unclaimed-perf-2026-10-28/issue-649/target)
compares `123d22ae` with `bc1b4861` on the locked 9700X. Its printing and
whole-process results measure `-E -P` on identical frozen input trees; they do
not establish ordinary `-c` throughput or the timing of later ports. The
retrospective interference audit excludes the extra reversed main phase pair.

Line markers count lines from the last marked token in the same file
(`pp_print_line`), not through `pp_line_of`'s per-file cursor and column scan.
The scalar printer, `pp_print_scalar`, wrote a token at a time through stdio
until #2924 deleted it, where the two gave the same bytes on every test.
Before #649's spellings, step 1 was
a loop over the tokens with a branch on each one's kind and a directory lookup
for each token that isn't an identifier. A variant without the branch (it
looked up both spellings and picked one) was 1–2% slower in an A/B on the
9700X: the location lookups it added for identifiers cost more than the
mispredictions it saved. `pp_print_spellings` takes neither: identifiers and
the other tokens go through loops of their own, and a range is looked up once
for all of the chunk's tokens inside it.

Where the time went before it, measured on a 2.1 GHz Intel Xeon with AVX-512
(a cloud VM, not the 9700X; medians of 41 prints of the same run, `-P` to
`/dev/null`): stubbing step 1's spellings out took printing from 76 to 32 ms
on `main.c` (6.6 million output tokens) and from 7.6 to 3.3 ms on `sqlite3.c`
(706,237), 57–59% of it. Leaving the batch's copies out took 8–10% more. With
`pp_print_spellings` and the check in the copies, printing took 38–40 ms
against 77–84 ms before on `main.c`, and 3.2–3.7 against 7.2–8.1 ms on
`sqlite3.c`, about half. The first print of an `-E` with line markers, as the
driver runs it, took 95–104 against 141–157 ms on `main.c`, and 12.7–15.1
against 15.7–17.0 ms on `sqlite3.c`. Unmasked 64-byte copies (each token's
zeros overwritten by the next) and unmasked stores of the spellings' columns
were within 1–3% on that host and were left out: Zen 5's power cap makes
overlapping 512-bit stores a cost to avoid (`docs/coding-style.md`), and the
9700X hasn't measured them.

The line markers' batches, on that host (an in-process harness timing 41 prints
of one run of each, the old printer compiled beside the new one, `-E`'s
expansion starts and deferred history, to `/dev/null`, two runs): printing with
markers took 55.3–56.5 against 91.9–95.3 ms on `main.c` and 6.7–7.1 against
11.1–11.8 ms on `sqlite3.c`, and with `-P` 35.8–36.3 against 37.9–39.5 ms and
3.10–3.16 against 3.30–3.49 ms. Without the batch's check for a splice waiting
for a backslash or a `?` before the rest of it, `-P` printed 4–8% slower, as
fast as before on `main.c` and 2–4% slower on `sqlite3.c`. Of what is left of the
markers' cost over `-P`, placing the line starts takes about 21 ns each (12 ms of
`main.c`'s 584,482, 2 ms of `sqlite3.c`'s 93,740), half of it counting their
lines, which read the whole source once (38 MB and 9.8 MB) a line at a time,
and the line starts that need markers took 1.3 ms and 2.3 ms token by token
before the batches went on after them.

On the 9700X (this PR's native job at `c389cd3c`, 21 passes, printing
phase), printing with line markers took 27.07 against 43.43 ms on `main.c`
and 3.51 against 5.63 ms on `sqlite3.c`, and with `-P` 18.19 against
18.19 ms and 1.80 against 1.82 ms. The markers' gain is about 38% on both
files; the Xeon's `-P` gain did not replicate on the 9700X, where `-P` is
unchanged (18.187 against 18.19 ms and 1.797 against 1.82, within noise).

Compacting a run's source bytes (#649's third direction) isn't built. On that
host, the batches' copies and their offsets are about half of `-P`'s printing:
with both stubbed out of the printer above, printing took 17.8–18.6 against
36.9–38.3 ms on `main.c` and 1.51–1.53 against 3.14–3.19 ms on `sqlite3.c`
(without the copies alone, 24.6–25.4 and 1.77–1.80 ms; medians of 41 passes,
each variant beside the printer in one process, two processes). Compaction
would replace them with a pass over each run's source bytes and the work to
mark each token's ends. A prototype that did so for a chunk whose 64 tokens
come in order from one range within 4 KB of it (each token's start and end
marked in a byte column, the bytes between a token's end and the next one's
start dropped by a prefix XOR of the marks, `pclmulqdq`, and `vpcompressb`,
with the gaps' spaces and breaks written over the bytes before each start)
printed the same bytes, but 5–7% slower than the printer above (39.6–40.2
against 37.5–37.8 ms on `main.c`, 3.40–3.62 against 3.18–3.42 ms on
`sqlite3.c`, in one process, two processes), though it took only the 22% and
14% of their chunks that qualify: marking a chunk's ends costs more than the
copies it saves. On the 9700X the copies are now a masked load and store and a
lookup a token (14 instructions with the loop's), about what marking a token's
two ends costs, and compaction would add a load, a prefix XOR and a
`vpcompressb` for each 64 bytes of the source, comments and blank lines
included, which the copies never read. It stays unbuilt (#649's third
direction).

The 9700X job times the printer with `pp_print_spellings` against its general
loop for every chunk (`benchmark-preprocessor --spelling-cost`), on `main.c`
and the frozen `sqlite3.c`, with `-P` and with line markers (`--markers`, which
runs and prints as the `-E` driver does), whose printed bytes must be the same.
Both take the printer's own copies, the line markers' batches among them, so
the comparison is of the spellings alone, and each row's history in the job is
its before. Before the line markers' batches, with line markers the general
loop printed in the time the printer before `pp_print_spellings` took (on the
Xeon: 145–151 against 146–149 ms on `main.c`, 16.9–19.0 against 17.5–17.7 ms on
`sqlite3.c`). With `-P` it printed 7–17% slower than that printer (80–84
against 86–91 ms on `main.c`), the cost of the loop's new shape to the rare
chunks the general loop takes, so `-P`'s gain over it is that much smaller than
it reads, and `main.c`'s `-P` history on main is the printer's before.

On the 9700X (#1028's run at `8ce011ad`, before the line markers' batches, on
the job's first CPU, medians of 21 passes; the step took 13 s),
`pp_print_spellings` against the general loop:

| | `main.c` printing | `main.c` whole run | `sqlite3.c` printing | `sqlite3.c` whole run |
| --- | --- | --- | --- | --- |
| `-E -P` | 18.19 against 39.42 ms | 103.2 against 124.2 ms | 1.82 against 4.11 ms | 12.55 against 14.85 ms |
| `-E` (line markers) | 43.43 against 59.24 ms | 116.1 against 131.8 ms | 5.63 against 7.30 ms | 15.95 against 17.62 ms |

At this head (`c389cd3c`, the same job and CPU), the spellings printer
printed `main.c` in 27.07 ms with line markers and 18.19 ms with `-P`, and
`sqlite3.c` in 3.51 and 1.80 ms, against the 43.43, 18.19, 5.63 and 1.82 ms
above: the line markers' batches cut `-E`'s printing by 38% on both files,
and `-P` is unchanged on the 9700X (the Xeon's 6–7% gain above did not
replicate; within noise).

The whole runs' differences are against the general loop, not against the
printer before #649. For `-P` that printer is main's history: its last three
complete runs (`ecdb823f`, `8cc7393c` and `6dec2ca0`, whose printer is the
base's) printed `main.c` in 33.8–34.1 ms for 6.10–6.12 million output tokens,
5.54–5.59 ns a token, against the general loop's 5.88 ns and
`pp_print_spellings`' 2.71 ns of this run's 6.70 million (`main.c` has grown
since): 51% less a token. At that rate the old printer would take 37 ms of
today's `main.c`, and its whole `-P` run about 122 ms against 103. The 9700X has
no history of `-E` with line markers or of `sqlite3.c`'s printing before #649;
on the Xeon, the general loop with line markers printed in the old printer's
time. With line markers printing was then 37% of `main.c`'s whole run and 35% of
`sqlite3.c`'s, against 18% and 15% with `-P`, and `pp_print_spellings` took 27%
and 23% off it, against 54% and 56%: the line markers' copies, which went a
token at a time, were what was left of `-E`'s printing, which the line markers'
batches took: at this head printing is 27% of `main.c`'s whole run and 25% of
`sqlite3.c`'s (27.07 and 3.51 ms of 100.7 and 13.9).

**Classes by kind and leaner copies (#649).** On the 9700X at `3ce71ec3`,
`-P`'s printing of `main.c` took 53.2 instructions and 14.3 cycles an output
token, 3.7 a cycle, and with line markers 80.4 and 22.2 (a harness printing
one run 88 times, to `/dev/null`): the printer is bound by its instructions.
In a cycles profile of `-P`, step 1's loop reading each token's first and last
bytes took 57% of `pp_print_spellings`' samples, and step 2's load of the 64
bytes those 128 byte stores had written, which store-to-load forwarding can't
serve, 21% of the rest of printing's; the copies took 17 instructions a token,
writing each gap a byte at a time. Taking the classes from the kinds alone cut
the instructions to 47.4 a token, and with line markers printed 3% (`main.c`)
and 5% (`sqlite3.c`) faster; but with `-P` 9% and 13% slower, at 3.15
instructions a cycle: those byte loads had been the first to read the source,
and now the copies were, and waited for it. Prefetching the spellings of the
tokens that aren't identifiers gave that back with `-P` (prefetching the
identifiers' interned spellings instead made it slower, and prefetching each
range's span of source a line at a time gained 1% and cost line markers 9%),
and cost 2–3% with line markers, whose line counts read those bytes first; so
only `-P` prefetches. The leaner copies and batches that end at a spelling past 64 bytes
came last.

On the 9700X (`benchmark-preprocessor --only vectorized`, `taskset -c 2`,
seven rounds of interleaved processes in one lock hold each, the medians of
each run's 21 passes and of the runs; `main.c` frozen at `3ce71ec3`, the
pinned `sqlite3.c`; [the record](https://github.com/buster14a/buster-performance/tree/d7a77b5b0cc6a3b9d32848efeabe0c67c387bcb5/docs/measurements/printer-classes-649-2026-11-02)
has the logs, the variants' patches and the scripts), this change against
`3ce71ec3`:

| | `main.c` printing | `main.c` whole run | `sqlite3.c` printing | `sqlite3.c` whole run |
| --- | --- | --- | --- | --- |
| `-E -P` | 17.94 against 18.36 ms | 103.1 against 103.9 ms | 1.685 against 1.776 ms | 12.27 against 12.58 ms |
| `-E` (line markers) | 24.81 against 27.70 ms | 97.6 against 102.2 ms | 3.294 against 3.509 ms | 13.60 against 14.05 ms |

With line markers, as ccache's preprocessor mode and `-save-temps` run, printing
is 10.4% and 6.1% faster and the whole run 4.5% and 3.2%; with `-P` 2.3% and
5.1%, and 0.8% and 2.5%. In the harness above, `-P` now takes 44.2
instructions and 13.9 cycles a token and line markers 60.6 and 19.3, 17% and
25% fewer instructions at 3.2 and 3.1 a cycle: what limits the printer now is
as much the source bytes it waits for as its instructions. Unrolling the
copies' loop by two printed `main.c` with `-P` 1% faster and the rest within
noise, and in the harness retired 5% fewer instructions in 1% more cycles; it
was left out.

`test-preprocessor` checks every 0–64-token prefix size with guarded input,
gap and output tails, arbitrary inactive gap bits, gaps of a byte and of counts
0 to 8 with the bits, and zero/64/65/large lengths. Full
printer fixtures move a pragma end through all 64 alignments, continue into
ordinary batches, cross the 1 MiB output buffer, and check the marker text
and the `-P` text's recorded digest. Long literals, line splices,
trigraphs, UCNs, generated numbers and embeds cover the exceptional handoffs.

`pp_print_spellings` is checked against a reference of its own (a linear
search of the ranges, the span of each identifier) on a preprocessor of four
ranges with gaps between some, every chunk size from 0 to 64 and 24 patterns
each: file runs, mixed ranges in any order, identifiers (of kinds below and
past the kind tables' 128), spellings past 64 bytes, and a location in a gap,
past every range, an empty spelling or an empty identifier, which must refuse
the chunk. The columns, the ranges' bytes and the interned records end at
`PROT_NONE` pages, and the spellings' and lengths' lanes past the count keep
their canaries. Each token's first and last characters must have its
spelling's classes: a one-byte token that is a punctuator has its kind, whose
classes come from the tables, and the others kinds whose bytes are read (an
unknown token, a pp-number, a string literal, a bracket or a brace longer than
a byte), whose characters must be those bytes. Some identifiers start or end
with `$`, and in a third of the patterns `$` is punctuation, where every
identifier's characters must be its bytes. The kind tables themselves are
checked against every punctuator's spelling, `%:` and `%:%:`, each literal
kind's plain and raw spellings, an identifier's (one of UTF-8 too) and the
keywords' below 128; the kinds they leave to the bytes must be exactly an
unknown token, a pp-number and a plain string literal. A wrong table entry, a
digraph or a byte left unread, an identifier's bytes left unread where `$` is
punctuation, or a keyword past 128 given its table entry make these checks
fail. That entry is its kind's less 128: for kinds 128 to 192 a token's or a
punctuator's, whose classes the checks catch, and past 192 a keyword's, whose
class is right anyway. `pp_print_unspliced` is checked against its rule on
4,000 groups of random spellings of up to 200 bytes, each ending at a
`PROT_NONE` page, with and without trigraphs. Every spelling it passes must be
what `pp_remove_splices` leaves as it is, for each kind that function treats
apart, and splices placed at every offset from 60 to 132 must be refused.
A fixture prints both ways, with markers and without, with trigraphs and
without, at 65 alignments. It mixes two headers' macros between the file's own
tokens, so that a chunk holds several ranges, with escapes, a backslash before
a blank, stray backslashes, splices in strings, numbers and punctuators and in
strings of 60 to 136 bytes at their middle, 63 and 64, identifiers past 64
bytes, pastes, stringizing and trigraphs. Disabling the copies' check makes
it, seven of the built-in cases and hundreds of fuzz cases fail.

The line markers' batches are checked on random sources at 65 alignments, both
printers, with markers and with `-P`: lines of 1 to 6 tokens after 0 to 11
blank lines (jumps of 1 to 12, past the common case's 8), comments over three
lines, includes of a header with lines, splices and a `#line` of its own,
`#line` directives with and without a name, invocations over several lines and
expansions of macros defined over two, line splices before a line's first
token, pragmas and null directives, and spellings past 64 bytes and with a
line splice, which stop a batch whose lines are placed. Keeping the markers'
state after a batch that doesn't print makes it, the batch fixtures and the
spelling paths fail.

## The oracle

The real-source command is `test-preprocessor --compare-clang [--clang PATH]`.
[Frozen preprocessor oracle](preprocessor-oracle.md) records its token-kind
and location checks, explicit skip/error accounting, pinned input manifests,
full-corpus reproduction and frozen CI subset.

`./build/compiler test-preprocessor [--clang] [--keep] [options] [file...]`:

- **Cases.** Without files, it runs the 419 built-in cases, runtime data in
  `tests/preprocessor/` (#2053; [the command guide](commands/preprocessor.md)). These are cases of
  our own on the topics of C 6.10.4.5's examples (rescanning and
  redefinitions, `#` and `##` with indirection, placemarkers, variadic macros),
  inputs past the vectorized kernels' limits, and the behaviors probed against
  GCC 16 and clang 23 (the research fixtures among them):
  - a splice makes a function-like macro, but a comment doesn't;
  - stringizing across splices and comments;
  - painting;
  - an alias's invocation;
  - arguments that aren't expanded;
  - `#if 0 && BAD(1)`;
  - `true` in C17 and C23;
  - `__VA_OPT__`, and GNU's comma;
  - pastes, including `1 ## .e+`;
  - stringizing spacing and escapes;
  - builtins;
  - guards and `#pragma once`;
  - pragmas;
  - `#if` arithmetic;
  - `#elif` chains;
  - identifiers written with UCNs (printed as UTF-8, but stringized as
    written);
  - redefinitions: `1` and `01`, `[` and `<:` and renamed parameters warn,
    while other amounts of whitespace and spellings across line splices don't
    (each case states its exact number of warnings);
  - `1e+` stays one pp-number, in active code and in a skipped group;
  - `#if 0 && (1/0)` skips an `#error`;
  - an argument across two 64-token blocks, parentheses 70 deep and 70
    arguments (the argument scan's slow path);
  - conditionals nested 40 deep, a group around 50 others, and unbalanced
    groups (the pairing's blocks and its fallback to the stack);
  - directives among a macro's arguments (a `#if` line expanded there, a
    `#define`), a builtin's operand from another context and with a `#define`
    in it, `_Pragma` from a macro, a computed `#include`, and `#line` with a
    macro (the main loop's frames);
  - the cases from #193's review:
    - missing headers by absolute path;
    - `__VA_OPT__` on either side of `##`;
    - spaces through empty expansions;
    - `__has_include` in a macro's argument;
    - header names with line splices;
    - a repeated `-I` with `#include_next`;
    - `_Pragma` of a macro;
    - `#line` without a file name;
    - `__is_identifier`;
    - `true` in C99;
    - the two places where we follow clang rather than GCC;
  - the cases from #193's second review:
    - a directory under both `-iquote` and `-I` with `#include_next`;
    - spliced literals from macros as header names;
    - pending spaces in `#__VA_OPT__`;
    - `__BASE_FILE__` after `#line`;
    - `#line` continued with its number indented;
  - the cases from #193's third review:
    - GNU's comma elision when a variadic macro's only argument is omitted, and
      C17's, which keeps the comma;
    - the space before a stringized `__VA_OPT__`;
    - an unused definition whose `#` names no parameter;
    - the signedness of `u'a'`, `U'a'`, `L'a'` and (C23) `u8'a'` in `#if`;
    - the standard features in C99, GNU17 and C23;
    - `#line`'s number and file name across line splices and with escapes;
    - line markers: `#line` in the main file and in a header, lines that macros
      start, the line after `_Pragma`, the include stack, system headers and
      escaped names, each with the exact text `-E` prints;
  - lexing by the language mode: the literal prefixes before C11, `u8'a'`
    before C23 and both in C23, a paste that would form `u8'a'` before C23, and
    trigraphs in the ISO modes and in the GNU ones;
  - `#pragma` and `#include` among a macro's arguments, which fail as clang's
    do and must then give clang's output, and are taken after an invocation in
    a `#if` line among them, as clang takes them;
  - the cases from #202's review: a line splice before the quote of a split
    literal (with `u`, `U` and `u8`, and a trigraph splice), and a trigraph a
    stringized argument spells, which stays, beside one a paste forms, which is
    replaced;
  - the `-f` options buster models (#281): GNU's keywords off in `gnu89`, on in
    `c89` with `-fasm`, and `-f[no-]gnu-keywords` against a later `-f[no-]asm`;
    `$` as punctuation in C, in a paste too and stringized (beside an
    identifier written with a UCN), and in assembly's identifiers; what follows a
    `$` joining the tokens after it, in C, C23 and assembly (#283's review):
    prefixed literals (`u8'x'` from C23 only), one across a line splice,
    pp-numbers, and a quote a digit separator frees; and character constants in
    `#if` with unsigned and signed char, multi-character ones among them;
  - c89's and C94's lexing (#288): digraphs and `//` in both (`%:define`, `<%=`,
    `<::>`, `//*` and a macro whose body takes `//`), stringized and pasted
    (`<` `##` `:`, `/` `##` `/` and `%:` `##` `%:` in c89, which fail, and in
    C94, where `%:%:` pastes), and `-f[no-]digraphs` in `c89`, C94, `gnu89` and
    `gnu17`.
  - a case for each difference from clang that #109's fuzzing found
    (minimized) and for each that probing around one found:
    - the order arguments expand in;
    - `_Pragma` in arguments and in directives' lines;
    - GCC poison;
    - `## ##` and GNU's comma, before `__VA_OPT__` past empty arguments too;
    - substitution spacing around `__VA_OPT__`, its content's pastes left to
      right, and `__VA_OPT__` in a macro without parameters;
    - `_Pragma`'s operand, read expanded a token at a time;
    - line splices (a trigraph's too) before a `)` and a `#line`'s number;
    - a line marker's tokens read expanded, and a `_Pragma`'s text that ends
      in a backslash;
    - `#line` and `#ident` among a macro's arguments, read unexpanded, and
      the parts of `#ident`, `#line`, a computed `#include`, `push_macro`
      and `pop_macro` that clang reads unexpanded;
    - a pragma line among a macro's arguments while a `_Pragma` waits for its
      `(`;
    - character constants in `#if`, and a prefix before an empty one;
    - the line after a `_Pragma` that prints nothing, and lines among a
      macro's arguments, which `-E` moves to their expansion's line;
    - a disabled macro's name among the arguments its expansion gives;
    - the attribute queries' operands, one at the file's end among them;
    - `#line` and line markers;
    - extra tokens after directives;
    - every pragma clang handles;
    - `__has_warning`, `__has_embed` and the target queries;
    - `-undef`;
    - UCN spellings;
    - lexing by the mode
    ([the fuzzing](preprocessor-fuzz.md) lists them).

  A case can name more files, and options for both sides (`-I`, `-include`,
  with `%d` for its directory), and the text `-E` prints with line markers. A
  case that fails can still give the output it must have after its error, as
  clang's does. Texts are lexed by the case's language mode. Each
  case is preprocessed by both kernels, with the built-in predefines. Their
  streams and directive tables must be the same, and their tokens' spellings
  must be the expected ones. With `--clang`, each case is also preprocessed by
  `clang -E`. It must give the same spellings, and its line markers must place
  every token as ours do: on the same presumed line, in the same include stack
  (each file's name as the marker spells it, and its system flags).
- **Fuzzing.** Then 1,500 generated cases in each of C17 and C23
  (`c_preprocessor_fuzz.c`, `--fuzz N` for more). Both kernels must agree on
  each case. With `--clang`, each case must also have clang's acceptance and
  tokens ([the fuzzing](preprocessor-fuzz.md)).
- **Timestamps.** `__TIMESTAMP__` in a file and in the header it includes,
  written with modification times of their own, must give each file's time in
  UTC, and `SOURCE_DATE_EPOCH`'s time when that is set, by both kernels and with
  `--clang` by clang. Epoch zero, leading zeros, 2009 and the last second of
  9999 also check `__DATE__` and `__TIME__`. #360's error cases check empty,
  malformed, negative, overflowing and unconvertible epochs, including a
  libc calendar whose year would overflow the old `tm_year + 1900` expression.
  Injected extreme file-mtime metadata exercises real builtin expansion,
  fatal diagnostics with source locations, no emitted token after failure,
  and the epoch override, in both preprocessing modes. Metadata is injected
  because file systems can clamp extreme modification times.
- **Predefines and keywords.** The cases and files under `--clang` give our side
  clang's predefines, so `--clang` checks our built-in ones separately:
  - In ten language modes (`c89` to `gnu23`) and C94 (`iso9899:199409`, and
    `c89` with `-fdigraphs`), with `-ffreestanding` and with `-O2`, without
    digraphs in C94 and `gnu89`, the six target profiles and independent tuning,
    26 option sets in all, `pp_predefines` must give `clang -dM -E` line
    for line after undefining clang's flag-output macro. The three macros that
    name clang's patch release are also left out.
  - `c_predefines.c`'s generated tables must be what the generator learns from
    clang now, field by field (`c_predefines_test.c`).
  - About 1,300 option sets must give `clang -dM -E`'s macros, and both must
    accept or refuse each. They are every `-march` CPU and `native`; every
    feature flag on and off, on x86-64 and on the CPUs with the most features
    (`diamondrapids`, `znver5`, `native`); each option of the table above,
    alone and in the orders that matter (last-wins families, the floating-point
    state machine, the soft rules, a feature's last flag); and 400 random
    combinations of them (`--seed N`).
  - `-E -dM` of a file with every kind of definition must be clang's byte for
    byte apart from `__BUSTER__` and the flag-output macro, and `__FLT_EVAL_METHOD__` clang's under
    `-ffp-eval-method=` and without SSE.
  - In each mode, `__is_identifier` of every predefined name (keywords,
    directive names, the preprocessor's names) must give clang's answer, and so
    must that of 568 candidates chosen apart from them, so that a keyword
    missing from our names fails too. The candidates are every spelling of a
    keyword, alias or type trait in clang 23's `TokenKinds.def` and its
    companions, and the ARM keyword attributes. The same holds in 25 sets of `-f`
    options (`pp_test_keyword_sets`): GNU's keywords turned on and off, in both
    orders of `-f[no-]gnu-keywords` against GCC's `-f[no-]asm` and of each
    against itself, and each refused family turned off again, which changes no
    keyword.
  - In each mode, `__has_feature` and `__has_extension` of every name in clang
    23's `Features.def` (251) must give clang's answers.
- **`-f` options** (#281, `pp_test_option_refusals`). Each of 63 option sets
  must be refused, with a message naming the option, or taken without one: every
  refused family where its last option turns it on, after its `-fno-` form, and
  turned off again; `-fzvector` before `-fno-zvector` and in assembly; digraphs
  on and off in `c17`, on in `c89` and off in C94, and both modes alone (#288);
  the charsets in either case. With `--clang`, clang's `-E`
  of a probe must change with each refused set, from the set's `-std=` alone or
  no options, which is why it is refused; and each taken set must give clang's
  tokens, by both kernels.
- **Directive tables and structure** (#118, `c_preprocessor_directives_test.c`).
  2,000 random sources (`--count`, `--seed`) and nests past the vectorized
  pairing's depth limit are prepared by both kernels, whose tables must be an
  oracle's: a walk of the tokens one at a time, of the test's own, that finds
  each directive and its line's end, classifies it by its name's spelling,
  pairs the conditionals with a stack and finds the notes and the include
  guard. The sources mix every directive name, `%:`, `#` alone, line markers,
  unknown names, `#`s inside lines, in literals and comments and after line
  splices, CRLF lines, unterminated comments, and conditionals nested to 64
  levels, balanced and not. With `--tables PATH...`, every `.c` and `.h` file
  under the paths is checked the same way: this repository's sources and the
  C library corpus (8,983 files, 598,310 directives) agree. Then 26 fixtures
  of the conditionals' structure must give the same diagnostics by both
  kernels, and under `--clang` clang's, byte for byte, columns included.
  Seven diagnostic-text fixtures also compare literal comments, quotes,
  splices and trailing blanks in `#error` and `#warning` messages. Active
  messages preserve the source after their logical newline; excluded ones
  retain the skipped group's raw lexing. Exceptional lexical overlaps get a
  private prepared view for that inclusion, retaining macro snapshots and
  shared cache/once/guard state. There is no separate repair-count limit.
  Each repair must mask new bytes, so source length bounds progress; actual
  arena or data-index exhaustion fails explicitly. One masking buffer is
  reused per inclusion, while immutable prepared columns remain alive for
  old macro definitions. For `R` exceptional repairs of `N` source bytes,
  preparation still costs `O(R * N)` and retained storage is `O(N + sum of
  prepared columns)`. Ordinary inputs create no private views. Tests cross
  8/9, 64/65 and 257 repairs, checking earlier macro definitions after all
  repairs; 65 exceptional diagnostic messages must also preserve the tail.
  Failure injection checks allocation, index exhaustion and lack of progress.
- **Raw-string diagnostics** (#285). Invalid delimiter characters, newlines,
  delimiters over 16 bytes and unterminated bodies produce errors at their
  physical source positions. Preparation records only exceptional unknown
  tokens; emission waits until active source or a directive consumes them.
  Definitions diagnose once, including an unused definition, and unused
  macro arguments still diagnose. Excluded group bodies and confirmed opaque
  header names/messages suppress these errors. An untaken `#elif` directive's
  own line is still lexed and diagnosed, as Clang does. Scalar/vector checks compare the
  records; diagnostic fixtures compare text and locations against Clang.
- **Definitions** (#121). Ten fixtures of `#define`'s and `#undef`'s
  constraints and of redefinitions (the groups above, C90's and C99's
  whitespace, and identical and different redefinitions) must give the same
  diagnostics by both kernels, and under `--clang` clang's, byte for byte.
  They avoid redefining a predefined macro other than `__STDC_*`: clang's note
  for it gives a line of its `<built-in>` buffer, whose lines ours doesn't
  keep in clang's order.
- **The location space** (#124). A file runs in a space shrunk to end where
  an inclusion would start (`PPOptions.location_limit`, `--location-limit N`),
  and another where its first pasted spelling would: both kernels must stop
  there, with the output before it, reporting the inclusion at its `#include`
  and the spelling without a place, as clang reports running out. Then the
  commands that split `-E`'s options from their files, run on a small file,
  must take `--location-limit N` with its value as an option of ours, which
  clang doesn't get: `test-preprocessor` with the file and
  `benchmark-preprocessor`, with `--clang` when the test has it, and
  `--compare-clang`. Each must succeed in a space the file fits in, and run
  out of a space of one byte.
- **Include guards** (#120). 20 fixtures:
  - the issue's: a guarded file included twice, `#undef` between inclusions,
    `#if !defined X` and `#if !defined(X)`, `#else` in the group, a token
    before the `#ifndef` or after the `#endif`, comments outside the group;
  - the guard's other shapes: parentheses and three `!`, two `!`, `|| 0`,
    `#elif`, directives before and after the group, null directives around
    it, extra tokens;
  - the macro defined before the first inclusion, an inclusion from inside
    the file, an inclusion in a skipped group;
  - `#pragma once` reached through a symbolic link and a hard link, and
    `#import`.

  Each must make its skips, by guards and by `#pragma once`, by both kernels,
  and under `--clang` give clang's output and clang's own count of skips by
  guards (`-Xclang -print-stats`). Every file under `--clang` must skip as many
  inclusions by guards as clang does too.
- **Files.** With files, each is preprocessed with the options, by both
  kernels, and compared. With `--clang`, our side reads clang's own predefines
  for the same options (`clang -dM -E`, through `--predefines`), so both start
  from the same macros; the files share their options, so clang makes them once
  for all of them (`pp_test_clang_predefines`). clang has no `--buster-headers`, so it gets ours'
  whole search instead of the directories' options (`pp_clang_arguments`):
  after `-nobuiltininc`, each directory ours keeps, with its option (`-iquote`,
  `-I`, `-isystem` or `-idirafter`), and in clang's resource directory's place
  a directory of links to its headers but buster's names; clang adds the
  standard directories after them, as ours has them. So clang searches what
  `pp_dedupe_directories` kept, which its links would otherwise hide from it:
  the resource directory given again as `-I` or `-idirafter` is dropped for the
  system one, and as `-isystem` keeps its place, where clang's headers are
  found and the links are left out (#255's review). With `-nostdinc` or
  `-nobuiltininc`, which leave out both, nothing is translated. The files clang
  finds through the links are compared under their names in clang's resource
  directory, where ours finds them, as clang escapes them in its line markers.
  clang's `-E` text, without its line markers' lines, is
  lexed with `c_tokenize` and compared with our stream's spellings, token for
  token. Then the places its markers give the tokens are compared with ours.
  The first difference is printed with the tokens around it. Last, with our own
  predefines, the macros defined at the file's end must be `clang -dM -E`'s
  byte for byte after undefining clang's flag-output macro before the user's
  options, but for the patch release's three macros and `__BUSTER__`
  (`pp_test_macros`, #121): the whole table, predefines, definitions and
  `#undef`s. `main.c` ends with 10,894 macros, `sqlite3.c` with 5,596.

In both, the two printers must give the same bytes, with line markers and
without, and the text must lex back into the stream's spellings.

So "token-identical" means the same sequence of lexical kinds and spellings. Whitespace
and line breaks may differ: clang's `-E` spacing heuristics aren't part of the
contract.

The configurations behind the results table:

```sh
./build/compiler test-preprocessor --clang
./build/compiler test-preprocessor --clang sqlite3.c
# in musl-1.2.5, after generating obj/include/bits/alltypes.h, obj/include/bits/syscall.h and
# obj/src/internal/version.h as its Makefile does:
../build/compiler test-preprocessor --clang -std=c99 -nostdinc -ffreestanding -D_XOPEN_SOURCE=700 \
    -I./arch/x86_64 -I./arch/generic -Iobj/src/internal -I./src/include -I./src/internal -Iobj/include \
    -I./include $(ls src/*/*.c src/*/x86_64/*.c)
# in this repository:
./build/compiler test-preprocessor --clang -march=native -Isrc -fwrapv -funsigned-char \
    -DBUSTER_COMPLETE_DRIVER=1 src/buster/compiler/main.c src/buster/compiler/*_benchmark.c
# in lua-5.4.8/src:
../../build/compiler test-preprocessor --clang -std=gnu99 -O2 -DLUA_COMPAT_5_3 -DLUA_USE_LINUX *.c
```

The C library corpus (Zig 0.14.1's `lib/libc`) contains headers and sources for
many targets without their build configurations. The corpus oracle tries each
C/header input alone, compares every one Clang accepts and records every
rejection's reason. Musl is also checked under its upstream build configuration.

## Where the time goes

The benchmark reports explicit lookup work separately from its phase totals.
`open` and `fstat` counts cover file-cache probes, including failed opens,
aliases not yet cached and nonregular candidates; cached paths, including
cached misses, make neither call. Include-search counts are a subset of these
file probes. Embed lookup's `stat` attempts and search-directory setup's
`stat` attempts are separate. These are calls made explicitly by the
preprocessor, excluding the harness and libc's directory-enumeration calls;
they are not process-wide syscall totals. Counts belong to the translation
unit, including when the prepared-file cache is shared.

Include lookup's inclusive interval starts before constructing candidates and
ends after locating or acquiring the file's bytes, before preparing or
executing its header. Embed lookup's interval covers constructing and checking
its candidate paths, before reading a resource. Both overlap the ordinary
phase breakdown and must not be added to it or subtracted again. The
`main loop/setup` remainder includes initialization as well as execution.

The final-output copy shares count file runs, buffer runs and direct
object-like copies at their destination. An intermediate capture contributes
nothing until tokens reach the final stream, where each copied token is
counted once. The denominator includes the final stream's pragma records and
its one record per embed resource; it does not expand an embed into bytes.
The rest of the stream comes from individual emissions or lifted pragma
records. The older run-work counters below include intermediate captures,
so their sum is not a final-output share. Timing-disabled preprocessing does
not collect the lookup intervals or final-output copy counters.

The [cloud macro-batching comparison](https://github.com/buster14a/buster-performance/blob/a00d16e47b6f1090b8a0424ab0dd8cb4e6016713/docs/measurements/preprocessor-cloud-2026-10-23/README.md)
records the flat-argument shortcut and compiled literal-run metadata, including
their construction cost, generated assembly, differential tests and complete
paired samples. The later [9700X/Clang 23 paired measurements](https://github.com/buster14a/buster/pull/304#issuecomment-6361692970)
and [control reduction](https://github.com/buster14a/buster/pull/304#issuecomment-6361693442)
support a literal-run gain, smaller flat/nested gains and a small observed
argument-copy slowdown. They do not establish a general frontend gain:
real-main differences are comparable to the baseline/baseline controls.

The benchmark counts what a run does (`PPStatistics`). On `sqlite3.c`, four
counts match clang's own statistics (`-Xclang -print-stats`, in #117) exactly:
31,587 object-like expansions (28,197 copied straight out, 3,390 through a
buffer), 21,755 function-like invocations, 3,312 pastes, and 98 includes
skipped by guards. The run also does:

- 16,746 directives;
- 31,626 file runs, which copy 560,742 tokens;
- 44,722 buffer runs, which copy 120,722 tokens;
- 42,978 arguments, 3,383 of which are expanded before substitution;
- 1,738 `#if` and `#elif` lines, of 5.3 tokens on average after expansion.

The 9700X profile of `sqlite3.c` (vectorized, `perf record` at 15 kHz, the
shares of all samples above 0.6%):

| Function | Share |
| --- | ---: |
| `refine_tokens_64_plain` (refinement) | 21.84% |
| `tokenize_c` (the lexer) | 14.42% |
| `clear_page_erms` (the kernel clearing fresh pages) | 13.30% |
| `pp_expand_current` (with `pp_invoke` and `pp_expand_object` inlined) | 7.94% |
| `pp_run_contexts` (with the run copies inlined) | 7.82% |
| `pp_substitute` | 4.86% |
| `intern_find_or_add_hashed` (new spellings) | 3.21% |
| `pp_append_tokens` | 2.52% |
| `pp_continue_invocation` | 1.57% |
| `pp_directive` | 1.47% |
| `pp_enter_file` | 1.42% |
| `pp_line_of` | 1.28% |
| `unmap_page_range` (the kernel, at each run's end) | 0.89% |
| `pp_condition` | 0.54% |

These rounds of changes, each measured on the 9700X on `sqlite3.c` (vectorized,
medians of 21 passes):

| Change | ms | Cycles/output token | Instructions/input token |
| --- | ---: | ---: | ---: |
| First complete version (token-identical on every input above) | 15.71 | 78.10 | 139.26 |
| Each array of records and each token column in an arena of its own | 13.98 | 78.25 | 139.08 |
| Files mapped (`MAP_POPULATE`) instead of read into the arena | 13.43 | 80.09 | 139.44 |
| Each file's token columns trimmed to its tokens, in arenas of their own | 13.07 | 80.37 | 140.54 |
| The path table starts at 1,024 slots instead of 2 million | 12.69 | 80.13 | 140.55 |
| Arguments collected in bulk from the top context; body runs and object-like bodies copied in bulk; placemarkers removed only when there are any | 12.39 | 77.83 | 131.33 |
| Bulk copies store only the groups of 16 that hold tokens | 12.00 | 74.66 | 126.39 |
| Leading-space words allocated exactly, after lexing | 11.83 | 74.34 | 126.42 |
| A paste of two identifiers (or an identifier and a number) interned without lexing it | 11.96 | 75.26 | 125.25 |
| The argument scan by a prefix sum, the conditionals' pairing by nearest smaller values (each within noise in its A/B) | 12.00 | 74.83 | 125.26 |

(Lines were already counted from a per-file cursor in the first row; a line
table built per file had taken 9% of an earlier profile. The pastes mattered for
`main.c`, 16.5 ms before and 15.2 ms after, with 66,530 of them. Runs differ by
about 2%.)

The early versions spent 18 to 31% of their time in the kernel's
`clear_page_erms`, because the arenas' layout touched far more huge pages than
the tokens needed. The arenas now touch about what they use, but every run
still clears its memory once. For `sqlite3.c` that is about 18 MB of tokens
(the files' columns at 9 bytes per input token, the output's at 10 per output
token), the intern table, and the unused part of each arena's last huge page.
In a process that preprocesses many translation units (#152), that memory is
cleared once and reused.

## The main loop against #117's budget

#115 budgets 2 ms for `sqlite3.c`'s directive tables and main loop on the 9700X.
The 2026-10-23 acceptance measured 0.301 and 6.846 ms. The fast paths in "The
main loop" and "Directives and `#if`" took the main loop down. The figures are
`benchmark-preprocessor --only vectorized` on the frozen inputs. Main and the
fast paths ran by turns, four rounds on `sqlite3.c` and three on `main.c`, 21
passes each, and a range is the rounds' medians ([the record](https://github.com/buster14a/buster-performance/blob/e8843e0b1b07c28159456041779c34a404effe89/docs/measurements/preprocessor-main-loop-117-2026-10-25/README.md)):

| `sqlite3.c` | Whole run | Directive tables | Main loop/setup | Instructions/input token |
| --- | ---: | ---: | ---: | ---: |
| main at `d0a61b8` | 11.630-11.700 ms | 0.307-0.310 ms | 6.728-6.798 ms | 134.93 |
| with the fast paths, `59f805c` | 10.603-10.654 ms | 0.296-0.298 ms | 5.797-5.827 ms | 118.73 |

| `main.c` (frozen at `635434f2`) | Whole run | Directive tables | Main loop/setup | Instructions/input token |
| --- | ---: | ---: | ---: | ---: |
| main at `d0a61b8` | 35.176-35.318 ms | 0.281-0.282 ms | 26.209-26.409 ms | 334.03 |
| with the fast paths, `59f805c` | 34.370-34.732 ms | 0.273-0.277 ms | 25.497-25.821 ms | 326.02 |

The budget isn't met. Where the main loop's time goes on the 9700X. History is
measured with `--history-cost`; the rest comes from a DWARF call-graph profile
of the run on CPU 2 and a counting build's census:

- **History: 0.78 ms (13%)**. That is 10.3 million of the run's 148 million
  instructions, from about 331,000 operations of about 33 instructions each:
  - 55,500 expansion records;
  - 40,000 substitutions;
  - 98,000 origin fills;
  - 37,700 origin copies;
  - 74,700 changes of output runs.

  Leaner versions of those operations added 2.7 million instructions:
  - a one-token fill inline;
  - runs found 16 origins at a time;
  - copies without `memmove`;
  - two changes at once.

  The cost is the number of operations.
- **Function-like invocations: about 1.85 ms.** Of 21,744 per run:
  - 8,089 are simple ones in a file's text (`pp_invoke_file`);
  - 6,604 are simple ones collected first;
  - 7,051 are general ones.

  The most frequent are:
  - `assert`, 5,438 of them, whose argument is unused under NDEBUG;
  - math.h's declarations, about 8,000, with their pastes: `#include
    <math.h>` alone is 13.3 million instructions for 7,058 output tokens;
  - `testcase`, 1,148 of them, empty.

  A simple invocation of two arguments in a file's text costs about 1,900
  instructions, and an empty one about 900.
- **The output columns' page faults: about 0.45 ms.** Each column ends in a 2
  MB huge page that the kernel clears whole: 12.25 MB are cleared for 7.07 MB of
  tokens.
- **`__LINE__`: about 0.5 ms, as it turned out.** `pp_line_of` (3% of the run)
  counted newlines in bytes that left the caches long before: an `-E` run's 218
  questions about lines read about 7 MB of `sqlite3.c` again from memory. The
  line pages ("Lines" above) took this away, agreed with #116.
- **The rest, about 1.5 ms:** directives, object-like expansions, buffer runs
  and the context stack. The system headers' share of the main loop is about
  22%.

What 2 ms would take, each estimated from the numbers above:

| Change | Saves | Needs |
| --- | ---: | --- |
| No history in the main loop; a replay records it when a diagnostic or a consumer first needs it | 0.78 ms | A change to #108's contract |
| The parser's input read from the file cache for file runs, rather than from the output | 0.5-0.8 ms | A change to the output's contract with the parser (#126, #335) |
| A leaner expansion engine: compiled bodies, one pass over a macro's items rather than three, no origins per token | about 1.2 ms | Large; inside the preprocessor. Its first step, templates for simple invocations, measured 0.1-0.2 ms (#444) |
| Line counts by page while each window is in the caches | 0.5 ms, measured | Done (#439) |
| Output columns that don't end in a mostly empty huge page | about 0.1 ms | |

With all of them, about 3.2 ms. The rest needs preprocessing on more cores
(#149), or another budget. On 2026-10-25 the owner chose to go on, history
replay first.

History replay is in ("Deferred history"). `-E`, `parse` and the checker's
driver record no history for a unit without diagnostics, which takes
`sqlite3.c`'s directive tables and main loop from 6.09-6.12 ms to 5.27-5.31 ms.
The checker judges system headers' tokens from runs the main loop keeps,
instead of the history ("System levels"). Its whole compile of `sqlite3.c`
(`-fsyntax-only`) took 149.6-150.3 ms on main before #412 and takes
147.3-147.8 ms.

The line pages are in too (#439, [the
record](https://github.com/buster14a/buster-performance/blob/69c5c334c7bdbd9cb29e9014f3eacda51f7e7ea5/docs/measurements/preprocessor-line-pages-117-2026-10-25/README.md)).
With the history recorded, as the benchmark records it, `sqlite3.c`'s main loop
took 5.889-5.926 ms on main and takes 5.380-5.405 ms, and its directive tables,
which now count the line ends, 0.296-0.299 ms against 0.347-0.368 ms. Their sum
went from 6.19-6.22 ms to 5.73-5.77 ms. As whole processes, `-E` of `sqlite3.c`
took 19.86-19.94 ms and takes 19.38-19.47 ms, and `parse` 18.86-18.98 ms against
18.10-18.38 ms. The instructions barely changed (118.16 and 118.02 per input
token): what the old count cost was reading the file from memory again.

The leaner engine's first step is in: templates for simple invocations
("Templates" in "The main loop", #444, [the
record](https://github.com/buster14a/buster-performance/blob/fd00c89eb172c310a42f0ad63b2dc2e0576125a3/docs/measurements/preprocessor-templates-117-2026-10-25/README.md)).
With the history deferred, as compiles run it, `sqlite3.c`'s main loop took
4.551-4.685 ms on main and takes 4.422-4.476 ms, and its directive tables and
main loop together 4.889-5.025 ms against 4.761-4.817 ms. Its instructions per
input token went from 109.51 to 106.38. `main.c`'s main loop took
21.344-22.172 ms and takes 21.035-21.289 ms. With the history recorded, which
takes the old paths, the times overlap. As whole processes, `parse` of
`sqlite3.c` took 18.30-18.34 ms and takes 18.00-18.15 ms, and `-E` didn't
change measurably. The first measurement found no gain in time:
`sqlite3.c`'s 254 templates had crossed into a huge page, which the kernel
cleared whole, 2 MB per run. They take base pages now.

Its second step is templates for `##` and `#` ("Templates with `##` and `#`"
in "The main loop", #473, [the
record](https://github.com/buster14a/buster-performance/blob/c2429b4d2624b6378944e97c60ba1f0d9002774d/docs/measurements/preprocessor-paste-templates-117-2026-10-26/README.md)).
On `sqlite3.c`, 3,522 of the 7,051 invocations that went through the
invocation stack take them; of the 3,529 left, 3,490 have arguments expanded
first (math.h's declarations). Against main at `dd982df`, with the history
deferred:

| | main | with the templates for `##` and `#` |
| --- | ---: | ---: |
| `sqlite3.c`, directive tables and main loop | 4.767-4.775 ms | 4.761-4.882 ms |
| `sqlite3.c`, main loop | 4.432-4.439 ms | 4.427-4.538 ms |
| `sqlite3.c`, instructions/input token | 106.56 | 105.21 |
| `main.c`, main loop | 20.983-21.018 ms | 20.583-20.829 ms |
| `main.c`, instructions/input token | 283.95 | 278.15 |

`sqlite3.c`'s time doesn't change measurably, and `main.c`'s main loop takes
about 0.3 ms less. With the history recorded, which takes the old paths, the
main loop takes up to 0.07 ms more (5.350-5.411 against 5.421-5.428 ms). As
whole processes, `-E` and `parse` of `sqlite3.c` don't change, with 240-290 KB
more peak resident set and 4 or 5 more page faults (more templates, of 272
bytes rather than 260). `-fsyntax-only` takes 0.2-0.5 ms more
(147.436-147.585 against 147.680-148.096 ms): its user instructions fall by
1.7 million and its user cycles rise by 0.4%, in checker code that is the same
in both binaries but starts at other places in its cache lines. On the PR's
first head, shifting the checker's unit 32 bytes back to main's offsets took
about 60% of that difference back. A change to the checker alone (an integer
literal's result written in place, which takes 0.8 million instructions out of
main) makes `-fsyntax-only` as much slower as the templates do ([the record's
addendum](https://github.com/buster14a/buster-performance/blob/c2429b4d2624b6378944e97c60ba1f0d9002774d/docs/measurements/preprocessor-paste-templates-117-2026-10-26/README.md#addendum-what-the-checkers-slowdown-is)):
changes that perturb the checker's code layout can move the whole compile by
about 0.3% in these builds. That doesn't show that all of the templates'
difference is placement, and the 0.2-0.5 ms above stays this pair's measured
result. #502 measured the effect directly: with the same instructions, moving
the checker's unit by 16 to 2,048 bytes changed `-fsyntax-only` of `sqlite3.c`
by up to 2.2% on main `35f26f6`, and there the templates, rebased onto it,
took 1.5% fewer user cycles than main at the same shift.

Its third step expands arguments of direct objects in place ("Arguments
expanded in place" in "The main loop", [the
record](https://github.com/buster14a/buster-performance/tree/44e42c04/docs/measurements/preprocessor-direct-arguments-117-2026-10-27)).
Against main at `530304fc`, with the preprocessor's unit at six placements
(#509's `build.sh shifts`) and main's executables again as the floor, the
history deferred, the medians of 12 runs:

| | main | with the arguments expanded in place | main again |
| --- | ---: | ---: | ---: |
| `sqlite3.c`, directive tables and main loop | 4.757 ms | 4.623 ms | 4.749 ms |
| `sqlite3.c`, main loop | 4.445 ms | 4.311 ms | 4.436 ms |
| `sqlite3.c`, instructions/input token | 105.56 | 102.57 | 105.56 |
| `main.c`, main loop | 20.721 ms | 20.541 ms | 20.723 ms |

`sqlite3.c`'s main loop takes 0.13 ms (3%) less, its runs' ranges apart from
main's at every placement. As whole processes, by `time-runs --copies 3` over
the same placements, `-E` and `parse` of `sqlite3.c` take 0.8 to 1.1% fewer
user cycles in each of three rounds (main against itself within 0.22%), about
0.1 to 0.15 ms of 18.3 ms, and `-fsyntax-only` doesn't change measurably.

The budget is 2 ms; `sqlite3.c`'s directive tables and main loop take about
4.62 ms. Of the invocations still left to the invocation stack, most have an
argument that invokes a function-like macro (1,143 of the 3,346 arguments
expanded first, before this step) or names an object-like macro whose body
names a macro; the rest needs #149 or another budget.

### Invocations inside arguments expanded in place (#643)

The next bounded step expands an invocation inside an argument in place when
its arguments are plain and its template produces at most 16 tokens with no
enabled macro left to expand. The ordinary scalar/history path remains its
semantic oracle. The retained locked 9700X campaign compares main `92c025e7`
with implementation `0a5c5762`, at six frontend placements, two kernel rounds,
three whole-driver rounds and fresh executable copies; main's binaries run
again as the floor.

| Deferred kernel, median of twelve observations | Main | Candidate | Main again |
| --- | ---: | ---: | ---: |
| SQLite main loop | 4.319 ms | 4.224 ms | 4.317 ms |
| SQLite directive tables + loop | 4.630 ms | 4.534 ms | 4.630 ms |
| SQLite instructions/input token | 102.68 | 101.07 | 102.68 |
| Frozen main.c main loop | 20.605 ms | 20.603 ms | 20.497 ms |
| Frozen main.c instructions/input token | 276.68 | 277.53 | 276.68 |

SQLite's budget improves about 2.1%; the 2 ms target remains unmet. Frozen
main.c's instruction cost increases 0.31%, with loop timings inside the
placement/round spread. All 1,458 whole-driver processes succeed. SQLite
`-fsyntax-only` medians are 115.904/115.935/115.938 ms for main/candidate/main
again, with overlapping ranges, so no whole-compilation timing gain is
claimed. Peak RSS is 483,286/483,414/483,288 KiB. The
[immutable qualification record](https://github.com/buster14a/buster-performance/tree/e9d8ade199dce0a350668543dfe8fc8429ba1d3b/docs/measurements/preprocessor-nested-invocations-117-2026-10-27)
retains every observation, range, placement/copy floor, source/input/binary
identity, command and mutation result.

Three completion regressions distinguish self-name painting through an
outer rescan, pending flags consumed by a plain run before another invocation,
and a nested body whose macro names still expand. All nine intended mutants
are detected; the 385-fixture baseline passes ASan/UBSan and the new cases
agree with Clang. These test/documentation additions do not create new timing
observations for the later integration head.

## Assembly output spacing

In `-x assembler-with-cpp` mode, the lexer splits `$` from names and
numbers so that macros beside it still expand. Both printers use that same
boundary: `$VALUE` can print as `$4`, and `foo$bar` stays a single GNU as
symbol in the printed text. Whitespace and comments that separate tokens in
the input still produce spaces. C mode retains its identifier-separation rules.
The boundary is `pp_dollar_punctuation`'s, so C with
`-fno-dollars-in-identifiers` prints `$` as assembly does, and assembly with
`-fdollars-in-identifiers` as C does ("The `-f` options").

The vector printer clears `$`'s entry in both byte-class tables once per
call, and applies the same classification to the token carried between
64-token chunks. `test-preprocessor` checks exact output bytes, including assembly macro
arguments, explicit whitespace, and the chunk boundary; comparing token
spellings alone would miss this change (#272).

## Not yet

- In the oracle's mode (`--clang-features`), the feature queries give clang's
  answers without options, but for the sanitizers': `-fblocks`, `-fno-builtin`,
  `-fno-gnu-inline-asm` and the other options that change clang's answers
  (#281's item 5) don't change ours.
- c89 and C94's `//` comments, which a compile lexes as clang's compiler does
  (`C_TOKENIZER_LATE_LINE_COMMENTS`, #4751), warn as clang's `-Wcomment`
  extension does (#4791), but for a first `//` on an `#error` or
  `#warning` line, whose text clang gathers without lexing the comment: ours
  warns there, clang at a file's next `//` there is none before.
- `#embed`'s line is expanded whole before its parameters are read, where clang
  expands it as it reads each one. The difference shows in one corner:
  `__has_include` and `__has_embed` inside `limit(...)` or `clang::offset(...)`
  are errors here, and clang evaluates them there as in `#if` (but not in
  `prefix(...)`). `-dE` (printing the directive rather than its data) isn't
  supported. A FIFO or a socket that `#embed` names is reported as a device
  file, where clang would read it.
- The target-builtin query table remains a bounded subset; see
  [the target contract](x86-target.md). Target feature switches and the
  predefined macros they affect are implemented as described in "The
  predefined macros" above. Feature queries use the compiler's implemented
  answers by default and Clang's answers with `--clang-features`.
- The printer's spacing differs from clang's in places. It puts a space between
  `<` and `>`, where clang doesn't, and it doesn't indent a line's first token
  to its column. It keeps apart tokens that clang's printer joins into one,
  such as a number and a UTF-8 identifier. Line markers differ in form but not
  in what they say: clang marks every file it enters, even one that gives no
  tokens, and every `#line`, and we mark only where a token needs it.
  #109's comparison prints our stream with clang's spacing
  ([the fuzzing](preprocessor-fuzz.md), "Clang's `-P` printer, emulated").
- Diagnostics include presumed locations, include stacks and macro backtraces
  (#108, above), and clang's source lines, carets, producer-selected highlighted
  ranges, independent note ranges and fix-it lines, and scratch-space excerpts
  (#2376).
- C++ (`-x c++`), dependency output (`-M`) aren't supported.
- `-E`'s line markers for the pragma lines that a `_Pragma` without its `(`
  reads past (a directive's among a macro's arguments, another `_Pragma`'s):
  we place them on the `_Pragma`'s line, and clang each on its own. Under
  `-P` the tokens agree.
- `-E`'s line markers when an attribute query's operand runs past an
  included file's end. Clang prints the file's exit before the answer and
  places the answer on the query's line; we place it in the included file.
  Under `-P` the tokens agree.
- A `_Pragma` in a computed `#include`'s line, where clang reads the string
  of a `_Pragma` written in the line itself as a header name and rejects it,
  but runs one from a macro. We reject both.
- Clang's `#pragma clang __debug` commands, a UCN that names a basic
  character (`\u0041`, which clang rejects in an identifier), and warnings
  that don't change acceptance (`-Wvariadic-macros`, `-Wexpansion-to-defined`
  and others). #109's generator writes none of these.
- After an `#include`'s written header name, clang reads one token expanded
  before the rest as it is (`CheckEndOfDirective`): `#include "a.h" f(`,
  with `f` a function-like macro, is an unterminated invocation there, and
  `#include "a.h" E`, with `E` empty, gives no warning. We warn about extra
  tokens and expand none. A computed `#include` reads them as clang does.
- A file that isn't a regular one (`#include "/dev/null"`) can't be included,
  where clang reads it as empty. #109's generator includes only missing
  files.
- `#pragma clang deprecated`, `final` and `restrict_expansion` read their
  `(`, `,`, `)` and message expanded and only the macro's name as it is
  (`HandleMacroAnnotationPragma`); we read them all as written, so a `(` or a
  message from a macro is an error here. #109's generator writes them
  literally.
- Named universal character names (`\N{name}`, #1447) are read by Unicode's
  names (`c_unicode_names.c`, from the Unicode Character Database 18.0.0), as
  clang reads them in C as its extension. In an identifier, the lexer takes one
  as clang's does: within the identifier (or a pp-number) a name exactly
  Unicode's of a character the token may have, silently; where one starts a
  token, a name that is Unicode's loosely too, as clang recovers from a
  misspelled one. Refinement interns it as its character's UTF-8, so
  `\N{LATIN SMALL LETTER E WITH ACUTE}`, `\u00e9` and `é` are one identifier,
  and `-E` prints it so. Where one starts a token, a name not exactly Unicode's
  is an error at the name ("'x' is not a valid Unicode character name", with
  clang's note where it is one loosely), and a basic or control character's
  an error at the backslash, both diagnosed where clang's lexer would read the
  UCN, as an invalid raw string literal's delimiter is: in active text, a
  directive's line, a macro's definition (once) and an unused argument, not in
  a literal or a comment (`pp_named_ucn_at`, `pp_diagnose_named_ucn`). A skipped
  group still diagnoses an exact name's basic or control character, while its
  malformed-name errors and extension warnings stay suppressed. In `#if`, a
  character constant's `\N{name}` is its
  character (`pp_parse_named_ucn`), with clang's errors and notes at their
  bytes otherwise (a missing brace, an empty or unterminated name, a name not
  Unicode's with its "did you mean" notes, a basic or control character's
  before C23). Each file's preparation finds the candidates (a backslash
  followed by `N`, or by a line splice) in the 64-byte chunks that
  refinement's scan marks as holding a backslash (`refine_tokens_chunks`,
  `pp_scan_named_ucn_chunks`), while they are in the caches, so that a chunk
  without one costs nothing more. Only a file with a candidate reads its bytes again
  and records the errors with its raw string literals' (`pp_record_named_ucns`).
  A first version, a scan of every byte of its own, added about 1 ms (3%) to
  `main.c`'s preprocessing on the 9700X (the refine phase 5.5 to 6.5 ms).
  A `\N` that clang reads as no UCN where a token starts or an identifier goes
  on has its -Wunicode warning at the backslash (#1447), which is then read as
  itself: "incomplete universal character name; treating as '\' followed by
  identifier" without a `{`, "empty delimited universal character name;
  treating as '\' 'N' '{' '}'", and "incomplete delimited universal character
  name; treating as '\' 'N' '{' identifier" where the line ends before the
  `}` (`BUSTER_PP_NAMED_UCN_INCOMPLETE` and after). One that starts a token,
  its name exactly Unicode's, has -pedantic's "named escape sequences are a
  Clang extension" at the backslash, before its character's error
  (`BUSTER_PP_NAMED_UCN_EXTENSION`). Both are raw errors found as the others
  (`pp_named_ucn_at`), so a file without a candidate pays nothing more. They
  and `#if`'s C23-extension warning are the preprocessor's warnings that
  follow clang's options and pragmas, with their flags (#1934,
  `pp_warning_severity`, by `PPWarning`): none under `-w` or in a system
  header without `-Wsystem-headers`, whatever promotes them; then the last
  `-W`/`-Wno-` of the group's names (`-Wunicode`; `-Wc23-extensions` and
  `-Wc2x-extensions`; `-Wdelimited-escape-sequence-extension` and the
  `-Wpedantic` that holds it), `-Weverything`, and for one off by default
  `-pedantic`; promoted by `-Werror`, `-Werror=` of the group and, for an
  extension, `-pedantic-errors`, unless `-Wno-error=` demotes it; and the
  source's `#pragma clang diagnostic` for the group over all of that, which
  the preprocessor follows through push and pop at any depth
  (`Preprocessor.warning_mappings`). The command line's part is read once a
  unit, at the warning's first use (`pp_warning_command_read`,
  `Preprocessor.warning_commands`, #2547), and a warning's text is formatted
  only after its severity says it is given (`pp_diagnose_group`). Every other preprocessor warning does the
  same (#1790, #1970): each is a kind of `PPWarning` (`pp_warnings`) with its
  group's flag, the groups that hold it (`-Wunknown-pragmas` under `-Wpragmas`
  and `-Wall`, `-Wmultichar` under `-Wmost` and `-Wall`), whether it is an
  extension that `-pedantic-errors` promotes, whether it is on by default,
  whether it is seen in system headers (`#warning`, clang's
  ShowInSystemHeader) and whether `-Werror` leaves it a warning
  (`#pragma message` and `#pragma GCC warning`, DefaultWarnNoWerror).
  `pp_warning_flag` gives its severity and flag: `[-Wgroup]`,
  `[-Werror,-Wgroup]` where promoted, and for a warning of no group
  (poisoning an existing macro, a character constant too long for its type)
  `[-Werror]` where promoted. `#warning` before C23 is also clang's
  "#warning is a C23 extension" (`-Wpedantic`), and in C23
  `-Wpre-c23-compat`'s. `#ident` and `#sccs` are clang's "#ident is a
  language extension" (`-Wpedantic`, #2222), at the directive's name. A parsed
  unit without a token is clang's "ISO C requires a translation unit to contain
  at least one declaration" (`-Wempty-translation-unit`, an extension off by
  default, #2222, `pp_diagnose_empty_unit`), at the main file's end, which
  clang's lexer puts at a final newline; `-E` gives none, as clang's parser
  alone does. A `#define`'s or `#undef`'s name reserved in every context
  (`__x`, `_X`) is clang's "macro name is a reserved identifier"
  (`-Wreserved-macro-identifier`, off by default, in `-Wreserved-identifier`,
  #2222, `pp_reserved_macro_name`, `CheckMacroName`'s) at the name, before the
  directive's other warnings, but for a `#define` of a feature-test macro
  clang's `isFeatureTestMacro` lists (`_GNU_SOURCE`, `_POSIX_C_SOURCE`,
  `__STDC_FORMAT_MACROS`, …, `pp_feature_macros`) and for the predefines' and
  the command line's definitions. Off by default, it costs a compile without it
  one bit's test a directive (#2547, `Preprocessor.warnings_possible`): the
  unit's first `#define` or `#undef` learns that no location can give it and
  clears the bit, which each `#pragma clang diagnostic` push, pop or mapping
  sets again, so the name, the table and the options are read only where it may
  be given (`c_preprocessor_warning_possible_test.c`). A `#define` in the main file itself, which nothing expands and
  no `#ifdef`, `#ifndef` or live `defined` names, is clang's "macro is not used" (`-Wunused-macros`, off by default,
  #2222, `pp_unused_macro_track`, clang's WarnIfUnused): at the macro's name, where its `#undef` or its redefinition
  outside a system header replaces it while it is unused, else at the main file's end, in the order of clang's set of
  the definitions' places (`pp_unused_insert`, clang's WarnUnusedMacroLocs, a `SmallDenseSet` whose buckets that order
  follows: the key is the place's raw source location, its hash the key times 37, the probe linear and a deletion's
  shift backward, as clang 23's LLVM has them). A `#pragma pop_macro` that replaces a definition takes its place out
  without a warning. Only the main file's own definitions are tracked, not a header's nor those after a line marker
  that enters a file, and the warning keeps the severity its place gave it, which clang reads at the end too. Off by
  default, it costs a compile nothing more than #2547's bit at a `#define` and a test of one flag an expansion
  (`Preprocessor.unused_tracking`, clear until the unit's first tracked definition). A GNU line marker is clang's
  "this style of line directive is a GNU extension" (`-Wgnu-line-marker`, an extension off by default, in `-Wgnu` and
  `-Wpedantic`, #2222, `pp_gnu_line_marker`): at its file name, or at its line's end without one, under the numbering
  *before* its own note, which clang has because it prints the warning as it reads the marker. A diagnostic given
  while `Preprocessor.diagnostic_line_notes` is set keeps that count (`PPDiagnosticRecord.line_notes`), and its
  rendering presumes its place under those notes alone (`Preprocessor.presumed_note_limit`, `pp_presumed`,
  `pp_line_note_at`), so a collected diagnostic reads the numbering its own run had.
  Not clang's yet, for `\N` as for `\u`: a UCN of a
  character no identifier may have within one ("character <U+2603> not allowed
  in an identifier"), which clang reads into the identifier after that error.
  The candidates' search takes a backslash before `u` and `U` too, so a `\u`
  or `\U` clang reads as no UCN has its -Wunicode warning, at its token's
  start, the first of any line splices before it: "\u used with no following
  hex digits" (`BUSTER_PP_UCN_NO_DIGITS`), too few digits, and a delimited
  `\u`'s empty braces or missing brace, which name its letter
  (`pp_ucn_letter`). A `\U{`, clang's error, gives none. One that starts a token and that clang
  reads whole, of a character below U+00A0 or a surrogate, is clang's error at
  its backslash (`BUSTER_PP_UCN_ERROR`, `pp_diagnose_ucn`): "character 'A'
  cannot be specified by a universal character name", "universal character
  name refers to a control character" or "invalid universal character". These
  hard character errors remain in skipped groups (`pp_read_skipped_ucns`),
  including inactive directive operands, as clang's raw lexer gives them.
  The sparse raw-error records are read between conditional-structure reports
  to retain source order, including after a header query re-lexes a condition.
  Malformed-name and incomplete-UCN diagnostics, extension warnings, and the
  contents of literals and comments stay suppressed there. Runtime fixtures
  under `tests/preprocessor/raw-errors/` compare the complete diagnostic output
  with Clang, including nested and unterminated groups, splices, trigraphs,
  included files and presumed line numbers.
- `-E -P` keeps no line numbers, so it doesn't move the token after a
  `_Pragma` that prints nothing to its own line, as clang's printer does when
  that token is on another line; `-E` with line markers does.

## Next steps

- **The main loop**, against #117's 2 ms: "The main loop against #117's budget"
  above has where the time goes and the plan. History replay is in, for `-E`,
  `parse` and the checker's driver ("Deferred history", "System levels"), and
  so are the line pages and the leaner engine's first step, templates for
  simple invocations. Next, the parser's input for file runs from the file
  cache (asked on #126), and more of the leaner engine: the general
  invocations' substitution and buffers, and the directives' dispatch.
  #110's object-macro eligibility cache was measured and rejected (see
  "Object-macro eligibility cache experiment" above).
- **Clearing pages.** In a single run, prefaulting the arenas on another core
  while the first files are lexed would hide most of the 13%. Across many
  translation units, the arenas are reused (#152).
- **Lexing and refinement** are 50% of `sqlite3.c`'s time. Both kernels run at
  about their own benchmarks' speeds here: `tokenize_c`'s samples come to 7.8
  cycles per input token and `refine_tokens`' to about 12, against 7.89 and
  10.50 in their benchmarks. So their next steps apply (`docs/c-lexer.md`,
  `docs/c-refinement.md`). Refinement has since come to 1.67 ms of a 10.0 ms
  run. Its phase takes 0.12 ms more than its kernel does with everything in
  the caches. The columns, the source and the table come from memory, because
  a whole file is lexed before it is refined. A lexer that hands over a block
  at a time would keep them in the caches (`docs/c-refinement.md`, "Next
  steps").
- **Streaming to the parser.** The first version preprocesses a whole
  translation unit before the parser reads it. Streaming needs a rule for when
  a block of output is final, since a function-like macro name at the end of an
  expansion can take a `(` from the input after it (#117).
- **Per-file jobs** cached for the process, which lanes fill ahead of the
  preprocessor, are `docs/c-files.md`'s (#150).

## Reproduction

```sh
./build.sh --config Release
./build/compiler test-preprocessor --clang
./build/compiler test-preprocessor --clang path/to/sqlite3.c
taskset -c 2 ./build/compiler benchmark-preprocessor --clang path/to/sqlite3.c
taskset -c 2 ./build/compiler benchmark-preprocessor --clang -march=native -Isrc -fwrapv -funsigned-char \
    -DBUSTER_COMPLETE_DRIVER=1 src/buster/compiler/main.c
./build/compiler -E [-P] [-dM] [-dD] [-dI] [-C|-CC] [-H] [-o file] [options] file.c
./build/compiler test-preprocessor --generate-targets   # c_predefines.c's generated tables, from clang
./build/compiler test-preprocessor --tables src path/to/libc
taskset -c 2 ./build/compiler benchmark-preprocessor --tables path/to/libc
```

On the 9700X, run each one under `EXCLUSIVE_OWNER=<name>
~/buster-fast-bench/exclusive.sh`. `benchmark-preprocessor --only vectorized`
runs one implementation, for `perf record`.

## Boundary audit #298

Audit pin: `42630114aeb0553c3e2fabfd7fe9bc84b0ce6126`;
[scope and evidence](simd-boundary-audit.md). The
[entry-point map](https://github.com/buster14a/buster/blob/42630114aeb0553c3e2fabfd7fe9bc84b0ce6126/src/buster/compiler/c_preprocessor.c#L4),
[token/file contracts](https://github.com/buster14a/buster/blob/42630114aeb0553c3e2fabfd7fe9bc84b0ce6126/src/buster/compiler/c_preprocessor.c#L317)
and [history implementation](https://github.com/buster14a/buster/blob/42630114aeb0553c3e2fabfd7fe9bc84b0ce6126/src/buster/compiler/c_preprocessor_history.c#L4)
identify these real edges, including the output's other consumers.

| Producer → consumer | Representation and readiness |
| --- | --- |
| `pp_prepare_into` → `pp_directive_table` → `pp_run_file` / include run-ahead | Per-file kind/start/value columns and space bits; directive u32 hash/end/next columns, byte kind, guard and skipped-diagnostic notes. Conditional pairing is prepared once, but macro state is consulted per inclusion. |
| Macro definition reader → compiled replacement items → `pp_expand_object` / function substitution | Definition/parameter ranges, parameter references and paste/stringify/VA_OPT operations reuse retained file tokens. Redefinition, disabled-macro and painted-occurrence semantics remain ordered. |
| Argument capture → pre-expansion/substitution → `pp_run_contexts` | Counted `PPTokens` buffers plus temporary origins and explicit context stack. Raw arguments remain available for paste/stringification; final-token lifetime extends through rescan. |
| File/buffer no-macro runs → `pp_copy_file_run_vector` / `pp_copy_buffer_run_vector` → output | Bulk kind/flag/value/location stores, stopping at an exceptional macro/directive/state boundary. Scalar twins preserve exact token order. |
| `#if`/`#elif`, includes, `_Pragma`, `#embed` → ordered unit state/output | Conditional evaluation and header search cannot be reordered across effects. Embed output retains a bounded data descriptor; pragma events keep output order. |
| Final output → `pp_resolve_keywords` → parser conversion | Mode-dependent keyword kinds, assigned only after macro expansion. Parser then derives grammar kinds, names, source indices, pragma positions and split colons. |
| Final output → `pp_print` / token oracle / assembly preprocessing | Exact spellings, leading-space and line/location metadata; the printer may insert necessary separation and line markers. This consumer still needs the original token representation. |
| Expansion/substitution/generated-origin producers → `pp_history_at` / `pp_history_lookup` / `pp_diagnose_output` | Tagged handles and append-only tables; final output uses sorted maximal `(token, origin)` runs, temporary buffers use origin columns. Diagnostics retain expansion occurrences, not merely spelling locations. |

`PPTokens` is four SoA columns: u8 kind, u8 flags, u32 value and u32 spelling
location (10 logical bytes/token), with count/capacity separate. Identifier
values are intern IDs; other values are end locations or the documented
special-token payload. Column arenas, origin storage, location ranges and
scratch spelling bytes remain alive until their consumers finish. The final
stream has no per-token origin column. The retained history tables/columns have
checked handle limits; growth preserves handles, and exhaustion is fatal.
An allocation error never licenses a truncated successful stream.

Internal reserve helpers provide their documented writable slack; consumers
must use logical counts or an explicit initialized-padding contract. The parser
conversion uses masked input loads and creates its own sentinel padding.
No source mapping, output count or arena reservation independently authorizes
wide reads. Shared per-file data is borrowed, whereas output, inclusion ranges,
macro state, generated spellings and history are unit-owned. Releasing the
cache/intern table first would invalidate spelling and diagnostic readers.

Batch boundaries are semantic runs/context transitions and source files, not
merely a vector width. A partial run flushes before directives, expansions,
pragma events and end of context; no batch can cross a macro-state dependency.
History compaction follows copied origins outside the token-copy loop.
Stringification/pasting and rare spellings need exact scalar work. Existing
batch/ordering tests vary legal run boundaries and compare full output/history,
not just tokens with whitespace stripped.

Observed potential duplication: final keyword resolution followed by parser
kind conversion/materialization, and raw/expanded argument storage where both
are semantically needed. The former is scoped in
[#335](https://github.com/buster14a/buster/issues/335); compare an opt-in parser
sink or bounded conversion with the current output, including `-E`, diagnostics
and assembly consumers. The latter is not removable without preserving raw
argument semantics. Include replay ([#111](https://github.com/buster14a/buster/issues/111)) must account for changed macro state,
locations and diagnostic history, not replay bytes alone.

Disposition: retain the current representations and the deliberate compressed
history. [#117](https://github.com/buster14a/buster/issues/117)/[#118](https://github.com/buster14a/buster/issues/118)–[#124](https://github.com/buster14a/buster/issues/124) own remaining PP budgets/accounting; active [#323](https://github.com/buster14a/buster/pull/323)'s
lookup and scalar-reference changes are outside the pin. `test-preprocessor`,
its batch/directive/history/order tests and the independent oracle/fuzzer
validate the implemented subset. Current end-to-end PP tests are not complete
source compilation. Existing benchmark phase counters omit some cross-stage
memory/occupancy costs; [#117](https://github.com/buster14a/buster/issues/117)/[#335](https://github.com/buster14a/buster/issues/335) require current frozen small/header-heavy/
SQLite totals, after-lighter-work controls and honest remaining budget results.

## Header inclusion transcript experiment (#111)

The isolated [#111 experiment](https://github.com/buster14a/buster-performance/blob/a00d16e47b6f1090b8a0424ab0dd8cb4e6016713/docs/measurements/header-replay-2026-10-23/README.md)
compares the existing preprocessor with a macro-read-set validated inclusion
transcript. Its serial batch consumer shares the file cache and intern table
across translation units, while charging the construction and destruction of a
fresh transcript cache to each candidate batch. It preserves token locations,
complete expansion history and macro effects, and falls back for unsupported
state. The general compiler driver in #152 is still a separate integration gap.

The decision is **reject**. The initial three-round 9700X screen was
1.60–1.96% slower on 1,315 Makefile-selected musl static-libc C units and
17.96–20.37% slower on Lua's 34 units. A second layout implements separate
identifier/definition columns, discards temporary location metadata, and cuts
musl's retained transcripts from 96,150,694 to 84,930,294 bytes. It still loses
when charging fresh file-cache/intern-table/transcript lifetimes, release and
the common output consumer inside one contiguous batch interval:

| Three process rounds on the 9700X | Original median range | Fresh replay median range | Replay cost |
| --- | ---: | ---: | ---: |
| musl, 1,315 selected C units | 405.610–415.382 ms | 426.641–431.124 ms | +3.17–5.18% |
| Lua 5.4.8, 34 C units | 29.943–30.318 ms | 36.379–36.791 ms | +20.30–21.89% |

All selected musl original observations span 404.967–416.687 ms, while replay
spans 426.138–433.009 ms: no speedup beyond run-to-run spread. Musl peak process
RSS rises from about 32.6 to 116.8–117.0 MiB. These are multi-unit preprocessing
batches, excluding process startup and option parsing; the selected musl C
inputs use x86-64 replacement rules, mallocng and common static-libc flags,
rather than constituting a complete musl build.

Headers accounted for about 95.6% of musl's original main preprocessing
interval, itself only about 154–156 ms of the initial screen's 382–384 ms
sampled total. Replacing that execution does not repay read-set validation,
complete provenance copying and first-batch recording. Musl's fresh cache
retains 1,100 transcripts and performs 1,908 replays, 1,163 eligible misses and
2,374,363 identity checks per batch.

Native equivalence passed for all token/provenance columns, diagnostics,
macro dumps and both printers: three passes over the musl/Lua units, all
8,983 libc C/header inputs, and 500 generated programs each in C17/C23.
The new vector kernels also pass their scalar/protected-page checks. The
supplemental parser/100 ms conditioning matrix ended after the primary gate
failed, withdrawing the last unacquired request; it supplies no complete-matrix
or full-compilation claim. The linked report retains raw timings, ranges,
memory, source identities
and the exact comparison boundaries. Per-header distributions are separately
labelled local diagnostics. This closes #111 through its measured
negative-result alternative. No production cache or dormant hooks are retained.
