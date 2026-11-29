# The tape path: one core, built for throughput (#3743): design

Status: built and opt-in ([#3743](https://github.com/buster14a/buster/issues/3743),
[#3745](https://github.com/buster14a/buster/pull/3745)); its tuning is in progress. The owner asked on 2026-11-29 for
a redesign of a plain `-c` of one C file with one goal: several GB/s of source on **one core** for `sqlite3.c`, or
the nearest to it that can be reached, on a base that can grow to clang's feature set. This page is that design, the
measurements it rests on, where it stands and what stands between it and the goal. Every figure is the 9700X's,
under the lock, on the frozen `sqlite3.c` (9,507,037 bytes) with the 9700X job's options, unless a line says
otherwise; [the record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/tape-path-3743-2026-11-29)
has the harnesses, the scripts and every reading. [The guide](commands/tape.md) has the commands.

## Where it stands

| | today's direct path (main `e7f9c792`) | the tape path |
| --- | ---: | ---: |
| a whole process | 17.51 ms, 0.543 GB/s | 15.09 ms, 0.630 GB/s |
| user cycles | 87.12 M | 78.19 M |
| the kernel's cycles | 10.03 M | 5.36 M |
| instructions | 242.24 M | 205.12 M |
| mispredicted branches | 894 K | 869 K |
| page faults | | 923 |
| a compile in a process that compiles 31 times | 16.52 ms | 14.70 ms |
| the front | 36.9 M cycles | 39.6 M (51% of the profile) |
| the generator | 47.0 M cycles | 35.2 M (46%) |
| the object | 2,056,632 bytes, 1,253,275 of code | 1,449,648 bytes, 960,278 of code |

The tape path's column is its harness (`tape_main.c` around `c_tape_try_compile`, the direct path's request) at
`tape-int` `ee21566b` with the front's `3eede84a`; today's is the product. The object links into SQLite's shell, which
gives clang's output on the repository's SQL scripts (`tests/sqlite`), and `test-tape` runs 42 programs compiled by
the path against clang's results.

That is a compiler that works and is 14% faster than the one it stands beside, not yet the one that was asked for:
both of its stages are about three times over the budget below. The sections that follow say what the budget is,
why the design is this one, and what is left to take out.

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
- **The lexer**: 77,395 blocks at about 40 cycles of vector work and 292,360 lookups at about 8 is 5.4 M cycles
  before any directive or macro.

The budget this design was sized to: the front 12 M cycles, the generator 12 M, the kernel 3 to 4 M: 28 M, 5.1 ms,
**1.9 GB/s**. With each row at an excellent implementation's cost and not its floor (18 M each) it is 40 M, 7.3 ms,
1.3 GB/s. 3 GB/s would need the whole compile in the cycles the lexer and the dispatch alone take; nothing measured
here says a per-token compiler reaches it on one core.

## The shape

```
bytes --front--> windows of final tokens --generator--> x86-64 code --> the object
```

- **One pass, no stream of the unit.** The front lexes, interns names, runs directives and expands macros into a
  small window of *final* tokens: a kind byte and a 32-bit word each (`Tape.kinds`, `Tape.data`). The generator
  reads the window once, writing code as it goes, and asks for the next with `tape_refill(tape, keep)`, which moves
  the tokens it still needs to the window's start. Nothing of the unit is kept but what the object needs: no token
  stream, no tree, no IR. A window is about a thousand tokens, 5 KB, and stays in the first-level cache between the
  stage that writes it and the stage that reads it; each stage runs about a hundred thousand cycles at a time, so
  its code and its predictor state stay warm too.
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
  punctuators (two- and three-byte operators by shifted compares, their kinds by `vpermb` tables), comments (a
  prefix XOR of the opens and closes) and a line's first token (a carry). The kinds of a block's tokens are one
  `vpcompressb`. What masks cannot say (a literal, a number with a point or an exponent, a line splice, a `#`) is an
  *event*: the block is cut there and scalar code takes the one token. Whole blocks inside a comment cost a compare.
- **Names** are looked up from the masks' starts and ends against the slot pairs.
- **Skipped groups** are passed by masks, without tokens: only a `#` that starts a line's directive is read.
- **Directives and macros.** The preprocessor is an engine with explicit frames, not recursive calls. An object-like
  macro whose body is one token is answered by its name's slot (the lexer writes the body's token and never sees a
  macro); bodies are stored expanded where their own macros allow it; function-like expansions run from *plans* made
  at definition.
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
the first build showed for the identifier table on the 9700X. With these the compile's page faults went from 2,101
to 923 and the kernel's cycles are half of the direct path's.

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
- **Output.** No debug information, no `-MD` (the direct path takes those units), `-O0`-style code only.
- **Tests in CI.** `test-tape` runs in the correctness inventory. The c-testsuite and SQLite's tests were run through
  the path's harness during development; they are not CI rows for it yet.

## What is left to take out

By the profile of the table above (cycles of a compile, the 9700X):

| | M cycles | what it is |
| --- | ---: | --- |
| `front_lex_text` | 15.1 | the block lexer and the names' lookups: about 110 cycles a block of text and 21 a name |
| the front's expansion (`front_engine`, `front_substitute`, `front_segment`, `front_emit`) | 9.4 | 20,933 expansions, mostly glibc's nested pasting macros in `<math.h>` |
| the front's directives and skips (`front_lex_line`, `front_skip`, `front_directive_name`) | 6.0 | 11,901 directive lines, 3.48 MB skipped |
| the names the slot pair misses (`tape_intern_slot`), the window's moves | 2.7 | |
| the generator's expressions (`tape_cc_expr`, `tape_cc_reduce`, `tape_cc_binary`, `tape_cc_call`) | 15.0 | |
| the generator's statements and declarations (`tape_cc_function`, `tape_cc_declaration`, the specifiers and declarators) | 10.4 | |
| the generator's values and encoding (`tape_x_rm`, `tape_cc_to_reg`, `tape_cc_load_into`, `tape_cc_store`) | 4.5 | |
| the kernel | 5.4 | 923 page faults, the files, the process |

The generator runs 112 instructions and 0.64 mispredicted branches a token where the budget has 40 and 0.3; the
front 124 M instructions where its floor is about 40 M. The work in hand is those two.
