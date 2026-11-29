# The tape path: one core, built for throughput (#3743): design

Status: built and opt-in ([#3743](https://github.com/buster14a/buster/issues/3743),
[#3745](https://github.com/buster14a/buster/pull/3745)); its tuning is in progress
([#3747](https://github.com/buster14a/buster/pull/3747) is the second round). The owner asked on 2026-11-29 for
a redesign of a plain `-c` of one C file with one goal: several GB/s of source on **one core** for `sqlite3.c`, or
the nearest to it that can be reached, on a base that can grow to clang's feature set. This page is that design, the
measurements it rests on, where it stands and what stands between it and the goal. Every figure is the 9700X's,
under the lock, on the frozen `sqlite3.c` (9,507,037 bytes) with the 9700X job's options, unless a line says
otherwise; [the record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/tape-path-3743-2026-11-29)
has the harnesses, the scripts and every reading. [The guide](commands/tape.md) has the commands.

## Where it stands

One Release build for `znver5` at #3747's `c8538956d`, the product run both ways on the same binary (`-c` and
`-c --tape`), whole processes on one CPU, 30 runs each, twice in turn:

| | the direct path | the tape path | the tape path at #3745's merge |
| --- | ---: | ---: | ---: |
| a whole process | 17.13 ms, 0.56 GB/s | 13.07 ms, 0.73 GB/s | 14.2 ms, 0.67 GB/s |
| user cycles | 86.0 M | 66.3 M | 72.9 M |
| the kernel's cycles | 7.84 M | 4.76 to 4.91 M | 5.06 M |
| instructions | 242.32 M | 166.47 M | 197.19 M |
| mispredicted branches | 890 K | 788 K | 797 K |
| a compile in a process that compiles 31 times (the harnesses) | 16.52 ms | 12.48 ms | 13.68 ms |
| the object | 2,056,632 bytes, 1,253,275 of code | 1,449,648 bytes, 960,278 of code | the same |

(The direct path's first turn read 17.60 ms of CPU and 20.4 ms elapsed +- 12% right after the build; the row is its
second. The harness rows: `direct_main.c` at main `e7f9c792`, `tape_main.c` at the head.) The object links into
SQLite's shell, which gives clang's output on the repository's SQL scripts (`tests/sqlite`); 212 of c-testsuite's
220 single-exec programs compile by the path and run as clang's do (the other 8 are refused by name); the front's
tokens are clang's on `sqlite3.c`, `shell.c` and those 220; and `test-tape` runs 44 programs compiled by it against
clang's results.

That is a compiler that works and has 31% more throughput than the one it stands beside. **It is not the one that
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
16-byte compare.

### The front (`c_tape_front.c`)

- **The block lexer.** 64 bytes a step in AVX-512: a byte's class by one `vpermi2b`, then masks for words, numbers,
  punctuators (two- and three-byte operators by shifted compares, their kinds by `vpermb` tables), comments (the
  opens taken from the closes, one subtraction, where a block's comments open and close in turn) and a line's first
  token (a carry). The kinds of a block's tokens are one
  `vpcompressb`. What masks cannot say (a literal, a number with a point or an exponent, a line splice, a `#`) is an
  *event*: the block is cut there and scalar code takes the one token. Whole blocks inside a comment cost a compare.
- **Names** are looked up from the masks' starts and ends against the slot pairs.
- **Skipped groups** are passed by masks, without tokens: only a `#` that starts a line's directive is read, and a
  block with no `#`, quote, backslash or comment edge moves two carries and nothing else.
- **Directives and macros.** The preprocessor is an engine with explicit frames, not recursive calls. An object-like
  macro whose body is one token is answered by its name's slot (the lexer writes the body's token and never sees a
  macro); an object-like macro's expansion is kept while no name it read is defined again (an *epoch*).
- **Plans.** A function-like macro's uses run from a plan, made once an epoch by the engine itself: it expands an
  invocation whose arguments are *markers*, one token each that no rule of the expansion looks into, and what comes
  out is the plan, the expansion's tokens with the markers among them. A `##` that meets a marker leaves a marker of
  its own, for a token each use makes. So a body that invokes other macros and pastes, as each of `<math.h>`'s
  declarations does through some fifteen invocations, is one copy with a few names made, not fifteen expansions. A
  use checks that its arguments are what one token would have been (final tokens and object-like macros' names whose
  kept expansions have their parentheses in pairs and their commas inside them; a `##` operand of one token or none)
  and is the engine's when they are not, so the plan never has to be right about what it cannot see.
- **Files.** The main file is mapped; headers are read (below); a header's guard is remembered so that a second
  `#include` of it opens nothing.

### The generator (`c_tape_cc.c` and its parts)

- **Pair dispatch.** The expression loop jumps once on an operand and the token after it (`x )`, `x ,`, `x +`,
  `7 ;`), which the dispatch experiment found to be the one form that lowers mispredictions (0.43 to 0.30 a token).
- **A value stack and an operator stack**, 16-byte values (an immediate, a frame slot, a global, a register, the
  flags), 32-bit type handles. Code is written as the operators reduce: no tree.
- **Bindings by id**: a name's value is `bindings[id]`, with an undo log for scopes.
- **Code by words.** An instruction is assembled in a register and stored as one 8-byte word; a rel32 to a static
  function not yet defined is a fixup, not a relocation.
- **The object** (`c_tape_elf.c`): sections, symbols, relocations and one FDE a function, written with `writev` over
  the file without truncating it first.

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
is 7.2 M.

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
takes as many again, and on btrfs costs seven times the write.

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

- **Warnings and most errors.** It prints nothing. A unit with a syntax error, an undeclared name or a type it
  doesn't know leaves for the paths behind it, which report; but it does not check everything the full pipeline
  checks, so it accepts some invalid programs. Parity needs the checks, in the generator's reductions where the
  types are at hand.
- **Language.** It leaves a unit for: `_Complex`, a bit-field in a 64-bit unit, `long double` arithmetic, vectors,
  inline assembly, VLAs, digraphs and trigraphs, a multi-character constant, and what `test-tape`'s refusals and the
  bail log (`BUSTER_TEST_TAPE_BAILS`) name.
- **Evaluation order.** Where C leaves it open, the path's choice can differ from clang's: in `g - f()` with an `f`
  that writes `g`, it reads `g` after the call and clang reads it before. Parity with clang's objects' behaviour
  needs clang's order.
- **Output.** No debug information, no `-MD` (the direct path takes those units), `-O0`-style code only.
- **Tests in CI.** `test-tape` runs in the correctness inventory. The c-testsuite and SQLite's tests were run through
  the path's harness during development; they are not CI rows for it yet.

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
66.1 M, all three 66.3 M against 66.2 M). The earlier profile-guided build is the same reading. So the generator's
33 M cycles are a front end's: jumps it mispredicts and code it has to fetch again, with the
work itself a minority. What would change it is a generator whose hot path is half the size: forms of operands and
operators as tables with one emitter each, not a specialized block for each form. That is a second generator, not
a tuning of this one.

## What is left to take out

In the order of what the measurements above say each is worth; cycles of a compile on the 9700X at #3747's head
(66.3 M the user's, 4.8 M the kernel's).

| | M cycles | how |
| --- | ---: | --- |
| the generator's code (33 M: 1.2 M instruction-cache fills, 440 K mispredictions) | 5 to 8 | a hot path that fits the instruction cache: operand and operator forms as tables with one emitter each (its 95% is 38 KB today); the value stack's top, the operator stack's top and the code cursor in registers through the expression loop |
| the generator's mispredictions (13 M) | 3 to 5 | the tests that follow no pattern gathered into one indexed jump or a select, as the emitter's five were (20 K fewer mispredictions, 1.4 M cycles): `switch (v->kind)` in the value code, the reducer's `switch (op.kind)`, the reduce-until loops, the statement end's loop, the member table's probe |
| the front's lexer (13 M: about 300 instructions a block of text, 21 cycles a name) | 4 to 6 | tokens written straight into the window where a block has no macro's name (97% of tokens); the block's predicates kept in vectors; 24 bytes of a name in its slot, so that a name of 17 to 24 bytes needs no second compare |
| a directive's line (the line lexer is 2.4 M for 7,666 calls, about 320 cycles each whatever the line's length; 4,382 are left now that a paste's name doesn't call it) | 1 | a lighter reader for a short line |
| skipped groups (2.9 M for 3.48 MB) | 0.3 | of the 24,183 skipped blocks that still take every mask, 13.7 K hold a comment's edge or follow one, 5.7 K a `#`, and 2.8 K only quotes: the last are all a cheaper path could take |
| repeated prototypes (31 K tokens) | 1 | a file-scope prototype whose tokens, but for the name, are an earlier one's takes that one's type |
| the kernel (4.8 M) | 0.3 | the generator's tables are some 600 base pages in thirty spans, each under the 63 pages a huge page pays for; they share one only if they can move as they grow, as the front's heap does |

Taken out since #3745: the front's expansion, 4.7 M of the 3 M it was put at (the engine's work is a third of what
it was), and 1.6 M of the lexer's and the skips'. Looked at and left: the arguments of the 8,041 macro calls that use
no parameter (lexing their 51,035 tokens costs about what cutting the lexer's block at each call would), and the
block lexer's mask moves (46 moves between mask and general registers in `front_lex_text` for 45 compares; the few
that mask logic could save are 3% of a block's instructions).

That is 14 to 22 M of today's 71 M, which would put the compile near 9 to 10.5 ms, 0.9 to 1.05 GB/s. The budget at
the top (28 M, 1.9 GB/s) needs each stage at about a third of its instructions and half its mispredictions, and
nothing measured here says how to get the second half of that: a quarter of C's tokens are not predictable from what
came before them, the 0.30 mispredictions a token of the dispatch experiment are a floor for a compiler that decides
at each token, and a generator that covers C's forms one block each does not fit the instruction cache. The honest
reading is that **one core's reach with this shape is between 1 and 1.5 GB/s** for this file, and that several GB/s
on one core needs a compiler that does not decide token by token.
