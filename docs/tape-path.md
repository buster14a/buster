# The tape path: one core, built for throughput (#3743): design

Status: built and opt-in ([#3743](https://github.com/buster14a/buster/issues/3743),
[#3745](https://github.com/buster14a/buster/pull/3745)); its tuning is in progress
([#3747](https://github.com/buster14a/buster/pull/3747) was the second round and
[#3749](https://github.com/buster14a/buster/pull/3749), [the generator's](#the-generators-round-3749), the third). The
owner asked on 2026-11-29 for a plain `-c` of the frozen SQLite amalgamation to approach several GB/s of source
on **one core**, on a base that can grow to clang's feature set. The throughput target now also covers all five
Linux unity units of the RAD Debugger. SQLite exercises a large main file. RAD also charges the compiler for
included source, intrinsic headers and generated tables of bytes. [RAD Debugger](#the-rad-debugger-3743)

Measure each input as a fresh compiler process on one core of the 9700X under its lock. Keep a wall-time median
and user-cycle count per unit and check the object's `.comment` for `buster tape` before reporting tape throughput.
Record a refusal against the compiler revision that produced it. The original measurements below use the frozen
`sqlite3.c` (9,507,037 bytes) with the 9700X job's options wherever a different source is not named.
[The original record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/tape-path-3743-2026-11-29)
has the harnesses, the scripts and every reading. [The guide](commands/tape.md) has the commands.

## Where it stands

One Release build for `znver5` at `c62f0a949` (the handler ahead), the product run both ways on the same binary
(`-c` and `-c --tape`), whole processes on one CPU, 30 runs each, twice in turn:

| | the direct path | the tape path | the tape path at #3747's merge | at #3745's merge |
| --- | ---: | ---: | ---: | ---: |
| a whole process | 16.88 ms, 0.56 GB/s | 12.68 ms, 0.75 GB/s | 13.07 ms, 0.73 GB/s | 14.2 ms, 0.67 GB/s |
| user cycles | 84.2 M | 64.2 M | 66.3 M | 72.9 M |
| the kernel's cycles | 8.15 M | 4.74 to 4.76 M | 4.76 to 4.91 M | 5.06 M |
| instructions | 232.56 M | 161.44 M | 166.47 M | 197.19 M |
| mispredicted branches | 875 K | 782 K | 788 K | 797 K |
| a compile in a process that compiles 31 times (the harnesses) | 16.52 ms | 12.22 ms at `4d6d00b3e` | 12.48 ms | 13.68 ms |
| the object | 2,056,632 bytes, 1,253,275 of code | 1,449,648 bytes, 960,278 of code | the same | the same |

(The direct path's first turn read 17.11 ms of CPU and 21.1 ms elapsed +- 14% right after the build; the row is its
second. One build is one placement of the code, and a placement moves the tape path's cycles by up to 1%: the
changes since `4d6d00b3e`, where this table read 64.6 to 65.2 M, are judged by sweeps of eight placements under
"The generator's round". The harness rows: `direct_main.c` at main `e7f9c792`, `tape_main.c`.) The object links into
SQLite's shell, which gives clang's output on the repository's SQL scripts (`tests/sqlite`); 212 of c-testsuite's
220 single-exec programs compile by the path and run as clang's do (the other 8 are refused by name); the front's
tokens are clang's on `sqlite3.c`, `shell.c` and those 220; and `test-tape` runs 76 programs compiled by it against
clang's results.

At `9eb915459` ([the skipped groups' quiet stretches](#skipped-groups-passed-without-being-followed-3743)) the same
run reads 157.29 M instructions and 762 K mispredictions for the tape path, 4.15 M and 20 K fewer. Its turns that
night read 63.2 to 64.6 M user cycles and 12.4 to 12.6 ms, on a machine whose memory was in pieces (the kernel's
share was between 5.3 and 8.9 M, with huge pages not to be had), so the table stays as it is and the change is
judged by its sweep of eight placements: 1.26 M cycles less, 2.0%.

With `--tape-pipe`, [the front on a thread of its own](#the-front-on-a-thread-of-its-own-3743), the tape path's
compile at `3807becb` (12.90 ms on one thread) takes 11.06 ms on one core's two hardware threads, 0.86 GB/s, and
9.02 ms on two cores, 1.05 GB/s, to the same object. A unit that ends in its first window starts no thread, so
piped, 500 empty units, Lua's 33 and musl's 1,355 take what one thread takes on the same CPUs ([units too small to
gain from it](#units-too-small-to-gain-from-it-3743)).

On units a hundredth of that size the table says little: [Small units](#small-units-lua-and-musl-3743) has Lua's
33 (41.3 to 41.8 ms for tcc's 61.7 to 62.9 and the direct path's 57.4 to 59.9) and musl's 1,355, of which the path
takes 1,242: all of musl in 0.82 s for tcc's 0.92.

That is a compiler that works and has 33% more throughput than the one it stands beside. **It is not the one that
was asked for**: both of its stages are about three times over the budget below, and the measurements under
["Where the cycles go"](#where-the-cycles-go) say why and how far this shape can go. The sections that follow give
the budget, the design, what the operating system and the branch predictor charge, and what is left to take out.

## What several GB/s means

`sqlite3.c` is 9.5 MB; the 9700X runs at about 5.5 GHz on one core. 1 GB/s is 52 M cycles for the whole compile,
2 GB/s is 26 M, 3 GB/s is 17 M. The unit's stream is 716,157 tokens after preprocessing (clang's count), from
691,189 raw tokens of active text in 77,395 blocks of 64 bytes, 292,360 of them names; 44% of the file's bytes are
comments and 3.48 MB lie in groups a conditional skips. So 2 GB/s is 36 cycles a token **for everything**: reading
the file, lexing, macros, parsing, types, code, the object and the kernel.

Three measurements bound what a single pass over tokens can cost:

- **A token's dispatch** (below): a loop that reads sqlite3.c's token kinds once and does almost nothing at each
  costs 8 to 18 cycles a token, because the processor mispredicts 0.30 to 0.43 indirect jumps a token whatever the
  jump's form. A generator cannot cost less than its dispatch.
- **The kernel**: a base page of fresh memory is about 320 ns, the source's mapping 0.18 ms, the headers 0.12 ms,
  the object's write 0.13 ms, a process 0.1 to 0.3 ms. A compile that touches 4 MB of fresh memory carefully pays the
  kernel about 0.6 ms, 3 M cycles.
- **A name's lookup** (["Where the cycles go"](#where-the-cycles-go)): 11 cycles in a loop that does nothing else
  and mispredicts nothing, for a hash, one cache line and a 16-byte compare. The text's 292,360 names are 3.2 M cycles
  at that price; its 77,395 blocks at an estimated 40 cycles of vector work are 3.1 M more, before any directive or
  macro.

The budget this design was sized to: the front 12 M cycles, the generator 12 M, the kernel 3 to 4 M: 28 M, 5.1 ms,
**1.9 GB/s**. With each row at an excellent implementation's cost and not its floor (18 M each) it is 40 M, 7.3 ms,
1.3 GB/s. 3 GB/s would need the whole compile in the cycles the lookups and the dispatch alone take; nothing
measured here says a per-token compiler reaches it on one core.

## The shape

```
bytes --front--> windows of final tokens --generator--> x86-64 code --> the object
```

- **One pass, no stream of the unit.** The front lexes, interns names, runs directives and expands macros into a
  small window of *final* tokens: a kind byte and a 32-bit word each (`Tape.kinds`, `Tape.data`). The generator
  reads the window once, writing code as it goes, and asks for the next with `tape_refill(tape, keep)`, which moves
  the tokens it still needs to the window's start. Nothing of the unit is kept but what the object needs: no token
  stream, no tree, no IR. A window is 16,384 tokens, 80 KB, which stays in the core's second-level cache between
  the stage that writes it and the stage that reads it, and each stage runs about a million cycles at a time, so
  its code and its predictor state stay warm. (Windows of 1,024 tokens, which fit the first-level cache, measured
  0.3 to 0.9 M cycles a compile worse: the stages' code changes places sixteen times as often, and each stage's hot
  code is the size of the first-level instruction cache.)
- **Final tokens.** Everything a token is was decided once, in the front: a keyword's kind is its own, an
  identifier's word is its dense id (the generator's tables are indexed by it, with no hashing of its own), a small
  integer constant's word is its value, a number's or a string's is an index into a side table. The kinds are laid
  out so that the generator's tests are ranges and its tables are small (`c_tape_base.c`).
- **A unit it cannot compile leaves.** `Tape.bail` names the reason; nothing is written, and the driver goes on to
  the direct path and the full pipeline. So the path can grow a feature at a time.
- **No recursion** over the input anywhere (the call-graph check has no cycle in it): the front's expansion and the
  generator's expressions and statements run on explicit stacks.

### The contract (`c_tape_base.c`)

`TapeKind` (the kinds: operators in runs so that precedence and compound assignment are table lookups), `TapeSlot`
and `TapeIdents` (the identifier table), `TapeNumber` and `TapeString` (side tables), `Tape` (the window) and
`TapeArena`. The identifier table's slot is 32 bytes: the name's first 16 bytes, its id, its length, and **the kind
and word the lexer gives a token of that name**. One cache line read answers "which name", "is it a keyword" and
"is it a macro" together; a name of 16 bytes or fewer, 93% of sqlite3.c's, is one CRC32 hash, one line and one
16-byte compare, and one of up to 80 bytes one masked compare more. The hash takes a name's next 16 bytes too, folded
into its first 16 ([why](#the-identifier-tables-hash-and-growth-3743)).

### The front (`c_tape_front.c`)

- **The block lexer.** 64 bytes a step in AVX-512: a byte's class by one `vpermi2b`, then masks for words, numbers,
  punctuators (two- and three-byte operators by shifted compares, their kinds by `vpermb` tables), comments (the
  opens taken from the closes, one subtraction, where a block's comments open and close in turn; a line comment from
  its line's first `//` to its newline, two more, [below](#line-comments-a-mask-3743)) and a line's first token (a
  carry). The kinds of a block's tokens are one
  `vpcompressb`. What masks cannot say (a literal, a number with a point or an exponent, a line splice, a `#`) is an
  *event*: the block is cut there and scalar code takes the one token. Whole blocks inside a comment cost a compare.
- **Names** are looked up from the masks' starts and ends against the slot pairs.
- **Skipped groups** are passed without tokens, and most of their bytes without being followed at all. With no
  comment open the scan looks only for a *mark* (a `#`, a `%:`, an `R"` that may start a raw string), three compares
  a block, and at a mark reads the state at its line's start off the bytes before it: after the nearest `*/` no
  comment is open, whatever came before it, and a newline with no backslash before it ends a line, so a literal or
  a line comment too. Where the bytes don't say (a `/*` nearest, a `/` before a backslash, `/*/`) the scan goes back
  to the line they do speak for, and from there masks follow the text: the comments are a subtraction, a line's
  first token is where a carry stops, and only a `#` there is read.
- **Directives and macros.** The preprocessor is an engine with explicit frames, not recursive calls. An object-like
  macro whose body is one token is answered by its name's slot (the lexer writes the body's token and never sees a
  macro); an object-like macro's expansion is kept while no name it read is defined again (an *epoch*).
- **Lazy macros.** A system header's function-like `#define` whose line can't make the front or clang say anything is
  recorded without being read: its name, `(`, its file and where its line starts (`front_define_lazy`). The line is read
  where the macro is first used, from the same text and so into the same tokens (`front_macro_use`). [Below](#function-like-macros-read-where-they-are-used-3743).
- **Plans.** A function-like macro's uses run from a plan, made once an epoch by the engine itself: it expands an
  invocation whose arguments are *markers*, one token each that no rule of the expansion looks into, and what comes
  out is the plan, the expansion's tokens with the markers among them. A `##` that meets a marker leaves a marker of
  its own, for a token each use makes. So a body that invokes other macros and pastes, as each of `<math.h>`'s
  declarations does through some fifteen invocations, is one copy with a few names made, not fifteen expansions. A
  use checks that its arguments are what one token would have been (final tokens and object-like macros' names whose
  kept expansions have their parentheses in pairs and their commas inside them; a `##` operand of one token or none)
  and is the engine's when they are not, so the plan never has to be right about what it cannot see. The engine
  takes plans too, for an invocation that lies whole in the list it reads ([below](#x-macro-lists-in-the-engine-3743)).
- **Files.** The main file is mapped; headers are read, and those of 64 KiB or more mapped (below); a header's guard
  is remembered so that a second `#include` of it opens nothing.

### The generator (`c_tape_cc.c` and its parts)

- **Pair dispatch.** The expression loop jumps once on an operand and the token after it (`x )`, `x ,`, `x +`,
  `7 ;`), which the dispatch experiment found to be the one form that lowers mispredictions (0.43 to 0.30 a token).
  A pair's case is a byte beside the token's kind, made for a whole window at each refill, 64 tokens a step
  (`tape_cc_pairs_of`: a permute for each of the two tables, a compare for the leads whose follower counts).
- **A value stack and an operator stack**, 16-byte values (an immediate, a frame slot, a global, a register, the
  flags), 32-bit type handles. Code is written as the operators reduce: no tree. Both hold 512; an operand's push
  isn't checked, so an operator's push refuses one whose operand would come within 8 values (a reduction's scratch)
  of the value stack's end, and a refused operator takes the value above that limit with it, since a bail doesn't
  stop the expression (#4485).
- **Bindings by id**: a name's value is `bindings[id]`, with an undo log for scopes.
- **Code by words.** An instruction is assembled in a register and stored as one 8-byte word; a rel32 to a static
  function not yet defined is a fixup, not a relocation.
- **The object** (`c_tape_elf.c`): sections, symbols (the source's `STT_FILE` first, its last component as clang
  names it), relocations and one FDE a function, whose rows after the prologue's give each epilogue its own: from the
  end of `leave` the CFA is `rsp+8` and `rbp` the caller's, for the `ret` or a musttail call's jump, bracketed by
  `DW_CFA_remember_state`/`DW_CFA_restore_state` where code follows it (#4734). It is written with `writev` over a file
  of one name without truncating it first; an output with other names (a hard link, another owner's file, a symbolic
  link) is written beside it and renamed over it, as the full pipeline's is, so the other names keep the old object
  (#4735).

## What the operating system costs

A fresh process a trial (fork), a hot page cache, 41 trials, medians.

**The source.** Open, every byte seen once by an AVX-512 scan, close:

| | µs | GB/s |
| --- | ---: | ---: |
| mmap, plain faults | 182.6 | 52.1 |
| mmap, `MADV_SEQUENTIAL` | 178.0 | 53.4 |
| mmap, `MAP_POPULATE` | 186.0 | 51.1 |
| mmap, `MADV_POPULATE_READ` | 186.3 | 51.0 |
| mmap, `MADV_WILLNEED` | 185.1 | 51.4 |
| read in 256 KB chunks into one buffer | 222.9 | 42.7 |
| read in 64 KB chunks into one buffer | 245.4 | 38.7 |
| read in 1 MB chunks into one buffer | 295.3 | 32.2 |
| read whole into a populated buffer | 398.5 | 23.9 |
| read whole into a huge-page buffer | 521.3 | 18.2 |
| read whole into base pages | 1,391.8 | 6.8 |

A mapping is the fastest way in, and nothing asked of the kernel beyond the mapping itself improves on its faults:
the file's pages are already in the page cache, fault-around maps sixteen of them a fault, and populating them first
only moves the same work. A read into fresh memory pays for the memory and for the copy. Interleaving reads with the
work (the chunked rows) is better than one read and worse than the mapping.

**Fresh memory.** Megabytes touched a page at a time:

| | 2 MB | 8 MB | 32 MB | a 4 KB page |
| --- | ---: | ---: | ---: | ---: |
| base pages, a fault each | 162.4 µs | 641.2 µs | 3,243.2 µs | 313 to 396 ns |
| base pages, `MADV_POPULATE_WRITE` | 97.7 µs | 386.2 µs | 2,304.5 µs | 189 to 281 ns |
| huge pages, a fault each | 20.0 µs | 73.1 µs | 486.7 µs | 36 to 59 ns |

A base page costs about 320 ns however it is asked for, and a huge page 20 µs: a table pays for a huge page once
it would write more than 63 base pages (252 KB) of it. So the arena's spans are of base pages, and a table that a
large unit writes densely takes its span with `tape_arena_span_huge`: the identifier table's slots (probed at hashed
places: one fault and one TLB entry where base pages were 256 of each), the code, the front's heap. The advice must
come before the span's first write: a 2 MB range that already has base pages under it stays so, which a census of
the first build showed for the identifier table on the 9700X. With these the table's 256 faults and the code's
235 became two, a compile has about 920 page faults, and the kernel's share is 5.1 M cycles where the direct path's
is 7.2 M. (The table's first slots are now in the front's heap, and a grown table of a huge page or more takes huge
pages in a small unit too: [a unit's fixed memory](#a-units-fixed-memory-3743).)

**When there is no huge page to give.** A span that asks for huge pages (`MADV_HUGEPAGE`) makes its fault wait
while the kernel tries to free one, and on a machine whose memory is in pieces that fails after the wait. The 9700X
at one hour of 2026-11-30 had 51 GB of its 64 in the page cache and one free 2 MB block: the compile spent 10.6 M
cycles in the kernel, with 1,312 faults and the kernel's compaction at the top of its profile, 13.7 ms in all; twenty
minutes later it was at 5.1 M again. Where the system gives every mapping huge pages (`always`), a span that asks
for nothing takes one when one is at hand and a base page at once when none is. So there a huge span is mapped
afresh, without the reservation's `MADV_NOHUGEPAGE`, and asks for nothing (`tape_huge_way`: one read of the
system's mode a compile); elsewhere it asks, since it would get none otherwise. With huge pages at hand the two
ways read alike (926 faults, 5.0 M). With none at all and no wait, which is the worst the new way can meet, a
compile is 13.0 ms: 2,729 faults, 7.4 M in the kernel, and 1.4 M more in user mode for the addresses that now miss
the TLB. (That is a bound, taken with huge pages off for the process: the machine was not found with its memory in
pieces again while the change waited, three tries, so the new way itself has no reading in that state.)

**The headers.** 158 files, 712,197 bytes: open, read and close 124.2 µs (0.79 µs a file); open, fstat, mmap, munmap
and close 320.1 µs. A header is read, not mapped.

**The object.** 2 MB written to a file:

| | tmpfs, no file | tmpfs, the file exists | btrfs, no file | btrfs, the file exists |
| --- | ---: | ---: | ---: | ---: |
| `O_TRUNC`, one write | 130.4 µs | 169.9 µs | 228.3 µs | 1,699.6 µs |
| `O_TRUNC`, 64 KB writes | 131.8 µs | 172.0 µs | 231.9 µs | 1,697.9 µs |
| `fallocate`, then one write | 154.6 µs | 195.2 µs | 281.7 µs | 1,652.9 µs |
| `ftruncate`, a shared mapping, memcpy | 267.5 µs | 307.5 µs | 467.2 µs | 1,578.6 µs |
| no `O_TRUNC`: one write over the file, then `ftruncate` | 129.6 µs | 56.9 µs | 230.0 µs | 233.8 µs |

One write over the file that is there, then a truncate to the length: truncating first gives the pages back and
takes as many again, and on btrfs costs seven times the write. (Only a file of one name that the user owns is
written over: one with other links is replaced, #4735, `executable_open`'s rule.)

**A process.** A static program that does nothing takes 0.100 ms from its parent's side (56 K user cycles, 112 K
the kernel's); the product compiling a one-function unit 0.295 ms (318 K and 650 K).

## What a token's dispatch costs

A compiler that reads a token stream once decides what to do at each token, and the processor has to guess. The
experiment: sqlite3.c's 716,157 preprocessed tokens, each kind a handler of a few instructions that goes to the next
token's handler, each token seen once a process.

| the jump | mispredicted, a token | cycles a token |
| --- | ---: | ---: |
| one central indirect jump (89 kinds) | 0.415 | 18.2 |
| a jump at each handler's end | 0.433 to 0.434 | 15.4 to 16.0 |
| the same, two tables chosen by whether the last token ended an operand | 0.426 | 16.7 |
| kinds merged into 35 classes | 0.435 | 15.4 |
| a jump for each pair of tokens (274 pairs of classes) | 0.300 | 10.5 |
| a token a jump, its target loaded one handler ahead and jumped to from a register | 0.433 | 12.7 |
| pairs, target one handler ahead | 0.300 | 8.1 |

With about 3 cycles a token of work, a miss costs about 28 cycles where the jump loads its kind and its target
after the flush, and about 22 where the target is already in a register. Fewer targets do not make the jump more
predictable; fewer jumps do. An offline predictor that remembers the last successor of each context of up to 16
tokens still misses 0.27 a token: about a quarter of C's tokens are not predictable from what came before, and that
is a floor of 6 to 8 cycles a token under any generator of this kind.

## What it does not do yet

The path is opt-in because of these, each a place to extend it:

- **Warnings and most errors.** It prints nothing but one family of warning, by a unit of its own
  ([What the path says](#what-the-path-says-4403)). A unit with a syntax error, an undeclared name or a type it
  doesn't know leaves for the paths behind it, which report; but it does not check everything the full pipeline
  checks, so it accepts some invalid programs. Parity needs the checks, in the generator's reductions where the
  types are at hand.
- **Language.** It leaves a unit for: `_Complex`, a bit-field in a 64-bit unit, VLAs but a block's own (#4244),
  inline assembly but the templates musl's headers are written with and [the RAD Debugger's](#the-rad-debugger-3743)
  (`cpuid`, `xgetbv`), a vector operation or builtin it doesn't make, a statement expression with a loop but `do`, a
  jump or a label in it, `typeof` of an expression after a type specifier in a cast or in the member type of a
  record declared before its definition, naming an earlier parameter in a parameter's `typeof`,
  `__auto_type` without an initializer or with more than one declarator (#4249),
  digraphs and trigraphs, a multi-character constant, a function whose result is a record that is a `long double`
  and nothing else, a transparent union but the typedef of a union of pointers, a record aligned past 16 bytes
  passed by value, and what `test-tape`'s refusals and the bail log
  (`BUSTER_TEST_TAPE_BAILS`) name. Of musl's 1,355 units 113 have one of these
  ([Small units](#small-units-lua-and-musl-3743) counts them), and a unit the path leaves is compiled twice: read
  by this path as far as what stops it, then by the full pipeline.
- **Evaluation order.** Where C leaves it open, the path's choice can differ from clang's: in `g - f()` with an `f`
  that writes `g`, it reads `g` after the call and clang reads it before. Parity with clang's objects' behaviour
  needs clang's order.
- **Output.** `-O0`-style code only; `-MD` and its kin it takes since #3820, writing the full pipeline's rule. A unit
  compiled with a `-W` option outside `-w`, the groups -Wall and -Wextra hold, `-Wno-` of a known group and the
  severity options goes to the full pipeline without trying this one (`check_driver_tape_warnings`); the others go
  to the [-Wall variant](#-wall-4250). `-g` it takes by default since #4262 (with `--tape` before): [Debug information](#debug-information-3743). `-S`
  of one C file it takes since #3817's step 2, printing its object: [-S](#-s-3817s-step-2).
- **Spellings.** `__PRETTY_FUNCTION__` is clang's full signature (`long f(int)`), spelled from the definition's tokens
  with its typedef names (`c_tape_pretty.c`, #4345). A signature it doesn't spell as clang does leaves for the full
  pipeline, with the reason: typeof, `_Atomic`, an unnamed or defined tag, a parameter of an array's typedef or
  declared as a function, an array bound that isn't an integer constant where it is printed, parentheses that group
  nothing, an attribute in a declarator, a `()` definition after a prototype, K&R's parameters. `__func__` and
  `__FUNCTION__` are the bare name.
- **Tests in CI.** `test-tape` runs in the correctness inventory, and the tape path is a build of
  [`test-sqlite` and `test-sqlite-testfixture`](commands/c-testsuite.md#sqlites-tests-146): SQLite's CLI tests and
  the Tcl suite's subset on every row, its full permutation nightly. The c-testsuite was run through the path's
  harness during development; it is not a CI row for it yet.

## The RAD Debugger (#3743)

The owner asked on 2026-11-30 that the path compile the RAD Debugger. At
[EpicGamesExt/raddebugger `5b0d5f6`](https://github.com/EpicGamesExt/raddebugger/tree/5b0d5f67a46af5fffa52322e95a116dabf393103)
its five Linux unity units (`raddbg_main.c`, `radbin_main.c`, `raddbg_server_main.c`, `lnk.c`, `metagen_main.c`)
compiled by `-c --tape -w` with `build.sh`'s options but `-g`, and linked as `build.sh` links them. What it took, each
on a branch the units of `sqlite3.c`'s kind never reach (its object is byte for byte main's; on the 9700X its
compile runs 157.66 M instructions against main's 157.95 M, and the same cycles over 40 alternating rounds):

- **The intrinsic headers.** RAD's base layer includes `<immintrin.h>` with every AVX-512 feature macro defined:
  5,509 `static` functions, each `nodebug`. A system header's static `nodebug` function's body is set aside as
  tokens at its definition and compiled at the unit's end only where something referred to its symbol
  (`tape_cc_defer`); the units use some seventy of them. The front notes where a file switch turns the tokens
  from a system header's into the user's or back (`TapeSysTrans`, per switch, not per token), and a body whose
  `{` is the user's own is compiled at its definition, referred to or not (#4718): clang checks it there, so
  the path must too. The headers' attributes (`target`, `min_vector_width`, `vector_size` and the rest)
  are read; the vector builtins' names are bound once a unit defers a body, so a unit without the headers interns
  none.
- **Vectors** (`c_tape_vector.c`). A `vector_size` type of 16, 32 or 64 bytes is a record-class object whose members
  are its elements (so an initializer list fills it as a record's), with operators, casts, elements,
  `__builtin_shufflevector` and the System V convention (xmm, ymm, zmm 0 to 7). An operation loads its operands into
  vector registers no value of the expression holds and stores its result to a new temporary: SSE in its legacy
  encoding for 16 bytes (the code runs where SSE2 is all there is), VEX for 32, EVEX for 64. The ia32 builtins are
  the ones the units' intrinsics reach: SSE2 to SSSE3, SHA, AVX2, AVX-512BW and VBMI's byte permutes and masked
  loads, BMI. A record that holds a vector, passed or returned by value, leaves (its convention isn't clang's here).
  An element of a volatile vector object leaves (#4722): clang reads such a vector whole and writes an element by
  reading, inserting and storing it whole, which the full pipeline refuses as unsupported (`tests/tape/volatile-vectors/`).
- **Compound literals and statement expressions** are frames of the expression engine (`TAPE_OP_PAREN` with token
  `{` or `;`): an element's or a statement's expression is read by the same engine at the same depth, so nothing
  recurses ([the call-graph check](commands/call-graph.md)). A statement expression takes declarations (with
  `typeof`), blocks, `if` and `do`; its value is its last statement's at its outermost level. glibc's `assert` in
  GNU's modes (651 of them in Zydis, which `raddbg` and `radbin` include) is one, and RAD's EINTR retry another.
  Before an `if` or a `do` in one, every value the expression around holds leaves its registers, the top one too
  (before `&&` and `?:` the top stays: it is the condition): a call in one arm would spill it on that arm alone, and
  one in a `do`'s body again each time around
  ([Lua's test suite](#luas-own-test-suite-and-a-statement-expressions-branches) found it).
- **Thread-locals** in `.tdata` and `.tbss`, reached by the initial-exec sequence (`fs:0` and the GOT's offset); a
  unit without one writes the sections every object has, as before. Under `-fPIC` or `-fpic` (`CTapeRequest.library`;
  not PIE's) by general-dynamic, clang's: `data16 lea x@tlsgd(%rip), %rdi` and `data16 data16 rex.W call
  __tls_get_addr@PLT`, the expression's live registers saved around the call as for libgcc's helpers
  (`tape_cc_tls_dynamic`, #4702). Initial-exec would mark a library's TLS static, which glibc's `dlopen` refuses once
  it is past the static block's surplus; a linker relaxes general-dynamic in an executable.
- **Inline assembly:** any template, its operands substituted and assembled by buster's assembler, each operand in
  its constraint's register ([Inline assembly](#inline-assembly-4247)); `cpuid.h`'s `cpuid` and `xgetbv`, whose
  outputs are any objects (`*__eax`, `info[0]`), among them.
- **The rest:** `va_arg` of a record passed in registers; `__func__`; `_Alignas`; a local aligned past the frame's 16
  bytes (its address rounded up at run time and kept in a slot); `#pragma pack(1)` (a token from the front) and
  packed bit-fields across their units; a record packed after its body; designators through anonymous records;
  `offsetof` with a variable index; `transparent_union` on the typedef of a union of pointers (glibc's
  `__SOCKADDR_ARG`; [any other leaves](commands/tape.md#against-the-checkers-programs)); the bitwise atomics, `cmpxchg16b`,
  rotates and popcount (a bit count, not `popcnt`, for SSE2); `section(".rodata")`, which places nothing (clang
  makes the section writable for an object that isn't const, and RAD writes its `read_only` nil objects);
  `__builtin_isnan` of any floating type (a value compared with itself; it is what glibc's `isnan` expands to, and
  the one thing SQLite's configured build, `testfixture`'s, had that the path left).

The programs were run against `build.sh`'s clang 23.1 build of the same commit, each in the same directory:
`metagen`'s 50 generated files, `radbin --rdi` of `radbin`, `raddbg_server` and `raddbg` (6.5 MB), `radbin
--breakpad`, `radlink /BREPRO` of a seven-object Windows program (its PE, PDB and RDI) with `radbin`'s conversion of
that PDB, and `raddbg --bin`'s conversions are byte for byte clang's; `raddbg`'s window under Xvfb is clang's, pixel
for pixel. (`radbin --dump`'s text differs from run to run in clang's build too.) The record, with its scripts, is
[tape-raddebugger-3743-2026-11-30](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/tape-raddebugger-3743-2026-11-30).
Since #3880 every correctness row does the same but the window, with `-g`: `test-raddebugger` builds the five units by
the path and by clang and compares the eight runs ([its guide](commands/c-testsuite.md#the-rad-debuggers-programs-3880)).

What the units take on the 9700X, whole processes on one core (a unit's bytes are the files it enters, each once;
[the record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/tape-path-3743-2026-11-29/small-units/long-double)
has the run):

| unit | bytes entered | `--tape` | | user cycles | the kernel's | clang `-O0` |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `metagen_main.c` | 8.37 MB | 13.1 ms | 0.64 GB/s | 58.2 M | 12.9 M | 156 ms |
| `raddbg_server_main.c` | 8.91 MB | 14.4 ms | 0.62 GB/s | 65.1 M | 13.2 M | 183 ms |
| `radbin_main.c` | 10.26 MB | 21.5 ms | 0.48 GB/s | 100.0 M | 19.6 M | 329 ms |
| `lnk.c` | 11.16 MB | 24.2 ms | 0.46 GB/s | 116.5 M | 19.0 M | 536 ms |
| `raddbg_main.c` | 35.51 MB | 94.0 ms | 0.38 GB/s | 464.1 M | 52.6 M | 1,825 ms |

`sqlite3.c`'s 9.5 MB in 12.2 ms is 0.78 GB/s by the same count. The kernel's share is a fifth of the smaller
units' cycles: 2,500 to 3,100 page faults a unit, where `sqlite3.c` takes 919.

### Frozen RAD workload and short hexadecimal integers

The [frozen inputs](commands/tape.md#frozen-rad-debugger-inputs) keep RAD's generated files, the headers entered
by the five Linux builds, the target predefines and the flags. For a RAD unit, report GB/s as the sum of the
distinct entered files' byte sizes divided by median elapsed time. Measure `-g` separately. For changes to the
compiler's input handling, compare the emitted object bytes as well. Radlink embeds `__TIME__`, so compile its
byte-comparison pair in the same second.

On December 1, the baseline at `6b4138cd9` and the change to number parsing both left all five complete units
at the unused-value check, including with RAD's `-w`. The table therefore identifies two compiler revisions.
The full-unit comparison applies the same lexer change to `40feac918`, the revision that produced the earlier
RAD measurements. Both builds there produced tape objects for all five. The four font and icon arrays from
`raddbg.meta.h` also form a standalone frozen C input that both revisions of the compiler can compile.

In the GUI unit, `front_number` took 13.4% of sampled user cycles. The four arrays contain 1,262,016 two-digit
hexadecimal literals. The block lexer already knows their token bounds. It now validates and packs up to eight
hex digits together and writes a value that fits a signed `int` straight to the tape. Suffixes, wider values
and other numeric spellings follow the existing C literal parser.

Elapsed times are whole-process medians on CPU 2 across four code placements, eleven runs per build and
placement after two warm-ups. Each measured input produced byte-identical objects before and after the change.

| Input | Compiler base | Before | After |
| --- | --- | ---: | ---: |
| RAD GUI (`raddbg_main.c`) | `40feac918` | 101.14 ms | 88.79 ms |
| RAD metagen | `40feac918` | 14.63 ms | 14.60 ms |
| RAD server | `40feac918` | 16.42 ms | 16.37 ms |
| RAD radbin | `40feac918` | 23.97 ms | 23.94 ms |
| RAD radlink | `40feac918` | 27.37 ms | 27.28 ms |
| RAD assets alone | `6b4138cd9` | 21.35 ms | 10.84 ms |
| SQLite amalgamation | `6b4138cd9` | 13.50 ms | 13.51 ms |

The GUI's elapsed time fell 12.2% (11.7–12.5% across placements) and its user cycles fell from 469.4 M to
401.3 M. Its 35,509,826 input bytes compiled at 0.351 GB/s before and 0.400 GB/s after. The other four
complete RAD units each moved less than 0.4% in median elapsed time. The SQLite placement comparisons ranged
from 0.34% faster to 0.23% slower. [Raw timings, source bundle and reproduction commands](https://github.com/buster14a/buster-performance/tree/5dd464c0abf2d4a15020b8626ac09a7b5a0067fc/docs/measurements/tape-rad-9700x-2026-12-01)

### Static byte-array initializers

With the short-hex lexer in place, the generator spent 49.9% of sampled user cycles on the standalone RAD assets
in `tape_cc_initializer`. At the start of a static character array it now checks 16 consecutive integer/comma
pairs, checks every value against the element type's range, and writes 16 bytes in one store. A partial group,
designator, expression or narrowing conversion resumes at the first unconsumed token.

| Input on one 9700X core | Before | After |
| --- | ---: | ---: |
| RAD GUI | 87.955 ms | 82.436 ms |
| RAD assets alone | 11.003 ms | 5.552 ms |
| SQLite amalgamation | 14.111 ms | 14.117 ms |
| Lua 5.4.8, all 33 units | 47.649 ms | 47.645 ms |
| musl, all 1,355 units | 2,319.103 ms | 2,304.431 ms |

The full GUI comparison used `40feac918` with the short-hex lexer on both sides. Wall time fell by 5.26–6.83%
at the four code placements. The four other complete RAD units were each within 0.45% of their previous median.
Both builds at the PR baseline `ddae7c745` still left all five complete RAD units at the unused-value check.
That baseline ran the other four table rows. The Lua and musl rows time each full build with the usual driver
fallbacks. All 1,388 objects were byte-identical across builds, including the 32 Lua and 1,064 musl objects
written by the tape path.

SQLite's wall-time difference was 0.006 ms. Independent five-run medians showed 0.27% fewer instructions
on SQLite, and the 9700X job's three-run command set the new reference at 162,615,308. [All timings, compiler identities and replay commands](https://github.com/buster14a/buster-performance/tree/69b2d6b4555399796d1b970155fb0dd0db8052eb/docs/measurements/tape-rad-9700x-2026-12-01/byte-initializers)

### Static tables' entries (#3743)

Zydis, which `raddbg_main.c` includes, is 11.9 MB of C, 94% of it the rows of static tables whose members are
bit-fields: 1.45 M tokens. Once the hexadecimal assets were out of the way it was the unit's largest single cost,
with `tape_cc_constant`, `tape_cc_init_store` and `tape_cc_initializer` at 16% of its user cycles. A profile of the
9700X's found three things in an entry's way:

- **The expression's engine, for one token.** Most entries are one token before a `,` or a `}`: an integer
  constant, a number with a suffix or past an `int`, or an enumerator's name. Each went through `tape_cc_constant`,
  which enters the engine, has it push one operand and leaves. `tape_cc_constant_token` reads such an entry's value
  where it stands. Beyond the value, all the engine does for a lone operand is clear the last operation's shape
  (`TapeCC.last`), which the store's checks read, so the token's way clears it too. Its first version didn't, and an
  entry took the shape of the one before it: a `0` for a pointer after a `-16` left the path as a 0 an operation
  made. Any other entry is the engine's, as before.
- **A unit read back through the stack.** A bit-field's unit was copied into a word of the stack by its size,
  changed and copied back. A copy of a size known only at run time is written in pieces, and the word's load after
  it waits for them to retire; a row fills one unit field after field. 61% of `tape_cc_init_store`'s samples were
  on the instruction after that load. The unit is read and written by its own size's load and store now.
- **Every constant sent to the cold check.** A bit-field's class has no range to test a constant against, so each
  one was sent to `tape_cc_conversion_check`. A constant that isn't negative, leaves a signed field its sign bit and
  has no address's truth behind it (`0 && &x` is such a constant, and a `_Bool`'s field warns of it) is one that
  check asks nothing of (`tape_cc_bitfield_plain`); every other constant goes to it as before.

Both shortcuts must leave every verdict and every byte as they were. The record's `tables_fuzz.py` writes random
tables (rows of bit-fields, integers, floating members and pointers; entries of one token and of operations, in any
order; scalars declared together) and compiles each with the tree before and the tree after, with `-w` and without:
the reason for leaving, the exit status, what is printed and the object must be the same. 10,000 units are; the
two mistakes above and three more faults, planted one at a time, each differ within 600.

Eight placements of each tree, five rounds of whole processes on CPU 2
([the record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/tape-rad-tables-3743-2026-12-01)):

| | before | after | |
| --- | ---: | ---: | ---: |
| `raddbg_main.c`, a process | 85.55 ms | 79.94 ms | -6.6% |
| its user cycles | 394.6 M | 363.7 M | -7.8% |
| its instructions | 1,487.7 M | 1,339.2 M | -10.0% |
| its mispredicted branches | 2,416 K | 2,284 K | -5.5% |
| the other four units' user cycles | 360.0 M | 359.5 M | -0.1% |
| `sqlite3.c`'s user cycles | 68.46 M | 68.32 M | -0.2% |

The five units' objects and `sqlite3.c`'s are the same bytes, and `sqlite3.c` takes 162,854 K instructions for
162,977 K. (The sweep's machine had few huge pages at hand, so its times are longer than those of the default
placement's fifteen rounds minutes before it: the kernel had 79 M cycles of `raddbg_main.c`'s compile in the sweep
and 52 M there. At the default placement the unit read 80.25 ms before and 74.44 ms after, and the five units
together 156.4 and 150.5.)

Left to the engine: 31 thousand entries that are an `|` of enumerators (Zydis's attribute masks), and the
strings and `sizeof`s of RAD's own generated tables. An `|` folded outside the engine would have to repeat its
precedence and shape rules, which the strictness checks read.

### The units' files (#3743)

A tenth to a fifth of each of the RAD Debugger's units is the kernel's time, and `strace -c` says what it is asked:
of `metagen_main.c`'s 2,363 opens, 1,942 fail. An `#include`'s search asks each directory before the one that has
the file, the unit has seven of them (`-I` four times, `-isystem` three), and almost every system header is in the
last. One `__has_include`, xxhash.h's of `<arm_neon.h>`, read the 3.2 MB of that header into every unit: the
question's answer came with the file's bytes, for the include that usually follows and here doesn't. And every
header was read into the heap, a copy of each byte onto pages the kernel zeroed first: 35.5 MB of them for
`raddbg_main.c`.

- **A search directory is listed once.** At a directory's second miss its names are read (`getdents64`) into a set
  of hashes, and from then on a name whose first component it doesn't list is not asked for there: no path is made,
  no known file is looked for and no open is made (`front_directory_list`, `front_directory_lacks`). The component
  is hashed once a search. A component the list has is asked for as before, so a hash that two names share costs one
  open and nothing else.
- **A list stands for the lookups only where they are the same thing.** It is used on ext2/3/4, btrfs, XFS, tmpfs
  and overlayfs (not on a network's file system, FUSE's or an automounter's, whose lookups make their own answers);
  in a directory whose lookups don't fold case, which one probe says (a listed name with a letter's case turned
  must not be found); for a component of plain ASCII that isn't `.` or `..`; and for a directory of at most 4,096
  names whose size (`st_size`) is at most 64 KiB, so that a large one is never read. Everywhere else each question
  goes to the kernel, as it did. A file that appears in a listed directory while the unit compiles is not found
  there.
- **A known file is found by its path's hash.** Before each directory's open the search asks whether the unit has
  read the path (`front_info_find`), and it scanned every file read so far, with a `memcmp` where the lengths
  matched: some 500 questions of up to 440 files in a RAD Debugger unit. The files are now hashed by their paths into
  a table of their indexes, which doubles at half full (`front_info_hashed`). On the 9700X over eight placements the
  five units take 0.52% fewer user cycles (`metagen_main.c` 0.66%, `raddbg_server_main.c` 0.92%), `sqlite3.c` the
  same within 0.1%, every object the same bytes.
- **`__has_include` reads nothing.** It answers from the open descriptor (a regular file, or the unit leaves as it
  did when a directory's read failed), and an include that follows opens the file again by its path.
- **A large header is mapped.** A file of 64 KiB or more is mapped (`MAP_PRIVATE | MAP_POPULATE`) at the top of the
  front's span, below the files mapped before it, instead of read into the heap (`front_file_map`). The page before
  it and the bytes after it, to the next page past its padding, are the span's and never written, so they read as
  zero as a read file's padding does. A file truncated while the unit compiles ends the process with `SIGBUS`, as
  clang's mapped files do.

What each unit asks of the kernel, by `strace -c`:

| unit | system calls | | opens that fail | | bytes read | |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `metagen_main.c` | 3,278 | 1,461 | 1,942 | 54 | 8.36 MB | 5.15 MB |
| `raddbg_server_main.c` | 3,584 | 1,671 | 2,068 | 84 | 8.89 MB | 5.69 MB |
| `radbin_main.c` | 3,802 | 1,979 | 2,047 | 153 | 10.27 MB | 7.07 MB |
| `lnk.c` | 3,945 | 2,122 | 2,020 | 126 | 10.84 MB | 7.64 MB |
| `raddbg_main.c` | 5,171 | 3,110 | 2,411 | 279 | 35.48 MB | 32.28 MB |

(The bytes read are before the mapping, which then reads the large ones' bytes not at all.) The opens that still
fail are a quoted name's first question, of the including file's own directory, which is no search directory and
has no list: RAD's files name each other from `src`, not from where they are.

On the 9700X, against the tree before (#3900's), on CPU 2 under the lock, every object the same bytes
([the record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/tape-rad-files-3743-2026-12-01)):

| unit | default placement, before | after | | eight placements, before | after | |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `metagen_main.c` | 13.41 ms | 12.68 ms | -5.5% | 14.82 ms | 13.39 ms | -9.7% |
| `raddbg_server_main.c` | 14.92 ms | 14.10 ms | -5.5% | 16.45 ms | 14.94 ms | -9.2% |
| `radbin_main.c` | 22.45 ms | 21.58 ms | -3.9% | 24.27 ms | 22.81 ms | -6.0% |
| `lnk.c` | 25.54 ms | 24.61 ms | -3.7% | 27.78 ms | 26.28 ms | -5.4% |
| `raddbg_main.c` | 74.81 ms | 72.68 ms | -2.8% | 80.21 ms | 74.53 ms | -7.1% |
| the five | 151.12 ms | 145.63 ms | -3.6% | 163.53 ms | 151.94 ms | -7.1% |
| `sqlite3.c` | 13.35 ms | 13.30 ms | -0.4% | 13.74 ms | 13.73 ms | 0.0% |

The default placement is twelve rounds of whole processes, the eight placements five rounds each. The two runs had
the machine in two states: in the second the kernel had 79 M cycles of `raddbg_main.c`'s compile before and 48 M
after, in the first 54 M and 40 M, and a header read into fresh heap pages costs more where huge pages are scarce.
User cycles are within 0.4% either way: the listing's lookups take fewer instructions than the opens did (3.6 M
fewer in `metagen_main.c`), and reading a mapped file's pages costs the lexer about what the copy saved it.

### Function-like macros read where they are used (#3743)

Every one of the RAD Debugger's units includes `<immintrin.h>`, and a unit of that line alone costs 23 M user cycles
on the 9700X: 166 files, 3.25 MB, 5,189 inline functions and 3,567 `#define`s, of which 2,460 are function-like
(`_mm512_mask_shuffle_epi32` and their kind, most of them spliced over several lines). A unit uses a few. Each
definition was lexed, its names looked up and its body copied, a quarter of that header's cost.

A function-like `#define` in a system header is now recorded without its line being read, where the line is one that
nothing can be said of (`front_define_lazy`): a name of ASCII letters, digits and underscores and `(` right after it,
which an object-like macro's line hasn't (its bytes aren't looked at then); its bytes, 64 a step, by a class table and
masks (`front_lazy_line_end`): such names, numbers, white space, spliced lines' ends and the punctuators
`()[]{},;+-*<>=!&|^~.:?`, so no `#` or `%` (a `#`, `##` or `%:` to check), no `/` (a comment, which may go on past a
newline), no quote, no other backslash (a space before a newline is a splice the front doesn't take), no byte past
ASCII, no `$`, no `__VA_`, and a newline at its end; then distinct parameters' names (no `...`); and a name that is no
macro yet (a redefinition is compared at once) and not `defined`. The record is the macro's name, its file and where
its line starts after `define`; until it is read it looks like a macro of no parameters and an empty body. A user's
file's `#define`s are read at once: such a file uses most of its macros, and each would be read twice.

The line is read where the macro's body is first wanted: by the engine, the fast expansion and the planner, which
look a macro up through `front_macro_use`. Where only whether a name is a macro matters (`#ifdef`, `defined`, a
guard, `#undef`, `push_macro`) the plain lookup doesn't read it. The read lexes the line from the same text, so it
makes the same tokens (a directive's line gives a name its own kind whatever macro it is now), into a line sink and a
token table of its own, since it may happen while a directive's own line is being expanded (`#if F(1)`); and it fills
the record in place (`front_define_from`), with the same bails as a `#define` read at once. A body the front doesn't
take leaves the unit at the use; where the macro is never used it doesn't, and clang says nothing of an unused body's
numbers either. Identifiers are numbered in another order (a body's names are interned when it is read), and no
object depends on it: the RAD Debugger's five units, plain and `-g`, and `sqlite3.c` are the same bytes.

On the 9700X, against the tree before (#3904's), every object the same bytes
([the record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/tape-rad-lazy-3743-2026-12-01)):

| unit | default placement, before | after | | eight placements, before | after | |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `metagen_main.c` | 12.43 ms | 11.75 ms | -5.4% | 13.58 ms | 12.51 ms | -7.9% |
| `raddbg_server_main.c` | 13.80 ms | 13.13 ms | -4.9% | 15.15 ms | 13.87 ms | -8.4% |
| `radbin_main.c` | 21.35 ms | 20.49 ms | -4.0% | 23.05 ms | 21.48 ms | -6.8% |
| `lnk.c` | 24.35 ms | 23.55 ms | -3.3% | 26.91 ms | 25.26 ms | -6.1% |
| `raddbg_main.c` | 72.59 ms | 71.55 ms | -1.4% | 74.59 ms | 72.93 ms | -2.2% |
| the five | 144.51 ms | 140.46 ms | -2.8% | 153.27 ms | 146.05 ms | -4.7% |
| `sqlite3.c` | 13.26 ms | 13.36 ms | +0.8% | 13.97 ms | 13.83 ms | -1.0% |

A unit of `#include <immintrin.h>` alone takes 19.18 M user cycles for 23.60 M, and 59.8 M instructions for 76.5 M.
`sqlite3.c` runs 0.32 M more instructions (+0.2%, the macro lookups' check), its user cycles within 0.5%.

The first form deferred every qualifying `#define`, in a user's file too, and checked a line with a byte loop that
called `memchr` for each byte: the five units 1.4% faster in time but `sqlite3.c` 2.4% slower in user cycles (4 M more
instructions), since a user's file uses most of its macros and each was then scanned and read. Only a system header's
are deferred now, and the line is scanned as the lexer scans, 64 bytes a step (`front_lazy_line_end`).

### Object-like macros read where they are used (#3743)

The system headers a RAD Debugger unit includes hold 6,000 to 20,000 object-like `#define` lines (glext.h's 5,110
constants, elf.h's, keysymdef.h's, glibc's feature macros), and a unit uses few of those it reads. In a system header an object-like `#define` is now
recorded as a function-like one is (`front_define_lazy`): its name, then a space, a tab or its newline, then a line of
the same bytes. A body right after the name is clang's to warn of, and a splice there joins the next line's bytes to
the name: those lines are read at once. The read (`front_macro_read`) fills the record where the macro is first wanted
and makes the macro simple where its body is one token, as its `#define` would have.

The first form made the units slower (the five +1.1% user cycles, `sqlite3.c` +3.0%, some 10 M instructions more
each): uses that a plan or a kept expansion had taken went to the engine, which doubled `metagen_main.c`'s
substitutions (5,993 to 11,639). Two causes, both fixed:

- **Names lexed before the first read.** The lexer writes a lazy macro's name as a macro's (`TAPE_FRONT_MACRO`), where
  a simple macro's would have been its one token. math.h's `_Mdouble_`, defined anew for each precision, is in every
  `__MATHCALL_VEC`'s arguments. The read now rewrites the raw tokens the lexer wrote since the `#define`
  (`front_raw_simplified`): a `#define` runs once the raw tokens before it are resolved. The resolution copies such a
  token with its run, though it stays in the list of hits.
- **A kept expansion's check.** `front_kept_stands` took a lazy macro for one that stands nowhere. glibc's empty
  `__DECL_SIMD_cos` and its kin are each met first as the name a `##` of `__MATHCALL_VEC`'s plan makes, so all of
  `metagen_main.c`'s 320 uses went to the engine. The check now reads a lazy object-like macro first.

`metagen_main.c`'s engine now substitutes 6,088 macros. On the 9700X over eight placements, against #3945's tree,
every object the same bytes:

| user cycles | before | after | |
| --- | ---: | ---: | ---: |
| `metagen_main.c` | 49.89 M | 49.13 M | -1.5% |
| `raddbg_server_main.c` | 57.18 M | 56.15 M | -1.8% |
| `radbin_main.c` | 91.68 M | 91.00 M | -0.7% |
| `lnk.c` | 109.13 M | 108.55 M | -0.5% |
| `raddbg_main.c` | 321.42 M | 319.34 M | -0.6% |
| the five | 629.31 M | 624.17 M | -0.8% |
| `sqlite3.c` | 68.86 M | 68.42 M | -0.6% |

**Names scanned at once.** A lazy `#define`'s name was scanned a byte at a time by compares, a quarter of
`front_segment`'s cycles in `metagen_main.c`, and so was a directive's name, each loop ending on a mispredicted
branch. A `#define`'s name is now found 64 bytes a step (`front_name_end`), and a
directive's name by one 16-byte compare (a longer run of lowercase letters is no directive's name), and then by a
perfect hash of its first 8 bytes rather than a length's test and a `memcmp` for each directive in turn: a multiplier
gives each of the 12 keys a slot of 16 (`front_directive_names`; `include_next` is `include_` and a tail), worth 0.19%
of the five units and 0.34% of `sqlite3.c` on its own. `front_macro_add`
is inlined, so that a macro's record is written where it stands rather than copied from the caller's struct: the copy's
load had 88% of the function's cycles, but the inlining alone is worth only 0.14% of the five units. Against the commit
before, eight placements, with 1.6% to 4.5% fewer mispredicted branches:

| user cycles | before | after | |
| --- | ---: | ---: | ---: |
| `metagen_main.c` | 49.12 M | 48.42 M | -1.4% |
| `raddbg_server_main.c` | 56.22 M | 55.08 M | -2.0% |
| `radbin_main.c` | 91.02 M | 90.25 M | -0.8% |
| `lnk.c` | 108.64 M | 107.86 M | -0.7% |
| `raddbg_main.c` | 318.50 M | 316.53 M | -0.6% |
| the five | 623.50 M | 618.14 M | -0.9% |
| `sqlite3.c` | 68.08 M | 67.83 M | -0.4% |

The record is [tape-rad-directives-3743-2026-12-02](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/tape-rad-directives-3743-2026-12-02).

### The identifier table's hash and growth (#3743)

**Names that share their first 16 bytes.** The hash was of a name's first 16 bytes and its length. Zydis, which
`raddbg_main.c` includes (11.9 MB, a quarter of that unit's compile on the 9700X), has 16,475 names, and those that
share their first 16 bytes and length make groups of up to 159 (`ZYDIS_MNEMONIC_VMOVNRAPD` and the other mnemonics of
24 bytes after `ZYDIS_MNEMONIC_V`): each group hashed to one place, and a lookup of one of them walked its group's
slots in `tape_intern_slot`, a `memcmp` a step. Of Zydis's 602,384 lookups by the lexer, 98,611 left it, only 6,276
for new names; of `raddbg_main.c`'s 1,185,741, 198,479 did, 48,661 for new names. Now a name's bytes 16 to 31 are
folded into its first 16 by xor before the two CRC32C steps (`tape_ident_fold`: a 32-byte masked load where there was
a 16-byte one, an extract and an xor), and the largest group that shares what is hashed is four names. A name of 16
bytes or fewer hashes as before. The lexer's own lookup compared a name of 17 to 32 bytes in its pair of slots only,
and gave one past its pair or longer than 32 bytes to `tape_intern_slot`; it compares up to 80 bytes now, in its pair
and in the slots after it, by one masked compare of 64 bytes (`front_ident_rest_same`). The lookups that leave the
lexer are then the new names: 6,371 of Zydis's (6,276 new) and 48,744 of `raddbg_main.c`'s (48,661).

**Names that share their first 32 bytes (#4375).** The same one step further out: the hash read a name's first 32
bytes and its length alone, so generated code's numbered names (`a_rather_long_identifier_name_..._000123`) and
Vulkan's `VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_...` families each hashed to one place, quadratic in their number (32,000
such declarations took 9.1 G cycles on a Zen 4 where `--no-tape` took 103 M). A name past 32 bytes now has the rest
folded in too (`tape_ident_fold_tail`: a masked 64-byte load a step, folded to 16 bytes by xor, one step for names to
96 bytes), behind a branch that names of 32 bytes or fewer, nearly all, don't take: they hash as before, and so keep
their slots. Every site that hashes a name for the table, the macro filter or the raw functions' table takes the one
helper, `tape_ident_name_hash`, and the growth's rehash folds the same bytes from the table's copy of the name.
`tape_ident_first32` also clamps its length to 32: `_bzhi_u32` reads its index's low byte alone, so a name of 256 or
4,096 bytes read none of its first 32, and since the slots compare bytes 0 to 15 by that key and the rest from byte
16, two such names differing in their first 16 bytes were one. `test-tape` interns families of each shape and checks
every name's id after the table's growths and how far each sits from its hash's slot.

**The grown table's pages.** The table starts at 8,192 slots for a small main file and doubles at 60% load: each of
the RAD Debugger's units grows it three times, to 65,536 slots (`raddbg_main.c` four times, to 131,072). The first
table's pages are populated by one `MADV_POPULATE_WRITE`, since a lookup reads a slot before a name is written there
and each page would fault twice ([Lua and musl](#small-units-lua-and-musl-3743)); a grown table's weren't, and its
rehash reads each slot before it writes one. They are populated in one call now: `metagen_main.c`'s page faults went
from 2,532 to 1,124, `raddbg_main.c`'s from 7,556 to 4,612 (`lnk.c`'s main file is large enough for the table's
spans to be of huge pages, and its faults didn't change).

On the 9700X, against the tree before (#3911's), every object the same bytes
([the record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/tape-rad-idents-3743-2026-12-01)):

| unit | default placement, before | after | | eight placements, before | after | |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `metagen_main.c` | 11.60 ms | 11.06 ms | -4.7% | 11.62 ms | 10.96 ms | -5.7% |
| `raddbg_server_main.c` | 13.04 ms | 12.45 ms | -4.6% | 13.10 ms | 12.45 ms | -4.9% |
| `radbin_main.c` | 20.29 ms | 19.62 ms | -3.3% | 20.33 ms | 19.54 ms | -3.9% |
| `lnk.c` | 23.45 ms | 22.86 ms | -2.5% | 23.51 ms | 22.85 ms | -2.8% |
| `raddbg_main.c` | 71.25 ms | 68.17 ms | -4.3% | 71.13 ms | 67.77 ms | -4.7% |
| the five | 139.62 ms | 134.14 ms | -3.9% | 139.68 ms | 133.57 ms | -4.4% |
| `sqlite3.c` | 13.34 ms | 13.51 ms | +1.3% | 13.48 ms | 13.53 ms | +0.4% |

The pages alone were 1.2% of the five units at the default placement and 1.5% over eight. Zydis alone, a unit of its
two files with the RAD Debugger's flags, takes 94.0 M user cycles for 103.3 M, and a unit of `<immintrin.h>` 17.5 M
for 19.1 M. `sqlite3.c` runs 0.2 M fewer instructions (-0.12%: its long names' lookups no longer leave the lexer) and
0.5% more user cycles over the eight placements, which move the unit's code in steps of 16 bytes and so leave the
lexer's loop where it lies within them; a form whose fold took two 16-byte loads in place of the extract ran the same
cycles and 1 M more instructions.

**The growth by blocks.** Each of RAD's small units grows the table three times, moving 34,401 names, and
`raddbg_main.c` four times, 73,722. A growth took some 45 cycles a moved name (by `rdtsc` around its loop: 1.1 M ticks
of the three in a small unit, and as much again populating and clearing its pages): a branch on each old slot's id
mispredicted on a third of the slots, and each insertion waited on its name's hash, whose bytes 16 to 31 are a load
at the name's text. Now the old table goes 16 slots at a time: their ids by one gather, the hashes of the names among
them, whose loads wait on nothing before them, then their insertions in the old order, so that the table is the one
insertions one at a time would make, with the pair's first slot or its second taken without a branch. The units'
mispredictions fall by 21 K to 42 K and their user cycles by 0.2% to 0.7% over eight placements, the five by 0.3%
([the record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/tape-rad-lines-3743-2026-12-01)).

**Growth in place (#4371).** Past the RAD Debugger's sizes, a unit that keeps making names spent 15 to 43% of its user
cycles growing the table (a Zen 4 at 80,000 to 320,000 names): each growth copied every name into the other of two
spans, cleared and populated anew, and probed it at the name's hash, a miss a name once the tables left the caches. Now
the first growth moves the table out of the front's heap into a span of its own, and each later one grows it in place
(`tape_idents_grow`). The grown table is regions of the old one's size (two, or up to 64 when a small first table grows
to 65,536 slots), the old table is the first of them, and only the new ones' pages are populated. The old table is read
16 slots at a time as before; a name whose home stays in the first region stays where it is or moves back into a slot a
name before it left, without a write when it stays, and the others go to the new regions, each written as a stream: a
region's frontier says how far it has been written, and a slot past it is empty without a read of its cold line. The run
of names at the old table's start, before its first empty slot, and any name whose probe would wrap around the grown
table's end are set aside and put back last, so that no name's probe passes over a slot the walk empties later. The
table is no longer the one insertions one at a time would make, but each name is found from its home as before, and the
objects are the same bytes. `test-tape` plants names that wrap around the end of each table before it grows, for each
origin of the first table and each way of huge pages.

In a cloud VM (an Intel Xeon at 2.3 GHz, no hardware counters, a shared host: informational, and **not the 9700X**),
`rdtsc` around the growths of a unit of N enumerators (names of 32 bytes or fewer), medians of 11 interleaved
compiles, against main before #4498:

| names | growth before | in place | |
| ---: | ---: | ---: | ---: |
| 160,000 | 34.1 M | 24.5 M | -28% |
| 320,000 | 73.2 M | 59.5 M | -19% |
| 640,000 | 158.1 M | 131.2 M | -17% |
| 320,000 `int gN;` | 73.9 M | 65.6 M | -11% |

Populating the pages, a third to two fifths of a growth before, fell by about 30%. Not measured: the 9700X, and the
RAD Debugger's units (three or four growths of 65,536 slots or fewer).

**Names' slots fetched ahead.** In a unit of headers the table is 2 to 4 MB, past the second-level cache, and a
lookup's pair of slots is at a hashed place: the load of its first slot's length was 7% of the lexer's samples in
`metagen_main.c`. The lexer's loop over a call's names now makes each name's hash eight names before its lookup and
fetches its pair then (`_mm_prefetch`); the hash is kept whole and masked at the lookup, since the table may grow in
the loop. Over eight placements the five units take 1.0% fewer user cycles (each of them 0.8% to 1.3%) and
`sqlite3.c` 0.9% fewer, for 4.8 M to 33 M more instructions: 7.0 M more of `sqlite3.c`'s 163.4 M (+4.3%), each name's
hash made apart from its lookup with the prefetch's address. A block of sixteen hashes, then sixteen lookups, took
nothing off: the two loops' ends mispredicted, 20 K to 100 K a unit. With the growth by blocks the five take 1.3%
fewer user cycles.

**The first growth to 65,536 slots.** A table of fewer than 65,536 slots (`BUSTER_TAPE_IDENT_GROWN`) grows to that
many at once, not to twice its size: a unit that outgrows its first 8,192 slots reads headers by the dozen, and each of
the RAD Debugger's small units grew three times to 65,536, inserting 34,401 names again and clearing each table's pages
between. Over eight placements, against #3950's tree, every object the same bytes: `metagen_main.c` 3.4% fewer user
cycles, `raddbg_server_main.c` 2.8%, `radbin_main.c` 1.8%, `lnk.c` 1.4%, `raddbg_main.c` 0.4% (it grows once more,
to 131,072), the five 1.2% (599.37 M to 592.05 M) and 1.3% less time; mispredictions fall by 29 K to 31 K a unit.
`sqlite3.c`, whose main file sizes its first table at 65,536 slots, never grows and is unchanged. A unit of eight glibc
headers, which grows once, takes 0.09 M more user cycles of 4.6 M and 0.77 M fewer kernel cycles of 3.9 M (91 fewer
page faults), 7.7% less time. Fetching ahead measured nothing in the same sweeps: the growth's next block hashed and
its new slots fetched while a block is inserted, with or without the long names' tails, ran the same cycles within
0.1% (fetching the tails behind a test of each slot's length cost 0.6% in mispredictions), and a lazy `#define`
fetching the slot of the next line's `#define` name ran 0.6 M more instructions on a small unit for no fewer cycles.

### Static rows' entries written in runs (#3743)

Zydis, a quarter of `raddbg_main.c`, is mostly tables: rows of a struct of bit-fields, `{ ZYDIS_MNEMONIC_V4FMADDPS
ZYDIS_NOTMIN(4) ..., ZYAN_FALSE, ... }`, 3,645 of 33 members in one table and 586,794 entries in all. Each entry went
through the initializer's walk (the next token's dispatch, the frame's cursor, the member's class) and then
`tape_cc_init_store` (the value's class and the member's again, the conversion's gates, the bit-field's record), some
40 cycles an entry: `tape_cc_init_store` and `tape_cc_initializer` were 22% of the cycles of a unit of Zydis alone.

Most of the entries are one token, a number or an enumerator's name, that the member takes as it is: 249,340 for
bit-fields and 117,808 for integers. For those the store makes no check: the conversion's gate
(`BUSTER_TAPE_CONVERSION_SUSPECT`) is false for an integer member whose range holds the value, and a bit-field that holds
it without its sign bit is plain (`tape_cc_bitfield_plain`). So where the walk is in a static struct, it hands the
struct's frame to `tape_cc_init_run`, which goes down the members from the cursor while each entry is such a token
before a `,` or the `}`, and writes each as the store writes it: an integer's bytes (a `_Bool`'s truth), a bit-field's
unit by its own load and store. What the store does ask of such an entry the run asks too: an enum's member or
bit-field given another enum's value (`-Wimplicit-enum-enum-cast`, which `test-tape`'s refusals caught the first form
missing), and an enumerator is marked used for the debug information. Anything else stops the run with nothing of
its entry taken: an operation (`A | B`), a negative number, a designator, a member that is an array or a record, an
`unsigned long`'s enumerator (a class whose value the store doesn't read as it is), a value the member doesn't hold.
The walk goes on there, and hands the frame back at its next entry.

On the 9700X, against `main` before it, every object the same bytes
([the record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/tape-rad-rows-3743-2026-12-01)):

| unit | default placement, before | after | | eight placements, before | after | |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `metagen_main.c` | 10.93 ms | 11.00 ms | +0.7% | 10.98 ms | 10.96 ms | -0.2% |
| `raddbg_server_main.c` | 12.41 ms | 12.43 ms | +0.2% | 12.49 ms | 12.47 ms | -0.2% |
| `radbin_main.c` | 19.53 ms | 19.62 ms | +0.5% | 19.63 ms | 19.60 ms | -0.1% |
| `lnk.c` | 22.77 ms | 22.92 ms | +0.7% | 22.93 ms | 22.94 ms | +0.0% |
| `raddbg_main.c` | 68.23 ms | 67.00 ms | -1.8% | 68.38 ms | 67.04 ms | -2.0% |
| the five | 133.85 ms | 132.96 ms | -0.7% | 134.41 ms | 133.01 ms | -1.0% |
| `sqlite3.c` | 13.43 ms | 13.50 ms | +0.5% | 13.51 ms | 13.53 ms | +0.1% |

`raddbg_main.c` runs 44 M fewer instructions (1,269 M to 1,225 M) and 2.2% fewer user cycles over the eight placements.
A unit of Zydis alone takes 85.5 M user cycles for 92.4 M and 401 M instructions for 446 M. The other units have few
such rows, and their instructions are the same within 0.05%; `sqlite3.c` runs 0.19 M more (+0.11%): the run is asked
first of its 2,910 entries in structs, most of them pointers and strings that it leaves. An entry the run writes
costs some 120 instructions and 20 cycles less than the walk's: the walk's many instructions ran at a high rate.

### Line comments a mask (#3743)

Each of the RAD Debugger's units includes `<immintrin.h>`: 138 of clang's headers, 3.1 MB, of
which 1.13 MB are comments, most of them Doxygen lines (`/// \brief ...`). The block lexer took a block comment as a
mask but a line comment as an event: the block was cut at its `//`, a scalar scan found the newline, and the next
block started there, a block and a scan for each line. A unit of 10,000 such comments in a system header (1.49 MB)
took 4.87 M user cycles more than an empty one on the 9700X, 3.3 cycles a byte of comment. Now a line comment is a
mask too. A line's events are its `//`s outside the block comments and its end (its newline, or the text's end); the
first in each line is found by one subtraction from the lines' starts (`events & ~(events - starts)`), and the
comments' bytes, from each first `//` to its line's end, by a second (`(ends - firsts) & ~ends`). A comment that
reaches the block's end is carried into the next block as a `//` at its first byte. Inside a comment a quote, a `#`, a
byte past ASCII or a backslash is no event. Where a comment's bytes would change what the events do, the `//` is an
event as before: a `/*` in it (the block comments' mask was made without the line comments, and opens one there), a
backslash whose next byte other than white space is a newline (a splice carries the comment on; with white space
between, the path leaves the unit), or one the block's end may hide. A comment carried from the last block is then
passed by the scalar scan and the block taken again from its newline, as an irregular block comment is; so is a call
whose budget ends inside one. A `*/` in a line comment is a close outside a comment to the block comments' mask, which
takes that block the slow way as before. The same unit takes 1.88 M user cycles more than an empty one now, 1.3 cycles
a byte, and 9.7 M instructions where it took 20.3 M. `test-tape` writes line comments of every length up to 139 bytes
and from every place in a block, in each of the shapes the mask leaves to the events.

On the 9700X, against `main` before it (6297a6f08), every object the same bytes
([the record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/tape-rad-lines-3743-2026-12-01)):

| unit | user cycles, eight placements, before | after | | instructions, before | after |
| --- | ---: | ---: | ---: | ---: | ---: |
| `metagen_main.c` | 52.13 M | 50.74 M | -2.7% | 149.4 M | 146.2 M |
| `raddbg_server_main.c` | 59.54 M | 58.20 M | -2.3% | 169.0 M | 165.9 M |
| `radbin_main.c` | 94.67 M | 93.41 M | -1.3% | 290.3 M | 287.6 M |
| `lnk.c` | 112.47 M | 111.29 M | -1.0% | 319.2 M | 317.0 M |
| `raddbg_main.c` | 333.80 M | 332.87 M | -0.3% | 1,225.5 M | 1,230.5 M |
| the five | 652.61 M | 646.50 M | -0.9% | | |
| `sqlite3.c` | 68.63 M | 68.98 M | +0.5% | 163.4 M | 165.3 M |

`sqlite3.c` has no line comment outside its block comments and strings: its 1.9 M more instructions are the mask's
test in each block, some 13 instructions a block, and its cycles over the eight placements are within their spread
(68.50 to 69.73 M after, 67.90 to 68.87 M before). `raddbg_main.c`'s 5 M more are its blocks' tests too, where Zydis's
11.9 MB has few comments.

### Macros met inside other macros' expansions (#3743)

`raddbg_main.c`'s macro engine substituted 45,940 macros, and 17,416 of them were `rd_regs()`
(`#define rd_regs() (&rd_state->top_regs->v)`). `rd_regs_lit_init_top`, an object-like macro of the RAD Debugger's
generated code, holds 55 of them. It is used only inside `rd_cmd`, `rd_push_regs` and `rd_set_autocomp_regs`, whose
uses go to the engine because their arguments invoke macros. Where the engine's tokens go straight to the tape, it copies
an object-like macro's kept expansion (`front_engine_kept`), but it made none there: a kept expansion came only from a
use of the macro in the text (`front_expand_fast`). So each of `rd_cmd`'s uses substituted `rd_regs_lit_init_top` and
its 55 `rd_regs()` again. Now the engine lists an object-like macro it substituted there with no expansion kept this
epoch. Once it is done with the text's use (`front_expand_hit`) the expansion is kept, as a use in the text would keep
it, and the next use copies it. It is made there and not inside the engine because the expansion is the engine's own
run above a barrier. A small unit makes some 70 such expansions and copies each about twice; `raddbg_main.c` makes 76
and copies them 1,044 times.

On the 9700X, against the tree before it (#3943's), every object the same bytes
([the record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/tape-rad-kept-3743-2026-12-02)):
`raddbg_main.c` takes 2.4% fewer user cycles over eight placements (331.24 M to 323.16 M, each placement's range below
the other's) and 2.1% less time, for 43 M fewer instructions (-3.4%); the other units and `sqlite3.c` are the same
within 0.1%; the five units take 1.3% fewer user cycles. Clearing the names flagged in an epoch when it ends, so that
a name met only by out-of-date expansions ends no later epoch, was measured with it: it took nothing off and cost the
small units 0.3% to 0.45%, so it isn't kept.

### A plan's plain uses (#3743)

Zydis's tables hold 146,569 uses of `ZYDIS_NOTMIN(x)` (`#define ZYDIS_NOTMIN(x) , x`), each one a plan's use
(`front_plan_use`): 3.4% of `raddbg_main.c`'s profile and 7.8% of a unit of Zydis alone. The use's checks are for plans
that make tokens (a `##`'s) and for arguments that hold tokens of the front's own kinds, and it zeroed its scratch for
made tokens each time. A use with neither, which all of these are, goes to `front_plan_use_plain` now: the plan's
tokens counted, the room reserved, and the plan's tokens and the arguments copied, the same tokens as before. On the
9700X, against the kept expansions' tree, `raddbg_main.c` takes 0.5% fewer user cycles over eight placements (323.04 M
to 321.54 M) for 17 M fewer instructions (-1.4%), and a unit of Zydis alone 1.3% fewer at one placement. The other
units run 1.0% to 1.3% fewer instructions (`sqlite3.c` 0.3%) in the same cycles within 0.1%. In the Zydis unit's
profile `front_plan_use`'s 7.8% became `front_plan_use_plain`'s 4.7%, but `tape_cc_refill`, where the use's dispatch
(`front_expand_fast`) is inlined, rose from 4.7% to 6.7%.

### X-macro lists in the engine (#3743)

The RAD Debugger's generated headers are X-macro lists. `codeview.h`'s `CV_Reg_X64_XList(X)` is 701 entries like
`X(AL, 1, rax, 0, 1)`, used four times by `radbin_main.c`, `lnk.c` and `raddbg_main.c`: an enum
(`CV_Regx64_##CVN = C,`), two switches that paste, and one that spells each name (`str8_lit(Stringify(_N))`, three
macros deep). `dwarf.meta.h` and `rdi.h` hold 66 object-like lists (`DW_ExprOp_XList` and its kin), each used once
between its X's `#define` and `#undef`. A census of the engine's time by the macro each use in the text starts from
put `CV_Reg_X64_XList`'s four uses at 31% of `radbin_main.c`'s engine and the object-like lists at 21%. Every entry
took all of the engine's stages: a frame, the parenthesis, the arguments collected a token at a time, the body
substituted, and the expansion read again (four macros' worth for each entry of the spelling list). Now:

- **Inert runs.** Where no frame collects tokens, no trial or plan is made and no directive's line is read (one test
  where the engine steps, so that its other steps pay nothing), the top list's tokens that nothing more is done to (no
  macro's name, none of the front's own kinds) go to the tape together (`front_engine_fast`), where each took
  `front_next`, the run's tests and `front_emit`. Spent lists are left first, as `front_next` leaves them before the
  token after them: it read that token for the engine in the same step, so after one entry the engine expanded, every
  later entry was the engine's too.
- **Plans where the engine reads a list.** An invocation whose parentheses lie in the list the engine reads, with
  arguments that hold no macro's name, is written from its macro's plan (`front_engine_plan`,
  `front_plan_use_list`), as a use in the text is. The plan is made where the engine is, with the lists' macros
  enabled meanwhile (`front_lists_enable`), so that it is the text's plan; a use is refused where the plan met a macro
  being expanded there, whose name is painted there. It is made at the macro's second use in an epoch: an invocation
  used once paid for a trial and the use.
- **A `#` in a plan.** A `#` of one marker is a string each use makes (`front_stringify_later`), as a `##` with a
  marker is a token each use makes. A use's arguments hold no macro's name, so what the engine would spell is the
  argument as written, through however many expansions (`str8_lit(Stringify(_N))` passes three). Only the engine's
  uses make and take such plans: in the text a lexer's lookup may have put a simple macro's token for its name.
- **Variable arguments a body doesn't use.** A variadic macro that pastes or reads an invocation has a plan where its
  body doesn't use `__VA_ARGS__` (`X(_N, _ID, ...)`): the arguments' commas reach nothing.
- **No plan for a use that refuses it.** A use in the text whose expanded argument holds a function-like macro's name,
  as `CV_Reg_X64_XList(X)`'s `X`, makes no plan (`front_plan_refuses`): the list's plan, a trial over its 8,400
  tokens, was made at each use and never taken.
- **Lists kept from their second use.** An object-like macro whose body invokes a function-like macro is kept at its
  second use in an epoch, not its first, until one of its kept expansions has been copied at a later use
  (`front_kept_later`): an object-like list used once was expanded by a trial, whose engine takes neither the inert
  runs nor the plans, and then copied once. Delaying every object-like macro took the same off the large units and
  cost `metagen_main.c` and `raddbg_server_main.c` 0.4% each, their system headers' macros expanded by the engine at
  each first use; delaying only bodies of 32 tokens or more gave back half the gain, `rdi.h`'s lists being short.

On the 9700X, eight placements against main (962a5c53f), every object the same bytes
([the record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/tape-rad-engine-3743-2026-12-02)):

| user cycles | main | now | | instructions |
| --- | ---: | ---: | ---: | ---: |
| `metagen_main.c` | 48.11 M | 47.85 M | -0.54% | -1.2% |
| `raddbg_server_main.c` | 54.58 M | 54.35 M | -0.42% | -1.1% |
| `radbin_main.c` | 89.58 M | 83.78 M | -6.5% | -11.5% |
| `lnk.c` | 106.96 M | 102.88 M | -3.8% | -7.6% |
| `raddbg_main.c` | 315.53 M | 307.78 M | -2.5% | -3.6% |
| the five | 614.77 M | 596.64 M | -2.95% | |
| `sqlite3.c` | 67.35 M | 67.49 M | +0.2% | +0.09% |

The five units' time went from 126.14 ms to 122.62 ms. The lists kept from their second use are 0.83% of it, in a
sweep of their own (`radbin_main.c` 2.2%, `raddbg_main.c` 0.9%, `lnk.c` 0.4%; the small units 0.1% slower).

A unit of a 750-entry list used the four ways alone runs 3.01 M user cycles where main ran 5.36 M (14.9 M instructions
for 27.3 M); its spelling use alone 1.70 M for 3.33 M. The test-tape program "X-macro lists the engine reads with
plans" has each kind of use and each refusal (an argument that is a macro's name, a paste that makes one, a list that
names itself, variable arguments read by an invocation), with clang's result. A fuzzer of random X-macro lists against
main's compiler (`lists_fuzz.py`: 4,000 units, half of them written by the path, each with `-w` and without, none
different) and the program found each of the 11 faults planted in the new code one at a time, the fuzzer nine and the
program eight.

### A plan's uses in the text, step by step (#3743)

Zydis's amalgamation (`zydis.c`, 11.9 MB) is inside `raddbg_main.c`'s unity build: compiled alone with the RAD
Debugger's flags it is 84 M of `raddbg_main.c`'s 306 M user cycles, and 36% of its instructions. Its tables hold the
146,822 uses of `ZYDIS_NOTMIN(x)` that the plain uses above serve, and their dispatch in `tape_cc_refill`
(`front_resolve` and `front_expand_fast`, inlined) with `front_plan_use_plain` was 15% of the unit. A table of 100,000
uses of `NM(x)` (`, x`) cost 89 user cycles and 493 instructions a use more than the same table written out, 17 cycles
of it lexing. Single-stepping one use in gdb counted 306 instructions: most were the setup of short loops (two in each
of three token copies, a plain plan's two passes over its 64-kind blocks, unrolled four times) and values spilled from
registers, and the plan's count waited on the arguments' ranges, stored to arrays by the scan and loaded back. Now:

- **Simple invocations from masks.** An invocation whole in its first 64 raw kinds with no `(` before its `)`, as many
  arguments as parameters, none of them holding a token of the front's own kinds, takes its arguments' edges from two
  masks over that block (`front_argument_edge`, one `pdep` and `tzcnt` each): nearly every use in a table.
- **The general scan by masks.** The other invocations' parentheses and commas are found 64 kinds a step and visited
  in order, and the scan says whether any argument holds a token of the front's own kinds: where none does,
  `front_plan_refuses` can't refuse and isn't asked.
- **A plain plan in one pass.** It reserves at most its tokens and, for each marker, the arguments' whole span, and
  counts exactly only where that doesn't fit (the tape grows by the exact count, as before).
- **Short copies.** A copy of 16 tokens or fewer, nearly all of a table's, is one store of each array.
- **Tests inlined, work not.** The epoch tests of kept expansions and plans and the tape's room are inlined where they
  are asked; the trials and the growth they guard are not.
- **Registers.** `front_resolve` keeps its cursor, next hit and the tape's count in registers, written through for
  whatever reads them in F. Alone, against the first four, it took nothing off (the `NM` table's user cycles within
  0.6%); a counter of the fast expansions that nothing read goes.

The `NM` table now runs 13.50 M user cycles where main ran 14.65 M (70.3 M instructions for 80.5 M).

On the 9700X, eight placements against main (dbfdcc07e), every object the same bytes
([the record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/tape-rad-plans-3743-2026-12-02)):

| user cycles | main | now | | instructions |
| --- | ---: | ---: | ---: | ---: |
| `metagen_main.c` | 45.98 M | 45.46 M | -1.1% | -1.6% |
| `raddbg_server_main.c` | 52.54 M | 51.78 M | -1.5% | -1.7% |
| `radbin_main.c` | 82.44 M | 81.36 M | -1.3% | -1.7% |
| `lnk.c` | 100.84 M | 99.31 M | -1.5% | -1.9% |
| `raddbg_main.c` | 304.92 M | 298.66 M | -2.1% | -3.0% |
| the five | 586.72 M | 576.57 M | -1.73% | |
| Zydis alone | 86.09 M | 82.36 M | -4.3% | -5.6% |
| `sqlite3.c` | 68.12 M | 67.56 M | -0.8% | -1.3% |

The five units' time went from 120.47 ms to 118.62 ms.

The test-tape program "a plan's uses in the text, simple and not" takes each way above with clang's result, copies of
15, 16 and 17 tokens among them, and two refusals have a simple invocation an argument too few and too many. A fuzzer
of random invocations in the text against main's compiler (`invoke_fuzz.py`: arguments with parentheses, commas inside
them, macros' names, invocations, nothing, sums that cross a 64-token block; tables past a segment's end; variadic
macros and wrong counts) found none of 6,000 units different on the final build, and none of 26,000 on the variants
before it, each with `-w` and without. Ten faults planted one at a time in the new code, each changing what the path
writes, were each found by the fuzzer and by test-tape: an argument's edge one argument off, the first argument's
start, a parenthesis or a macro's name let into a simple invocation, the `)` left unread, a wrong count let through
(found by the refusals), a copy of 17 tokens as one store, a plan's tail left out, the tape's count not read back after
the engine, and the cursor not written through. An eleventh, the refusal skipped where an argument holds a macro's
name, changes nothing written: `front_plan_use` refuses such a use itself, and the refusal spares only the plan's trial.

### System headers' `#define` lines with comments, and defined again (#3743)

A system header's `#define` line is recorded unread where it stands and read where the macro is first used (above),
but the scan refused any `/`, so a line that ends in a comment was read at once: most of glibc's `elf.h`
(`#define EI_MAG0 0 /* File identification byte 0 index */`), of X11's `keysymdef.h`
(`#define XK_BackSpace 0xff08 /* Back space, back char */`) and of errno's, signal's and the other headers'
constants. The scan now passes a block comment that closes on its line (`front_lazy_comment_end`, 64 bytes a step):
printable ASCII and tabs, and no `/*` inside it, which clang's `-Wcomment` speaks of. A line comment still has its line
read at once. `metagen_main.c` records 806 more lines unread (7,280), `raddbg_server_main.c` 2,796 more (10,804) and
`raddbg_main.c` 4,526 more (19,634).

That alone took 0.3% off the five units' user cycles and nothing off `raddbg_main.c`'s: its window manager's header
includes `<X11/keysym.h>`, which includes `keysymdef.h`, and then `keysymdef.h` itself, which has no guard, and a
`#define` of a name that is a macro was read at once to be compared with the macro, whose line was read for that. In a
system header clang compares no definitions (the new one stands, quietly; the path leaves under `-Wsystem-headers`),
as the front's own redefinition there does, so a `#define` of a lazy macro not read yet now replaces it unread, as
lazily. A macro read since is compared as before.

On the 9700X over eight placements, against #3952's tree, every object the same bytes
([the record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/tape-rad-lazy-comments-3743-2026-12-02)):

| user cycles | before | after | | instructions |
| --- | ---: | ---: | ---: | ---: |
| `metagen_main.c` | 45.20 M | 44.94 M | -0.6% | -0.8% |
| `raddbg_server_main.c` | 51.84 M | 51.05 M | -1.5% | -1.8% |
| `radbin_main.c` | 81.14 M | 80.76 M | -0.5% | -0.4% |
| `lnk.c` | 99.27 M | 98.74 M | -0.5% | -0.4% |
| `raddbg_main.c` | 298.26 M | 296.19 M | -0.7% | -0.9% |
| the five | 575.71 M | 571.68 M | -0.70% | |
| `sqlite3.c` | 67.30 M | 66.93 M | -0.55% | -0.5% |

The five units' time went from 118.59 ms to 117.88 ms; Zydis alone, which has few system headers, didn't move.

test-tape's lazy units "a system header's macros whose lines have block comments" (used and unused, before the body, two
on a line, an empty one, a function-like macro's, a splice after one, and those read at once: a `/*` inside, a byte past
ASCII) and "a system header's macros defined again" (a header included twice with a macro read between, another body for
an unread macro, a function-like macro for an object-like one, then one `#undef`'d and its name a variable's) run with
clang's results. A fuzzer of random system-header `#define` lines against main's compiler before #3952 (dbfdcc07e;
`lazy_fuzz.py`: comments in every place, unclosed, nested, with a backslash or bytes past ASCII; bodies with divisions,
strings and splices; macros used, unused, `#undef`'d, used in `#if`, defined again in the header or in the unit's file,
the header included twice) found none of 20,000 units different, each with `-w` and without; the plan-use fuzzers above
none of 6,000. Two faults planted in the redefinition (the name's own kind not restored before the new record, and the
new line dropped) each fail test-tape.

### A run of `#define` lines, a new name's bytes, a plan's room (#3743)

Single-stepping a system header's lazy `#define` line in gdb counted 464 to 554 instructions, a quarter of them
between two lines: `front_segment`'s loop and its look for the next directive, `front_directive_name` (a 16-byte scan
and a perfect hash) and the dispatch, and ten vector constants set up again for each line. Now:

- **A run of `#define` lines.** `front_directive`'s `#define` case takes the next line itself where it starts with
  `#define` and a space or a tab (`front_define_next`, one 8-byte compare); any other line, white space before or after
  its `#` among them, is the segment loop's, as before. 328 to 435 instructions a line.
- **A new name's bytes.** `tape_ident_insert` stores a name of 63 bytes or fewer with its terminating zero as one
  64-byte store, where it called `memcpy` (2,197 of the first 4,000 calls of `memmove` in `raddbg_server_main.c` were
  its, 13 bytes on average).
- **A plain plan's room.** `front_plan_use_plain` bounded the expansion by the plan's tokens and its markers'
  arguments, counting the markers at every use: 0.6% of `raddbg_main.c`'s cycles, in Zydis's tables. The bound is now
  the plan's length times the arguments' span plus one; the exact count runs where that doesn't fit, as before.

On the 9700X over eight placements against #3953's tree, every object the same bytes (`lnk.c` prints `__TIME__`: its
objects are the same where they were compiled in the same second)
([the record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/tape-rad-define-runs-3743-2026-12-02)):

| user cycles | before | after | | instructions |
| --- | ---: | ---: | ---: | ---: |
| `metagen_main.c` | 44.89 M | 44.68 M | -0.5% | -0.35% |
| `raddbg_server_main.c` | 51.04 M | 50.70 M | -0.7% | -0.63% |
| `radbin_main.c` | 80.75 M | 80.48 M | -0.3% | -0.32% |
| `lnk.c` | 98.66 M | 98.32 M | -0.3% | -0.32% |
| `raddbg_main.c` | 295.62 M | 293.94 M | -0.6% | -0.83% |
| the five | 570.96 M | 568.12 M | -0.50% | |
| Zydis alone | 82.28 M | 81.66 M | -0.75% | -1.43% |
| `sqlite3.c` | 67.19 M | 67.02 M | -0.25% | -0.27% |

The five units' time went from 117.55 ms to 117.03 ms.

test-tape's lazy unit "a system header's run of #define lines in every form" (a tab after `define`, white space before
and after the `#`, an `#undef` and an `#ifdef` in the run, a line read at once inside it, a header whose last line has
no newline, a run in the unit's own file) runs with clang's result, and "a system header's run of #define lines with a
#defineX in it" must leave. The lazy lines' fuzzer with those forms and runs in the unit's own file (`lazy_fuzz2.py`)
found none of 10,000 units different from #3953's compiler, each with `-w` and without. Three faults planted in the new
code each fail test-tape: any byte taken after `#define` (found by the `#defineX` unit), the cursor left one byte
early, and a name's last byte dropped from its copy.

### An X-macro list's names pasted, and its plan's markers (#3743)

An X-macro list's entry that the engine reads, `X(AL, 1, rax, 0, 1)` of `CV_Reg_X64_XList`'s 700 (used four times in
some units; `front_engine_plan` runs 4,855 times in `lnk.c`, 8,264 in `raddbg_main.c`), cost some 1,410 instructions,
single-stepped in gdb. Now:

- **Two names pasted.** A paste (`E_##NAME`) measured each spelling in the text a byte at a time
  (`front_spelling_length`), copied both by `memcpy` and tested the result's bytes one at a time before the table
  found it. A name's spelling is its text in the identifier table (the lexer interns a name's bytes as written, and
  `front_raw_token` gives a name the lexer replaced by its macro's one token back its own), so `front_paste_names`
  takes the lengths and bytes there, each name of 63 bytes or fewer one store, and the result is a name for the
  table to find.
- **The plan's markers.** `front_plan_use_list` counted the plan's tokens and copied them testing each one's kind; its
  markers are now found 64 kinds a step, and the tokens between them copied as runs.

An entry now runs some 1,220 instructions. Reading its arguments by masks too, the 16 tokens' kinds by two gathers
or by three loads and two permutes rather than a token at a time, took it to 1,016 or 1,070 instructions but not to
fewer cycles: over eight placements the token loop was 0.1-0.5% faster in each unit, and it stays.

On the 9700X over eight placements against the run of `#define` lines above, every object the same bytes
([the record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/tape-rad-xlists-3743-2026-12-02)):

| user cycles | before | after | | instructions |
| --- | ---: | ---: | ---: | ---: |
| `metagen_main.c` | 44.96 M | 44.61 M | -0.8% | -0.57% |
| `raddbg_server_main.c` | 50.70 M | 50.45 M | -0.5% | -0.52% |
| `radbin_main.c` | 80.54 M | 80.01 M | -0.7% | -1.37% |
| `lnk.c` | 98.37 M | 97.89 M | -0.5% | -0.80% |
| `raddbg_main.c` | 293.98 M | 293.63 M | -0.1% | -0.43% |
| the five | 568.55 M | 566.59 M | -0.34% | |
| `sqlite3.c` | 67.56 M | 67.36 M | -0.30% | -0.37% |

The five units' time went from 117.24 ms to 116.87 ms.

test-tape's program "X-macro lists the engine reads, and names pasted" has entries of names and numbers, an argument
in parentheses, more than 16 tokens, a variadic X, an argument that is a macro's name, names of 62, 63 and 64 bytes
pasted, pastes that make keywords and pastes of them, an entry a `)` follows (in a list in parentheses, whose X has
tokens after its last parameter), and an X of no parameters, with clang's result. The X-macro lists' fuzzer of #3950
(`lists_fuzz.py`, 16,000 units), the invocations' of #3952 (`invoke_fuzz.py`, 4,500) and the lazy lines' above
(`lazy_fuzz2.py`, 2,000) found none different from the compiler before, each with `-w` and without, over this build
and the two masked readings. Faults planted in the paste
(the right name copied at the left's length) and in the copy (a made token dropped) each fail test-tape; so did three
in the masked readings, and a fourth there (the entry's end taken from the last `)` of the 16 tokens) only once the
program's X had tokens after its last parameter: before, the `)` taken into the argument stood where the X's own would
have.

### `#if` lines of simple terms (#3743)

An `#if` or `#elif` line was lexed, its tokens expanded by the engine and evaluated: 1,755 to 2,846 instructions a line,
single-stepped in gdb in `raddbg_server_main.c`, which reads 1,743 of them. Most of a header's are some terms joined
by `||` and `&&`, each a name, an integer or `defined NAME`, with `!` before it and a comparison after it
(`defined(__linux__) || defined(__gnu_linux__)`, `OS_WINDOWS`, `_MSC_VER >= 1920`, `0`): of the 1,485 such lines in
the files `raddbg_server_main.c` includes, about 60%. `front_condition_simple` reads such a line straight from the
text:

- a name that is no macro is 0, a macro whose body is one integer is that integer (a lazy one's line is read, as the
  expansion would read it), and `defined NAME` or `defined (NAME)` is whether NAME is a macro;
- integers are decimal, hexadecimal or octal with C's suffixes, no more than `INT64_MAX`, so that no conversion changes
  a comparison of two of them; `!` makes 0 or 1 of its operand, and binds before the comparison;
- anything else is the full path's, with nothing read: another operator, a parenthesis, a comment, a splice, a
  keyword (C23's `true` among them), a builtin, a function-like macro, a macro of another body, a number of another
  form.

The same lines run 282 to 691 instructions. On the 9700X over eight placements against the X-macro list above, every
object the same bytes
([the record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/tape-rad-conditions-3743-2026-12-02)):

| user cycles | before | after | | instructions |
| --- | ---: | ---: | ---: | ---: |
| `metagen_main.c` | 44.87 M | 44.68 M | -0.4% | -0.85% |
| `raddbg_server_main.c` | 50.81 M | 50.48 M | -0.6% | -0.81% |
| `radbin_main.c` | 80.02 M | 79.81 M | -0.3% | -0.52% |
| `lnk.c` | 99.01 M | 98.76 M | -0.3% | -0.53% |
| `raddbg_main.c` | 294.26 M | 294.00 M | -0.1% | -0.14% |
| the five | 568.97 M | 567.73 M | -0.22% | |
| `sqlite3.c` | 67.07 M | 66.32 M | -1.1% | -1.20% |

test-tape's lazy unit "conditions read straight from their lines" has every shape the simple reading takes (`defined`
with and without parentheses, `!` and `!!`, names that are no macro, macros of one integer of each form and lazy ones,
each comparison at equality, `INT64_MAX` both ways, `||` and `&&` together, an `#elif` chain) and, next to them, the
lines the full path reads, with clang's result; "a condition with an octal number's digit 8" must leave. A fuzzer of
random conditions (`conds_fuzz.py`: those shapes and near misses, other operators, comments, splices, suffixes too
long or mixed, numbers too big, keywords, builtins, function-like macros, in the unit's file and in a system header)
found eight units different from the compiler before: `!!x > 1` had made `x` of `!!x`, where `!` makes 0 or 1. Fixed,
it found none of 20,000. Five faults planted in the reading each fail test-tape: `&&` read as `||`, `!` applied after
the comparison, a name that is no macro read as 1, a digit past an octal number's taken, and `>=` evaluated as `>`.

### `#if` lines the simple reading leaves (#3743)

The simple reading above left 917 to 1,279 conditions a unit to the full path. A census build that printed them showed
two causes:

- **Carriage returns.** The RAD Debugger's own files end their lines with `\r\n`, and the reading took the `\r` for no
  white space: every condition in them (`#if COMPILER_MSVC`, `#if OS_WINDOWS`) went the full way. Its blanks are now
  `front_is_blank`'s, C's. The full path's lines fell to 707-883 a unit. A carriage return no newline follows ends a
  line for clang (a line comment, a directive's line, a literal, `__LINE__`'s count): a file that has one leaves
  (`front_has_lone_cr`, a 64-byte scan when the file is entered, #4689).
- **Parentheses and the other operators.** `defined(__cplusplus) && (__cplusplus >= 201103L)`, lines continued by a
  splice, a comment after the condition. Such a line's tokens are now made straight from its text as the full path's
  expansion would give them (`front_condition_tokens`), and handed to `front_evaluate`, which the full path ends with
  too: a name that is no macro as itself, a macro of one number as that number, `defined`'s operand as itself, numbers by
  the lexer's own `front_number`, the punctuators `front_evaluate` takes where no longer one starts, and C's white
  space, comments and splices between them. Anything else is still the full path's: a builtin (`__has_include`), a
  function-like macro (`__GLIBC_USE (ISOC2X)`, `__GNUC_PREREQ (4, 3)`), a macro of another body. The full path's lines
  fell to 422-531 a unit.

The tokens' reading takes about twice the simple reading's instructions on the simple reading's lines (592 to 1,470
for 274 to 687, the four lines single-stepped above), so the simple reading stays first; alone, the tokens' reading
measured no gain. On the 9700X over eight placements against #3954's tree, every object the same bytes
([the record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/tape-rad-conditions2-3743-2026-12-02)):

| user cycles | before | after | | instructions |
| --- | ---: | ---: | ---: | ---: |
| `metagen_main.c` | 44.94 M | 44.81 M | -0.3% | -0.84% |
| `raddbg_server_main.c` | 50.99 M | 50.90 M | -0.2% | -0.78% |
| `radbin_main.c` | 80.07 M | 79.95 M | -0.15% | -0.52% |
| `lnk.c` | 98.88 M | 98.86 M | -0.02% | -0.47% |
| `raddbg_main.c` | 294.29 M | 294.07 M | -0.07% | -0.16% |
| the five | 569.17 M | 568.59 M | -0.10% | |
| Zydis alone | 81.84 M | 81.61 M | -0.3% | -0.07% |
| `sqlite3.c` | 65.96 M | 65.97 M | 0.0% | -0.30% |

test-tape's unit "conditions read straight from their lines" adds parentheses, the arithmetic, shift and bitwise
operators, unary `-` and `~`, `?:`, an unsigned difference that wraps, comments between and after the tokens, a
splice, a line that ends in a carriage return and `defined` of a macro beside parentheses, with clang's result; "a
condition with a splice inside a name" must leave. The conditions' fuzzer with those shapes, comments, splices (one
inside `defined`) and lines that end in a carriage return (`conds_fuzz2.py`) found none of 30,000 units different from
the compiler before the conditions' readings, each with `-w` and without, and its first form none of 5,000. Four faults
planted in the tokens' reading each fail test-tape: `defined`'s operand expanded, a splice inside a name taken for
white space, a comment ended at its first `*`, and `%` read as `/`; a fifth, `<<=` read as `<<`, changes nothing,
since what follows makes no line front_evaluate takes either way.

### `#if`'s integers as `intmax_t` and `uintmax_t` (#4204)

In `#if`, signed and unsigned integer types act as `intmax_t` and `uintmax_t` (C17 6.10.1). `front_evaluate` took a
constant's signedness from its type outside `#if`, so an unsuffixed hexadecimal or octal constant past `INT_MAX` that
fits `unsigned int` (`0xffffffff`, `037777777777`) was unsigned there: `~0xffffffff < 0` was false, where clang and the
full path make it true. `front_evaluate_unsigned` makes a constant unsigned only with a `u` or `U` suffix or a value
past `INTMAX_MAX` (and a `char16_t`'s or `char32_t`'s character constant). The lexer's type tells them apart but for
an `unsigned int` past `INT_MAX`, `0x80000000` or `0x80000000u`, whose spelling is read for its `u`; no other number
reads anything more. The simple reading needed no change: it takes no operator that a sign changes, and no integer past
`INT64_MAX`.

test-tape's unit "conditions' integers as intmax_t and uintmax_t" has each base at 2^31, 2^32 and 2^63, `u`, `l` and
`ll` suffixes, `~`, unary `-`, shifts, `/`, `%`, comparisons and `?:`, signed and unsigned operands together, macros of
one such number, the simple reading's lines and an `#elif` chain, with clang's result; before the change the path left
it. A matrix of 61 such conditions, each as an `#if`, an `#elif`, a macro's body and inside parentheses, gave clang's
branch in all 244 after the change and differed in 72 before. The compile's count (G2) moved +0.0003%.

### Plans whose expansion holds a `#`, a `__LINE__` or a `__FILE__` (#3743)

A plan's trial stopped at any builtin, since a builtin's value is its use's, and took a `#` of a marker only where the
engine reads a list: in the text a lexer's lookup may have made a name its macro's one token, whose spelling is the
name's. So every use of glibc's `assert` (its GNU C form has `#expr`, `__FILE__` and `__LINE__`) was the engine's, and
so was every use of a macro around it: the 475 of Zydis's `ZYAN_ASSERT` in `raddbg_main.c` and in Zydis alone, and
`sqlite3.c`'s `SQLITE_CORRUPT_PAGE`, `SQLITE_CORRUPT_PGNO` and `unixLogError` (their `__LINE__`). Now:

- a plan's trial takes a `__LINE__` or `__FILE__` of a macro's body for a marker whose token each use makes, as a `#`
  of a marker's is (`front_builtin_later`): the line of the invocation's `)`, where the engine has the expansion end,
  and the file being read;
- every plan takes a `#` of a marker. Where a plan is used in the text (`front_plan_use`), its argument must hold no
  macro's name and be as written (`front_raw_as_written`: `front_raw_token` gives a name back where the lexer made it
  its macro's one token, and the engine would expand such a name first and spell what it gives);
- those tokens are made once nothing else can refuse the use, in the order the engine makes them, which is the trial's;
- a `##` of such a token stops the trial, and a list's use (`front_plan_use_list`) leaves a `__LINE__` or `__FILE__` to
  the engine.

`ZYAN_ASSERT`'s uses in the engine fell from 495 to 82 in `raddbg_main.c` and to 65 in Zydis alone (the engine's
census); the rest have a macro's name in their argument. An object-like macro's (`ZYAN_UNREACHABLE`, `sqlite3.c`'s
`SQLITE_NOMEM_BKPT` and kin) stay the engine's: a kept expansion is copied as it is. On the 9700X over eight placements
against #3955's tree, every object the same bytes
([the record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/tape-rad-asserts-3743-2026-12-02)):

| user cycles | before | after | | instructions |
| --- | ---: | ---: | ---: | ---: |
| `metagen_main.c` | 44.32 M | 44.38 M | +0.14% | -0.05% |
| `raddbg_server_main.c` | 50.16 M | 50.19 M | +0.06% | -0.07% |
| `radbin_main.c` | 79.65 M | 79.51 M | -0.18% | -0.12% |
| `lnk.c` | 97.62 M | 97.40 M | -0.23% | -0.15% |
| `raddbg_main.c` | 292.55 M | 292.05 M | -0.17% | -0.28% |
| the five | 564.30 M | 563.53 M | -0.14% | |
| Zydis alone | 81.43 M | 80.89 M | -0.67% | -0.52% |
| `sqlite3.c` | 66.83 M | 66.66 M | -0.26% | -0.78% |

test-tape's lazy unit "plans whose expansion holds a # of a marker, a __LINE__ and a __FILE__" has glibc's two forms
through wrappers, a variadic one and a `__LINE__` alone; a system header's made where `lazy_big.h` uses it (under its
own `#line`) and used again in the unit's file; uses over several lines and a splice before the `)`; a string and a
character with escapes and a comment in the argument; an argument with a macro's name and one with a lazy macro the
lexer made its one token; `#line` between uses; a `__LINE__` pasted through a second macro and a `#` of more than a
marker, which no plan takes; with clang's result. A fuzzer of such macros and uses (`asrt_fuzz.py`) found none of 5,000
units different from the compiler before, each with `-w` and without, nor did #3954's X-macro lists' (3,000) and
invocations' (2,000). Four faults planted in the uses each fail test-tape: the line taken where the engine was last, an
argument spelled as written with a name the lexer made its macro's one token, `__FILE__` the main file's, and the
argument's last token left out of its string. A fifth, a `##` of a `__LINE__` let into the trial, passes: at the use
the paste comes before the line's token is made, fails, and leaves the use to the engine.

### A body's tokens copied as runs (#3743)

The engine's substitution of a function-like macro (`front_substitute`) went through the body a token at a time: two
tests of a `##` beside it, one of its kind, a reservation of the expansion's buffer, and the item's tokens copied one by
one with a test of each one's white space. gdb counted 82 to 7,981 instructions a call in `raddbg_main.c`, most in long
bodies of plain tokens. Now a run of tokens that are no parameter, no `#` and no `##`'s right operand is copied in one
pass with one reservation, the first with the white space an empty argument before it left (a `##`'s left operand is
copied so in the general way too: the `##` takes it from the end of what was made). An item's tokens (an argument
expanded or as read, a string, a pasted token) are one copy, then its first token's white space: its parameter's in the
body, and an empty argument's before it.

On the 9700X over eight placements against #3956's tree, every object the same bytes
([the record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/tape-rad-substitute-3743-2026-12-02)):

| user cycles | before | after | | instructions |
| --- | ---: | ---: | ---: | ---: |
| `metagen_main.c` | 44.27 M | 44.02 M | -0.57% | -1.54% |
| `raddbg_server_main.c` | 50.13 M | 49.84 M | -0.59% | -1.45% |
| `radbin_main.c` | 79.58 M | 78.70 M | -1.12% | -2.67% |
| `lnk.c` | 97.44 M | 96.46 M | -1.01% | -2.47% |
| `raddbg_main.c` | 291.70 M | 289.78 M | -0.66% | -1.30% |
| the five | 563.12 M | 558.80 M | -0.77% | |
| Zydis alone | 81.11 M | 80.94 M | -0.22% | -0.26% |
| `sqlite3.c` | 66.54 M | 66.63 M | +0.13% | -0.34% |

A first form that also left a `##`'s left operand to the general way measured -0.55% on the five. The white space only
shows where a `#` spells the expansion's tokens through a second macro, which no program did: test-tape's program "the
white space of expansions a # spells" has empty arguments at either end and in the middle, parameters with and without
white space around them in the body, and `##` operands, with clang's result. #3954's invocations' and X-macro lists'
fuzzers and #3956's asserts' found none of 4,750 units different from the compiler before, each with `-w` and without.
Four faults planted in the copies each fail test-tape: the run's first token without an empty argument's white space and
an argument's first token without its parameter's (the new program), a run that starts at a `##`'s right operand (two
programs leave at a `##` without its operands), and an argument copied a token short.

### Runs of plain blocks (#3743)

After #3957 the lexer (`front_lex_text`) was 26% of `raddbg_main.c`'s user cycles and 20 to 24% of the other units'.
That unit lexes 30.9 MB of text into 5.4 M tokens; Zydis's amalgamation (11.9 MB) and `raddbg.meta.h`'s embedded files
(6.3 MB, 1.3 M numbers like `0x0b`) are most of it. The lexer's instructions and its cycles split alike over its parts,
at 3.6 instructions a cycle: about 45% the block loop's, 37% the names' lookups, 10% the numbers' conversion. The block
loop took 334 instructions a block of 64 bytes on its common way, 95 of them the stack's: its state for comments and
events, and the masks it keeps across its event's branch, are more than the registers hold.

`front_lex_plain` takes runs of plain blocks: no comment open where the block starts, no `/` in it, no event, no
digraph, no number that is more than its word (a point or an exponent's sign after it, a point before it), no pairs
that overlap. Such a block is words, punctuators and white space, what tables are made of, and the function's loop
keeps its state in registers: 221 instructions a block, 31 of them the stack's. It is a function of its own for that,
called where the general loop's next block passes its first test (the cheap one: no event, no `/`), and it stops at
the first block that isn't plain, which the general loop takes. A block's places and kinds are written as soon as
their masks are made, and kept only if the block is plain. Its digraph test is `front_digraph`'s in vector form: a
call in the loop put every vector register on the stack. In `raddbg_main.c` 83% of the blocks are plain, in runs of
20; in `metagen_main.c` 47%, in runs of 7.5; in `sqlite3.c` 45%, in runs of 4.7, whose calls cost what the runs save.

On the 9700X over eight placements against main 539c558f8, every object the same bytes
([the record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/tape-rad-lexer-3743-2026-12-02)):

| user cycles | before | after | | instructions |
| --- | ---: | ---: | ---: | ---: |
| `metagen_main.c` | 44.36 M | 44.10 M | -0.59% | -1.88% |
| `raddbg_server_main.c` | 50.23 M | 49.85 M | -0.76% | -1.91% |
| `radbin_main.c` | 78.98 M | 78.50 M | -0.61% | -1.91% |
| `lnk.c` | 96.66 M | 96.03 M | -0.65% | -2.09% |
| `raddbg_main.c` | 290.56 M | 283.48 M | -2.44% | -4.27% |
| the five | 642.10 M | 628.64 M | -2.10% | |
| Zydis alone | 81.32 M | 76.70 M | -5.68% | -6.16% |
| `sqlite3.c` | 66.08 M | 66.33 M | +0.38% | -1.32% |

`sqlite3.c`'s rise is inside its placements' spread (65.45-67.28 M before, 65.75-66.87 M after). No tape test had a
digraph: test-tape now refuses each of the five after 0 to 69 bytes of indentation, every place of a block and across a
block's end, with a function after it (the text's end is an event, and the general way would find the digraph in its
block), and compiles a `?:` and remainders at the same places. Two lexer fuzzers comparing each unit's verdict, status,
output and object with main's build, with `-w` and without (numbers of every shape, names of 1 to 90 bytes, literals,
both kinds of comments, splices, CR LF, runs of punctuators, member access, bit-fields, `...`, floating constants with
signs, digraphs, directives after runs of plain text at every length), found none of 3,000 units different (nor of
6,000 with the function's first form), nor did #3954's invocations' and X-macro lists' fuzzers (1,200 units). Of eleven
faults planted in the function, the fuzzers catch nine, and the new test the two digraph faults they miss.

### Numbers converted eight at a time (#3743)

`raddbg_main.c`'s 1,467,827 numbers are 1,355,854 hexadecimal ints of eight digits or fewer, 1,300,700 of them four
bytes long (`0x0b`: the embedded files). The lexer converted each the same way: the decimal test (front_decimal's
multiplications), and where it failed a call of `front_lex_number`, which tested for `0x` and called `front_hex_int`:
some 70 instructions an int. `front_lex_numbers` takes a call's numbers eight at a time: one gather reads each one's
first eight bytes, and each lane makes its value both ways, a decimal int of eight digits or fewer as `front_decimal`
does and `0x` with one to six digits (as many as the eight bytes hold) as `front_hex_int` does, each with its own test
of the lane's bytes. A lane that is neither (a suffix, a floating constant, an octal int, a longer number) is
`front_lex_number`'s, as before. About 20 instructions a number. A call of the lexer with fewer than eight numbers,
which a directive's line is, converts them one at a time as before: a group of eight with one number in it waits on
its gather, and the first form, with no such limit, cost the four smaller units 0.1 to 0.5% (`raddbg_main.c` the same).

On the 9700X over eight placements against #3958's tree, every object the same bytes
([the record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/tape-rad-numbers-3743-2026-12-02)):

| user cycles | before | after | | instructions |
| --- | ---: | ---: | ---: | ---: |
| `metagen_main.c` | 44.59 M | 44.64 M | +0.11% | +0.01% |
| `raddbg_server_main.c` | 50.62 M | 50.52 M | -0.20% | -0.00% |
| `radbin_main.c` | 78.96 M | 78.88 M | -0.10% | -0.10% |
| `lnk.c` | 97.32 M | 97.23 M | -0.09% | -0.07% |
| `raddbg_main.c` | 285.11 M | 277.36 M | -2.72% | -8.52% |
| the five | 633.21 M | 624.87 M | -1.32% | |
| Zydis alone | 76.61 M | 76.24 M | -0.48% | -1.42% |
| `sqlite3.c` | 66.61 M | 66.62 M | +0.02% | -0.25% |

Two lexer fuzzers comparing each unit with main's build found none of 6,000 units different. Of seven faults planted in
the conversion, the five that change a value (a letter's nibble one short, an octal int taken as decimal, nine decimal
digits taken, the nibbles' pairs swapped, a hexadecimal int's last digit left out) each fail the fuzzers at once; taking a
seventh hexadecimal digit, or leaving a lane to `front_lex_number`, changes nothing (the digit test refuses the
seventh: the eight bytes hold six).

### The text fetched ahead of the plain loop (#3743)

After the numbers' round the lexer was 27% of `raddbg_main.c`'s user cycles, and 18% of `front_lex_plain`'s own were its
first use of a block's bytes: the text, 30.9 MB in that unit, is read once, a block after another, and lies in the
third-level cache after its files are read, and the hardware's prefetcher stayed too close to the loop. The loop now
fetches the line a kilobyte ahead (sixteen lines; a block takes some 60 cycles). The same fetch in the general block
loop and in the scan of skipped groups measured nothing (+0.12% on the five): those loops are slower than the stream. A
plain block's places, too, are two stores of 16 whatever their count, with a branch only past 32: the branch at 16
mispredicted where a table's numbers (26 places a block) and lines of code (a few) alternate.

On the 9700X over eight placements against #3958's tree, every object the same bytes
([the record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/tape-rad-prefetch-3743-2026-12-02)):

| user cycles | before | after | | the fetch alone |
| --- | ---: | ---: | ---: | ---: |
| `metagen_main.c` | 43.72 M | 43.26 M | -1.05% | -0.98% |
| `raddbg_server_main.c` | 49.61 M | 49.20 M | -0.83% | -0.51% |
| `radbin_main.c` | 78.01 M | 77.40 M | -0.78% | -0.54% |
| `lnk.c` | 95.73 M | 94.93 M | -0.84% | -0.49% |
| `raddbg_main.c` | 275.35 M | 266.13 M | -3.35% | -3.10% |
| the five | 618.38 M | 603.74 M | -2.37% | -2.09% |
| Zydis alone | 75.96 M | 72.83 M | -4.12% | -3.69% |
| `sqlite3.c` | 66.88 M | 66.70 M | -0.27% | -0.34% |

(the last column is its own sweep against the same tree.) The instructions are 0.2 to 0.6% more.

### Line comments in runs of plain blocks (#3743)

After the fetch's round the general block loop was 18 to 35% of `front_lex_text`'s samples (35% in `metagen_main.c`),
and most of its blocks in the RAD Debugger's own code held a `//` or started inside one: its code has a comment line
every few lines (`//-` notes, `////` rules). `front_lex_plain` now takes those blocks too. It masks a block's line
comments as the general loop does (from each line's first `//` to its newline, and from the block's start where one is
open) and takes their bytes out of the words, the punctuators and the events; a comment open at a block's end goes to
the next, and the call takes and gives back the general loop's. A `/*`, a `*/` outside the comments, a splice (a
backslash with only white space before its newline, or one the block's end may hide) and the text's end, whose zeros a
comment would hide, stay the general loop's. The general loop calls it for a block with no event before its first `/`,
and not for one with a `/*`: a call that returns at once costs some 250 instructions, and before that test `sqlite3.c`'s
10,500 comment openings cost it 1.3%. In `metagen_main.c` the runs now take 81% of the blocks (47% before), 20,140 of
them with a comment; in `raddbg_main.c` 91% (83%).

On the 9700X over eight placements, ten rounds each, against #3958's tree, every object the same bytes
([the record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/tape-rad-comments-3743-2026-12-02)):

| user cycles | before | after | | instructions |
| --- | ---: | ---: | ---: | ---: |
| `metagen_main.c` | 43.47 M | 42.81 M | -1.52% | -1.86% |
| `raddbg_server_main.c` | 49.33 M | 48.66 M | -1.36% | -1.77% |
| `radbin_main.c` | 77.55 M | 76.71 M | -1.08% | -1.38% |
| `lnk.c` | 95.10 M | 94.19 M | -0.96% | -1.25% |
| `raddbg_main.c` | 265.79 M | 265.26 M | -0.20% | -0.26% |
| the five | 604.03 M | 601.09 M | -0.49% | |
| Zydis alone | 72.80 M | 73.46 M | +0.91% | +0.38% |
| `sqlite3.c` | 66.46 M | 66.33 M | -0.20% | +0.25% |

Zydis's tables, 182,145 plain blocks with no comment, pay some 7 instructions a block for the comments' masks. Two
forms that spared them measured worse on the five: a comment's bytes given zero codes, so that the masks after them
needed nothing (-0.22% against #3958's tree: the codes then waited on the comment's mask), and the comment-free blocks
in the old loop with the commented ones in a second function (-0.37%, `sqlite3.c` +0.51%; Zydis still +0.40%, with
fewer instructions than before, so part of its cost is not the loop's). test-tape's line comments now run a second
time with a function after them, so that their blocks are the runs' and not the text end's, and a line comment that
the general loop opens is carried into a run; a fuzzer of line comments (their events, splices, CR LF, comments at the
text's end, `//` after any token, division in every spacing) found none of 6,000 units different from #3958's build
(nor of 18,000 with the other forms), nor did the lexer's two fuzzers of 3,000.

### The files with #pragma once listed, and the names hashed first (#3743)

An `#include`, once some file of the unit has had `#pragma once`, asks whether the file it found is one of them by
another path: the same device and inode. It looked through all the unit's files for that, at every `#include`, a loop
of 7% of `front_segment`'s cycles in `raddbg_main.c`. The files with `#pragma once` were then listed (by their infos'
indices, as the pragma is met) and looked through, which was still a scan: a unit of 16,000 such headers cost 759 M
user cycles against 68 M with include guards on Zen 4 (#4381). On the 9700X, Release, user cycles of a unit of 16,000
`#pragma once` headers went from 470 M to 35 M (guarded: 35 M), 4,000 from 36 M to 8 M, 1,000 from 4.1 M to 2.4 M; a
unit of 4 such headers and 2,000 guarded ones stays within noise (4.5 M, 4.6 M); the raw logs are in
buster14a/buster-performance `docs/measurements/2026-12-07-4381-pragma-once`. Now each one is entered, once, in an open-addressing table keyed
by its device and inode (`front_once_enter`, `front_once_find`), when the next `#include` asks: a file's stat by its path
is taken then, once, and a probe answers. The table starts at 16 slots and doubles at half full, so the few-files case
costs a probe of a line or two. test-tape includes a header with `#pragma once` by its name and by a symbolic link's,
and forty such headers with a link to one of them included last, past the table's first growth; a fault that left the
table empty fails them (a record defined twice).

The lexer's name lookups made each name's hash eight names before its lookup, in the same loop, and fetched its pair of
slots then; now a pass of its own makes every hash of the call's names (some 800 a segment) and fetches their pairs, and
the lookups follow it. The units run 0.9 to 1.4% fewer instructions. Neither fetching earlier in the loop (16 names
ahead) nor later (4) did better, and the pass gains little more in cycles: the table's lines, at hashed places in 2 to
4 MB, are what the lookups wait on.

On the 9700X over eight placements, ten rounds each, against #3980's tree, every object the same bytes
([the record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/tape-rad-once-3743-2026-12-02)):

| user cycles | before | after | | instructions |
| --- | ---: | ---: | ---: | ---: |
| `metagen_main.c` | 43.38 M | 43.35 M | -0.07% | -1.08% |
| `raddbg_server_main.c` | 49.54 M | 49.49 M | -0.10% | -1.15% |
| `radbin_main.c` | 77.24 M | 77.26 M | +0.03% | -1.24% |
| `lnk.c` | 95.62 M | 95.46 M | -0.17% | -1.40% |
| `raddbg_main.c` | 266.31 M | 265.42 M | -0.33% | -1.17% |
| the five | 605.65 M | 604.32 M | -0.22% | |
| Zydis alone | 73.55 M | 73.34 M | -0.29% | -1.03% |
| `sqlite3.c` | 66.48 M | 66.46 M | -0.03% | -0.93% |

A third change measured nothing and is not here: a lazy `#define`'s name hashed and its pair fetched before the line's
scan (the lookup's first load waited on the table, 12% of `front_segment`'s cycles in `metagen_main.c`; the scan is too
short to hide it).

## Inline assembly (#4247)

An asm statement is compiled in five steps (`c_tape_asm.c`), and keeps no temporary in a register across itself: a body
with asm has no homes, so the general registers are the statement's.

1. **Its operands**, in clang's order: each output's object (a local or a global as it is, any other through its
   address, which waits in a slot of the frame), a `+` output's value read into a slot then; then each input's value
   into a slot of its own type, a memory input's object as an output's. No operand's evaluation meets a register
   another waits in.
2. **Their places** (`tape_asm_place`): a constant where a letter takes it (clang's code places one before a register:
   `"rI"(31)` is `$31`), printed as clang prints it, its type's bits sign-extended (`"Z"(0xffffffffu)` is `$-1`); a
   fixed register (`a b c d S D A`, or a register variable's), which an output may share with an input but for an early
   clobber's; else the first free of `rax rcx rdx rsi rdi r8`–`r11`, then the callee-saved ones, which the statement
   saves to slots around itself; an XMM or MMX register; the x87's `st(0)` or `st(1)` (`t`, `u`); memory (a local's
   `disp(%rbp)` as it is, another object's address in a general register); a flag output's condition; a matching
   input's output's register. Every operand has a register of its own but those, and none is a clobber's.
3. **The template**, substituted (`tape_asm_substitute`: `%N`, `%[name]`, the modifiers `b h w k q z c n P p a V A H
   x t g`, `%l` and the labels' numbers, `%=`, `%%`, and `{att|intel}`'s first) and assembled by the driver's callback
   (`CTapeRequest.assemble`, `c_tape_assemble` in the checker's unit, `asm_assemble` with the full pipeline's index of
   every form), placed after `.skip` of the code's offset in `.text` modulo 4096 so that an alignment directive pads as
   it would in place; `.text` is then aligned as far as the template asks. A template of white space alone is no code.
4. **The code:** the saves, each flag output's slot cleared, the inputs loaded (a narrower integer zero-extended, which
   is how clang's code widens a matching input; the x87's pushed, `st(1)`'s first), the template's bytes.
5. **After it**, on each way out: each flag output's `setcc`, each register output to its slot, the x87 stack emptied
   from the top (its outputs stored, then each input the template didn't pop: one is popped where it is an output's
   too or `st`/`st(1)` is clobbered), the saved registers restored, and each output's slot stored to its object at the
   object's type. An asm goto's labels each have a stub after the statement, its outputs' stores and a jump to its C
   label; the template's references to a label (an undefined symbol the assembler leaves, `buster_tape_goto_N`) are
   patched to reach it.

What the code may be is what the path can place among the function's bytes: one atom of `.text`, aligned to at most 4,096 bytes,
whose only fixups are 32-bit PC-relative references to its asm goto labels and whose only labels are `.L` ones and
numbers. A template that moves to another section, defines a label the object would name, or refers to
any other symbol (a call, a global's address) leaves the unit, as do a constraint with alternatives or a letter not
above (`f`, `k`, `Y`...), an operand of a type its place doesn't hold (`__int128` in `A`, a vector in `x` outside a
blank template, a narrow integer in MMX), a register variable of a register the path doesn't place (`ah`, `mm2`,
`xmm9`, `rsp`), and an asm goto whose label leaves or enters a cleanup variable's scope (one within the scope
stays, and the cleanup runs where the scope is left, #4247). An operand of a blank template that no register holds (a `"+v"`
vector, the benchmarks' barriers) is evaluated and left where it is, and its other operands need no move but a
matching input's and the x87's, which change values as clang's code does.

Against main `24439e29`, with the gate's options, the path takes 43 of the 81 `tests/` units that left at inline
assembly, and its own `tests/tape/inline-assembly/general.c`; each of the 43 that link (one defines no `tested`)
prints what clang's object prints over a range of arguments. Of musl's 1,355 units with its build's options it writes
1,089 where main writes 1,088 (`src/thread/__unmapself.c`; main's table had taken the x87 and SSE math templates since
the step's inventory), and of `src/`'s 1,524 files 1,389 where main writes 1,372 (that unit and 16 of other
architectures' files, `src/math/i386/` and `src/linux/x32/sysinfo.c`, which compile with x86-64's options too).
`ioperm.c` and `iopl.c` still leave, at `<sys/io.h>`'s `in` and `out` templates, which buster's assembler has no forms
of (the full pipeline compiles those units because their inline functions are never emitted). musl's statements that
the table took now go through the general path: each `=a` output is stored straight to its local, as the table's was,
and their code is the table's instruction for instruction but for the registers chosen.

## Debug information (#3743)

The owner asked on 2026-11-30 that the path write full debug information, and not get slower for it. `-c -g --tape`
writes DWARF 5 that gdb, lldb and `llvm-dwarfdump --verify` read: every function with its parameters, each local in
the block that declares it, labels, static and thread-local objects, the unit's own objects, every type they name as
the source spells it (a typedef's name, an enum and its enumerators, qualifiers on every level of a pointer,
bit-fields, anonymous records, vectors, incomplete records), and a line program with a row for each statement.
[The record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/tape-debug-3743-2026-11-30)
has the scripts and every reading below.

**Not slower: the unit is compiled twice.** `c_tape_g.c` is `c_tape.c` with `BUSTER_TAPE_DWARF` set, and every
field, array and hook of `-g` is under that macro. A compile without `-g` runs the unit it ran before: of its 235
functions each has the instructions and relocations main's has (`scripts/plain-unchanged.sh` compares the two
objects' disassembly), and on the 9700X the frozen `sqlite3.c` takes 157,629,295 instructions where main's takes
157,629,237, and 64.1 M user cycles and 12.50 ms where main's takes 64.2 M and 12.51 (the medians of twelve rounds
of ten runs each, the two in turn; the two objects are the same file). (That is the branch of the RAD converter's
check below against the main it was merged with; the branch that brought `-g` read the same against its own.) What
it costs is one more unit to build (eight seconds, beside the others) and 478 KB of the executable's code, the tests
of `-g` included. A test in a hot loop for "is this a `-g` compile" would have been one compare a statement and a
token's line carried through the front for nothing; the generator's hot functions are also at the size where clang
stops inlining them into their one caller, so a hook's call in the shared code would have moved them.

**The lines** come from the front, which is the only part that sees the text. A record of the raw sink is a block
of 64 bytes and the mask of the bytes where its tokens start. The newlines of the block are one compare; its tokens
and its newlines together are the block's events, and the tokens' lines are the indices of the tokens among the
events less their indices among the tokens (`_pext_u64` of the newlines by the events, and a compress of 0 to 63
by the result's zeros), added to the line at the block's start, which is the block before it's line and that
block's newlines up to here. A token a macro's expansion makes has the line of the name that was expanded, as
clang's line tables have; `#line` renames and renumbers. The tape carries a line (four bytes) and a file (two) a
token beside its kind and data.

**The rows.** The generator writes code in the order of the tokens, so the whole of `.text` is one sequence and
its start one relocation. A row's hook, at a statement's first token, at a call written on a later line than its
statement, at a loop's third expression and a `do`'s condition where their code is made, at a switch's dispatch
and at a function's closing brace, compares the token's place with the last row's and notes the place and the
address. A row that got no code is replaced by the next. The opcodes are made of 1,024 rows at a time, eight rows
a step without a branch: each row is a lane of eight bytes that holds every piece a row may have
(`set_prologue_end`; `advance_line` and its one or two bytes; `advance_pc` and its one or two bytes; the special
opcode), `vpmultishiftqb` picks the bytes out of the row's line and address changes, and the pieces the rows do
have are compressed together. (The opcodes chosen as each row was made, by four branches on the changes' sizes,
cost 1.7 M cycles of `sqlite3.c`'s compile; noted and encoded so they cost 0.8 M, of which the encoding is 0.13 M.)

**The types.** The generator's type handles tell apart what code generation needs: they have no typedef names, no
enums, and no qualifier but a base type's `const`. `-g` carries a second value beside a handle where a declaration
is read, a "dtype": the handle, or an index into a table of sugar (a typedef's name, an enum, a qualified type, a
pointer to one of these), found by what it is so that the same spelling is the same entry. A typedef's binding
holds its sugar, so the scopes' undo log restores it with the binding. A type's entry is written the first time
something names it, with what it names before it, so a reference is an offset that is known when it is written;
the walk keeps a stack of its own, not a call's. The one thing waited for is a record that isn't complete yet or
is being written: the fields that name it are a chain threaded through themselves, as a forward jump's fields are.
An enum is written where something names its type or one of its enumerators, and a cast's type where the cast is
compiled, as clang keeps it (a typedef the unit only casts to is one a debugger can cast to).
`__builtin_va_list`, `__int128_t` and `__uint128_t` are typedefs' names, declared on no line.

A record or an enum that a member's declaration defines without a tag is its record's entry's child, after that
member's, as clang's is. A reader may take a record's members from its entry's whole subtree, an anonymous
member's among them: the RAD Debugger's converter does, and such a record had none of its anonymous members'
members there while their types were the unit's children. The type readers note the record whose body defined the
type (`TapeDwarf.owners`) and, on that record's place, that it holds one: two stores a definition, and nothing
on a member's or a declaration's way. The walk writes what the type names and leaves the type itself to its
record's entry, which looks at its members' types' roots only where its place says so, and holds what that type's
own members' declarations defined in turn. Where the type is asked for first, its record's entry is written then;
where the record's entry was written without it (an enum no member has, named by an enumerator later), it is the
unit's child.

A declaration's base type as spelled is the declaration's for every declarator, given back at each comma: an
initializer or a bit-field's width may name a type before the next declarator (`T a = (char)x, b;` once gave `b`
the type `long`). A statement expression's `__typeof__(expression)` object has the expression's type, which has
no typedef's name: an expression's value carries the handle alone.

**The entries** are written in the order of the compile: a function's when its body starts, its parameters, each
local where it is declared, a block's when the first object is declared in it (a block that declares nothing has
none, as clang's has none) and its end where its scope ends; the unit's objects at its end, each where its last
defining declaration was. A function's or block's address is an index into `.debug_addr`, whose slot has the
object's one relocation for it. A function that `nodebug` sets aside has no rows and no entries, as clang writes
none: those bodies are compiled after the sequence's end.

**What `-g` costs.** `sqlite3.c` on the 9700X, whole processes on one CPU, the plain compile and the `-g` one of
the same binary in turn (the medians of twelve rounds of ten runs each):

| | `-c --tape` | `-c -g --tape` | |
| --- | ---: | ---: | ---: |
| a whole process | 12.50 ms | 14.18 ms | +13.4% |
| user cycles | 64.1 M | 71.5 M | +11.5% |
| the kernel's cycles | 5.14 M | 7.08 M | |
| instructions | 157.63 M | 176.05 M | +11.7% |
| page faults | 921 | 1,177 | |
| the object | 1,449,024 bytes | 2,211,200 bytes | |

(Main's `-g`, before the RAD converter's check below, in the same rounds: 14.15 ms, 71.3 M user cycles and
175.74 M instructions. The check's entries cost 0.31 M instructions, and no cycles or time that these rounds or
twenty at the branch's own base show: there `-g` took 14.08 ms and main's 14.11.)

The object without its debug sections is the plain one (`llvm-objcopy --strip-debug` of it is that file). Its debug
sections: 483 KB of `.debug_info` (2,674 functions, 9,264 objects, 7,923 parameters, 2,209 blocks, 2,677 types, 42
of them inside the record whose member's declaration defined them), 109 KB of `.debug_line` (51,419 rows), 42 KB of
`.debug_addr` and 126 KB of its relocations. The first working version cost 25% of instructions and 23% of time;
what brought it here, each found by a profile of the 9700X's: a function's end that looked at every scope depth for
a block left open (11 M instructions); the rows' opcodes (above); a block's text compared three times for its
newlines; a table of sixteen slots a type for the types' entries' offsets, of which `sqlite3.c` touched 200 pages
for 2,650 entries (now a row of sixteen a type that is named, taken when the first is). Where the rest is, in user
cycles of the 7.8 M it was then: the tokens' lines in the front 1.6 M and their copies into the windows 0.7 M; the
rows 0.8 M; the entries of functions, parameters and locals 1.3 M; the types' entries 0.7 M; the declarations'
second value 1.1 M; and 0.9 M in the lexer and the macro table, whose code is the same and whose data shares the
caches with six more bytes a token. The kernel's share is 245 more page faults and 760 KB more of object to write.

**What reads it** (`test-tape`, [the guide](commands/tape.md#test-tape)): the test's own reader, which checks
every form, reference and range of every program's object and stops six programs at lines they mark to read
their frames as a debugger would; `llvm-dwarfdump --verify` on those, on `sqlite3.c`'s object, on c-testsuite's
213 units the path takes and on the 1,181 of `tests/`'s C files it takes, each also compared with its plain
object; and gdb 15 on those programs linked (breakpoints after prologues, `bt`, `finish`, `info locals` in
nested blocks, bit-fields, enums, thread-locals, a `#line`'s file), whose readings are the frozen texts'. Twenty-two
faults planted in the writer one at a time (a frame offset, a line, a block's end, a file's number, a row left out
at a call, at a loop's third expression, at a switch's dispatch, a typedef's name dropped, and so on) each fail the
test, and twenty-seven more planted in what the next paragraph's check added.

**The RAD Debugger's converter** reads it too, and what it makes of it was compared with what it makes of
clang's. `radbin --rdi` (raddebugger `5b0d5f6`, built by clang as `build.sh` builds it) converts a program's
DWARF to RAD's own format, which is what its debugger loads. RAD's four units that need no library's headers
(`radbin`, `raddbg_server`, `radlink`, `metagen`) were each built by clang `-g -O0` and by the path with `-g`,
both programs converted, and the two conversions' dumps compared (`scripts/rad-rdi.sh`, `scripts/rdi-compare.py`
in the record). The converter takes the path's programs without a word. Of clang's 2,742 procedures over the
four units every one is in the path's conversion, with its frame base and, but for two, its type as clang spells
it (those two are defined with another spelling of their type than they are first declared with: clang's entry
has the declaration's, the path's the definition's); each of the 261 objects of the units' own that clang has is
there with the same type; and every one of the 2,463 records and enums that have a name in both has the same
members at the same offsets, as has every record without a name. Before this check 62 of the named ones differed
and 53 nameless ones had no like, each for an anonymous member's members, and 173 names were clang's alone, most
of them typedefs the units only cast to; 70 are now: clang's own name for an array's bound's type, and sixteen
or seventeen names a unit that the intrinsic headers' `nodebug` functions cast to, for which the path writes
nothing as it writes nothing for those functions. The parameters and locals have the same names and types in
2,669 of the procedures. Of the other 73, 56 have a result object that clang returns in place and the converter
lists apart, 13 an object `__typeof__(expression)` declares, and 4 are one function a unit whose declarations
before a `switch`'s first label clang gives no entry. The path's conversions hold more than clang's: it compiles
the static functions nothing calls.

**What it does not have.** Macro information (`-g3`'s `.debug_macro`); columns (every row is column 0);
locations that change (none is needed: every object lives in its frame slot from the function's start, and a
block's entry starts at its first declaration, so an object reads as garbage before its initializer runs, as at
clang's `-O0`); an entry for a function the unit only declares; a function's own types inside its entry (they
are the unit's children; clang's are the function's); a typedef's name on what `__typeof__(expression)`
declares; split DWARF, type units and compressed sections. A unit the path leaves with `-g` is the full
pipeline's (the direct path writes no debug information), so it is compiled twice.

## -S (#3817's step 2)

`-S` of one C file goes to the path as `-c` does, and its text is the object the path made, printed back
(`c_tape_assembly.c`). The path writes bytes and relocations as it goes and keeps nothing a printer could start from:
no records, no symbolic view, which the full pipeline's sink (`assembly_output.c`) prints from. So the driver takes
the finished ELF file in place of writing it (`CTapeRequest.object_sink`, its pieces the image's iovecs), and the
writer reads it back: the sections, the symbols sorted by section and offset, each section's relocations, and the
code through the disassembler, each record encoded again (`x86_encode`) and spelled by the sink's own printer
(`assembly_instruction`) where it gives back its bytes. Whatever an assembler would encode otherwise is printed as
its bytes under a comment that spells it, so the text holds its own check: clang's object of it is the `-c` object,
which `test-tape --assembly` checks for every unit the path writes in `tests/`, c-testsuite, musl, SQLite and Lua
([the driver's guide](commands/driver.md#-s-on-the-tape-path-3817) has the form).

Three things in the path's code are not what a disassembler expects:

- **Switch tables in `.text`.** A dense switch's dispatch (`lea rcx, [rip + 9]; movsxd rax, [rcx + rax * 4]; add rax,
  rcx; jmp rax`) is followed by its table of offsets from itself, so the decoder read the table as instructions and
  came out of step with the code after it: in `sqlite3.c` 709 branches then reached no record's start and were
  printed as bytes. The writer finds the dispatch's sixteen bytes (four byte compares of 64 places a step, then
  `memcmp`), decodes up to each, takes the table's length from the `cmp rax, range` before its `ja`, and prints the
  table as `.long` of each case's label less the table's: 36 tables in `sqlite3.c`, and every branch spelled.
- **Moves between registers in the load direction** (`8B /r`), which the path writes and an assembler doesn't
  choose: GNU as takes `{load}` for them, clang doesn't. They are bytes, under `# {load} mov %rax, %rcx`: 2,487 of
  `sqlite3.c`'s records (2,387 `mov`, 71 `movq`, 29 `movaps`).
- **`81 /r` with an immediate that fits a byte**, which the path writes where GNU as would write `83 /r` (each
  function's `sub $N, %rsp`, its frame's size patched in later): the sink's escaped forms, bytes under `# sub (GNU as
  would encode it otherwise)`, 3,512 records in `sqlite3.c` (2,440 of them `sub`).

Of `sqlite3.c`'s 216,031 records 210,032 are spelled and 5,999 (2.8%) are bytes under their comment; its text is
6.4 MB.

`xchg` between two registers is bytes too: clang puts its AT&T first operand in ModRM.rm where GNU as puts it in
ModRM.reg, so one spelling assembles two ways. A unit whose object has a local and an undefined symbol of one name
(an inline definition beside an external reference of its own name, C99's inline rules) can't be printed, since an
assembler names a symbol by its name alone; that unit leaves to the full pipeline.

**Cost on the 9700X** (2026-12-06, branch 18ac24c9 against main 3866c56d, Release, CPU 2 under the lock;
buster-performance's
[tape-s-3817-2026-12-05](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/tape-s-3817-2026-12-05)).
`-S` by default against `--no-tape -S`, the same compiles in turn, medians of 11 rounds (musl 5), outputs on tmpfs:

| unit | tape path's `-S` | full pipeline's `-S` | |
|---|---|---|---|
| the empty unit | 180 us | 323 us | -44.2% |
| `sqlite3.c` | 53.9 ms | 158.5 ms | -66.0% |
| Lua 5.4.8's 33 units | 55.4 ms | 141.7 ms | -60.9% |
| musl's 1,355 units | 1,190 ms | 1,776 ms | -33.0% |

No unit of the first three left; 291 of musl's left at `-c`'s own rules (236 of them for an operator's precedence
clang questions) and paid the path's attempt and the full pipeline's `-S`, none at the writer's. On the host's btrfs the
outputs' file system came into the times. Where both paths wrote the same names, each tape text, shorter than the full
pipeline's for 31 of Lua's 33 units and for `sqlite3.c`, shortened the file the other had just written
(`object_write_file`'s `ftruncate`), and Lua's `-S` took 150.8 ms a round against 55.4 ms on tmpfs (likely btrfs
writing a shortened file's tail back first); with names of their own, Lua's rounds of both paths still fell in two
modes. The record has all three runs.

`-S` against `-c`, both the path's: the empty unit 172 us against 165 us, `sqlite3.c` 53.4 ms against 14.0 ms, Lua's
units 54.8 ms against 37.3 ms. So the text is most of a large unit's `-S`: a profile of twenty `-S` compiles of
`sqlite3.c` puts about 70% of the samples in printing, and 2.8% in the decoder (`x86_disassemble`). The printing is
the sink's (`assembly_instruction` 18.8%, `assembly_append` 10.3%, the walk itself 7.4%), and 14% is libc's string
functions (`strcmp` 7.9%, `strlen` 4.9%) on spellings that depend on a record's form alone: the AT&T mnemonic's
table of renamed names, the indirect jmp and call, `bnd`, `mov`. It stays per record, as the sink is, since each line
is variable-length text whose spelling depends on the record's form, operands and relocation; finding the switches'
dispatches is AVX-512, and the decoding and the encoder's check run over a section at a time. The spellings that
depend on the form alone could be read from a table built per form, which would serve both paths' `-S`.

A plain `-c` doesn't change: 165,555,759 user instructions at the base and 165,555,791 at the branch for `sqlite3.c`
(medians of five rounds of `measure-compile --runs 3`, each round's spread about 100), 68.5 M cycles at both;
`compile-count.sh`'s instrumented count 23,792,663 and 23,792,662.

## -Wall (#4250)

#4243's second step. A command with a warning option went to the full pipeline before the path was tried, and `-Wall`
is the option most builds carry. The variant that takes it (`c_tape_w.c`; [the guide](commands/tape.md#-wall-4250)
has its rules) is the plain unit with hooks on the generator's cold sides: a name's word in `TapeWall.words`, set where
a binding is made and read where its scope ends, a for statement's condition and step read as the head goes by, and
the few token-level reads a CFG tautology needs beside an operator the generator reduces anyway. It leaves wherever
the full pipeline would print, the rule the plain unit keeps for the warnings on by default. Where it writes a unit,
the object is the plain unit's, byte for byte, so its code is the plain `-c`'s.

| with `-Wall` | the variant writes | differential against the full pipeline |
|---|---|---|
| `tests/` | 654 | 0 differ |
| c-testsuite's programs | 181 | 0 differ |
| musl's `src/` | 1,140 | 0 differ |
| `sqlite3.c` | 1 of 1 | |
| Lua 5.4.8's 33 units | 32 (`ldump.c` leaves for `-Wsizeof-array-decay`, as the plain unit does) | |
| musl's 1,355 units, the build's options | 1,076 | |

Of musl's 279 units it leaves, 246 are #4403's precedence form (`endian.h`'s `__bswap32(__x)+0ULL<<32`), which the
reporting variant takes without `-W` options and not yet with them; 9 hold && inside || (-Wall's
`-Wlogical-op-parentheses`), one a block's object only set, and the rest leave at the plain unit's own rules. Two
(`regcomp.c`, `strsignal.c`) clang is silent for: they assign a name to itself through a macro, which the variant
counts and clang doesn't.

**Cost on the 9700X** (2026-12-08, head 7e70c86d against main e5cd1edc, Release, CPU 2 under the lock;
buster-performance's
[tape-wall-4250-2026-12-08](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/tape-wall-4250-2026-12-08)).
`-Wall -c` by default against `--no-tape -Wall -c`, the same compiles in turn, medians of 11 rounds (musl 5):

| unit | tape path, `-Wall` | full pipeline, `-Wall` | |
|---|---|---|---|
| the empty unit | 192 us | 466 us | -58.9% |
| `sqlite3.c` | 21.0 ms | 144.9 ms | -85.5% |
| Lua 5.4.8's 33 units | 43.7 ms | 123.5 ms | -64.6% |
| musl's 1,355 units | 1,138 ms | 1,907 ms | -40.3% |

`sqlite3.c`'s tape rounds climbed from 16.8 ms to 21 ms through that run while the host's `/home` was nearly full; the
variant against the plain unit, both the path's, by the same harness: `sqlite3.c` 15.94 ms against 14.43 ms (+10.5%),
Lua's units 45.97 ms against 45.10 ms (+1.9%). That is the checks' price: a word read and written per name a binding
or an expression meets, and the tokens beside each logical operator and equality read again.

A plain `-c` doesn't change: 174,196,254 user instructions at the base and 174,196,263 at the head for `sqlite3.c`
(medians of fifteen `measure-compile` runs, each tree's spread about 90), 72-73 M cycles at both. The hooks are
`((void)0)` outside `c_tape_w.c`, and the plain `c_tape.c` object's code is the same at both.

### The options beside -Wall (#4250's slices 2 to 4)

The severity options (`-Werror` and its forms), `-Wextra` and the warning groups (`-WNAME` of a group -Wall or -Wextra
holds, `-Wno-NAME`) go to the -Wall variant too, each family it leaves for turned on as the full pipeline's own policy
turns its warning on (`CTapeRequest.wall_families`; [the guide](commands/tape.md#-wall-4250) has the rules). On the
9700X (2026-12-09, Release, CPU 2 under the lock), the tape path against `--no-tape` with the same options, medians of
11 rounds (musl 5):

| options | empty unit | `sqlite3.c` | Lua's 33 units | musl's units |
|---|---|---|---|---|
| `-Wall -Werror` | 179 / 355 us | 17.3 / 127.2 ms | 39.7 / 129.1 ms | 444 / 1,253 ms (the 1,092 that compile) |
| `-Wall -Wextra` | 257 / 702 us | 16.9 / 129.1 ms | 39.8 / 130.6 ms | 1,911 / 1,910 ms (a tie) |
| `-Wall -Wextra -Wno-unused-parameter -Wno-sign-compare` | 212 / 533 us | 17.1 / 127.2 ms | 39.9 / 129.6 ms | 1,023 / 1,751 ms |

With `-Wall -Wextra` the variant writes 533 of musl's 1,355 units and leaves the rest, most for an unused parameter
(the full pipeline gives `-Wunused-parameter` in 618 of them): each pays the path's attempt and the full pipeline,
which takes what the written ones save. Gaining there needs the path to say -Wextra's warnings where it now leaves,
as the [reporting variant](#what-the-path-says-4403) says one family's.

**Saying an unused parameter (#4647).** The -Wall variant that reports (`c_tape_wr.c`, [the
guide](commands/tape.md#-wall-4250)) compiles a unit the -Wall variant left for an unused parameter again and says it,
and `-Wshift-op-parentheses` too. Its parameter names' places come from the definition's header, which
`tape_cc_header_take` already copies, so the -Wall variant's code doesn't change. On the 9700X (2026-12-09, Release,
CPU 2 under the lock, medians of 11 rounds, musl 5; buster-performance's
[tape-wextra-say-4647-2026-12-09](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/tape-wextra-say-4647-2026-12-09)),
`-Wall -Wextra -c` against `--no-tape`: the empty unit 290 / 687 us, `sqlite3.c` 16.5 / 129.1 ms, Lua's 33 units
37.6 / 127.7 ms, **musl's 1,355 units 1,440 / 1,901 ms** (-24%, the tie before). A plain `-c` of `sqlite3.c` runs
170,720,484 user instructions against the base's 170,720,527 (medians of 15, within each other's ranges). Over musl's
`src/` the differential with `-Wall -Wextra` writes 1,099 units (550 before), and with `-Wall` 1,190 (1,165). What
musl's units still leave for with `-Wall -Wextra` is mostly -Wall's: `-Wunused-but-set-variable` (`libm.h`'s volatile
`y`, 261 of `src/`'s files) before `-Wsign-compare` (96). A plain `-c` doesn't change at any slice (the
plain `c_tape.c` object's functions are the base's; `sqlite3.c`'s user instructions within the rounds' ranges, and CI's
instrumented count -1 at the second slice). Records: buster-performance's
[tape-werror-4250-2026-12-09](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/tape-werror-4250-2026-12-09),
[tape-wextra-4250-2026-12-09](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/tape-wextra-4250-2026-12-09),
[tape-wgroups-4250-2026-12-09](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/tape-wgroups-4250-2026-12-09).

**-Wpedantic and -Wformat=2 (#4648).** They go to the -Wall variant with its checks of what they turn on ([the
guide](commands/tape.md#-wall-4250)); an empty unit's `-Wempty-translation-unit` the -Wall variant that reports says. On
the 9700X (2026-12-09, Release, CPU 2 under the lock, medians of 11 rounds, musl 5; buster-performance's
[tape-wpedantic-4648-2026-12-09](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/tape-wpedantic-4648-2026-12-09)),
the tape path against `--no-tape`:

| options | empty unit | `sqlite3.c` | Lua's 33 units | musl's units |
|---|---|---|---|---|
| `-Wpedantic -Wformat=2` | 332 / 632 us | 21.0 / 114.9 ms | 44.2 / 123.1 ms | 681 / 1,691 ms |
| `-Wall -Wextra -Wpedantic -Wformat=2` | 251 / 346 us | 20.9 / 129.4 ms | 44.3 / 127.5 ms | 1,452 / 1,921 ms |

Two of the first slice's checks were wider than G1 allowed: a zero-length array counted one an empty initializer
completes (`sqlite3.c`'s `sqlite3azCompileOpt`) and glibc's `f_handle[0]` in a system header, where clang is quiet. The
check is now a written size's, and the generator's pedantic checks leave as reportable so that the reporting unit, which
knows each token's file, is quiet in a system header. A plain `-c` of `sqlite3.c` runs 170,715,848 user instructions
against main's 170,720,499 (-4,651): the plain tape unit's functions are main's, and the difference is the preprocessor
unit's inlining around `pp_warning_command`, which the change makes a wrapper of `pp_warning_command_of`.

**A system header's unused statics (#4800).** The file-scope check listed every internal function that isn't `inline`
and every internal object wherever declared, so one such static in a system header — clang 23's `amxfp8intrin.h`
declares four `always_inline` ones nothing calls, in every `<immintrin.h>` unit — left the path for a unit the full
pipeline compiles silently. It now leaves reportable, as the pedantic checks do, and the reporting variant stays
where every declaration of the static is a system header's (its last token's inclusion, kept at the declaration);
a user file's declaration of it leaves as before, for the full pipeline to say. No timing is claimed for it here.

## typeof and `__auto_type` (#4249)

The specifier reader can't read an expression (the engine reads type names, which read specifiers, and nothing
recurses), so a `typeof`'s operand, or an `__auto_type`'s initializer, is typed *before* the specifiers that hold it
are read, and handed to them by its own token (`c_tape_typeof.c`):

- **The type is the engine's**, read in code that isn't kept (`tape_cc_dead_enter`, as `sizeof`'s operand), with
  `TapeCC.unevaluated` raised for a `typeof`'s. No second, type-only reader: the operand's checks are the engine's.
- **The handoff** is `TapeCC.typeofs`, a ring of 16 that keys the `typeof` or `__auto_type` token's window position
  (and the tokens' array, so that a replayed run's positions aren't the window's) to the type and the token after the
  specifier. `tape_cc_refill` moves the positions with the window. `tape_cc_typeof_specifier` takes the type there,
  or a declared name's as before.
- **At statement level** (a declaration at file scope, in a block or in a `for`'s head), the specifier reader leaves
  with one reason (`tape_cc_typeof_wanted`) and the token it left at (`TapeCC.typeof_wanted_at`); `tape_cc_declaration`
  tests for it where its specifiers took the slow reader, whose tokens it holds while they are read (`TapeCC.hold`,
  released before the declarators), and `tape_cc_typeof_retry` (the statement's code, which the engine never calls)
  reads that one ahead and the specifiers again from the declaration's start, until they are read. The declaration's
  own `typeof` or `__auto_type` (past `__extension__`, qualifiers, storage classes, function specifiers, attributes
  and `_Alignas`) is read from the start, its operand with `tape_cc_expr`. Since #4622 a `typeof` inside the specifiers
  is read at its own token too, in the scope of the declaration's start: an enumerator's value
  (`enum { A = sizeof(__typeof__(x + 1)) }`), a member's type, an attribute's argument. What the failed read bound is
  unbound before the specifiers are read again (`tape_cc_typeof_unbind`): the enumerators it read, and the tags of the
  records and enums whose types it made (the reader binds what it read whether or not it left).
- **`__auto_type`'s declarators** (#4622): pointers with their qualifiers (a const pointer among them), and parentheses
  around the name or its pointers, nested, followed by a function's parameters or an array's size as suffixes, several
  of them after one closing parenthesis (`__auto_type *p`, `__auto_type *const p`, `__auto_type (*p)`,
  `__auto_type (p)`, `__auto_type (*f)(void)`, `__auto_type (*row)[3]`, `__auto_type (*(*f))(void)`); the declarator is
  scanned level by level (`tape_cc_auto_type_declarator`), and the type `__auto_type` stands for is the initializer's
  (converted, unqualified) with those layers peeled off, innermost level first, each level's suffixes reversed before
  its pointers (`tape_cc_auto_type_deduce`); the declarator then reads as any, its initialization checked as any. A
  suffix on the name itself (an array there is clang's error) is not read ahead. Several declarators are read ahead in
  turn, and each must give one type (clang's rule). An initializer is typed as an lvalue converted (an array's or a
  function's a pointer) and unqualified, and generated once, after, as any initializer.
- **Its own name** (#4623): while the initializers are read ahead, each declarator's name is bound to a mark
  (`tape_cc_auto_type_mark`, a small stack of the bindings it hid), and the engine leaves where a name resolves to one:
  clang's error for the declarator's own initializer. That is the binding, not the spelling: a statement expression in
  the initializer that declares its own object of the name, and a member of the name, are not the object. Once a
  declarator is deduced (and checked against the others'), its mark is replaced by a dead local of the type it
  declares, so a later declarator's initializer may name it, as clang reads them in turn (#4622); the code is not
  kept, and the real declaration binds the name again when it is read.
- **typeof of type names inside a type name** (`typeof(typeof(int))`): the reader leaves at the inner one, which is read
  and recorded first, and the outer type name read again; a chain is read from its innermost out, with a stack of the
  links waiting (`tape_cc_typeof_type_name`), in declarations and in an expression's casts and `sizeof`.
- **Inside an expression** (a cast's or a compound literal's `(typeof(`, `sizeof(typeof(` and `_Alignof(typeof(`),
  a frame of the engine (`TAPE_OP_PAREN`, token `TAPE_KW_AUTO_TYPE`) reads the operand. At its `)` the type is
  recorded and the engine goes back to the construct's first token, which it reads again with the type known; the
  tokens from there are held while the frame is open (`TapeCC.hold`), so a window that ends inside the operand
  keeps them (`tests/tape/typeof/long-operands.c`). A statement expression's `typeof` or `__auto_type` declaration
  has no frame: past the tokens `tape_cc_typeof_lead` takes before it (whose parentheses a frame's two-bit offset
  cannot hold), every declarator's initializer (or the `typeof` operand) is read ahead whole by
  `tape_cc_typeof_open` and the statement read again from its first token with the type known
  (`tests/tape/typeof/statement-leads.c`, #4622).
- **The common paths don't pay** (G2): a declaration whose specifiers take the slow reader tests one reason, a cast
  and `sizeof(type)` compare the first token of their type name, and the family's functions are `noinline` and
  `cold`. Both matter: a first version that looked ahead of every declaration starting with a storage class or a
  qualifier (some 9,000 of `sqlite3.c`'s) cost +0.49 M instructions, and one whose specifier case the compiler inlined
  into `tape_cc_spec_token` made each call of it save two more registers (+0.39 M).
- **In a parameter's or a `_Generic` association's type** (#4622): the declarator reader leaves at the parameter's
  `typeof` as the specifier reader does at a declaration's, and `tape_cc_declaration` tests for it where its
  declarator left, its tokens held while they are read as the specifiers' are; `tape_cc_typeof_retry_declarator` reads
  that one ahead at its own token and the declarator again, the failed read's staged parameters put back by the
  reader itself (`tape_cc_declarator_complex`'s checkpoint). A `_Generic` association's type is read ahead likewise,
  in the scan that chooses and in the engine's read of each association again (`tape_cc_typeof_generic_type`). A
  parameter's `typeof` naming an earlier parameter leaves: its binding is staged where the read ahead can't reach
  it, and the outer binding it would resolve is clang's wrong object (`tape_cc_typeof_param_named`).
- **What leaves**, with its reason: a `typeof` of an expression after specifiers in a cast but `const`, `volatile`
  and `restrict` (`(const typeof(e))` is read ahead since #4622, as many qualifiers as the frame's four offset bits
  hold from the construct's first token (two in a cast were the two bits' limit, and one in `sizeof`; the four bits
  take two in `sizeof` and `_Alignof` too); `tape_cc_typeof_qualified`, reached by one bitwise test of the type name's
  first two tokens), inside a `typeof`'s type name in an
  expression's frame (`(typeof(typeof(e)*))`), or inside a declaration's specifiers whose record or enum was declared
  before its definition (its tag isn't the failed read's to unbind); `__auto_type` without an initializer, after
  `_Atomic` (#4246), with a nullability qualifier (which the path doesn't read anywhere), or whose later
  declarator's initializer names an earlier one, or with more than one declarator in a statement expression; a
  comma operator in a frame's `typeof` operand; and clang's errors: a bit-field's `typeof` or `__auto_type`, an
  `__auto_type` object named
  in its own initializer, declarators that deduce other types, a pointer declarator over an initializer that isn't a
  pointer, a `typeof` type name whose pointer is const itself (a handle can't say so), and a `mode` or `vector_size`
  attribute on an `__auto_type`, among its specifiers or on its declarator (`spec.auto_type`, #4866: the deduced type
  had taken the mode as an ordinary `int`'s).
- **Variably modified operands.** Clang evaluates a `typeof` operand of a variably modified type; the full pipeline
  drops its effects (#4296). Since #4244 the path has a block's own variable length arrays, so an operand read ahead
  whose type is one, or a pointer to one (`tape_cc_typeof_variable`), leaves the unit, as does an `__auto_type` that
  would deduce one and a `typeof` of such a type name: the path never generates an operand, and evaluating one there is
  work for when it should take them (`typeof(*(i++, &a))`, #4296's reproducer, is `test-tape`'s refusal).

## What the path says (#4403)

#3817's step 1 made the path leave every unit the full pipeline prints anything for, and so a unit with one warning
is compiled twice: read by the path as far as the warning, then by the full pipeline. musl's build is where that
shows. Of its 1,355 units the path left 291, and 236 of those for one
expression of one header, `include/endian.h`'s `__bswap32(__x)+0ULL<<32` (`-Wshift-op-parentheses`), which every
unit that includes `<endian.h>` gets; the build's own lines took 0.999 s at main `86ddcaf3b` and the same lines under `-w` 0.686 s
([the research's record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/one-thread-gbs-3743-2026-12-07)).
Step 4 of #3817 is the path's own diagnostics, and this is its first slice: the path says that family itself.

**A unit of its own.** The warning's text is clang's: the file's name as clang spells it, the line and column, the
line of source, the two ranges and the caret under it, the note with its two insertions, the include stack before,
the count after. None of that is anything the path's tokens have: a token is a kind and a word of data. So the
places are kept by a fourth compile of the unit, `c_tape_r.c` (`BUSTER_TAPE_REPORT`), as `-g`'s lines are kept by
the second: the plain unit has none of the hooks, and a compile with nothing to say runs it alone. Where the plain
unit leaves for a shift's warning and nothing else (`Tape.bail_reportable`), the driver runs the reporting unit over
the whole file; it says the warnings, goes on where the plain unit left, and writes the object the plain unit
writes under `-w`. What it can't say exactly it leaves, and the unit is the full pipeline's as before, so the
command's output never depends on which of the three wrote the object.

**Places.** The front's lexer already keeps a record a block of 64 bytes with the bits of the tokens that start in
it. The reporting front makes each raw segment's places from those records, a compress a block
(`front_report_places`), copies them beside the tokens a segment's resolution copies to the tape (sixteen a store),
and gives every other token of the tape no place: a macro's expansion's, a directive's. A token's inclusion is the
file's entry (`TapeInclusion`: its text, its name, the `#include` whose `#` entered it), and an inclusion stops being
exact at a `#line` or a pragma that makes it a system header's. The segments lexed straight into the tape
(#3743's direct path for a segment without a macro) are off in this unit, as in `-g`'s, since they have no records'
pass behind them; and it never pipes, the pipe's windows carrying no places.

**The look.** The generator has no tree: an operand is a value and the shape of its last operator
(`TapeCC.last`), which is what tells it that a shift's operand is a `+` or a `-`, and nothing says where that
operand began. Rather than have every value carry its extent, the reporting generator only counts
(`tape_report_pending`: how many operands, of how many `>>`, how many right ones), and at the full expression's end
the tokens, which the window keeps from the expression's first, are read again (`tape_report_expression`): each
bracket's partner, which `+ - * &` are binary (the token before ends an operand; a parenthesis that closes a type's
name, by the generator's own rule for a cast, doesn't), and for each shift its two operands' extents and their
roots, the last binary operator of the lowest precedence at the shift's depth. That is the rule clang applies to its
tree, read from the tokens. The shifts are said in the order clang builds them, each when its right operand is
complete, the left operand first. The look and the count don't read each other: where they disagree the unit
leaves. So do a brace in the expression, a keyword that is not `sizeof`, `_Alignof` or a type's, and a range that
is not one line of plain text in one exact file.

**Why this part is a token at a time.** The look runs for the full expressions that have a warning to say, one a
unit in musl's build (the same expression of `endian.h`), a few dozen tokens each, and its work is a bracket
stack and two walks from each shift; the snippet is one line. The places, which every token of the reporting unit
pays for, are made a block at a time.

**The layout** is the full pipeline's (`pp_diagnostic_snippet`) for the case the variant takes: one line, bytes
of plain ASCII and tabs (a tab to the next stop of eight, counted from the tab before), the gutter as wide as the
line's number sixteen lines on needs, `~` under each range without the blanks at its ends, the caret over them, and
under an insertion's column its text.

**Measured** on the 9700X, Release for `znver5`, one CPU, whole processes, the branch's base (`ed4b2de1c`) and its
head built side by side and run in turn
([the record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/tape-reports-4403-2026-12-07)):

| | the base | this change |
| --- | ---: | ---: |
| musl's 1,355 units by the build's own lines | 935.2 and 936.6 ms | **752.4 and 749.8 ms** |
| their user instructions | 6,294.5 M | 4,925.8 M |
| units of them left to the full pipeline | 272 | 104 |
| the same lines under `-w` | 615.7 and 616.4 ms | 611.3 and 609.3 ms |
| their user instructions | 3,542.87 M | 3,542.85 M |
| `sqlite3.c` | 13.91 and 13.79 ms | 13.73 and 13.79 ms |
| its user instructions | 166,042,111 and 166,042,100 | 166,042,206 and 166,042,209 |
| Lua's 34 units | 36.72 and 36.89 ms | 36.75 and 36.66 ms |
| their user instructions | 309,949,358 and 309,949,911 | 309,950,472 and 309,949,622 |
| 100 empty units | 15.12 and 15.51 ms | 15.20 and 15.28 ms |

(Each pair is two turns, base and head alternating; a time is the median of 10 runs of musl's lists and of 20 of
the others.) The 168 units the path newly writes are the ones whose only warning was the shift's, and musl's build
by its own lines is a fifth faster for them. Each is still compiled twice, by the plain unit as far as the warning
and then whole by the reporting one: that, and the 9 units more that leave for another warning, is what separates
751 ms from `-w`'s 610 ms (the two were not measured apart). A compile with nothing to say is the plain unit's, whose instructions
moved by a hundred in 166 million on `sqlite3.c` (the one word, `Tape.bail_reportable`, and the entry's read of
it); its user cycles read 71.5 to 71.9 M at the base and 71.9 to 72.2 M at the head in these two builds, which is
inside what one placement of the code moves them.

**With `-g` (#4613).** A seventh compile, `c_tape_rg.c` (`BUSTER_TAPE_REPORT` and `BUSTER_TAPE_DWARF` both set),
is the reporting unit with debug information: the places front and the `-g` front in one unit, the look at a full
expression's end and the DWARF writer in one generator, no lane's cache and no pipe as in the reporting unit. The
driver runs it where the `-g` unit (`c_tape_g.c`) left a unit reportable, in place of the reporting unit: a plain
`-c -g`, an `-S -g` of one file and each unit of a `-c -g` of several files, writing the `-g` unit's object under
`-w`. A `-Wall` command with `-g` reaches neither unit (the gate leaves it whole to the full pipeline), and a
link with `-g` stays the full pipeline's, so those ask for neither. The cost is one more compile of the unit in
every build, as `c_tape_wr.c`'s was; a compile that runs no variant pays none of it.

**What is next.** The other families musl's and Lua's units leave for (the bail log's reasons, in the record), the
units of a command with several files (`check_units_tape`), a `-Wall` command's `-g`, a macro's expansion's notes, a range over
several lines, and the `-W` options (#4250), each its own step of #3817's step 4.

## Where the cycles go

The fused compile at the PR's `32a59149`, 31 compiles in a process: **76.6 M cycles, 203.5 M instructions, 852 K
mispredicted branches**, 790 K first-level data-cache read misses, 21.1 M cycles with nothing coming from the front
end. That is 107 cycles, 284 instructions and 1.19 mispredictions for each of the stream's tokens. The front has 51.6%
of the profile and the generator 46.1%. (This section's readings are that build's unless a line says otherwise. The
head, after the generator's last round and the identifier table's new size, is at 71.7 M cycles, 196.8 M
instructions and 785 K mispredictions.)

**It is bound by mispredicted branches and by instructions, in that order of surprise.**

- *A profile-guided build runs 10% fewer instructions in the same cycles.* The harness built with a profile of this
  very compile: 182.9 M instructions for 203.8 M, 76.95 M cycles for 77.06 M, and 910 K mispredictions for 861 K.
  Seven builds of the generator alone (`-O1` to `-O3`, `-Os`, `-Oz`, an inline threshold, a profile) fit
  **cycles = 0.27 x instructions + 30 x mispredictions** within 1.5 M each: of its 35 M cycles, 21 M are instructions
  at an IPC near 3.75 and 14 M are mispredictions at about 30 cycles each. In the fused run the cycles without ops
  from the front end are the mispredictions times 25.
- *The mispredictions are everywhere.* By stage: the front 42%, the generator 56%. By function: `tape_cc_expr`
  14.8%, `front_lex_text` 14.6%, `tape_cc_function` 7.7%, the front's refill 5.4%, `tape_cc_call` 4.9%, the
  emitter's `tape_x_rm` 3.7%, then thirty functions under 3.5% each. By source line no line has 3%: the generator's
  top hundred lines hold 243 K of its 460 K, and its indirect jumps (the dispatches) are 178 K, 0.25 a token, close
  to the dispatch experiment's floor. The rest are tests of a value's kind, a type's class, a member's slot, a loop
  that reduces operators until a parenthesis: data that follows no pattern.
- *It is not the data side.* For the generator: 152 K fills from the second-level cache or beyond a compile, 34 K
  first-level TLB misses, 218 K failed store forwards, no stall on a full reorder buffer. Of its dispatch slots 54%
  had no op from the front end, 25% retired, 4.8% waited on the back end. Its executed code is 1,707 lines of 64
  bytes, 95% of the instructions in 32 KB of them.
- *A name's lookup costs 11 cycles and its rare cases as much again.* `lookbench.c` replays the stream's 249,223
  names against the table: the lookup alone 11.1 cycles a name with no misprediction; with its results stored 12.2;
  with a block of the source read every four names 13.4; with the two branches the lexer has (a name longer than 16
  bytes, 4.9% of them; a name outside its hash's pair of slots, 3.5%) 20.6 cycles and 26 K mispredictions. Moving the
  rare cases to a list handled after the loop was no better (22.0): their work, not only their branches, costs.

**What the stream is made of** (sqlite3.c's 716,157 tokens):

- 5,422 statements `((void)(0));`, the expanded asserts: 48,798 tokens, 6.8% of the stream, and no code. The
  generator now passes one by a 64-bit compare of eight kinds; that was 1.4% of its cycles, because such a statement
  was already predicted well.
- 8,041 macro calls whose bodies use no parameter carry 51,035 argument tokens, 7.4% of the text's raw tokens: lexed,
  looked up and thrown away.
- File-scope declarations without a body are 104,640 tokens, 14.6%, most of them libc's and never used. The 3,727
  function prototypes among them are 62,386 tokens, and 31,032 of those (4.3% of the stream) are in a prototype
  whose tokens, but for the name declared, are an earlier one's: `<math.h>`'s 86 `extern double NAME (double __x)`
  and their like for each floating type.
- By statement shape (identifiers and numbers as one kind each): 10 shapes cover 16.0% of the tokens, 25 cover
  24.0%, 100 cover 37.2%, 500 cover 52.3%. A table of shapes is not a way out: the common ones are the cheap ones.
- The stream's 249,223 names are 11,283 distinct; 50 of them are 46.7% of the occurrences, 1,000 are 81.7%.

**The kernel** has 4.84 M cycles of a product compile (0.88 ms of 15.2): clearing pages 20%, the source's mapping
about 10%, the 158 headers' opens, reads and closes about 15% (611 `openat` calls, 440 of them the search's misses),
the object's write, the process's start and end. The direct path's is 7.2 to 8.5 M.

### The second round (#3747)

Each change against the one before it, the fused harness, 30 whole processes and 31 compiles in a process, twice in
turn:

| at | change | instructions | user cycles | mispredicted | a process |
| --- | --- | ---: | ---: | ---: | ---: |
| main `7b0a94fe0` | | 197.01 M | 71.94 M | 791 K | 13.90 ms |
| `794005894` | the comments' mask by one subtraction for six shift-and-xor steps | 195.02 M | 71.2 M | 790 K | 13.89 ms |
| `c923ff2c6` | a skipped block without a mark moves two carries (19,926 of 55,315 skipped blocks) | 193.72 M | 70.8 M | 797 K | 13.78 ms |
| `12dec8d2a` | plans made by the engine for bodies that invoke macros and paste | 168.08 M | 66.2 M | 787 K | 12.96 ms |
| `a27831775` | the engine reads an invocation's frame in place | 168.06 M | 66.2 M | 786 K | 12.9 ms |
| `c8538956d` | a paste that makes a name asks the identifier table | 166.38 M | 65.7 M | 787 K | 12.85 ms |

The plans took the names the engine meets from 18,780 to 5,315 a compile: 3,783 uses of 313 plans, 108 uses left to
the engine. `dbb217d5a`, between the second and third rows, is three corrections to the kept expansions (a name a
trial read and lost to a `##`; a `_Pragma` in a trial; a `_Pragma` that pops a macro's definition), found while
reading the engine for the plans; each gave wrong tokens before.

At `12dec8d2a` the front has 47.5% of the profile and the generator 49.8%: `front_lex_text` 19.7%, `tape_cc_expr`
13.9%, `tape_cc_function` 7.3%, `front_skip` 4.3%, `tape_cc_call` 3.7%, the line lexer 3.2%, the front's refill
3.1%, `front_segment` 3.1%, then nothing above 2.6%.

**The compile waits for its own code.** The front end's counters for a compile at that build (user mode):

- 213.2 M ops dispatched from the op cache and 21.9 M from the decoder, for 157.7 M retired: a third of what is
  dispatched is thrown away after a misprediction.
- The op queue is empty in 18.7 M of the 66.2 M cycles. Of the dispatch slots 41% had no op from the front end and
  14% waited on the back end.
- 778 K mispredicted branches: 204 K indirect jumps (27% of the 744 K executed), 487 K taken conditional branches,
  449 returns.
- 6.0 M misses of the first-level instruction cache's tags, 1.6 M fills from the second-level cache; 7.5 M misses
  of the op cache in 52.7 M accesses. Three quarters of the fills are the generator's: `tape_cc_expr` 20.1%,
  `tape_cc_function` 13.0%, `tape_cc_call` 5.0%.
- The code the cycles are in, by lines of 64 bytes: half of the generator's samples are on 74 lines, 90% on 430
  (27.5 KB), 95% on 599 (38 KB), 99% on 959 (61 KB) of 1,271 touched; the front's 90% on 274 (17.5 KB), 99% on 606
  (39 KB). The instruction cache is 32 KB. The generator's hot code does not fit it and has no small kernel that
  would: `tape_cc_expr`, 8.1 KB with 104 hot lines, takes 320 K fills a compile, its lines put out between two
  visits by the functions it calls.

No way of building the same source makes that smaller where it counts: `-O2` 66.8 M cycles for `-O3`'s 66.2 M, `-Os`
68.9 M, an inline threshold of 100, 50 and 500 (the default is 225) 66.4 M, 67.1 M and 66.4 M,
`-fno-inline-functions` 79.0 M; the emitters out of line (`tape_x_rr` 67.3 M, `tape_x_rb` 66.4 M, `tape_x_rm`
66.1 M, all three 66.3 M against 66.2 M).

**That reading was half wrong.** This section first concluded that the generator waits for code that does not fit
the instruction cache, and that a generator of half the size would be the remedy. The profile-guided builds measured
after it say otherwise: 9% fewer instructions (151.6 M), 0.95 M **more** fills (2.55 M), 55 K more mispredictions,
and the same cycles (66.1 to 66.2 M for 65.6 to 65.7 M). The instructions it saved paid for the fills, at about two
cycles a fill: the fills are 3 M cycles of the generator's 33 M, not the bulk of them. What the generator is bound
by is the count of its instructions and of its mispredictions, and [its own round](#the-generators-round-3749) measured
what each is worth. [A later study](tape-supply.md) measured the supply itself and puts the fills lower still: with
the path's hot code laid out by a trace of a compile, a third of the fills and of the taken branches and a tenth of
the op-cache misses go, and no cycle goes with them. A fill behind a predicted branch costs nothing that a compile
shows.

### The generator's round (#3749)

The owner asked for the generator rebuilt around tables. The first generator is the oracle: the objects of 1,260
units (the repository's `tests`, c-testsuite, the path's own programs and `sqlite3.c`), each compiled for PIC and
without, 2,518 objects, are the same bytes after every change. The generator alone on `sqlite3.c`'s token stream,
counted under callgrind (a build for haswell: valgrind has no AVX-512), started at 72.3 M instructions, 101 a token.

| at | change | generator's instructions | the compile's | user cycles | mispredicted | a compile of 31 |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| main `acb962e33` | | 72.31 M | 166.38 M | 65.50 to 65.65 M | 787 K | 12.47 ms |
| `592844352` | a local's load is its class's row of opcodes (to a register, as a dereferenced pointer, into a call's register, widened); a free register by two bit scans; the emitter steps past its optional bytes where it branched over them | 68.43 M | 162.29 M | 64.65 to 64.73 M | 777 K | 12.30 ms |
| `4d6d00b3e` | a plain store's one or two instructions; every token pair's case by vectors at a refill | 66.62 M | 160.97 M | 64.17 to 64.25 M | 770 K | 12.22 ms |

**Pairs by vectors.** The expression loop's operand state jumps on a token with the one after it (an identifier or a
small constant with each of fourteen followers). It looked the two kinds up in three tables before the jump could
resolve. `tape_cc_pairs_of` now classes a whole window at each refill, 64 tokens a step: the two tables are a
`vpermi2b` each over their 128 entries, the identifiers and constants a compare that masks an add; the loop jumps on
the byte it loads.

**What an instruction and a misprediction are worth.** Between the first and last rows 5.41 M instructions and
17.7 K mispredictions went and 1.4 M cycles with them. Builds that move both together cannot price them apart: this
page first read them as 0.26 cycles an instruction and 18 a misprediction, a pair that accounts for 25 M of the
generator's 32 M cycles. [The same statements compiled in another order](tape-columns.md#order-without-stamps) move
the mispredictions alone, and price one at 46 to 52 cycles and an instruction at about 0.17, which do add up: the
generator's 66.6 M instructions are about 11 M of its cycles and its mispredictions (420 K when it runs alone on the
stream; two thirds of the compile's by the branch records below) some 20 M. Neither is one price, though. An
instruction added to a straight line can cost nothing, and so can a misprediction taken out of a test: the
paragraph on selects below has 21.5 K of them gone for 2 M instructions more and the same cycles. The mispredictions
that cost are the dispatch jumps'.

**The instructions have no center.** By source line over the whole stream, the largest is `tape_cc_peek`'s load,
2.8 M (4%), then a type's class, 2.2 M on two lines, a closing parenthesis where the loop inlines it, 1.3 M, the
emitter's word, 1.0 M, and after them no line above 0.8 M among some 3,400 that run. A statement costs what its layers do: `x = 5;` 415 instructions (456 at the start), `x = y;` 461
(554), `x = p->a;` 587 (770), `p->a = 0;` 565 (683), `g(p, x);` 767 (888), `if (x == 5) y = 1;` 961 (1,019). Each
layer (the statement loop, the expression's entry and exit, the operator stack, a reduction, a store, the emitter)
is 15 to 55 of them, and a table for one layer saves a part of that layer. One table made things worse: the sizes
of `tape_x_alu_mi`'s immediate forms as a table took the function out of line and lost what the compiler folds for
each caller's constant operation.

**The mispredictions are the tokens'.** `perf record -j any` on `branch-misses` gives the mispredicted branch itself
(the record's `misses2.sh`). The generator has 67% of the compile's mispredictions and the front 31%. Three
indirect jumps have 32%: the operand state's switch on a pair 16.4% (about 126 K for 322 K dispatches), the
statement's switch on its first token 10.5% (81 K, most of its turns), the operator state's switch 5.5%; then
`tape_cc_load_into`'s test of the operand's kind 3.0%, the reduction's switch 2.5%, the member table's compare
1.9% and its growth 1.6%, the statement end's switch 1.8%, a specifier's switch 1.4%, a scope's undo 1.1%. Two
attempts to have them predicted, each built and measured:

- *The statement's shape in the branch history.* Before a statement, the kinds of its first tokens (to its `;`, `{`
  or `}`) hashed to one of 256 jump targets five bytes apart, one indirect jump there and on, so that the jumps
  after it have a history that names the shape. The new jump takes 13.2% of the mispredictions, more than the statement's
  switch did, and the jumps after it are mispredicted hardly less: the statement's switch from 1.13% of the branch
  records to 0.91%, the operand's from 1.76% to 1.54%. 816 K mispredictions for 770 K, 68.2 M cycles for 64.2 M.
- *Compare trees for jump tables* (`-fno-jump-tables`): 815 K mispredictions, 65.2 M cycles.

So the predictor is not failing at something it could learn; the next token is news. What the statements are, in
`sqlite3.c`'s 568,641 tokens inside function bodies (the other 147,517 are at file scope): 77,407 pieces to a `;`,
`{` or `}` outside parentheses, of 10,894 shapes by their kinds. The 16 commonest shapes are 46% of the pieces and
24% of the tokens, 64 are 64% and 36%, 256 are 74% and 48%, 4,096 are 90% and 81%: the frequent statements are the
short ones (`}` alone is 15,661 pieces; `((void)(0));`, which the statement loop already takes by one compare,
5,422).

**One jump a statement was built, and did not pay.** With the predictor ruled out, fewer decisions were the way
left: one jump a statement on its whole shape, to code that knows every token of it. The owner's go-ahead was taken
as far as a measurement (the record's `shapes.patch`; not in the tree). Every piece of a window was looked up at
its refill (the ends by a compare and a `vpcompressd`, a piece's kinds as a 16-byte key, a CRC, a two-way bucket, no
jump in it), the shape written beside the piece's first token, and the statement loop jumped on that byte. A shape's
code pushed the operands and called what the expression loop would have called, without its jumps. 25 shapes
(assignments of simple operands such as `i = n ;`, `i -> i = i ;`, `i = i -> i . i ;`, and `i ++ ;`) took 7,337
of the 79,621 pieces, and the 2,518 objects stayed the same bytes.

| | user cycles | instructions | mispredicted |
| --- | ---: | ---: | ---: |
| `4d6d00b3e` | 64.57 to 64.77 M | 160.97 M | 770.2 to 770.5 K |
| with the shapes | 66.15 M | 166.20 M | 770.4 to 771.1 K |

The mispredictions did not move: the operand switch went from 16.4% of them to 14.9% and the statement's jump from
10.5% to 10.9%. **The jumps inside the commonest statements were already predicted; what is mispredicted is in the
statements a table of shapes does not hold.** And the lookup costs more than the shapes save: 42 instructions a
piece over the stream's 90,796 pieces, where a shape's code saves about 100 for each statement it takes. Those 7,337
statements cost 1 M cycles in all, less than the lookup's 1.5 M; with every family the census suggests (returns,
conditions, calls, declarations, some 24 K statements) and code that emits each directly, the saving is at best
2 M cycles against a lookup of 0.75 to 1.5 M.

**Selects for the tests that follow no pattern: built, and worth nothing.** After the columns' price of a
misprediction, the conditional branches the records name looked like 4 M cycles: `tape_cc_load_into`'s test for a
local (3.0% of the compile's mispredictions; the kind of an argument is news each time), the member table's "found
yet?" (1.9%) and the rehash at its growth (1.7%), a scope's undo loop (1.1%), and in the lexer a name longer than 16
bytes (3.3%) and the token copy's last turn (1.4%). Each was made a select or an unrolled masked step (the record's
`selects.patch`; not in the tree), with the objects unchanged, and timed at eight placements of the code, 16
readings a build:

| | user cycles, mean (least to most) | instructions | mispredicted |
| --- | ---: | ---: | ---: |
| `4d6d00b3e`, in each of the three sweeps | 64.38 to 64.44 M (64.04 to 65.10) | 160.97 M | 771.6 K |
| the load's memory operand and its constant both made and one kept; the member in either of two slots; four masked undo steps | 64.49 M (64.30 to 65.10) | 166.00 M | 750.9 K |
| the lean forms: one line for a local and a register's operand, two masked undo steps, the rehash by a compress, the copy 64 tokens a step | 64.42 M (64.09 to 65.02) | 163.01 M | 750.1 K |
| the lean forms but the copy's, and the long name's compare for every name | 66.12 M (65.86 to 66.41) | 168.30 M | 746.0 K |

21.5 K mispredictions fewer, 2.0 M instructions more, and the cycles where they were. These tests resolve at once
from values already in registers, with a few instructions of wrong path behind them; a miss of theirs costs a
fraction of what a dispatch jump's does, and the selects' instructions, which run beside the rest, cost a fraction
of the average too. The lexer's long names are the other lesson: its name loop runs for 284,270 names a `sqlite3.c`,
and the compare for each came to 19 instructions more (5.3 M), which cost 1.7 M cycles, for a jump the records give
26 K misses. (This page first said "about a million names, five or six instructions each", from the instructions
alone; the front's own counter has the names.) And one placement says nothing at this size: a build's cycles span 1%
over eight offsets of the same code, and two builds of these changes read 0.13 M better and 0.36 M worse than the
base at the default one, both within 0.1 M of it over the eight.


**The next handler a handler ahead** is the one change of these that pays, and it is in the tree. A state of the
expression loop jumped on a case it loaded after the handler before had finished, and then on that case's address:
two loads between the jump's fetch and the moment the processor can tell it guessed wrong. A handler that knows as
it starts which token it will stop at (nearly all do) loads the next handler's address then, from a table of labels,
and jumps there from a register when it is done; the two switches stay as the way round for the rest. Three sweeps
of eight placements, 16 readings a build:

| | user cycles, mean (the three sweeps) | instructions | mispredicted |
| --- | ---: | ---: | ---: |
| main (`4d6d00b3e`'s tape sources) | 64.34, 64.39, 64.35 M | 160.97 M | 771.5 K |
| the expression loop's handlers ahead (`c62f0a949`) | 63.95, 64.01, 63.97 M | 161.36 M | 776.0 K |
| and the statement loop's | 64.04 M | 162.14 M | 776.1 K |

0.38 M cycles less, 0.6%, at every one of the three: about two cycles for each of the two states' 170 K misses,
where the dispatch experiment's small handlers had six. The statement loop's jump the same way (its next
statement's address loaded before what ends the statement runs) added 0.8 M instructions and nothing else, and is
not kept.

**The lexer, measured again.** `front_lex_text` is 20.4% of the compile at main, 13.1 M cycles, and what this page
put at 4 to 6 M inside it is not there. Its lookup of a name is 3.8 M in all: 284,270 names at 13 cycles, some 45
instructions each. The rest is the blocks' work with no line above 2.3% of the function. By the profile's lines
the table's items come to: the token copies, 0.34 M in all (what tokens written straight into the window could
save, at most); a long name's second compare and its jump, 0.5 M in all (what 24 bytes of a name in its slot could
save, at most, before the wider compare it needs for every name). One more thing was built for the names, since the
identifier table of this unit is 2 MB and past the second-level cache: a batch of 32 names hashed first and each
one's line asked for before the first compare. 9.3 M instructions more, 15.6 K mispredictions more, and 0.8 M
cycles more over eight placements: the lookups were not waiting on memory, they are their instructions. Not kept.

### Skipped groups, passed without being followed (#3743)

The scan of a skipped group followed every block of it: 55,315 blocks of `sqlite3.c`, 3.48 MB, 2.9 M cycles, 24,203
of them through every mask, because any block may open a comment and a directive inside a comment is none. The
rounds above made a block cheaper one way at a time and put what was left at 0.3 M. It was 1.2 M, by not following
the text:

- **A mark.** Three things can start a directive or hide the rest of the group from the scan: a `#`, a `%:`, and
  (with raw strings) an `R"`. With no comment open the scan looks for the next of them and for nothing else, three
  compares a block. 48,495 of the 55,315 blocks have none.
- **The state, read backwards.** At a mark the scan must know whether its line is a line and whether a comment is
  open there, and the bytes before the line say so without the ones before them. No comment is open after a `*/`,
  *whatever came before it*: one was open and ended there, or none was and none is, and a literal or a line comment
  that held the `*/` ends with its line. So the nearest comment edge before the line decides, found by a scan back
  from it; and the line's newline ends a line unless a backslash is before it. A `/*` nearest may open a comment or
  sit in a literal: the question moves to that `/*`'s own line, and the masks read on from there. What the pairs'
  masks cannot see says nothing (a `/` before a backslash, since a splice may put a `*` after it; `/*/`; a `*/`
  whose `*` is a line's first byte after a splice), and then the scan follows the stretch from its start as it did
  before.

On `sqlite3.c` 2,258 stretches settle and 19 don't; the masks follow 8,476 blocks and 46,376 are passed. Eight
placements, 16 readings a build:

| | user cycles, mean (least to most) | instructions | mispredicted |
| --- | ---: | ---: | ---: |
| main (`dc92d31ae`'s tape sources) | 64.125 M (63.84 to 65.41) | 161.361 M | 774.6 K |
| the quiet stretches, and the directive lines below (`9eb915459`) | 62.869 M (62.47 to 63.71) | 157.334 M | 757.9 K |

**1.26 M cycles less, 2.0%**; the stretches alone, in a sweep of their own, 1.21 M (64.470 to 63.256 M). The
directive lines are 0.38 M of the instructions: `#endif /* NAME */` and its like end without the line's lexer, and
`#undef NAME` reads its name as `#ifdef` does, 1,037 calls of that lexer fewer. `front_skip` is 2.4% of the compile
after it, 1.5 M cycles, where it was 4.6%.

**Two misses of the scan as it was** came out of the fuzzer written for the stretches (skipped groups whose
stretches open, hold and end comments before lines that are directives or are not; clang's tokens decide). Both
are a block's last byte and the next block's first: a `/` before a line splice and a `*`, a comment's opening that
neither block's masks saw, so that an `#else` inside the comment was read (tokens that are not clang's, and no
refusal); and an `R` at the end of a block with no other mark, before a quote, a raw string's start that went
unseen. Both are fixed and are `test-tape` refusals now. The fuzzer was itself tried on 22 faults planted in the
new checks: it found 12 of them in 500 units, 89 directed units find the rest but one, and that one no input can
show (a stretch that never settles is only slower).

Built after it and not kept, each with the tokens unchanged:

- **A directive read at its mark**, when its line's start is known and the line has no backslash and leaves no
  comment open, so that the scan goes on from the next line and the masks follow 1,504 blocks instead of 8,476:
  0.18 M instructions fewer and the same cycles. The state's proof for each directive costs what the masks' block
  did.
- **The directive lines' byte loops as 64-byte runs** (a `#define`'s name and body, the white space between, an
  `#ifdef`'s name) **and a directive's name looked up whole** (sixteen bytes against the one name its first eight
  hash to, where a chain of lengths and compares was): 0.98 M instructions and **23.3 K mispredictions fewer, and
  the cycles the same** over eight placements (62.946 M before, 62.982 M after). A short loop's exit, guessed wrong,
  has a few instructions of wrong path behind it and the right ones already fetched: the same finding as the
  selects' above, in the front this time. Counting mispredictions says where a predictor fails, not what it costs.

## Small units: Lua and musl (#3743)

`sqlite3.c` is one unit of 9.5 MB. A comparison of tcc, clang, gcc and buster on Lua 5.4.8's 33 units and musl's
1,355 (a process a unit, one core of the 9700X) read the path **behind the direct path and behind tcc** on both:
Lua tcc 61.5 ms, direct 72 ms, `--tape` 93 to 99 ms; musl tcc 0.92 s, direct 1.45 to 1.52 s, `--tape` 1.95 to
1.97 s. [The record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/tape-path-3743-2026-11-29/small-units)
has every run; what it found:

- **The path left most of the units, and a unit it leaves is compiled again** by the direct path, and by the full
  pipeline where that leaves it too. Of Lua's 33 it left 21: 20 for `visibility("internal")`, which clang writes as
  hidden, and one for `(__extension__ (lua_CFunction)(p))`, read as a cast's type name. Of musl's 1,355 it left
  946: 535 for inline assembly (the `static inline` system calls and atomics of its headers), 283 for a `long
  double` or complex argument, 76 for `typeof`, 52 for a dozen other things.
- **A process's start is not the cause**: an empty unit is 0.32 ms by the path, 0.23 ms by the direct path and
  0.38 ms by tcc. Nor are huge pages: with them off for the processes the lists read the same.
- **Where it did take a unit it was ahead of tcc and behind the direct path**, on 56% more instructions: 11% of its
  user cycles on musl were a `memmem` for `??` over every file entered under `-std=c99`, and about a third the 414
  predefined macros, defined for every unit at some 300 cycles each where the direct path's take 50.
- **An empty unit took 213 page faults, 126 of them two instructions'**: the identifiers' first table, 64 pages,
  each read by a name's lookup (the zero page) and then written by its insert, the keywords' and the predefined
  macros' 700 names reaching every page.

Four changes: `internal` is `hidden`, and `__extension__` after a parenthesis starts an expression; the trigraph
check reads 64 bytes at a step; **labels' addresses and computed gotos** (`&&name` in a static table is a
relocation against `.text` whose addend the function's end fills in, in code a `lea` whose field is a link of the
label's chain as a forward jump's is, and `goto *` takes the whole expression after it), which Lua's interpreter
loop is written with; and the identifiers' first table is populated by one `MADV_POPULATE_WRITE`. With them:

| | tcc | the direct path | the tape path before | now |
| --- | ---: | ---: | ---: | ---: |
| Lua's 33 units | 61.7 to 62.9 ms | 57.4 to 59.9 ms | 76.5 to 78.8 ms (12 units its own) | **41.3 to 41.8 ms** (all 33) |
| user cycles | 267 M | 211 M | 299 M | 158 M |
| the kernel's cycles | 67 M | 88 to 98 M | 111 to 116 M | 55 to 57 M |
| the 409 musl units the path takes | 218.5 to 222.3 ms | 164.0 to 176.1 ms | 177.2 to 179.3 ms | **160.8 to 161.9 ms** |
| all of musl's 1,355 | 0.920 to 0.925 s | 1.215 to 1.227 s | 1.777 s (in a hold where tcc read 0.957 s) | 1.561 to 1.566 s |
| an empty unit | 0.379 ms, 169 faults | 0.225 ms, 104 | 0.316 ms, 209 | 0.293 ms, 85 |

The interpreter linked from the path's 33 objects gives clang's output on the comparison's five scripts.

**musl's units, 409 taken to 958.** What stopped the other 946 first was inline assembly, then `typeof` and a
visibility:

- **Inline assembly was a table of templates** (`c_tape_asm.c`, until #4247's general path:
  [Inline assembly](#inline-assembly-4247)), not an assembler: the fifteen that musl's x86-64
  headers are written with (`syscall` with its register operands and its `register long r10 __asm__("r10")` locals,
  the atomics' `lock ; cmpxchg`, `xchg`, `lock ; xadd`, `lock ; and`, `lock ; or`, `lock ; incl`, `lock ; decl` and
  the store with its barrier, `bsf`, `bsr`, `pause`, `hlt`, the thread pointer's `mov %%fs:0,%0`, and the empty
  template). A statement's operands are evaluated into slots of the frame, in the order written (an input's value,
  a memory operand's address), so that none meets a register another waits in; then each is loaded into the register
  its row sets, the instruction's bytes are written, and a register output is stored to its local. Any other
  template, constraint or operand leaves the unit.
- **`typeof`** took a declared name alone (a variable's or a function's type as declared, an array's the array's,
  or a typedef's): an expression or a type name there would have the specifiers' reader call the expression's or
  the declarator's, which read specifiers themselves, and the style has no recursion. Since #4249 the operand is
  typed *before* its specifiers are read ([typeof and `__auto_type`](#typeof-and-__auto_type-4249)); **`alias("name")`**
  makes the declared symbol another name of one the unit defines, found by the symbol's name (an asm label's where
  it has one) when the object is written, where a definition that is also an alias, or a name the unit doesn't
  define, leaves the unit as clang's error would; **`visibility("protected")`** is `STV_PROTECTED`. `weak_alias` is
  the three together.

| the 958 musl units the path writes now | wall | user cycles | the kernel's cycles |
| --- | ---: | ---: | ---: |
| tcc | 0.664 to 0.665 s | 2.383 G | 1.10 G |
| the direct path (923 its own, 35 the full pipeline's) | 0.621 to 0.623 s | 1.364 G | 1.75 to 1.77 G |
| the tape path | **0.484 to 0.489 s** | 1.358 G | 1.01 to 1.02 G |

A `libc.a` of the path's objects (946 of its 1,315, the allocator among them) runs the comparison's workload to its
checksum. All 1,355 units are still behind tcc, since 397 are compiled two and three times: in that hold tcc read
0.92 s, the direct path 2.39 to 2.75 s and `--tape` 2.35 to 2.59 s, on a machine with one free 2 MB block, where the
paths behind this one spent 8 to 10 G cycles in the kernel (an hour before, with memory less in pieces, the direct
path read 1.22 s). What was left of musl then: `long double` and complex values (284 units stop there first:
`math.h`'s own inline comparisons take `long double`), compound literals (59), `#pragma STDC` (15), a `long double`
constant (9), and 30 others. After those, what a small unit costs is the predefined macros' definitions (about
130 K of an empty unit's 363 K user cycles: the path's user cycles on the 958 are the direct path's, 1.42 M a unit)
and the kernel (1.06 M cycles a unit, where the executable's own start and end are 0.23 M).

**musl's units, 1,013 taken to 1,191: `long double`** (`c_tape_f80.c`). ([The RAD Debugger's
constructs](#the-rad-debugger-3743), compound literals first, had taken the 958 to 1,013 in between.) 284 units
stopped at a `long double` argument first, most with none of their own: `math.h`'s inline comparisons take one, and
its classification macros (`isnan(x)` and its kin) call `__fpclassifyl(x)` in an arm no `double` reaches, which the
path compiles, and does not keep, before it knows that.

- **A value is an object in memory or a constant; none stays in a register.** An operation pushes its operands on
  the x87 stack (`fld` of the ten bytes, of a `double` or a `float`; `fild` of a signed 16, 32 or 64 bits; anything
  else through a general register and a slot of the frame, with 2^64 added to an unsigned 64-bit value whose top bit
  is set), computes there (`faddp` and its kin; `fucomip` for the six comparisons, read by the flags and the
  unordered jumps `ucomisd`'s are read by) and pops the result into a temporary of the frame. The stack is empty
  between operations, so nothing is saved around a call, a branch or a spill, and its eight places can't run out.
  A conversion to an integer is `fistp` under a control word that rounds toward zero, with the caller's put back;
  to an unsigned 64 bits, 2^63 is taken off first where the value is that large.
- **Calls.** An argument is 16 bytes of the stack, aligned to 16, whatever registers are left; a result comes back
  in `st(0)` and is popped into the frame at once, used or not; `va_arg` reads the overflow area alone; a
  function's end leaves a zero where control reaches it, for the caller's pop.
- **Constants** have 80 bits and a value's word 64: they are in a pool of the generator's (the value holds an
  index), are folded with the host's own `long double`, which is the same format, and go to `.rodata` where code
  loads one (a zero and a one are `fldz` and `fld1`). **A literal is converted where it is compiled, not where it
  is read**: the front keeps its spelling, as a string of the tape's, and the generator calls `strtold` and judges
  the range as the type's (the front judged it as a `double`'s, so `0x1p-16445L` and `LDBL_MAX` left the path).
  Every unit's predefined macros spell the type's limits (`__LDBL_MAX__`, `__LDBL_MIN__`, `__LDBL_DENORM_MIN__`,
  `__LDBL_NORM_MAX__`); `strtold` takes 90 to 190 K instructions for each, and converting them as they were read
  cost every compile 0.3 M instructions for values next to no unit uses.
- **A record of 16 bytes with a `long double` in it** was memory's to the path, always. The ABI's merge of classes
  says otherwise, and clang follows it: a union with integers in both eightbytes (musl's `union ldshape { long
  double f; struct { uint64_t m; uint16_t se; } i; }`) is passed and returned in two general registers; one with
  integers in the first eightbyte alone is memory's; one that is the `long double` and nothing else is passed in
  memory and returned in `st(0)`. The path classes the first two as the ABI does and leaves a unit that returns the
  third, or that passes a record whose classes depend on its members' order (a floating member beside the `long
  double`: X87 merged with SSE is memory's, unless an integer came first). A record of 16 bytes with a `__float128`
  in it (SSE, SSEUP: vector registers) stayed memory's until #4096; the path now leaves a unit that passes or
  returns one.
- **A packed record** was memory's too wherever a member was wider than a byte. The rule is narrower: it is
  memory's where a member isn't at a multiple of its type's alignment, and a `struct { int a; int b; }` that is
  packed is one register's. Against code compiled by clang both were wrong, in either direction (a caller by one
  and a callee by the other read zeros, or crashed); eight shapes with a `long double` and ten packed ones now
  agree in all four pairings.
- **A folded invalid operation** (`0.0 / 0.0`, which musl's `log1pl` returns) is the positive NaN, as clang folds
  it; the host's instruction made the negative one, for `double` and `float` too.
- **Two conventions the path had wrong, on `main` too,** came out of running its objects against the checker's
  programs ([the guide](commands/tape.md#against-the-checkers-programs) has the method): a `transparent_union`
  attribute on a union's definition was read and dropped, so the union passed by its own classes where clang passes
  its first member's (a struct of two floats in `xmm0`, not a general register), and a typedef's was given the first
  member's type, which is the union's convention only where every member is a pointer (glibc's `__SOCKADDR_ARG`,
  what the attribute was learned for); and a record aligned past 16 bytes took the next eight bytes of the stack,
  where clang aligns the stack for it and puts it at a multiple of its alignment. Programs of one compiler's callers
  and the other's callees read other values, or crashed. The path leaves those shapes now: 20 of the corpus's units.
  (A vector of 32 or 64 bytes is a record to the path and as aligned as it is large; it goes in a vector register
  as before. The rule's first form took it too, and with it every unit of the RAD Debugger, which `test-tape` did
  not show: it passed no such vector to a function.)

A `libc.a` of the path's objects (1,152 of its 1,315) runs the comparison's workload to its checksum, and prints
what a musl built by clang prints for its `long double` library (70 functions over 14 arguments), for `strtold`,
`strtod` and `strtof` on 30 spellings, and for `printf` and `scanf` of them: 907 lines. Of the corpus's 5,162 units
in two modes, every object the path wrote before and writes now is the same bytes (2,774); the 9 units it newly
writes have clang's symbols, results where they run, and data byte for byte; and the 76 of the checker's programs
it compiles that define `tested()` give clang's results through the checker tests' own harness. [The RAD
Debugger's](#the-rad-debugger-3743) five units compile by the path as before: `raddbg_server`'s and `metagen`'s
objects are `main`'s bytes, and in the other three the code of five functions that take a packed record by value
(`coff_reloc_list_push` and four of CodeView's `cv_make_`, which nothing in those units calls) is what differs.

| | tcc | the direct path | the tape path |
| --- | ---: | ---: | ---: |
| the 1,191 musl units the path writes now | 0.823 to 0.825 s | 0.824 to 0.826 s (184 of them the full pipeline's) | **0.574 to 0.576 s** |
| user cycles | 2.96 G | 2.35 G | 1.63 G |
| the kernel's cycles | 1.35 to 1.36 G | 1.74 G | 1.18 to 1.19 G |
| all of musl's 1,355 | 0.921 to 0.926 s | 1.147 to 1.148 s | **0.980 to 0.999 s** (4 the direct path's, 160 the full pipeline's) |
| Lua's 33 units | 61.5 to 63.0 ms | 56.8 to 59.2 ms | 41.3 ms |

(`main` at `580cfc785` in the hold before: all of musl by the path 1.199 to 1.201 s, 1,013 units its own.) On all
of musl the path is 15% ahead of the direct path now and 7% behind tcc: the 164 units it leaves take 0.40 of its
0.98 s, 2.4 ms each where a unit it writes takes 0.48. Those 164 three ways: the full pipeline alone (`--no-direct`)
0.280 s; after the direct path's attempt 0.332 to 0.334 s; after this path's attempt and then the direct path's
0.393 to 0.399 s. The direct path takes 4 of them: behind this path its attempt costs a unit 0.32 ms and returns
next to nothing, and without it all of musl would read about 0.93 s.

**What the hooks cost a unit with no `long double`** was measured too, and was not nothing at first: 1.26 M
instructions more on `sqlite3.c` (0.80%). In the generator the cost was not the new code but four places where a
hook changed code everything runs (an inlined conversion wrapper that grew and stopped a helper's inlining; the
condition function's frame; `x++`'s new branch inside a function inlined into the expression loop, 345 K
instructions of that loop's register moves; a call's result tested for three classes): each is behind a branch that
was rare already, and the generator alone on `sqlite3.c`'s tokens reads 215.201 M instructions for `main`'s
215.225 M. In the front it was the literals' conversion above. **Merged with the RAD Debugger's work, whose own
count was under `main`'s too, the two together read 332 K over**: the `++` helper's call, in the expression loop
through a function inlined there, cost that loop 398 K instructions of register moves again, until the helper was
marked cold. A count taken on each side of a merge says nothing of the merge. The product on `sqlite3.c` now:
157.604 M instructions for `main`'s 157.669 M (`580cfc785`), and 63.15 to 63.20 M user cycles for 63.08 to 63.11 M
at the one placement a build is; over eight placements the harness reads 63.22 M for `main`'s 63.17 M, where the
placements themselves span 0.8 M
([the record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/tape-path-3743-2026-11-29/small-units/long-double)
has the sweeps, the runs above, the planted faults and the programs).

What is left of musl's 164: `_Complex` results, parameters and objects (59), a record defined inside a type name
(44: `((union { float f; uint32_t i; }){ x }).i`, the bit casts of musl's `libm.h`), inline assembly the table has
no row for (19: the x87 instructions of `src/math/x86_64`), `#pragma STDC FENV_ACCESS` (15), a function defined
through a typedef (9), a compound literal of a scalar (8), a name that isn't a constant in a type's constant (7),
and wide string literals (3).

**musl's units, 1,191 taken to 1,242: all of musl ahead of tcc.** Three constructs, and the driver's order:

- **A record or an enum defined where a type name is read.** musl's `libm.h` reads a float's bits as
  `((union { float _f; uint32_t _i; }){ f })._i`, and 39 of its math units stopped there. The expression-level type
  name (a cast's, `sizeof`'s, a compound literal's) takes the defining reader where it starts with the record's or
  the enum's keyword and a body, and the type is the scope's from there on, as a declaration's would be. The call
  graph stays without a cycle: the defining reader reads members' declarators and their constants, which read no
  expression-level type name. A definition in a parameter's type, or after another specifier, still leaves.
- **A compound literal of a scalar type** is read as an array of one's, one element converted as an initializer's,
  and its object and its value are the scalar: `&(int){ 5 }` is an object's address, `(const wchar_t*){ ws }` what
  musl's `wcstombs` takes the address of. A designator or a second element leaves (clang's error, and its warning).
- **A function's name in parentheses** (`int (getc_unlocked)(FILE* f)`, written so where a macro of that name
  takes arguments): parentheses that held the name and nothing else, no pointer and no suffix, give their level
  back when they close, and the parameter list that follows is the name's own.
- **A unit this path reads and leaves goes to the full pipeline without the direct path's attempt**
  (`c_checker_driver.c`): that attempt was a third of a millisecond for each of the 164, of which the direct path
  took 4. Where a dependency rule is wanted, which this path doesn't write, it does not read the unit and the
  direct path tries first, as before.

| | tcc | the direct path | the tape path |
| --- | ---: | ---: | ---: |
| the 1,242 musl units the path writes now | 0.874 to 0.881 s | 0.962 to 0.973 s (232 of them the full pipeline's) | **0.610 to 0.611 s** |
| user cycles | 3.14 G | 2.81 to 2.82 G | 1.71 G |
| the kernel's cycles | 1.43 to 1.44 G | 1.97 to 2.00 G | 1.26 G |
| all of musl's 1,355 | 0.922 to 0.954 s | 1.169 to 1.173 s | **0.819 to 0.827 s** (113 the full pipeline's) |
| Lua's 33 units | 61.6 to 63.7 ms | 57.1 ms | 40.8 to 41.1 ms |

The 113 units it leaves, three ways: the full pipeline alone 0.162 to 0.164 s; after the direct path's attempt 0.199
to 0.202 s; after this path's 0.202 to 0.203 s. What a unit the path leaves costs is its own attempt now, 0.35 ms.

A `libc.a` of the path's objects (1,201 of its 1,315) runs the comparison's workload to its checksum and prints
what a musl built by clang prints: the 907 lines of the `long double` library, and 5,709 more for the units it
newly writes (72 of the `double` and `float` library's functions over 30 arguments, `sscanf`, the wide `printf`,
`wcstombs`, `iconv` and `crypt`'s Blowfish). The RAD Debugger's five objects are byte for byte the ones before;
the corpus's are too, with 9 more units compiled. `sqlite3.c` by the product reads 157.630 M instructions for
157.609 M before (a type name that isn't one specifier looks at its first token); over eight placements the harness
reads 63.25 M cycles for 63.44 M before, inside what a placement moves them
([the record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/tape-path-3743-2026-11-29/small-units/type-names)
has the runs, the comparison's program and the planted faults).

What is left of musl's 113: `_Complex` results, parameters and objects (67), inline assembly the table has no row
for (19: the x87 and SSE instructions of `src/math/x86_64`), `#pragma STDC FENV_ACCESS` (15), variable-length
arrays (9) and wide string literals (3).

### Lua's own test suite, and a statement expression's branches

Lua 5.4.8's test suite (`lua-5.4.8-tests`, 27 files run by `all.lua`) is a second check of the interpreter the
path builds, beside the comparison's five scripts. It has two modes:

- **Portable** (`lua -e "_U=true" all.lua`), for an interpreter built as released. The tape path's 33 objects pass
  it, and print what clang's build prints apart from the random values and the clock.
- **Complete**: Lua rebuilt with the suite's `ltests.c` and `LUA_USER_H="ltests.h"` (every `lua_assert` on, the
  suite's allocator, the VM without its jump table) and readline (its makefile's `linux-readline`: `main.lua`
  expects readline's echo of a prompt), with the suite's five C libraries. Here the interpreter the path built
  **crashed before its first line**, in `init_registry`.

The crash was wrong code, on `main` since statement expressions came (#3800). `val_(io).gc = obj2gco(x_)` is, with
`lua_assert` on, glibc's `assert` inside an assignment's right side: a statement expression whose `if` calls
`__assert_fail` in its else. At that `if` the path spilled what the expression around held, with the routine `&&`
and `?:` use, which leaves the top value in its register because there it is the operator's condition. Here the
top is the store's address. The call in the else arm then moved it to its slot on that arm alone, and the store
after the arms read the slot on both. A `do` has a second form of it: the spill is in the body, and runs again each
time around with what the register holds by then. That form was in the RAD Debugger's units:
`process->fd = LNX_RETRY_ON_EINTR(open(...))` in `lnx_dmn_process_alloc` stored the descriptor through `errno`'s
address when `open` was interrupted once.

The fix is one line (every value leaves its registers before the branch, by the routine a call uses). What checks it:

- `test-tape`'s program for it: ten shapes (a product before a `+`, a store through a pointer and through an
  indexed one, a `double`, a call's earlier argument, its callee, a statement expression inside another, an arm that
  runs out of registers, a retry loop, an `if` in a `do`), each `if`'s run with the arm's call made and then without
  it, where a spill made in the arm leaves the first run's value in the slot. Eight faults planted in the line each
  fail it.
- A generator of 516 functions against clang (the record's `segen.py`): 43 things an expression can hold when a
  statement expression starts, times 12 bodies that call on one path, loop, or run out of registers in an arm.
  **305 of them gave another result than clang's on `main`** (or crashed); none does now.
- The suite's complete mode passes with all 34 objects and the five libraries the path's, and prints what clang's
  build prints (the random walks' dots apart).
- SQLite with its own assertions on (`-DSQLITE_DEBUG`: `ALWAYS(X)` is `((X)?1:(assert(0),0))`, an `assert` in a
  conditional's arm): the shell `main`'s path built crashed in three of the repository's four SQL scripts; now all
  four print what clang's build of the same prints. One function of `sqlite3.c` changes, `updateAccumulator`.
- Of the RAD Debugger's five units the fix changes that one function (its jump back lands after the spill now; the
  size is the same); musl's, Lua's and SQLite's objects and the corpus's are byte for byte the ones before.

### Random functions against clang, and fixed registers evicted in a row

Lua's suite found a fault no other check had, so a second kind of check followed it: functions of random
expressions and statements, compiled by the path and by clang (the record's `exgen.py` to `exgen4.py` and
`exrun.sh`). Every function has the same locals (integers of each width and sign, a `double`, a `float`, a
record and a pointer to it, a pointer into an array) and a few statements over them, and returns a checksum of all
of them. Nothing in one depends on the order its operands are evaluated in (one assignment a statement; calls that
add to one counter and return what their arguments give), signed arithmetic wraps on both sides (`-fwrapv`), and
clang must agree with itself at `-O0`, at `-O2` and under its sanitizers before the path's result counts. The
second form adds bit-fields, a union, 128-bit integers, `long double`, records copied, function pointers,
builtins and gotos; the third, records of every class of the ABI passed and returned by value (in registers, on
the stack once the registers are spent, between other arguments), `long double` arguments, variadic doubles,
strings, packed and aligned records, and loops left early; the fourth puts an inner expression to the right of
three to eleven operators whose left operands wait in registers while it is computed (general registers, vector
registers, or both by turns), which is the condition both of the faults below needed.

2,400 functions of the first form agreed with clang. The second form's first seed had one that did not:
`(x % d) + (long)(big * 3)`, a remainder added to a 128-bit product, read 1800 where clang reads 902.

`tape_cc_gp_evict` moves whatever holds a register to another free one. Three routines evicted two or three
registers in a row without taking the ones already evicted, so a later eviction could move its value into a
register evicted a moment before, which the routine then overwrote:

- **a 128-bit multiplication** (`rax`, then `rdx`): the remainder waited in `rdx` with `rax` free, was moved to
  `rax`, and the multiplication loaded its operand there;
- **a record copy of more than 64 bytes** (`rdi`, `rsi`, `rcx`), with six values waiting in registers;
- **a clear of more than 128 bytes** (`rdi`, `rcx`, `rax`), with four:
  `h5(x + 1, x + 2, x + 3, x + 4, ((struct Big){ .a = y }).a)` passed a wrong first argument.

Each register is taken as it is evicted now and given back after the operation, so that neither the next eviction
nor an operand's reload lands in it. What checks it:

- `test-tape`'s program: twelve shapes of the three, each an initializer of its own so that what waits in
  registers is its own operands alone, three of them with an operand's own address in a register the routine
  evicts. Of ten faults planted, the seven that leave a register untaken fail it; the three that only keep a
  register from the allocator until the statement ends change no result.
- The random functions: 6,000 of the second form, 2,600 of the third and 2,600 of the fourth agree with clang with
  the fix. Before it 8 of the second form's 6,000 did not, and 3 of the fourth's first 200.
- The corpus's objects, musl's, Lua's, SQLite's (with its assertions too) and the RAD Debugger's are byte for byte
  the ones before: none had the shapes. Lua's suite passes in both modes, and the 516 statement-expression shapes
  agree with clang.

### A unit's fixed memory (#3743)

An empty unit with musl's options cost the 9700X 0.31 M user cycles and 0.78 M of the kernel's, where a static
program that does nothing costs 0.06 M and 0.12 M. A musl unit is a few times the empty one, so what every unit
pays before its first token is much of what it costs. A build that counts each span's resident pages after a
compile ([the record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/tape-small-memory-3743-2026-12-03)
has it and its counts for 375 units) found three costs of the layout:

- **The identifier table's first slots**, 8,192 of 32 bytes in a span of their own: 64 base pages that every unit
  populated in one call, some 60 K of the kernel's cycles. The front's heap, whose first huge page the front's state
  takes at its first write, held 1.3 to 2.1 MB in musl's units, under 1.4 MB in half of them.
- **The tape's first room**: four windows, which `front_reserve` makes 98,304 tokens (5 bytes each, 11 with `-g`),
  the heap's largest block and mostly unwritten. The most any of the 375 units held was 46,958 (`raddbg_main.c`),
  then 40,203 (Lua's `lvm.c`); `sqlite3.c` held 19,137.
- **A grown table in a unit of a small main file**, whose spans are of base pages: a RAD Debugger unit's 65,536
  slots (2 MB) were 512 base pages to populate, 100 to 140 µs where a huge page takes 20, and `raddbg_main.c`'s
  131,072 were 1,024 more.

The changes (`tape_idents_init`, `tape_idents_grow`, `tape_front_open`):

- The table's first slots are the heap's block after the state, in the huge page already mapped. Its first growth
  takes one of its two spans and the second the other; after that they alternate as before. Alone, this pushed 21
  of Lua's 34 heaps past their first huge page, and `lapi.c` took more faults and cycles than before, hence the
  next change.
- The tape's first room is two windows' (49,152 tokens). A unit that holds more grows it (`front_tape_grow`).
- A grown table of a huge page or more, where the spans are of base pages, takes its pages the way the compile's
  huge spans do (`tape_huge_span`): mapped afresh where the system gives every mapping huge pages (which also clears
  what an earlier table wrote there), asked for elsewhere, and none on a busy host. If the kernel refuses the
  mapping, the table takes no more names than leave two of its slots empty, so that every probe still ends.

Two sweeps of eight placements on the 9700X, cycles a compile (runs A B B A at each placement, every object the
same bytes). In the first the host gave huge pages; in the second it gave none (`thp_fault_fallback` rose by one a
compile and `thp_fault_alloc` by none), so the heap's first page was of base pages too and the first two changes
had nothing to save:

| | user, before | the kernel's, before | user, after | the kernel's, after | user and kernel | with no huge pages |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| an empty unit (musl's options) | 265 K | 757 K | 267 K | 669 K | -8.4% (-9.3% to -6.4%) | -2.0% |
| musl, a unit in four (334) | 1.85 M | 1.42 M | 1.85 M | 1.33 M | -2.75% (-3.2% to -2.3%) | -0.4% |
| Lua's 34 units | 4.43 M | 1.80 M | 4.43 M | 1.72 M | -1.2% (-1.9% to -0.8%) | -0.3% |
| the RAD Debugger's five | 104.3 M | 16.3 M | 103.7 M | 14.9 M | -1.65% (-2.3% to -1.2%) | +0.05% |
| `sqlite3.c` | 63.8 M | 5.1 M | 63.9 M | 5.1 M | +0.19% (+0.01% to +0.51%) | -0.05% |

The gain is the kernel's. Without huge pages the empty unit's kernel cycles were 696 K before and 681 K after: a
huge page for the heap cost more than the 41 base pages the empty unit wrote in it, and pays now that the table's
64 pages are in it too. `sqlite3.c`, whose spans were of huge pages already, read 0.21% fewer user cycles than
before in a third sweep, so its first row is the placements' noise. Every object of Lua's, the RAD Debugger's,
`sqlite3.c`'s and `shell.c`'s, plain and with `-g`, of musl's 1,337 units (a quarter of them with `-g` too) and of
the 5,199 C files under `tests/` is the same bytes, and the differentials' verdicts are main's. `test-tape` grows the identifier table three times and the tape once,
in units of small main files, with each way of huge pages and none (the guide's "Tables that grow").

What is left of the empty unit, 0.27 M user cycles and 0.67 M of the kernel's: of the 90 page faults it took
before, 44 were the executable's own text, read-only data, data and relocations, 23 the arena's and 12 the stack's;
the generator's start interns some 200 builtin and attribute names and takes 22 spans; the system's huge-page mode
is read twice (`lane.c`'s policy and `tape_huge_way`), and the input's size is taken twice (`c_tape_compile`'s
`stat` and the front's `fstat`).

### A small unit's memory (#3820)

At the switch (#3820, #3817's step 1) the empty unit was the one input of G1's four that the tape path compiled slower
than the direct path it replaced: 500 compiles took 80.87 ms against 74.97, 12 K more of the user's cycles and 53 K
more of the kernel's a compile ([the record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/tape-switch-g1-3820-2026-12-05)).
The 9700X gives every mapping huge pages: the front's heap took one at its state's first write, which the kernel
clears whole, where the direct path's arenas were of base pages and an empty unit wrote some 80 of them.

A unit is **small** (`front_small_unit`) when its main file is under 64 KB, it has no `-include`, and its bytes hold
no "incl", "impo" or "embe" (one scan, 64 bytes a step, that stops at the first): it reads its main file and the
predefined macros alone. A small unit's heap is of base pages, its identifier table starts at 2,048 slots and its
tables at `front_small_sizes`, which grow as any unit's do, and one `MADV_POPULATE_WRITE` brings the pages of its
slots, its tables and the texts the setup copies in after them, whose first bytes an empty unit writes. A populated
page costs the kernel about 1.6 K cycles and a fault 2.1 K, so the call pays while more than three of four of its
pages are written: a small unit's window is 512 tokens and its segment 128, which size the tables no small unit
grows (the tape, the raw sink, the lexer's word lists), the paste sink is made at its first use, and the call ends
at the page the texts end in. An empty unit populates 52 pages of the front's heap and writes 47. For every unit:
one `fstat` fewer, the ELF writer's tables in one span, the front's directory arrays and the generator's fixed
tables at their states' ends (a unit that uses none of them writes none of their pages), `tape_intern` looks a name
up in place, without its 4 KB padded copy, and the system's huge-page mode is read where a span first asks for huge
pages (`BUSTER_TAPE_HUGE_UNREAD`), which an empty unit's spans never do.

On the 9700X, 500 empty compiles and the direct path's in the same rounds (the record's `small3-probe`, 16 rounds):
71.68 ms against 72.71, with 93.3 M user cycles against 98.4 M and the kernel's the same (293.6 M against 293.5 M).
Lua's units, which aren't small, were as before. At the switch's last commit, G1's four inputs against c84011a1's
direct path (the record's `final`, each a Release build of its own tree):

| Corpus (rounds) | Direct path | Tape path | Change | User cycles | Kernel cycles |
| --- | ---: | ---: | ---: | ---: | ---: |
| `sqlite3.c` (11) | 17.49 ms | 14.28 ms | **-18.4%** | 84.0 M to 69.5 M | 11.7 M to 8.4 M |
| Lua's 33 units (11) | 54.77 ms | 37.43 ms | **-31.7%** | 212.2 M to 144.2 M | 88.4 M to 61.1 M |
| musl's 1,355 units (5) | 1,063.7 ms | 919.0 ms | **-13.6%** | 3,478 M to 2,837 M | 2,375 M to 2,213 M |
| 500 empty units (11) | 76.25 ms | 73.82 ms | **-3.2%** | 99.9 M to 92.5 M | 310.4 M to 304.5 M |

Looked at and left (the record has each probe):

- **Fewer page tables.** The tables every unit writes in the reservation's first 768 MB, aligned to a gigabyte, so
  that an empty unit's pages need fewer of the kernel's tables of 2 MB entries: the empty unit moved by nothing
  (72.65 ms against 72.51) and Lua's units by less than their rounds spread.
- **No populate.** A small unit's pages faulted one at a time cost 4.2 ms more of the 500 compiles.
- **The start's code order.** An empty unit's `-c` ran 265 functions, 227 of them in `.text` outside the start's
  order, in 17 windows of 64 KB: the include search's setup, the options the tape path's driver reads, the path's
  own unit. `cmake/BusterStartOrder.txt` was traced before the switch; tracing it again with the tape path's `-c` is
  the next step for the executable's faults (4 more than the direct path's on the 9700X, its binaries on tmpfs).

### Homes: locals in callee-saved registers (#3820)

#3817's G1 also asks that the code of a plain `-c` be no slower than the direct path's build (c84011a1). At the
switch three programs of seven were slower: Lua's `calls` by 18.9%, its `arithmetic` by 4.8%, the musl workload by
5.3%. The tape path kept every local and parameter in the frame, so a loop's counter was loaded and stored at each
use; `luaV_execute`'s `pc`, `base` and `k` were memory operands of most of its instructions.

- **The census**, before a body's code, in two parts (#3743). The pass that makes a window's pairs at each refill
  (`tape_cc_scan`, 64 tokens a block) also reads the census's rules for every token: one `vpermi2b` of the kinds
  gives each token's own rules, another pair those of the tokens before and after it and of the token two before,
  and their AND is the token's. It leaves three lists a window: the names a body counts (a name's id, with a bit
  where a name is before it), the names it marks, and the `}` that bring the braces back to the unit's level (a
  prefix sum of a block's lanes, done only in a block with as many `}` as the depth). A block keeps its masks and the
  lists' lengths before it, so a function's census (`tape_cc_census`) finds its body's end and its part of each list
  by a rank (a `popcnt` under a mask) and makes no pass over the body's tokens. It counts the names 16 a turn, each
  one subtraction in memory from a table by identifier; the borrow of a name's first subtraction lists the body's
  distinct names, whose words are read and given back once each, so no function clears the table. Marks keep a name
  out: an address taken (`&x`, and `&((x))` through a run of parentheses where a `)` follows the name; not `&p->m`,
  `&a[i]`, Lua's `&((base + i)->val)` or its `&(ra)->val`, where a member or an element follows that `)`), a record's
  object (`s.m`, `struct s x`), an array, an object of a type no register holds (`double x`, a typedef's name before
  it whose type isn't of `BUSTER_TAPE_CLASSES_HOME`), a label, a parameter of such a type, and a name a file-scope
  binding has now (a local would hide it only from its declaration on). A body has no homes with `asm`, a call of
  setjmp's family (clang's list, interned at a unit's first census) or 262,144 tokens or more. Of the names counted
  three times or more, the five greatest counts are chosen.
- **Runs of parentheses.** The run's first parenthesis, added to the block's mask of parentheses, carries through the
  run to the token after it, and the carry out of a block goes into the next: one addition a block finds every run's
  name, wherever the blocks' edges fall. A body is whole in the window before its census (the window is refilled,
  from the body's brace, until its end is there), so the scan sees what follows every name of it. An address the
  census misses still leaves the path: `tape_cc_address` refuses the address of a home.
- **A home** is one of rbx, r12, r13, r14, r15. A declaration of a chosen name whose type a register holds (not
  volatile, aligned no further than its size, no asm label) takes the next one the first time and the same one after;
  the register is held from the declaration until its scope closes (`home_held`, cleared by `tape_cc_scope_close`),
  so a block's declaration of a name an outer scope's home holds takes a slot of the frame. A parameter is moved from
  its register (or its stack slot) into its home. A home keeps one byte of the frame, its place among the scope's
  slots, which `tape_cc_local_again`'s redefinition check reads.
- **Frames.** The prologue pushes the chosen registers after `rbp`; each return restores them from their slots and
  `leave; ret`. At the function's end, the saves of registers no declaration took are cut (the pushes' tail a nop,
  each return's restores int3s after its `ret`), for up to 64 returns. The FDE says where each is saved, and DWARF
  writes a home's location as `DW_OP_reg3` or `reg12` to `reg15`.
- **Operands.** A home is a LOCAL whose register is its object: `tape_x_rb_any` writes mod 11 for it, and an
  operand through a pointer (IND) never has a home as its base. `-DBUSTER_TAPE_HOME_CHECK` builds a generator that
  traps where a home's register would be used as a memory base.

`luaV_execute` (43,370 tokens) had no homes at first: the census stopped at 32,768 tokens and at every `&((`, which
Lua's `s2v` and `gco2*` macros write dozens of times. With both lifted it saves all five registers and its frame
operands fall from 3,097 to 1,707. Its `ra`, named 240 times (after `i` and `pc`), was still marked by
`&(ra)->val`; read as a member's, it takes a home in all 80 of its declarations, with `base`, `ci`, `pc` and `i`, and
the frame operands fall to 1,635.

What checks it: `test-tape` (its `-g` probe captures the callee-saved registers at the marked line and follows each
frame's prologue pushes, so the programs' marked lines read their homes; the census's unit puts `&` and its name at
every place of a block; the rules' unit has a function for each rule (a name named twice, three times, a body
calling `setjmp`, an object of a typedef's type and a parameter no register holds, the five most named of six in
either order and of eighteen, a body of 260 names) and, at each of a block's 64 places, a name two tokens after a
binary operator, a record's tag and a member after a `)`, and reads each function's prologue for the homes chosen
and those taken; each of 21 faults planted in the scan and the census, one at a time, fails it: the record lists
them); the check build
over Lua's units, `sqlite3.c` and musl's (the verdicts main gives, no trap, and a planted misuse traps); and random
units against clang (functions of often-named locals in nested scopes that declare names again, loops with returns,
calls between them, more than six parameters, addresses taken through one to five parentheses, elements read through
`&(p)[i]`, a checksum of every function's results): 2,632 ran with no difference.

The compile's count (G2) first rose by 1.32% on `sqlite3.c`: the instrumented build counts each call of a function
and each `?:` arm, and an operand's home test, a local's load and the home's choice ran for most operands and
declarations. As macros, and with selects of masks, it is +0.12%.

Measured on the 9700X ([tape-homes-3820-2026-12-05](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/tape-homes-3820-2026-12-05)),
task-clock medians of 21 runs against the direct path's build (c84011a1), main's tape path before them in brackets:
Lua's `calls` -11.6% (+20.6%), `arithmetic` -11.7% (+8.2%), `closures` -16.6% (-0.3%), `strings` -21.2% (-7.2%),
`tables` -23.7% (-1.4%), the musl workload -1.0% (+5.3%) and `speedtest1` -19.4% (-10.2%), every output the same.
G1's compile stays faster than the direct path's: `sqlite3.c` 14.96 ms (17.57), Lua's 33 units 38.97 ms (55.87),
musl's 1,355 units 920 ms (1,063), an empty unit 500 times 71.5 ms (74.4). Against main's tape path the homes cost
`sqlite3.c` 4.1% (7.6 M instructions: the census reads every body's tokens first) and the other corpora under 1%.

#3743 moved the census's reading of a body's tokens into the pass that makes a window's pairs (above). Measured on
the 9700X ([tape-homes-cost-3743-2026-12-06](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/tape-homes-cost-3743-2026-12-06)),
`sqlite3.c`'s compile is 0.3 to 0.7 M cycles below main's (73.0 against 73.4 M, 69.9 M without homes), with 0.34 M
fewer instructions; the programs are those of main with the lane fix, their run time unchanged. Of the homes' 3.5 M
cycles, the census is about 0.9 M and the scan 0.5 M; the rest is the homes' declaration and frame work.

## The front on a thread of its own (#3743)

The owner's answer on 2026-12-05 to what "one core" holds: both of its hardware threads, each way reported. So the
path has a second way to run, asked for with `--tape-pipe` (or `BUSTER_TAPE_PIPE`): the front on a thread of its
own, a few windows ahead of the generator (`c_tape_pipe.c`). The object is the one thread's byte for byte, with
`-g` too, and a unit is left for the same reason; a compile whose affinity holds it to one CPU stays on one thread,
a unit that ends in its first window never starts the thread ([units too small to gain from
it](#units-too-small-to-gain-from-it-3743)), and without the option nothing runs differently.

Whole processes on the 9700X at `3807becb` and this change, 30 runs a reading, two or three readings in turn; one
thread is CPU 3, one core is CPUs 3 and 11 (its two threads), two cores are CPUs 3 and 4; milliseconds and, for the
head's, GB/s of the unit's distinct input bytes
([the record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/tape-pipe-3743-2026-12-05)):

| | bytes | one thread before | one thread | piped, one core's two threads | piped, two cores |
| --- | ---: | ---: | ---: | ---: | ---: |
| `sqlite3.c` | 9,507,037 | 12.96 | 12.90, 0.74 | 11.06, 0.86 | 9.02, 1.05 |
| RAD metagen | 8,368,654 | 8.62 to 8.88 | 8.85, 0.95 | 8.07, 1.04 | 6.71, 1.25 |
| RAD server | 8,906,448 | 10.07 | 10.02, 0.89 | 9.22, 0.97 | 7.62, 1.17 |
| RAD radbin | 10,258,136 | 15.89 | 15.86, 0.65 | 13.82, 0.74 | 11.01, 0.93 |
| RAD radlink | 11,155,298 | 19.50 to 19.84 | 19.05 to 19.38, 0.58 | 16.53, 0.67 | 13.05, 0.85 |
| RAD GUI | 35,509,826 | 55.00 | 55.03, 0.65 | 48.11, 0.74 | 37.28, 0.95 |

On one core that is 1.17 times one thread's throughput for `sqlite3.c` and 1.14 for RAD's five (108.9 ms to
95.8); on two cores 1.43 and 1.44. The one-thread path reads 0.1% more instructions than before (159.06 M for
158.89 M on `sqlite3.c`: the generator reaches the identifier table through a pointer, `Tape.names`) and the same
cycles within the readings (64.8 M for 65.1 M). A piped compile on one core is 17.0 ms of CPU time for one
thread's 12.7 and 8.6 M of the kernel's cycles for 4.9 M; where both threads share one CPU's queue it would only
lose, which is why it has to be asked for. With the choice of CPUs left to the kernel (ten of them allowed),
`sqlite3.c` read 9.2 to 9.6 ms.

**How.** The front's thread fills windows as it does on one thread, each from its first token, into a ring of four
buffers, and publishes each with the places of the tables its tokens index. The generator reads through a tape of
its own, the pipe's view: where the one-thread path calls `tape_refill`, `tape_pipe_refill` makes the next
published window the view's and gives the one before back. A window the generator keeps no token before is read
where the front wrote it; a few kept tokens are copied into the 2,048 tokens of room each buffer has before its
window; more go with the window into arrays of the pipe's own. On `sqlite3.c` 42 of the 43 windows are read in
place and one behind one kept token. Everything the generator reads was settled before its window was published:
the front's heap frees nothing, so a table that grows leaves its old place good for the windows published with it,
and a name's text is asked through a table by id that no growth moves (`TapeIdents.name_of`), the generator's own
late names (the vector builtins' and setjmp's family's) interned before the front's thread starts. The generator joins the front's thread when it takes the unit's last
window, so deferred bodies, debug information and the object run with the front at rest. A thread that waits reads
the other's word 128 times and then sleeps on a futex. `mwaitx` before the sleep, as `lane.c`'s waits have, lost:
11.41 ms with a millisecond of it, 11.25 with 20 us, 11.19 with none (and 20.4, 17.7 and 17.1 ms of CPU time): a
thread asleep in the kernel leaves its sibling more of the core than one waiting in user mode. Rings of 2, 8 and 16
windows and windows of 1,024 to 8,192 tokens were each no better than four windows of 16,384 (a wait costs some
7 K cycles, so small windows pay for their number; a longer ring only lets the front run further ahead of a
generator that is behind anyway).

**Why 1.17 and not 2.** Two measurements bound it. Two compiles of `sqlite3.c` at once on one core's two threads
take 18.74 ms each for one's 12.77 alone: a core gives two busy threads 1.36 times what it gives one. And the two
stages aren't busy together for long: the unit begins front-bound and ends generator-bound. The first window of
`sqlite3.c` is published 1.07 ms into the compile (the front has read 74 files and defined 1,855 macros for 16,384
tokens, and the generator has waited 0.9 ms); the next seven take the front 150 to 530 us each for the generator's
200; from the ninth on the front fills a window in 105 to 135 us and then waits, 45% of its time, on a generator
that needs 195 to 205. With the front's work f and the generator's g in milliseconds alone, and each thread at
0.63 of its speed while the other runs, a stretch where the generator never waits takes g + 0.59 f: what the
second thread saves is 0.41 of the work moved onto it. A split with both threads always busy would take
(f + g) / 1.26: about 10.3 ms for this file, 0.9 GB/s, against the 11.06 measured. That is this shape's ceiling on
one core, whatever the split: function bodies compiled on both threads, behind a front that shares one of them,
would reach it, and would go on to more cores as this pipe cannot (its third core has nothing to do).
[That design has been measured in emulation](tape-bodies.md) and is not built: free of its own costs it would
come within 1% of that ceiling (10.69 ms where the pipe measured 11.41 and one thread 13.38 that day), but
recording the bodies, compiling them apart and merging them costs more than is left to gain, and on more cores it
gains on the third and stops, behind a front that is one thread.

**What it leaves.** The kernel's work moved into the waits (the generator's first 0.9 ms, the front's 45% late in
the unit) is worth at most its share of the cycles times that 0.41: under 3%. The front's early stretch is the
headers' and the macros' (a quarter of its samples there are the kernel's: pages cleared for what it reads and
defines), the generator's late one is the dispatch this page already describes. Neither changes with a second
thread; both get every later gain of their stage in full, where on one thread each stage's gain is diluted by the
other.

[`test-tape`](commands/tape.md#test-tape) compiles every one of its programs and refusals both ways, at every
window size, with `-g` and without; 6,747 units of `tests/`, musl 1.2.5 and SQLite compiled both ways gave the same
status, messages, reason for leaving and object (1,941 of them the tape path's), as did RAD's five with `-g` and
without. CI holds that in standing checks, each of which says whether its compiles piped and fails on a planted
fault ([the tape guide](commands/tape.md)): `test-tape` under ThreadSanitizer as well, the paths' differential's
third compile of every file in `tests/` and c-testsuite's programs, and the SQLite, testfixture and RAD builds' piped
compile of each unit the tape path wrote. `c_tape.c` poisons the names of the tape's own identifier table and the
front's state for the generator, so that it reads `Tape.names` alone.

### Units too small to gain from it (#3743)

The thread above started with the compile: before the generator had a window to read, the front's thread was filling the
first. A unit that ends in that window (an empty one, 21 of Lua's 33, all but two of musl's 1,355) then paid for a
thread that only took over work its caller would have done, and for the tables the pipe made for it. Now the generator
fills the first window itself, by `tape_refill` as on one thread, and starts the front's thread right after it, where
the unit goes on and the compile may run on two CPUs: the front fills the second window while the generator reads the
first. Until then the pipe has made nothing: the table of names by id (`TapeIdents.name_of`, from the ids interned so
far), the generator's late names, the ring's buffers, the scratch arrays and the question of the CPUs it may use are all
`tape_pipe_start`'s. A unit of one window compiled piped is one thread's compile through the pipe's view of the tape: an
empty unit's whole process read 296,418 user instructions and 84 page faults where `-c --tape` read 295,911 and 83
(`perf stat -r 200`); plain `-c` read 293,753, the 2,158 between them the driver's parsing of one more option. The
standing checks above are checks of the thread, so their piped compiles start it before the unit's first window
(`CTapeRequest.tape_pipe_thread`, which `BUSTER_TEST_TAPE_PIPED` asks for), as `test-tape` does beside the path's own
start: c-testsuite's programs, nearly all of one window, still run through it.

Whole lists by `runlist` on the 9700X (a compile after another, each a process of its own), at `f2820d7c` (main) and
this change; milliseconds for the list, the median of 11 rounds (the empty units, Lua's), 7 (`sqlite3.c` ten times), 9
(RAD's five) or 5 (musl's), the configurations in turn within each round, each on the CPUs its row names, one thread on
the same CPUs as the pipe; "any" is every CPU the host has online (0 to 9 and 11 to 15), the kernel's choice
([the record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/tape-pipe-small-3743-2026-12-06)):

| | CPUs | one thread | piped, main | piped |
| --- | --- | ---: | ---: | ---: |
| 500 empty units | 3 | 89.98 | | |
| | 3, 11 | 103.29 | 126.90 | 103.17 |
| | 3, 4 | 85.20 | 100.40 | 86.43 |
| | any | 86.54 | 100.90 | 88.53 |
| Lua's 33 | 3 | 38.97 | | |
| | 3, 11 | 43.07 | 44.43 | 42.85 |
| | 3, 4 | 41.13 | 40.05 | 41.12 |
| | any | 46.97 | 45.93 | 44.95 |
| musl's 1,355 | 3 | 1,037.3 | | |
| | 3, 11 | 1,123.9 | 1,256.9 | 1,121.4 |
| | 3, 4 | 1,086.6 | 1,121.5 | 1,074.1 |
| | any | 1,221.0 | 1,265.9 | 1,213.7 |
| `sqlite3.c`, 10 times | 3 | 133.26 | | |
| | 3, 11 | 138.79 | 114.97 | 114.61 |
| | 3, 4 | 139.15 | 94.43 | 95.02 |
| | any | 141.60 | 98.07 | 100.62 |
| RAD's five | 3 | 116.03 | | |
| | 3, 11 | 118.80 | 100.85 | 100.63 |
| | 3, 4 | 117.26 | 80.55 | 79.57 |
| | any | 118.79 | 81.95 | 82.27 |

**One thread on the same CPUs.** A compile allowed CPUs 3 and 11 took 103.3 ms for the 500 empty units where one
held to CPU 3 took 90.0, with no pipe opened: the kernel's cycles grow from 286 M to 425 M. So the first comparison,
one thread on CPU 3 against the pipe on CPUs 3 and 11 (90.7 ms to 126.2 for the empty units, 38.7 to 43.4 for Lua's,
1,039 to 1,252 for musl's), charged the pipe for the second CPU as well as for its thread. On the same CPUs main's
pipe cost the empty units 47 us a compile on one core's two threads and 30 us on two cores, and musl's 12% and 3%.

**What it costs now.** Where units end in their first window the pipe takes what one thread takes, within the readings'
spread: the empty units 103.2 ms for 103.3 on one core, 86.4 for 85.2 and 88.5 for 86.5 on two cores and any CPU (2 to 4
us a compile: of the 9.6 K user cycles an empty unit's piped compile spent over `-c`, 7.4 K were the option's parsing,
which `--tape` costs too); musl's 1,121 for 1,124, 1,074 for 1,087 and 1,214 for 1,221. Every object and every reason
for leaving was main's one-thread compile's, for all five sets.

**What it gives up.** Where most units outlast their first window, main's start is still a little better on two cores:
it set the generator up (`tape_cc_init`) while the front filled the first window, where now the generator fills that
window itself first. `sqlite3.c`'s first window is 1.07 ms of headers and macros: 95.0 ms for main's 94.4 on two cores
(0.6%; this change's first two versions read 95.1 and 95.4 for 92.8 in an earlier set of rounds), 100.6 for 98.1 on any
CPU, 114.6 for 115.0 on one core. Lua's, 12 of whose 33 units go on past the first window: 41.1 for 40.1 on two cores,
but 42.9 for 44.4 on one core and 45.0 for 45.9 on any CPU. RAD's five, whose windows are many: 79.6 for 80.6, 100.6 for
100.8, 82.3 for 82.0.

**Why after one window.** The generator filling 2, 4 or 8 windows before it starts the thread
(`BUSTER_TAPE_PIPE_ALONE_WINDOWS`) changed nothing on the units of one window and cost the rest: `sqlite3.c` took
99.7, 104.2 and 107.5 ms on two cores for 95.0 with one, and 116.1, 118.7 and 121.8 on one core for 114.6.

**Why not a size.** A pipe only where the main file has 32 KB (or 256 KB), its thread from the start as main's, read
as well as this change on the empty units, Lua's, musl's and `sqlite3.c` (94.6 and 93.9 ms on two cores). But RAD's
units are main files of 2.6 KB to 44 KB that include the whole program: at 32 KB metagen's, the server's and radbin's
get no pipe, and the five take 92.6 ms for 79.6 on two cores, 107.4 for 100.6 on one core and 93.4 for 82.3 on any
CPU. A main file's size doesn't say what a unit holds; its first window does.

**A whole build.** `runjobs` keeping 15 compiles running (every CPU the host has online) or 8, any CPU, 20 rounds for
musl's units and 15 for the rest; one thread and piped by main's binary and this change's, milliseconds for the whole
build and, after the slash, CPU time summed over its processes:

| | jobs | one thread | piped, main | piped |
| --- | ---: | ---: | ---: | ---: |
| musl's 1,355 | 15 | 197.6 / 2,004 | 200.5 / 2,156 | 198.0 / 2,016 |
| | 8 | 212.3 / 1,637 | 225.8 / 1,739 | 213.9 / 1,644 |
| `sqlite3.c`, 30 times | 15 | 55.5 / 726 | 56.5 / 728 | 55.7 / 723 |
| | 8 | 73.3 / 533 | 59.5 / 640 | 59.7 / 638 |
| RAD's five, 6 times | 15 | 129.3 / 1,217 | 114.5 / 1,326 | 114.4 / 1,325 |
| | 8 | 155.3 / 939 | 127.9 / 1,182 | 127.2 / 1,174 |

(One thread by this change's binary read within 1.5 ms of main's.) In musl's build, where all but two units are one
window, main's pipe cost 6.4% at 8 jobs and 7.6% more CPU time at 15; this change's reads 213.9 ms for 212.3 and 2,016
ms of CPU time for 2,004, within the rounds' spread. Where units are large the pipe gives the build the CPUs its
compiles leave idle: `sqlite3.c` 30 times at 8 jobs takes 18% less time for 20% more CPU time, and RAD's units, whose
compiles take 8.8 to 55 ms, 18% less at 8 jobs for 25% more and 11% less at 15, where the build's tail leaves CPUs idle;
with every CPU busy (`sqlite3.c` at 15 jobs) it gives and costs nothing.

**As a default.** Piping every tape compile that may run on two CPUs, as `--tape-pipe` asks now, would give a unit that
outlasts its first window the overlap of its two stages: on any CPU (an unpinned compile) `sqlite3.c` ten times took
100.6 ms for one thread's 141.6, RAD's five 82.3 for 118.8, 1.41 and 1.44 times one thread's throughput; a build of such
units gains where its compiles leave CPUs idle and loses nothing where they don't. It would cost a unit of one window
some 500 instructions and a page, which no list or build above can tell from one thread; a long unit more CPU time where
both threads share a core (176.4 ms for 138.6 of `sqlite3.c` ten times on CPUs 3 and 11) and a little elsewhere (145.9
for 142.2 on any CPU, 722.6 for 718.8 at 15 jobs); and each piped compile the ring's four buffers of the front's heap
(0.7 MB, 1.5 MB with `-g`) and a second thread. Not measured: hosts with fewer CPUs, other loads beside the build, and
builds that already run more jobs than CPUs. Whether `-c` pipes without being asked is the owner's decision; the option
stays as it is.

## What is left to take out

In the order of what the measurements above say each is worth; cycles of a compile on the 9700X at the generator's
round's head (64.6 to 65.2 M the user's, 4.8 M the kernel's).

| | M cycles | how |
| --- | ---: | --- |
| the generator's instructions (66.6 M, about 11 M cycles) | about 1 | more of what its round did, at 0.17 cycles an instruction: the expression's entry and exit and the statement loop (some 130 instructions of every expression statement), a call's arguments, a condition's compare and jump (`if (x == 5)` is 550), a member's load. Each is 1 to 2 M instructions; there is no larger piece |
| the generator's mispredictions (516 K: about 9 M cycles at 18 each, some 20 M at the 46 to 52 that [changing only the statements' order](tape-columns.md#order-without-stamps) measures) | none found | they are one decision a token on tokens that are news, and they are not in the common statements: one jump a statement on its whole shape, built for 25 shapes and 7,337 statements, left the count where it was and cost 1.5 M cycles for its lookup ("The generator's round"). What is mispredicted is in the uncommon half of the tokens. Sorted by shape, the expression statements and conditions lose half of theirs and 30 to 36% of their cycles, the ones that occur once included; sorting them, a column of bindings and gathering the code cost as much. The tests that follow no pattern (an operand's kind, the member table's probes, a scope's undo) are 21.5 K of them and worth nothing: selects took them out and the cycles stayed |
| the front's lexer (13.1 M: about 300 instructions a block of text, 13 cycles a name) | under 1 | by the profile's lines ("The lexer, measured again"): tokens written straight into the window where a block has no macro's name, 0.34 M at most; 24 bytes of a name in its slot, so that a name of 17 to 24 bytes needs no second compare, 0.5 M at most; the block's predicates kept in vectors, 3% of a block's instructions. The earlier 4 to 6 M was an estimate without a profile behind it |
| a directive's line (the line lexer is about 320 cycles a call whatever the line's length; 3,331 calls are left: 1,693 conditions, 1,522 definitions that are more than a name and a word) | under 0.5 | a lighter reader for a short condition (`defined(X)`, a name, a negation: 38% of them); the lines' byte loops as vector runs were built and gave nothing but fewer mispredictions |
| skipped groups (1.5 M for 3.48 MB, after the quiet stretches) | under 0.3 | the stretches' three compares a block, the 8.5 K blocks the masks still follow, the directives' names; reading a directive at its mark was built and gave nothing |
| repeated prototypes (31 K tokens) | 1 | a file-scope prototype whose tokens, but for the name, are an earlier one's takes that one's type |
| the kernel (4.8 M) | 0.3 | the generator's tables are some 600 base pages in thirty spans, each under the 63 pages a huge page pays for; they share one only if they can move as they grow, as the front's heap does |

Taken out since #3745: the front's expansion, 4.7 M of the 3 M it was put at (the engine's work is a third of what
it was), 1.6 M of the lexer's and the skips', and then 1.2 M more of the skips', which this table had at 0.3 (the
quiet stretches). Looked at and left: the arguments of the 8,041 macro calls that use
no parameter (lexing their 51,035 tokens costs about what cutting the lexer's block at each call would), and the
block lexer's mask moves (46 moves between mask and general registers in `front_lex_text` for 45 compares; the few
that mask logic could save are 3% of a block's instructions).

That is 3 to 4 M of today's 68 M, which would put the compile near 11.7 ms, 0.8 GB/s. The
budget at the top (28 M, 1.9 GB/s) needs each stage at about a third of its instructions and half its
mispredictions, and the generator's round says how far tuning is from that: a table took 2 to 5% of the
generator's instructions each time, an instruction is a sixth of a cycle, and the mispredictions are neither the
predictor's to fix nor the common statements' to give up. A quarter of C's tokens are not predictable from what
came before them, and the 0.30 mispredictions a token of the dispatch experiment are a floor for a compiler that
decides at each token. The honest reading is that **one core's reach with this shape is about 0.8 GB/s** for
this file, little above where it stands (the earlier "1 to 1.5" counted on a generator that fits the instruction
cache, which was not what bound it, and the later "0.9 to 1" on 4 to 6 M in the lexer that a profile does not
find), and that several GB/s on one core needs a compiler that does not decide token by token: one that classes a
window's tokens with vectors, compiles like with like, where a loop's branches repeat, and puts the code back in
order. The shapes' result is against that design's simplest form in source order: one jump a statement on its
whole shape gains nothing where shapes are common, and a quarter of the pieces and half of the tokens are in shapes
outside the 256 commonest, where a batch has one member.

[That design has been measured](tape-columns.md) and is not built. Statements with an exact like hold a sixth of
the generator's cycles, and looking every statement up costs what stamping those saves. Sorting statements by shape
does make this generator, unchanged, 30 to 36% cheaper on its expression statements and conditions (half their
mispredictions gone, on the same instructions, the statements that occur once among them). An order that keeps most
of that costs little to produce (a statement's first eight token kinds, sorted in batches), but the design around
it, emulated whole in the generator, comes to 32.1 M cycles for the generator's 31.9 M: compiling a statement away
from its place costs what the order saves. Two of its readings correct this page: where only the order of the
statements changes, a misprediction of the generator is worth 46 to 52 cycles, not 18, which makes its
mispredictions some 20 M of its 32 M cycles; and the 0.27 to 0.30 mispredictions a token above are source order's
floor (the same dispatch over the same statements sorted has 0.107).

[The supply of the path's own code has been measured too](tape-supply.md), as the premise of three more candidates
(the code laid out by a trace of a compile; statements in sorted order, set aside by a vector pass; a body in two
passes with a tape of operations between them), and it is worth nothing. Layouts that take out a third of the
instruction fills and of the taken branches leave a compile within +0.0 to +2.4% on one thread, which is within what
a placement moves it; two compiles on one core's two threads read 1 to 2% ahead, in one build at one placement.
What that study leaves is a price, in two parts. A mispredicted branch that is the last of its work to finish costs
the cycles it waits from its dispatch to its completion, plus 14: 20 at the least, 32.5 in `sqlite3.c`. Where older
work that the next step waits for outlasts the branch, the restart hides behind it, down to nothing. The
processor's samples put the compile's between 14.0 and 32.5 cycles each, 11 to 26 M of its 71 M user cycles (the
fits above, 30 to 52, are at that range's top or over it). They also say where the lateness is. The waits above
the least are 6 to 10 M over the whole compile, and 1.2 to 1.4 M of that is two jumps, the statement loop's on a
statement's first token and the expression loop's on an expression's first pair, each found out 24 cycles after its
dispatch with nothing to hide behind. The count, about one a token, is still what bounds this shape.
