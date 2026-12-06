# The tape path's code supply (#3743): three candidates, the layout experiment, and why none is built

Status: measured, **not built**. [The tape path's document](tape-path.md#what-is-left-to-take-out) leaves one core's
reach with this shape at about 0.8 GB/s, and the two designs measured after it, [compiling by
columns](tape-columns.md) and [function bodies on more than one thread](tape-bodies.md), are not built. This page
asks the next question of the same path ([#3743](https://github.com/buster14a/buster/issues/3743)): from the cost
structure of main `d7083aa6`, what is the next architectural step for one thread? It derives that structure, sets
out three candidates, runs the strongest one's experiment and reads the other two by what it found:

- **The compile today** is 76.4 M cycles for `sqlite3.c` on one hardware thread: 8.0 a source byte, 107 a final
  token, 0.68 GB/s. 45% of its dispatch slots have no op from the front end, which reads as a compiler waiting for
  its own code: 12.7 M op-cache misses and 3.8 M instruction fills from the second-level cache a compile.
- **Three candidates**, each a way of having the code at hand: the same instructions laid out by a trace of a
  compile (by layout), like statements after like (by order), and a body in two passes with a tape of operations
  between them (by phases).
- **The experiment** was the layout's, as a dose and its response in the whole compiler on whole units: three
  layouts that leave the instructions as they are and take out 30 to 38% of the taken branches, 6 to 13% of the
  op-cache misses and 15 to 33% of the fills; the same chains in a random order; the same blocks shuffled. **It
  gains nothing**: +1.1 to +2.4% user cycles on `sqlite3.c` and +0.0 to +0.5% on RAD's units on one thread, -0.4 to
  +1.2% with the front on a second thread, -1.2 to +1.4% on four small units. The shuffle costs 12 to 23%, and code
  compiled for size (29 to 40% less of it) 8 to 16%. Only where two compiles share a core's two threads is a layout
  ahead, by 1 to 2% of the wall time. (A build is one placement of its code, and a placement alone moves a compile
  by 1 to 3%: these rows rule out a gain of the size the premise had room for, and the benchmarks rule out the
  rest.)
- **Why.** With its branches predicted the 9700X hides where code comes from. What the compile pays for is its
  mispredicted branches, and a restart's price is not the code's place. A mispredicted branch that no older work
  outlasts costs **the cycles it waits from dispatch to completion, plus 14**: 20 at the least, 32.5 in
  `sqlite3.c`. Where older work that the right path waits for is still under way when the branch is found out, the
  restart hides behind it, cycle for cycle, down to nothing. The processor's samples of the compile put a
  misprediction between 14.0 and 32.5 cycles by that: 11.2 to 26.1 M of its 70.8 M user cycles.
- **So** the layout is rejected, and with it the premise the other two were built on; they fall back on what their
  own studies measured, a wash and a loss. What is left is narrower than an architecture: the mispredicted
  branches' lateness. Their waits above the least are 6.3 to 10.0 M cycles (9 to 14%) over the whole compile, and
  the first piece is named: two jumps, the statement loop's on a statement's first token and the expression loop's
  on an expression's first pair, 76 K mispredictions a compile that are found out 24 cycles after their dispatch
  with nothing to hide behind. With their targets in a register before they are fetched they would be 1.2 to 1.4 M
  cycles less, 1.7 to 2.0%. They are not built.

Every figure is the 9700X's, under the lock, from Release builds for `znver5` at main `d7083aa6`, unless a line says
otherwise: one thread is CPU 3, one core is CPUs 3 and 11 (its two hardware threads), two cores are CPUs 3 and 4.
The units are the frozen `sqlite3.c` and three of the RAD Debugger's (the GUI's `raddbg_main.c`, the server and
metagen), compiled with `--tape -c`; every build of the experiment wrote the same object for each unit. [The
record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/tape-supply-3743-2026-12-06)
has the patch, the layouts, the trace, the scripts and every reading.

## The compile, and what it is divided by

Every rate on this page has one denominator unless a line names another: **one compile of the frozen `sqlite3.c`
by `--tape -c`, the whole process from its `exec` to its exit, on one hardware thread.** A *source byte* is one of
the main file's 9,507,037 (the headers it includes are not counted, as in the path's own page); a *token* is one of
the 716,157 final tokens the generator reads, after preprocessing. GB/s is the main file's bytes over the process's
wall time; where several compiles run at once it is all their bytes over the time until the last of them ends.

| | a compile | a source byte | a token |
| --- | ---: | ---: | ---: |
| user cycles | 70.79 M | 7.45 | 98.8 |
| the kernel's cycles | 5.56 M | 0.59 | 7.8 |
| **together** | **76.35 M** | **8.03** | **106.6** |
| instructions (user) | 174.05 M | 18.3 | 243 |
| mispredicted branches | 804 K | 0.085 | 1.12 |
| wall time | 13.99 ms: 0.68 GB/s at 5.46 GHz | | |

At that clock 1 GB/s is 51.9 M cycles a compile (5.46 a byte, 72 a token) and 2 GB/s 25.9 M (2.73 and 36). By part
of the path, the cycles and instructions from three profiles by function scaled to the counters, the mispredicted
branches and their waits from the op samples [below](#what-a-misprediction-costs):

| part | user cycles | a byte | a token | instructions | mispredicted | cycles they wait | their cost, [at most](#what-a-misprediction-costs) |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| generator: expressions and values | 23.81 M | 2.50 | 33.2 | 49.84 M | 335 K | 14.9 | 9.7 M |
| front: lexing | 15.17 M | 1.60 | 21.2 | 51.42 M | 119 K | 23.3 | 4.4 M |
| generator: declarations, types, initializers | 7.16 M | 0.75 | 10.0 | 21.86 M | 59 K | 18.3 | 1.9 M |
| generator: statements, control, functions | 6.24 M | 0.66 | 8.7 | 14.06 M | 97 K | 19.6 | 3.3 M |
| front: segments, resolution, the rest | 5.65 M | 0.59 | 7.9 | 11.70 M | 89 K | 21.8 | 3.2 M |
| front: macro expansion | 2.82 M | 0.30 | 3.9 | 7.96 M | 27 K | 17.2 | 0.8 M |
| front: directives and files | 2.68 M | 0.28 | 3.7 | 5.98 M | 40 K | 20.6 | 1.4 M |
| generator: homes census | 2.49 M | 0.26 | 3.5 | 3.68 M | 15 K | 24.0 | 0.6 M |
| front: skipped groups | 1.99 M | 0.21 | 2.8 | 4.14 M | 19 K | 23.9 | 0.7 M |
| generator: instruction bytes | 0.83 M | 0.09 | 1.2 | 1.46 M | 5 K | 13.4 | 0.1 M |
| libc, the object, the rest | 1.83 M | 0.19 | 2.6 | 1.97 M | 13 K | | 0.5 M |
| **the generator** | 40.53 M | 4.26 | 56.6 | 90.90 M | 510 K | 16.4 | 15.5 M |
| **the front** | 28.31 M | 2.98 | 39.5 | 81.20 M | 294 K | 21.9 | 10.6 M |

(The samples name the branch itself; the profiles' own counts of mispredictions, in the record, name where the
compile went on, and differ by up to 27 K a part.)

Three readings of the same 70.8 M user cycles, which the rest of the page sets against each other:

- **By dispatch slot** (eight a cycle): 256.5 M without an op from the front end (45%), 167.1 M retired (30%),
  69.8 M dispatched and thrown away (12%), 73 to 84 M stalled by the back end (13 to 15%). The op queue is empty in
  20.6 M cycles and the reorder buffer in 11.1 M.
- **By a fit over 77 functions**: 0.18 cycles an instruction and 46 a misprediction (R² 0.990); or, with the
  op-cache misses as a third term, 0.18, 28 and 1.16 a miss (R² 0.991).
- **By interval**: a compile is 804 K stretches of 216 instructions and 88 cycles, each ending in a branch that went
  the wrong way. By the two rules [below](#what-hides-a-restart), 14.0 to 32.5 of the 88 cycles are that branch's,
  and the others run the 216 instructions at 2.9 to 3.9 a cycle.

## The decisions, from the bytes to the object

What is decided, where, what the decision waits for, what C orders there, and what it costs a compile of
`sqlite3.c`. A mispredicted branch's *wait* is the cycles from its dispatch to its completion, which is when it is
found out.

| the decision | where | what it waits for; what C orders | a compile |
| --- | --- | --- | --- |
| **a byte's class, a token's ends and kind** (decoding, from the bytes) | `front_lex_text`, `front_lex_plain`: one `vpermi2b` a 64-byte block, masks, one `vpcompressb` | nothing inside a block is ordered; its loops wait for the end of the block's vector chain, and what masks cannot say (a literal, a number with a point, a splice, a `#`) cuts the block | lexing 15.17 M, 21.2 a token; 119 K mispredictions that wait 23.3, the longest of a large part |
| **a name's identity** (binding, its first half) | the identifier table: a CRC32, one line of 32 bytes, a 16-byte compare; the slot answers "which name, a keyword, a macro" together | the table as it is at that byte: `#define` and `#undef` are ordered | inside lexing: about 13 cycles each of 292,360 names |
| **whether text is active, and what a macro's name stands for** | `front_condition`, `front_skip`, the engine and its plans, `front_segment`, `front_resolve`, `front_window_fill` | macro state, conditional groups and `#include` are C's order and one thread's; between two directives the text is free | 13.14 M, 18.3 a token; 175 K mispredictions that wait 17 to 24 |
| **a token's handler** (decoding, in the generator) | `tape_cc_expr`: one indirect jump on a pair of tokens' byte, its target loaded a handler ahead; `tape_cc_function`'s switch on a statement's first token | the token before it. A quarter of C's tokens are news | `tape_cc_expr` 8.52 M with 152 K mispredictions that wait 16.5; `tape_cc_function` 5.14 M with 92 K that wait 19.6 |
| **a name's meaning** (binding, its second half) | `bindings[id]`, a 16-byte value copied; a scope's end undone from a log; a typedef's name decides whether a statement declares | declarations before uses, scopes, typedef visibility: the strictest order in the path | in the operand handlers and the declarations' rows |
| **types** | specifiers and declarators (`tape_cc_spec_token`, `tape_cc_declarator`); an operator's conversions and result (`tape_cc_binary`, `tape_cc_convert_narrow`) | a declarator's tokens in order; an operator's operands before it | declarations 7.16 M, 10.0 a token, 59 K that wait 18.3 (`tape_cc_spec_token`'s 10 K wait 26.5) |
| **reduction** | the operator stack: `tape_cc_reduce`, `tape_cc_call`, `tape_cc_open_paren`, `tape_cc_index` | precedence, from tables; the order of side effects | 3.02 M and 3.33 M; 33 K that wait 14.1 and 57 K that wait 13.2, the shortest |
| **where a value is** (materialization) | a value's kind (an immediate, a frame slot, a global, an indirect, a register, the flags): `tape_cc_load_into`, `tape_cc_to_reg`, `tape_cc_deref`, `tape_cc_store_classes` | the operand's kind, just copied from its binding | 3.6 M in those four; 16 K that wait 17.5, 10 K that wait 9.3 |
| **registers** | temporaries from a mask of free ones, none kept from a statement to the next; homes: a census of each body before its code (`tape_cc_census`) | the census reads a body's tokens ahead of its code: the path's one look ahead | the census 2.49 M, 3.5 a token; 15 K that wait 24.0 |
| **relocations and fixups** | a relocation is appended as its instruction is written; a call of a static function not yet defined is a fixup filled at the unit's end; a forward jump is chained through its own field until its label | an offset in `.text` is the running sum of the code's lengths: code in order | in the next row |
| **the output** | an instruction assembled in a register and stored as an 8-byte word; the object by one `writev` | the sections' layout | instruction bytes 0.83 M, the object 0.10 M, libc's copies 0.48 M; the kernel 5.56 M (fresh pages, the files' mappings, the write) |

Three things in that map decide what another representation could be worth. The cycles are not where the
instructions are: the lexer runs 30% of the instructions for 21% of the cycles, the generator's expressions 29% for
34%, and what separates them is 0.17 and 0.47 mispredicted branches a token. The decisions that cost are few
in kind and each is taken on news: which handler a token gets, which statement begins, where a block of text is
cut, whether a name is a macro's. And what C orders (macro state, bindings, the code's offsets) orders the *stages*,
not those decisions' waits: a branch in `tape_cc_load_into` waits 17.5 cycles for a kind that was copied from the
binding a few instructions before, and no order of C's is in that.

## Three candidates

### The premise they share

The baseline read as a compiler short of its own code. 45% of the dispatch slots have no op from the front end;
the op cache misses 12.74 M times in 53.2 M lookups and 18% of the ops come through the decoders; 3.77 M lines of
code are filled from the second-level cache. A trace of every instruction of one compile (174.4 M of them) says why
it could be so. The generator runs 40,066 distinct instructions, 90% of its work in 8,915 of them (35.7 KB) and 99%
in 17,997 (71.1 KB); the front's are 25.4 KB and 54.1 KB; the op cache holds about 6,000 ops and the instruction
cache 32 KB. The blocks entered 1,024 to 16,383 times a compile are 46 KB of generator and 33 KB of front, and they
run 84 M of the 174 M instructions. Fetch samples put 15.4 M cycles (summed, and overlapping other waits) on the
1.23 M fetches a compile that complete from the second-level cache, two thirds of them in those blocks. And the fit
with three terms prices the op-cache misses at 14.8 M cycles, 21% of the compile, taken out of what the fit with
two charges a misprediction: on that reading [the column study's](tape-columns.md) 46 to 52 cycles a misprediction
were a restart into code that was not at hand.

The path's own page had met a part of this before. [Its second round](tape-path.md#the-second-round-3747) first read
the generator as waiting for code that does not fit the instruction cache, and the profile-guided builds measured
after it bound a fill at about two cycles: 9% fewer instructions, 0.95 M more fills, the same cycles. Those builds
moved the instructions and the mispredictions with the fills, and they priced the instruction cache alone. The op
cache's misses, the fetches that complete from the second level and the slots without an op were not priced by
them, and on the readings above they are five times the fills' 3 M. A layout moves all of them and leaves every
instruction where it was.

### What each would change

| | 1. by layout | 2. by order | 3. by phases |
| --- | --- | --- | --- |
| the change | the tape unit's basic blocks ordered and split by a trace of a compile: what runs is packed and falls through, the rest is out of line. No representation of the program changes | a body's statements compiled like after like ([the column study's ordering](tape-columns.md#order-without-stamps)), set aside by a vector pass over the window, not by the statement loop | a body in two passes: today's reading writes each reduction as an operation word, a second loop makes types, values and code from the words ([the body machine](direct-path-redesign.md#step-2-measured), with what its records cost as the thing to change) |
| 1. work that disappears | the taken branches between blocks that run on (10.4 M a compile), op-cache misses, instruction-cache misses and fills. No instruction of the compile | half the mispredictions of the expression statements and conditions: 30 to 36% of their cycles, measured, on the statements that are 56% of the generator | the reading's code and the emitting's displacing each other at every token |
| 2. work that moves | cold blocks to the unit's end: a rare path pays a jump out and one back | a statement's code to a second pass and to a fragment; strings, static data and symbol numbers to the first pass | types, conversions, values, registers and bytes to the second pass |
| 3. work that appears | none in a compile; in the build a trace, a list of clusters and one more output section | statement ends and keys, a column of bindings, a sort, the gather, the relocations sorted again | the words written and read; a second dispatch, on each word |
| 4. C's order that remains | all of it, untouched: nothing in the compile changes its order | macro state; declarations, scopes, typedefs and labels (29% of the generator); strings and symbols in source order; the code's offsets, by the gather | all that the first pass does today; the second keeps the order of side effects and the code's offsets |
| 5. the most it could give the whole compile (shares of its user cycles) | 14.8 M cycles, 21%, if every op-cache miss went: 6.5 cycles a byte, 86 a token, 0.84 GB/s. A layout reaches a part of that: the op-cache model promised a third of the fills and few of the misses | the column study's rows, in its cycles: 2.5 to 4.1 M (3.5 to 6%; 7.6 to 7.8 a byte, 101 to 103 a token, 0.70 to 0.72 GB/s) with every pass lean, 6.4 to 8.0 M (9 to 11%; 7.2 to 7.4 a byte) with every added cost at zero | the expressions' and the statements' share of the supply, 8.1 M (11%; 7.2 a byte, 95 a token, 0.76 GB/s), if both passes fit the op cache; every decision of today's loop is still taken, once, in one of the two |

And the costs a representation brings with it, heading by heading:

| | 1. by layout | 2. by order | 3. by phases |
| --- | --- | --- | --- |
| classification | in the build: a block is hot if the trace entered it 1, 64 or 1,024 times | a statement's end (0.24 to 0.27 cycles a token) and key (11 cycles a statement by kinds; 14 to 18, and 2.4 to 3.3 a token, for a key a template could be trusted on) | none new: a reduction knows its operation |
| binding | unchanged | a binding copied beside every identifier token, so that a statement can wait: 1.8 cycles a token, 1.28 M | in the first pass, as today; a word carries the value's 16 bytes or its index |
| storage | the same bytes in another order, 96 to 259 KB of them hot and together | a body's tokens, bindings and fragments of code kept until its second pass: the 80 KB window no longer bounds what is live | a tape a body, 8 to 32 bytes an operation (the body machine: 395 K postfix records of 32 bytes for `sqlite3.c`) |
| decoding | a token's is unchanged; the processor's is not: 16 to 20% more ops come through the decoders | a token's kind is read twice, by the classifying masks and by the generator | a second dispatch, on a word's operation (the body machine's sweep and walk: 104 K mispredicted indirect jumps a unit) |
| ordering | none | the sort (21 to 30 cycles a statement in batches of 2,048 to 8,192; 0.9 M emulated) and the way back | none: the words are in the order of evaluation |
| fixups | the linker's: the parts of a split function jump to each other | jump chains and labels need final places: code to fragments, a gather (25 to 61 cycles a statement; 0.65 M emulated), `.rela.text` sorted by offset again | as today |
| diagnostics | unchanged: the same code runs, and what leaves the path is out of line | the path says nothing itself; a statement it cannot compile [leaves the unit](tape-path.md#the-shape), found a pass later and out of order, so the first reason by position has to be kept | a type's refusal comes in the second pass, a body late |
| fallback | unchanged | the whole unit leaves, as today, after more work is spent | the same |
| setup | none in a compile; in the build a trace (109 s, single-stepped), the layout and a second link, and a profile that ages with the source | the keys' table and the batches, a unit; nothing before the first body | a tape reset a body |
| small inputs | measured [below](#small-units): nothing, either way | a batch of few statements has no like to follow (half the tokens are in shapes outside the 256 commonest), and the column and the gather are paid all the same | the two passes' entries, a body: `sqlite3.c`'s 1,385 smallest bodies have 1.5 operators to a group |

### Against the column study and the body study

[The column study](tape-columns.md) failed on four mechanisms: (a) an exact key's repeats are 16.5% of the
generator and the lookup costs what stamping them saves; (b) a statement compiled away from its place costs 70 to
105 cycles before any order, 2.5 M; (c) code gathered from fragments gives back mispredictions that the order took
(1.1 to 1.7 a statement); (d) the ordered third, resolve, stays. [The body study](tape-bodies.md) failed on three:
(e) bodies away from their place cost 4 to 12% (the record, the merge, the tied bodies entered cold); (f) on one
core the second thread shares everything with the first, and the pipe already has it; (g) the front is one thread.

- **By layout** meets none of them, which is what made it the strongest. Nothing is deferred, recorded, merged or
  gathered, so (b), (c) and (e) cannot arise; it needs no repeats (a); it applies to the ordered third and to the
  front as to the rest (d, g); it is one thread's (f). Its ceiling is the largest of the three. And the assumption
  it changes is one both studies shared without testing: that part of what a misprediction costs is the code's
  supply, so that the cycles could come back with the instructions and the mispredictions left exactly as they are.
- **By order** changes (b): the 70 to 105 cycles were the generator's own statement loop finding a statement's end
  by reading it; masks find the ends for a quarter of a cycle a token. It keeps (c) and (d). The study's own lean
  rows are this candidate, 1.09 to 1.15 on the generator; it could be more only if a second pass over one shape at
  a time also had its code at hand in a way the generator in source order does not.
- **By phases** changes (e)'s record and the body machine's: no postfix records with keys made by vector passes (41
  cycles a token before a type is made) but the reductions today's loop already makes, a word each. It keeps (d),
  and it stands on the supply alone: no decision goes away.

So the three have one premise, the first tests it at no cost to a compile, and its answer prices the supply for the
other two before either is built.

## The experiment

The tape unit's code is laid out from the trace by clang's `-fbasic-block-sections=list=` over the same source and
flags, the listed blocks linked first in the given order:

| build | what |
| --- | --- |
| `L1`, `L64`, `L1024` | the blocks entered at least 1, 64 and 1,024 times in the trace (259 KB, 171 KB and 96 KB of the unit's 641 KB), each function's in chains along the transfers taken most (Pettis and Hansen's), the rest out of line |
| `RC` | `L1`'s chains in a random order: the same fall-throughs on other lines |
| `SH` | `L1`'s blocks in a random order: every fall-through a jump |
| size 1, size 2 | another dose: every function of the unit, or the generator's, compiled for size (40% and 29% less code) |

It is a dose and its response in both directions: if the supply is worth what the fit says, the three layouts gain
and the shuffle loses in proportion to the misses and fills each moves. Nothing is emulated. It is the compiler,
linked each way, compiling whole units to the same objects (the logs carry the hashes), so what a layout brings
with it (the jumps between a function's hot part and its cold one, the decoders' larger share, the kernel's work
for a rearranged text) is in every figure. The trace is `sqlite3.c`'s, so for RAD's units the layout is a profile
of another program, as a shipped compiler's would be.

### One hardware thread

User cycles and what moved, against main's build (medians of 8 rounds for `sqlite3.c` and 6 for the others, the
builds taken in turn, each row of counters in a lock hold of its own):

| `sqlite3.c` | main | `L1` | `L1024` | `L64` | `RC` | `SH` |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| user cycles | 70.789 M | +1.3% | +2.4% | +1.1% | +1.1% | +12.8% |
| instructions | 174.050 M | +0.0% | +0.1% | +0.1% | +0.1% | +7.3% |
| mispredicted branches | 0.804 M | +3.9% | +4.0% | +3.6% | +3.0% | -4.1% |
| taken branches | 10.414 M | -38.3% | -35.3% | -38.2% | -37.7% | +124.3% |
| op-cache misses | 12.719 M | -8.6% | -6.1% | -10.2% | -10.4% | +40.3% |
| ops from the decoders | 42.453 M | +19.5% | +17.3% | +16.0% | +15.6% | -4.3% |
| instruction fills from L2 | 3.784 M | -31.5% | -30.1% | -32.9% | -23.9% | +73.1% |
| cycles with the op queue empty | 20.669 M | +0.0% | +3.2% | -0.2% | +0.6% | +28.2% |
| the kernel's cycles | 5.563 M | +1.3% | +0.7% | +0.5% | +0.5% | +2.7% |

| user cycles | main | `L1` | `L64` | `RC` | `SH` |
| --- | ---: | ---: | ---: | ---: | ---: |
| `raddbg_server_main.c` | 51.821 M | +0.2% | +0.5% | +0.0% | +16.0% |
| `raddbg_main.c` | 284.952 M | +0.3% | +0.5% | +0.3% | +17.1% |
| `metagen_main.c` | 45.379 M | | +0.5% | | +16.6% |

The 32 readings of main's build for `sqlite3.c` span 70.67 to 71.00 M and `L64`'s 71.42 to 71.83 M: the two builds
differ, and no layout is the faster one. In RAD's units the layouts take out 29.5 to 30.6% of the taken branches,
9.7 to 12.8% of the op-cache misses and 15.3 to 24.6% of the fills, and leave the mispredictions within 1.2% and the
cycles within 0.5%. In wall time `L64` is +1.2% for `sqlite3.c` (13.99 ms) and for `raddbg_main.c` (58.20 ms), and
`SH` +11.9% and +15.7%. Compiled for size, `sqlite3.c` takes 8.2 to 11.0% more cycles for 12.7 to 20.4% more
instructions, with 18 to 28% fewer fills and 1.5 to 2.6% fewer mispredictions; the server unit 10.1 to 15.9% more.

**What one placement can say.** A build is one placement of its code, and a placement alone moves this path's
cycles: [the path's sweeps](tape-path.md#the-generators-round-3749) of eight placements, a pad of nops ahead of the
code, move one build's compile of `sqlite3.c` by 0.6 to 1.8 M from end to end (1 to 3%) and, in their logs, its
mispredictions by 4 to 9 K. No sweep was run here. The four layouts are four placements of the hot blocks (`RC` is
`L1` on other lines) and span 1.3% among themselves; main's build is one. So these rows do not show that a layout
is slower, and they could not have shown a gain of 1%. What they show is that no gain of the size the premise had
room for is there: a third of the fills and of the taken branches gone in every layout, and on no unit a build
ahead of main's. That the last 1 or 2% is not there either is the benchmarks' to say, [below](#why), and not
these rows'.

### Small units

Where a compile is mostly its start, the same: an empty file, `hello.c` (`<stdio.h>` and one call) and two of Lua
5.4.8's units, 6 rounds of 100 compiles a row.

| | main: user cycles | `L1024` | `L64` | `SH` | main: the kernel's | page faults: main; the others |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| an empty file | 211 K | -0.8% | -0.6% | +16.8% | 542 K | 90; 89 to 91 |
| `hello.c` | 1.429 M | +1.3% | -1.2% | +22.2% | 1.371 M | 266; 267 to 268 |
| Lua's `lapi.c` (36 KB) | 5.666 M | +1.4% | +0.4% | +18.5% | 2.064 M | within 0.4% |
| Lua's `lvm.c` (59 KB) | 10.695 M | +1.2% | +0.4% | +19.4% | 2.570 M | within 0.3% |

The kernel's cycles are +0.2 to +2.0% for the two layouts. The Lua units' wall times follow their cycles (+0.5% and
+1.2 to +1.3%); the two smallest units' are too unsteady to read (0.12 to 0.25 ms for the empty file in every
build).

### One core, both hardware threads

Two ways to fill a core: the front on the sibling thread (`--tape-pipe`), and two plain compiles at once.

| | main | `L1` | `L64` | `SH` |
| --- | ---: | ---: | ---: | ---: |
| piped, `sqlite3.c`: user cycles of both threads | 90.809 M | -0.4% | -0.3% | +18.4% |
| piped, `sqlite3.c`: wall time (0.78 GB/s) | 12.229 ms | | -0.0% | +16.5% |
| piped, `raddbg_main.c`: user cycles of both threads | 392.192 M | | -0.4% | +22.7% |
| piped, `raddbg_main.c`: wall time | 51.054 ms | | +0.1% | +20.5% |
| two compiles of `sqlite3.c` at once, both done (0.85 GB/s) | 22.499 ms | | **-2.2%** | +19.1% |
| two compiles of `raddbg_main.c` at once, both done | 95.070 ms | | **-1.1%** | +21.8% |

This is the one place a layout is ahead. The two threads share the op cache and the instruction cache, the layouts
take 4.3 to 5.6% of the cycles the op queue is empty there, and two compiles that each run the whole path gain 1 to
2%; the pipe, whose threads run different code, gains 0.3 to 0.4% of its cycles and none of its time. The gain is
one build's, `L64`'s at its one placement, on two units: it is of the size a placement moves a compile that runs
alone, and no sweep says how much of it is the layout's.

### Several cores

| | main | `L64` | `SH` |
| --- | ---: | ---: | ---: |
| piped on two cores, `sqlite3.c`: user cycles | 70.978 M | +1.0% | +12.5% |
| piped on two cores, `sqlite3.c`: wall time (0.94 GB/s) | 10.101 ms | +1.3% | +12.2% |
| piped on two cores, `raddbg_main.c`: wall time | 40.417 ms | +0.4% | +15.9% |
| four compiles of `sqlite3.c` at once on four cores, all done (2.2 GB/s) | 17.117 ms | +0.5% | +9.5% |
| eight at once on eight cores, all done (3.9 GB/s) | 19.580 ms | +0.7% | +9.0% |
| eight of `raddbg_main.c` at once on eight cores | 80.923 ms | +0.1% | +12.3% |
| fourteen of `sqlite3.c` at once on both threads of seven cores, all done (4.6 GB/s) | 29.003 ms | **-2.3%** | +16.1% |
| fourteen of `raddbg_main.c` at once on both threads of seven cores | 132.066 ms | **-1.3%** | +16.7% |

A core to a compile, the layout loses what it loses alone. With both threads of every core busy (seven cores: CPU
10, the second thread of the eighth, was offline that day) it is ahead as it is on one core: 1.3% for
`raddbg_main.c`, and for `sqlite3.c` 2.3% by the median of six rounds or 1.0% without the one round another
process disturbed (main's build read 48.8 ms in it).

## Why

### Predicted, the code's place is hidden

A benchmark (`restart.c` in the record): blocks of 23 instructions, one 64-byte line each, that end in an indirect
jump to the block a sequence names next, the sequence either a fixed order (every jump predicted) or random (every
jump mispredicted).

| the code | every jump predicted: cycles a block | a mispredicted jump adds | of that, the reorder buffer empty |
| --- | ---: | ---: | ---: |
| 0.25 to 16 KB (in the op cache) | 4.64 to 4.70 | 23.7 to 23.9 | 14.9 to 15.2 |
| 20 to 32 KB (the decoders, from the instruction cache) | 6.21 to 6.47 | 23.8 to 25.4 | 15.7 to 17.1 |
| 48 and 64 KB (a fill from L2 for every block) | 6.39 | 30.0, 32.4 | 21.6, 24.2 |
| 128 KB to 1 MB | 6.51 to 8.43 | 36.8 to 49.5 | 28.3 to 41.1 |

Predicted, a block from the decoders costs 0.07 cycles an instruction more than from the op cache, and a fill from
the second-level cache for every block costs nothing beyond that until the code is a megabyte: the fetch runs
ahead of the decoders. That is the layouts' whole result. They trade op-cache misses for longer runs through the
decoders (6 to 10% fewer misses, 16 to 20% more ops decoded), they take a third of the fills, and the cycles the
op queue is empty do not move, because those were not the fills'. What the shuffle shows is what does cost: 12.9 M
more taken jumps for 9.1 M cycles, 0.7 a jump.

### At a restart the code is at hand

Mispredicted, the benchmark says, the code's place decides: nothing was fetched ahead, and each cycle the right
path's code is late is a cycle more with the reorder buffer empty (15.0 in the op cache, 15.7 to 41.1 beyond it).
But the compile's restarts are not into code that is away. For each mispredicted branch its reorder buffer is empty
13.95 cycles; `L64` reads 14.22, the two size builds 13.57 and 13.74, the shuffle 17.02. Neither a third of the
fills gone nor 40% of the code changes what a restart finds. (The figure answers to the supply, and that is all it
is used for here. It is not the restart's cost and cannot be set against the benchmark's 15.0: it is shorter by
whatever older work is still in the buffer, and [below](#what-hides-a-restart) it goes to nothing while the cost
stays whole.) The reading that fits both tables: the branches that are mispredicted go to the path's hottest code,
which is at hand in any layout, and the code that is not at hand is reached by predicted branches, behind which
the fetch hides it.

### What a misprediction costs

`depth.c` is the same benchmark with the jump's target passed through 0 to 8 multiplications by one, three cycles
each, so that a mispredicted jump is found out later; predicted, they cost nothing (4.3 to 4.8 cycles a block at
every depth).

| the jump's target is late by | 0 | 3 | 6 | 9 | 12 | 18 | 24 cycles |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| a mispredicted jump adds, cycles | 23.2 | 26.1 | 29.5 | 31.4 | 34.3 | 40.1 | 45.6 |
| ops dispatched and thrown away | 62 | 84 | 102 | 115 | 131 | 133 | 167 |

0.93 cycles for each cycle the jump is late. The processor's op samples (IBS: one dispatched op in 250,000 over
2,000 compiles a unit) measure that lateness in the compile itself: a sample has the cycles from its op's dispatch
to its retirement and from its completion to its retirement, and the difference is how long the op waited to
complete, which for a branch is when it is resolved. On `depth.c` the mispredicted jumps read 9.0, 20.2 and 32.0 at
0, 12 and 24 cycles of lateness, and the cost above is the reading plus 14.2, 14.1 and 13.6. So: **a mispredicted
branch that no older work outlasts costs its wait from dispatch to completion, plus 14 cycles.** The least a wait
reads is 6.1 to 6.4, for a branch whose inputs are ready when it is dispatched, and a jump that waits for one load
reads 9.0: 20 and 23 cycles. (In the benchmark the jump is the last of its block to finish, and the next block
waits for nothing the jump waited for. [The next section](#what-hides-a-restart) is the other case.)

| mispredicted branches | a compile | their wait, mean | 25% | 50% | 75% | 90% |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `sqlite3.c` | 0.816 M (the counter: 0.804 M) | 18.5 | 9 | 14 | 22 | 32 |
| its generator | 0.509 M | 16.4 | 9 | 14 | 20 | 28 |
| its front | 0.293 M | 21.9 | 9 | 16 | 28 | 38 |
| `raddbg_server_main.c` | 0.469 M (the counter: 0.469 M) | 20.3 | 9 | 15 | 24 | 35 |
| its generator | 0.187 M | 16.7 | 9 | 14 | 20 | 28 |
| its front | 0.262 M | 23.1 | 10 | 16 | 28 | 40 |

By that rule a misprediction costs `sqlite3.c`'s compile 32.5 cycles and 26.1 M in all, 37% of its user cycles; the
server unit's 34.3 and 16.1 M, 31%. That is the most they cost. The compiles throw away 87 to 98 dispatched ops a
misprediction where a jump on one load throws away 62.

And the compile is behind between its restarts too. In `sqlite3.c` every op waits 17.4 cycles from dispatch to
completion, the predicted branches 14.8 and the loads 16.7, where the benchmark's ops wait 6 to 9: ops arrive
faster than the chains they belong to let them finish. That is the other half of why supply bought nothing, and it
reads the slots again. The 45% without an op from the front end are not a compiler waiting for its code. They follow
its restarts (the op queue is empty 25.8 cycles for each, where the benchmark's least is 11.0 to 11.7) and its taken
branches (the shuffle's jumps add 28% to them); they do not follow the misses and the fills, which the layouts
moved by a tenth and a third without moving them.

### What hides a restart

`behind.c` is the benchmark again with work that outlasts the jump: a chain of 0 to 16 multiplications in each
block, three cycles each, which the jump does not wait for. *Carried*, the chain goes on from block to block, so
the next block's work waits for this block's. *Local*, each block begins its chain anew, so the next block waits
for nothing. The jump waits 9 cycles for its target in both.

| the chain, cycles a block | 0 | 6 | 12 | 18 | 24 | 30 | 36 | 48 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| carried: a block, every jump predicted | 2.5 | 6.4 | 12.4 | 18.4 | 24.4 | 30.4 | 36.4 | 48.4 |
| carried: a mispredicted jump adds | 24.2 | 20.2 | 14.2 | 9.2 | 3.4 | 0.2 | 0.2 | 0.2 |
| local: a block, every jump predicted | 2.5 | 3.4 | 3.4 | 4.0 | 4.6 | 5.1 | 5.8 | 8.0 |
| local: a mispredicted jump adds | 24.2 | 23.2 | 23.3 | 24.3 | 23.1 | 23.6 | 23.1 | 21.7 |
| local: of that, the reorder buffer empty | 15.0 | 15.0 | 10.0 | 5.7 | 0.1 | 0.0 | 0.0 | 0.0 |

Where the right path waits for older work, each cycle of that work is a cycle off the misprediction, and from 30
cycles on a block every jump of the benchmark is mispredicted for nothing (with the jump 12 cycles later the same:
34.7, 26.4, 15.3, 4.3 and 0.2 at chains of 0, 12, 24, 36 and 48). Where it does not, older work hides nothing,
however long it lasts, though the reorder buffer is never empty. So a mispredicted branch has two prices, and what
is between them is whether the right path could have begun before the work ahead of the branch was done.

The same samples say how the compile's mispredicted branches stand. A sample's cycles from completion to
retirement, less the 5 that the benchmark's jumps read when nothing outlasts them, are how long older work was
still under way when the branch was found out (the script reads 5.0 where the carried chain is 12 cycles and the
jump costs 14.2: the lower price is 19 less the reading).

| mispredicted branches | older work outlasts them by 0 or 1 cycles | 2 to 13 | 14 or more | mean | a misprediction costs between |
| --- | ---: | ---: | ---: | ---: | ---: |
| `sqlite3.c` | 51% | 32% | 17% | 8.9 | 14.0 and 32.5 cycles: 11.2 and 26.1 M |
| its generator | 55% | 34% | 11% | 5.7 | 15.0 and 30.4 |
| its front | 45% | 27% | 28% | 14.5 | 12.2 and 35.9 |
| `raddbg_server_main.c` | 51% | 29% | 21% | 9.8 | 13.4 and 34.3 cycles: 6.3 and 16.1 M |

Half of the mispredicted branches are the last of the work before them to finish: for those the restart is paid
whole, and their wait with it unless the right path was waiting for the same thing. The lexer's are the other kind:
47% of `front_lex_text`'s are found out with 14 cycles or more of the block's vector chain still to run, and
theirs cost between 8.9 and 37.6. Which price holds for the whole compile the samples cannot say. Its other
readings say the higher: [a fit over seven builds of the generator](tape-path.md#where-the-cycles-go) has 0.27
cycles an instruction and 30 a misprediction, and [a repetitive input][periodic], on which the same code is
predicted, 0.24 and 34, with 4.0 to 4.3 instructions a cycle between restarts, where the higher price leaves 3.9
and the lower 2.9.

[periodic]: https://github.com/buster14a/buster-performance/tree/main/docs/measurements/tape-path-3743-2026-11-29/generator-round#what-the-cycles-are-made-of-a-repetitive-input-and-the-source-against-its-preprocessed-text

### The prices

| | cycles |
| --- | ---: |
| an instruction, in the fit over functions | 0.18 |
| a block of 23 instructions, predicted: from the op cache; the decoders; with a fill from L2 for each | 4.7; 6.2 to 6.5; 6.4 to 6.7 |
| a taken jump put between two blocks that ran on | 0.7 |
| a mispredicted branch that no older work outlasts | its wait from dispatch to completion + 14 |
| the least: its inputs ready at its dispatch; a jump on one load | 20; 23 to 24 |
| each cycle the branch is resolved later | 0.93 |
| each cycle of older work that the right path waits for, after the branch is found out | 1 less, to nothing |
| its target's code from L2 and not the op cache | 6 to 26 more |
| in the compile, mean | 14.0 to 32.5 (`sqlite3.c`), 13.4 to 34.3 (the server unit) |

A design's worth to a compile can be read from that list before it is built: the instructions it removes at 0.18,
the mispredictions it removes at 14 to 33 (a dispatch on a token just read at the high end, a test in the middle of
a handler's work at next to nothing), the cycles by which it resolves the others sooner at about one each.

**The path's earlier readings, by this list.** Four of them were on the page before this study, and the list
places each. [The dispatch experiment](tape-path.md#what-a-tokens-dispatch-costs) had a miss at about 22 cycles
with the jump's target in a register and 28 with its kind and its target loaded after the restart: a wait at the
least, 6, and one of two loads more, plus 14. [The handler ahead](tape-path.md#the-generators-round-3749), the one
change of the generator's round that paid, took out no misprediction: it has 4.5 K more, and 0.38 M cycles fewer,
two for each of 170 K misses found out sooner. The selects of the same round took 21.5 K mispredictions out of
tests on registers for 2 M instructions more and the same cycles, and either price allows that. A select does not
take a late value's wait away: every turn pays it, where the branch paid it and 14 more on a wrong guess alone. And
a test found out in the middle of its handler's work, with the rest of the handler waiting for that work, is at the
lower price. The profile-guided builds' two cycles a fill were already most of this page's first answer.

## The other two candidates, read again

**By order** keeps the column study's arithmetic and loses the one reading under which it could be more. Sorting
does remove mispredictions, and that study measured the cycles directly, so its rows stand: 32.1 M for the
generator's 31.9 M emulated whole, 1.09 to 1.15 with every pass lean, 1.25 to 1.33 with every added cost at zero.
What this study adds is that there is no supply for a second pass to gain besides: a statement set aside still has
to be found, keyed, copied and gathered, and those are instructions at 0.18 and mispredictions at their price.
Against the compile that is 3.5 to 6% as a design and 9 to 11% as a ceiling no design reaches. **Not built, as
before.**

**By phases** has nothing of its own left. The gain it was drawn for, two loops that each fit the op cache, is
worth nothing on this machine. No decision goes away, so no misprediction does. What a second pass could have is
its decisions early: words already written can be read ahead, and a jump whose target is in a register before it
is fetched waits 6 cycles where the generator's mispredicted branches wait 16.4, which is 5.2 M over all of them
((16.4 - 6.1) × 0.509 M) and less than that at the lower price. But that is not the words' to give. Today's one
pass has a whole window's tokens before it and can load a handler earlier from them, as the dispatch experiment
did, without writing anything. Against the words stand what they cost, written and read, and a second dispatch on
each: the body machine's sweep and walk mispredicted 104 K indirect jumps a unit, and its records cost 15.8 cycles
a token to write (5.2 M for the 330 K expression tokens it took) and 41 with what they are made from. **Not
built.**

## The recommendation

**Reject the layout**, and with it the family: no next step for this path is to be found in the supply of its code.
One thread, one core's two threads piped, and a core to a compile on two, four and eight cores all say the same
within what a placement moves, and the benchmarks say why. There is no production change to make from it. The one
arrangement in which a layout read ahead, two compiles on one core's two threads, is 1 to 2% in one build at one
placement (1.0 to 2.3% with fourteen at once on seven cores), where the same build alone read up to 1.3% behind.
If a build that fills every thread with compiles becomes what is tuned, that reading waits to be checked over
placements first, with its tools in the record; it would buy a profile that has to be kept in step with the source.

**Narrow the search to the mispredicted branch's lateness.** Its count the path's own studies could not lower
without paying it back. What one change has lowered is how late it is found out (the handler ahead), and the prices
say what that is worth: a branch found out a cycle sooner gains a cycle at either price, down to a wait of 6, where
its inputs are in a register before it is fetched, and at the lower price on down to nothing. In `sqlite3.c` every
wait at 6 would be 6.3 to 10.0 M cycles, 9 to 14% of the user cycles (3.6 to 6.7 M, 7 to 13%, in the server unit).
That is a ceiling of what resolving the same branches sooner can give, and no design reaches all of it. By
function, from the op samples:

| | mispredicted, a compile | their wait | the last of their work to finish | they cost between | their waits above 6 |
| --- | ---: | ---: | ---: | ---: | ---: |
| `front_lex_text` | 92 K | 23.6 | 31% | 0.82 and 3.47 M | 1.62 M |
| `tape_cc_expr` | 152 K | 16.5 | 48% | 2.14 and 4.62 M | 1.57 M |
| `tape_cc_function` | 92 K | 19.6 | 71% | 1.51 and 3.08 M | 1.24 M |
| `front_segment` | 35 K | 27.4 | 74% | 0.54 and 1.44 M | 0.74 M |
| `front_window_fill` | 52 K | 18.2 | 27% | 0.63 and 1.68 M | 0.63 M |
| `tape_cc_call` | 57 K | 13.2 | 40% | 0.77 and 1.54 M | 0.40 M |
| `front_skip` | 16 K | 23.5 | 84% | 0.28 and 0.61 M | 0.28 M |
| `tape_cc_reduce` | 33 K | 14.1 | 49% | 0.49 and 0.94 M | 0.27 M |
| `tape_cc_census` | 15 K | 24.0 | 36% | 0.14 and 0.55 M | 0.26 M |
| `front_lex_plain` | 10 K | 31.6 | 15% | 0.05 and 0.44 M | 0.25 M |
| `tape_cc_spec_token` | 10 K | 26.5 | 90% | 0.19 and 0.42 M | 0.21 M |
| `tape_cc_load_into` | 16 K | 17.5 | 79% | 0.28 and 0.49 M | 0.18 M |

In the server unit the first two are `front_segment` (40 K that wait 35.9: 1.20 M above 6) and `front_lex_text`
(74 K, 21.4: 1.14 M). The lexer's long waits are the least to be had: seven in ten of its mispredicted branches are
found out while older work is still under way, so a sooner answer finds the next step still waiting (0.70 M of its
1.62 M at the lower price). The generator's are the other way round, and its statement loop most of all.

**The first piece is two jumps.** By address (`ibssites.py` in the record), a tenth of the compile's mispredicted
branches are at two indirect jumps, each a `switch` that loads its case and then the case's address once the work
before it is done. Nine in ten of them are the last of their work to finish:

| | turns a compile | mispredicted | their wait | they cost between | at a wait of 6 |
| --- | ---: | ---: | ---: | ---: | ---: |
| the statement loop's jump on a statement's first token (`tape_cc_function`) | 89 K | 46.5 K | 24.8 | 0.84 and 1.80 M | 0.73 to 0.87 M less |
| the expression loop's jump on an expression's first pair (`tape_cc_expr`) | 71 K | 29.6 K | 23.8 | 0.55 and 1.12 M | 0.44 to 0.52 M less |

Together that is 1.2 to 1.4 M cycles, 1.7 to 2.0% of the compile (0.22 to 0.26 M in the server unit, where the two
are 14 K). The expression loop's other jumps are where [the handler
ahead](tape-path.md#the-generators-round-3749) left them: 80 K mispredicted exits that wait 12.7, with 9.0 cycles of
older work still under way behind them, 0.4 to 0.5 M above the least. After those come single sites of 0.1 to
0.2 M: `tape_cc_load_into`'s jump on an operand's kind, the reduction's switch, the member table's first compare
(8 K that wait 33), `front_segment`'s jump (5 K that wait 44).

What each of the two needs is different:

- **The expression's first pair** is a token its caller has had since before its own jump: an expression
  statement's is the statement's first token, a condition's the one after `if (`. The caller can load the
  expression's entry beside its own target, and the expression loop then starts from a register: one table of
  entries, and one field or argument.
- **The statement's first token** is not known until the statement before it has run: its place is the expression
  loop's position, stored as the expression ends. So [the round's attempt at this
  jump](tape-path.md#the-generators-round-3749), its address loaded before what ends the statement runs, had nothing
  to load sooner, and gained nothing. It can be known sooner only from the window: statement ends by masks at a
  refill (a compare and a compress, 0.24 to 0.27 cycles a token in the column study: 0.2 M), so that a statement's
  code loads the next statement's address as it starts, with the switch kept as the way round for what masks cannot
  end.

Neither is built here. Their first measure is the samples' wait at the two addresses, which is a reading of those
branches and not of a whole build; the cycles then need a sweep of placements, since 1.4 M is what a placement
moves.

**What it comes to.** With every wait at 6 the compile is 60.8 to 64.5 M user cycles: 6.4 to 6.8 a byte, 85 to 90 a
token, 0.74 to 0.78 GB/s. With every misprediction free, which is where this road ends and no design gets, it is
44.7 to 59.6 M: 0.80 to 1.03 GB/s. So [the path's own reading](tape-path.md#what-is-left-to-take-out) stands with a
mechanism under it, and with one correction to what this page first drew from its own rule. One core's reach with
this shape is about 0.8 GB/s for this file, because a compiler that decides at each token restarts the processor
about once a token. But a restart has no one price. It costs its branch's wait and 14 cycles, 20 at the least,
where the branch is the last of its work to finish, as half of the compile's are, and nothing where the work the
next step waits for outlasts the branch by the restart. So the count binds a design by how late it finds each
wrong guess out: one whose jumps had their targets a step ahead of the work, as the dispatch experiment's did, would
pay 20 cycles for each at most, and less by whatever work of the step before was still under way.

What the study leaves to be used: the trace hook (`study.patch`, not merged), the op samples by function and by
address (`ibsop.sh`, `ibsop.py`, `ibsretire.py`, `ibssites.py`), which rank a build's mispredicted branches by
their waits and by what outlasts them, and the three benchmarks that give the machine's prices.

## What was not measured

- **Which price the compile's mispredictions pay.** The samples bound one between 14.0 and 32.5 cycles in
  `sqlite3.c`, and say that half are the last of their work to finish, which pay the restart at least. The path's
  fits are at the top of that range or over it: 30 and 34 over builds of the generator and a repetitive input, 46
  over functions, 46 to 52 from sorted order (a fit charges a misprediction whatever comes with it: the op queue is
  empty 25.8 cycles for each in the compile, against 11.0 to 11.7 in the benchmark). Two changes that took
  mispredictions out for no cycles are under it: the selects' 21.5 K, and [the directive lines'
  runs](tape-path.md#skipped-groups-passed-without-being-followed-3743), 23.3 K and 0.98 M instructions fewer. Each
  put a value's latency where a guess was, and no benchmark here prices that.
- **A sweep of placements.** Every build here is one placement, and a placement moves this path by 1 to 3%. The
  rows of one thread rule out a gain of the size the premise had room for, not a difference of 1%, and the reading
  with two compiles on a core (1 to 2% for `L64`) is of that size and stands unchecked.
- **The first piece.** Neither jump was given its target early. Its sizes are the samples' waits at the prices
  above.
- **Why the layouts mispredict more in `sqlite3.c`** (3.0 to 4.0%, 24 to 32 K, three to eight times what a pad of
  nops moves) and not in RAD's units (within 1.2%).
- **A layout from each unit's own profile**, and a layout of the code outside the tape unit (libc, the object's
  writer). The experiment moved the tape unit's blocks by `sqlite3.c`'s trace and nothing else.
- **Loads.** The op samples have 0.708 M loads a compile that miss the first-level cache, 0.626 M of them with a
  latency of 200 cycles or less (median 12; 13.5 M cycles summed, and overlapping), and 0.082 M that report about
  3,800 cycles, 0.063 M of them in `front_lex_text`, which is not explained: they cannot each have cost that.
- **Sixteen compiles at once.** CPU 10 was offline on 2026-12-06; the row with every thread busy is fourteen
  compiles on seven cores.
- **Candidates 2 and 3 were not built.** They are read from the column study, the body machine and the prices.
