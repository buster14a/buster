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
  ahead, by 1 to 2% of the wall time.
- **Why.** With its branches predicted the 9700X hides where code comes from. What the compile pays for is its
  mispredicted branches, and a restart's price is not the code's place: a mispredicted branch costs **the cycles it
  waits from dispatch to completion, plus 14**. That is 32.5 cycles in `sqlite3.c`, 26.1 M of the compile's 70.8 M
  user cycles, where the machine's least is 23.
- **So** the layout is rejected, and with it the premise the other two were built on; they fall back on what their
  own studies measured, a wash and a loss. What is left is narrower than an architecture: the waits of the
  mispredicted branches above that least, 7.6 M cycles (11%) at most, in pieces of 0.2 to 1.3 M.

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

| part | user cycles | a byte | a token | instructions | mispredicted | cycles they wait | [their cost](#what-a-misprediction-costs) |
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
  the wrong way. By the rule [below](#what-a-misprediction-costs), 32.5 of the 88 cycles are that branch's, and the
  other 55 run the 216 instructions at 3.9 a cycle.

## The decisions, from the bytes to the object

What is decided, where, what the decision waits for, what C orders there, and what it costs a compile of
`sqlite3.c`. A mispredicted branch's *wait* is the cycles from its dispatch to its completion, which is when it is
found out.

| the decision | where | what it waits for; what C orders | a compile |
| --- | --- | --- | --- |
| **a byte's class, a token's ends and kind** (decoding, from the bytes) | `front_lex_text`, `front_lex_plain`: one `vpermi2b` a 64-byte block, masks, one `vpcompressb` | nothing inside a block is ordered; its loops wait for the end of the block's vector chain, and what masks cannot say (a literal, a number with a point, a splice, a `#`) cuts the block | lexing 15.17 M, 21.2 a token; 119 K mispredictions that wait 23.3, the longest of a large part |
| **a name's identity** (binding, its first half) | the identifier table: a CRC32, one line of 32 bytes, a 16-byte compare; the slot answers "which name, a keyword, a macro" together | the table as it is at that byte: `#define` and `#undef` are ordered | inside lexing: about 13 cycles each of 292,360 names |
| **whether text is active, and what a macro's name stands for** | `front_condition`, `front_skip`, the engine and its plans, `front_segment`, `front_resolve`, `front_window_fill` | macro state, conditional groups and `#include` are C's order and one thread's; between two directives the text is free | 13.14 M, 18.3 a token; 175 K mispredictions that wait 17 to 24 |
| **a token's handler** (decoding, in the generator) | `tape_cc_expr`: one indirect jump on a pair of tokens' byte, its target loaded a handler ahead; `tape_cc_function`'s switch on a statement's first token | the token before it. A quarter of C's tokens are news | `tape_cc_expr` 8.52 M with 151 K mispredictions that wait 16.5; `tape_cc_function` 5.14 M with 92 K that wait 19.6 |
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

The 32 readings of main's build for `sqlite3.c` span 70.67 to 71.00 M and `L64`'s 71.42 to 71.83 M: the layouts are
slower, by little, and not one is faster. In RAD's units they take out 29.5 to 30.6% of the taken branches, 9.7 to
12.8% of the op-cache misses and 15.3 to 24.6% of the fills, and leave the mispredictions within 1.2% and the cycles
within 0.5%. In wall time `L64` is +1.2% for `sqlite3.c` (13.99 ms) and for `raddbg_main.c` (58.20 ms), and `SH`
+11.9% and +15.7%. Compiled for size, `sqlite3.c` takes 8.2 to 11.0% more cycles for 12.7 to 20.4% more
instructions, with 18 to 28% fewer fills and 1.5 to 2.6% fewer mispredictions; the server unit 10.1 to 15.9% more.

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
2%; the pipe, whose threads run different code, gains 0.3 to 0.4% of its cycles and none of its time.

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

### The compile's restarts are already at the machine's least

Mispredicted, the benchmark says, the code's place decides: nothing was fetched ahead. But the compile's restarts
are not into code that is away. For each mispredicted branch its reorder buffer is empty 13.95 cycles, where the
benchmark's least is 15.0; `L64` reads 14.22, the two size builds 13.57 and 13.74, the shuffle 17.02. Neither a
third of the fills gone nor 40% of the code changes what a restart costs. The reading that fits both tables: the
branches that are mispredicted go to the path's hottest code, which is at hand in any layout, and the code that is
not at hand is reached by predicted branches, behind which the fetch hides it.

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
0, 12 and 24 cycles of lateness, and the cost above is the reading plus 14.2, 14.1 and 13.6. So: **a misprediction
costs its branch's wait from dispatch to completion, plus 14 cycles.** (In the benchmark the work after the jump
does not wait for what the jump waited for. Where it does, in a compile, the rule charges too much.)

| mispredicted branches | a compile | their wait, mean | 25% | 50% | 75% | 90% |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `sqlite3.c` | 0.816 M (the counter: 0.804 M) | 18.5 | 9 | 14 | 22 | 32 |
| its generator | 0.509 M | 16.4 | 9 | 14 | 20 | 28 |
| its front | 0.293 M | 21.9 | 9 | 16 | 28 | 38 |
| `raddbg_server_main.c` | 0.469 M (the counter: 0.469 M) | 20.3 | 9 | 15 | 24 | 35 |
| its generator | 0.187 M | 16.7 | 9 | 14 | 20 | 28 |
| its front | 0.262 M | 23.1 | 10 | 16 | 28 | 40 |

By that rule a misprediction costs `sqlite3.c`'s compile 32.5 cycles and 26.1 M in all, 37% of its user cycles; the
server unit's 34.3 and 16.1 M, 31%. The benchmark's least is 23: a jump that waits for one load reads 9.0, and a
branch whose inputs are ready 6.1 to 6.4. The compiles throw away 87 to 98 dispatched ops a misprediction where that
least throws away 62.

And the compile is behind between its restarts too. In `sqlite3.c` every op waits 17.4 cycles from dispatch to
completion, the predicted branches 14.8 and the loads 16.7, where the benchmark's ops wait 6 to 9: ops arrive
faster than the chains they belong to let them finish. That is the other half of why supply bought nothing, and it
reads the slots again. The 45% without an op from the front end are not a compiler waiting for its code. They follow
its restarts (the op queue is empty 25.8 cycles for each, where the benchmark's least is 11.0 to 11.7) and its taken
branches (the shuffle's jumps add 28% to them); they do not follow the misses and the fills, which the layouts
moved by a tenth and a third without moving them.

### The prices

| | cycles |
| --- | ---: |
| an instruction, in the fit over functions | 0.18 |
| a block of 23 instructions, predicted: from the op cache; the decoders; with a fill from L2 for each | 4.7; 6.2 to 6.5; 6.4 to 6.7 |
| a taken jump put between two blocks that ran on | 0.7 |
| a mispredicted branch | its wait from dispatch to completion + 14 |
| the least: a jump on one load, its target in the op cache | 23 to 24 |
| each cycle the branch is resolved later | 0.93 |
| its target's code from L2 and not the op cache | 6 to 26 more |
| in the compile, mean | 32.5 (`sqlite3.c`), 34.3 (the server unit) |

A design's worth to a compile can be read from that list before it is built: the instructions it removes at 0.18,
the mispredictions it removes at 30 to 35, the cycles by which it resolves the others sooner at about one each.

## The other two candidates, read again

**By order** keeps the column study's arithmetic and loses the one reading under which it could be more. Sorting
does remove mispredictions, and that study measured the cycles directly, so its rows stand: 32.1 M for the
generator's 31.9 M emulated whole, 1.09 to 1.15 with every pass lean, 1.25 to 1.33 with every added cost at zero.
What this study adds is that there is no supply for a second pass to gain besides: a statement set aside still has
to be found, keyed, copied and gathered, and those are instructions at 0.18 and mispredictions at 30. Against the
compile that is 3.5 to 6% as a design and 9 to 11% as a ceiling no design reaches. **Not built, as before.**

**By phases** is rejected by the list. The gain it was drawn for, two loops that each fit the op cache, is worth
nothing on this machine. No decision goes away, so no misprediction does. What is left for it is the waits:
decisions taken from words already written could each be resolved as soon as the machine can, which over the whole
generator is 3.8 M ((16.4 - 9.0) × 0.509 M). Against that stand the words, written and read, and a second dispatch on
each: the body machine's sweep and walk mispredicted 104 K indirect jumps a unit, 3.1 M at 30 cycles, and its
records cost 15.8 cycles a token to write (5.2 M for the 330 K expression tokens it took) and 41 with what they are
made from. At best a wash.

## The recommendation

**Reject the layout**, and with it the family: no next step for this path is to be found in the supply of its code.
One thread, one core's two threads piped, and a core to a compile on two, four and eight cores all say the same.
There is no production change to make from it. The one arrangement it wins, two compiles on one core's two
threads, is 1 to 2% and costs the others up to 1.3%. A build that fills every thread with compiles sees about that
(1.0 to 2.3% with fourteen at once on seven cores), so if such a build becomes what is tuned, a measured 1 to 2%
waits there with its tools in the record; it buys a profile that has to be kept in step with the source, and a
compile that runs alone pays for it.

**Narrow the search to the mispredicted branch**, its count and its wait, with the prices above. Of `sqlite3.c`'s
26.1 M cycles of mispredictions, 18.5 M are the least the machine takes for 804 K of them, and 7.6 M (11% of the
user cycles; 10% in the server unit) are waits above that least. That is all that resolving the same branches
sooner can give, and it is a ceiling: where the work after the branch waits for what the branch waited for, a
sooner answer gains less than the rule says. By function, from the op samples:

| | mispredicted, a compile | their wait | by the rule | above the least |
| --- | ---: | ---: | ---: | ---: |
| `front_lex_text` | 92 K | 23.6 | 3.46 M | 1.34 M |
| `tape_cc_expr` | 151 K | 16.5 | 4.61 M | 1.13 M |
| `tape_cc_function` | 92 K | 19.6 | 3.09 M | 0.98 M |
| `front_segment` | 35 K | 27.4 | 1.45 M | 0.64 M |
| `front_window_fill` | 52 K | 18.2 | 1.67 M | 0.48 M |
| `tape_cc_call` | 57 K | 13.2 | 1.55 M | 0.24 M |
| `front_skip` | 16 K | 23.5 | 0.60 M | 0.23 M |
| `front_lex_plain` | 10 K | 31.6 | 0.46 M | 0.23 M |
| `tape_cc_census` | 15 K | 24.0 | 0.57 M | 0.22 M |
| `tape_cc_spec_token` | 10 K | 26.5 | 0.41 M | 0.18 M |
| `tape_cc_reduce` | 33 K | 14.1 | 0.93 M | 0.17 M |
| `tape_cc_load_into` | 16 K | 17.5 | 0.50 M | 0.14 M |

In the server unit the first two are `front_segment` (40 K that wait 35.9: 1.08 M above the least) and
`front_lex_text` (74 K, 21.4: 0.92 M). These are pieces of the size [the generator's
round](tape-path.md#the-generators-round-3749) took, each a branch whose input can be made ready sooner (as the pair
dispatch loads its target a handler ahead) or cannot; none is an architecture, and together they are a tenth of a
compile. All of it taken, the compile would be 68.7 M cycles: 7.2 a byte, 96 a token, 0.76 GB/s.

**The count is the other factor, and it is where an architecture would have to act.** 1.12 mispredictions a token
at the machine's least are 18.5 M cycles, a quarter of the compile, whatever is done to the waits. The one
measured way to lower the count, sorted order, is the column study's and costs what it saves. So [the path's own
reading](tape-path.md#what-is-left-to-take-out) stands with a mechanism under it: one core's reach with this shape
is about 0.8 GB/s for this file, because a compiler that decides at each token restarts the processor about once a
token, and a restart cannot cost less than 23 cycles.

What the study leaves to be used: the trace hook (`study.patch`, not merged), the op samples by function
(`ibsop.sh`, `ibsop.py`), which rank a build's mispredicted branches by what their waits cost, and the two
benchmarks that give the machine's prices.

## What was not measured

- **The 13 cycles between the rule and the fit.** The rule charges a misprediction 32.5 cycles and the fit over
  functions 46 (the column study, from sorted order, 46 to 52). The op queue is empty 25.8 cycles a misprediction in
  the compile against 11.0 to 11.7 in the benchmark, which is of that size; but the layouts lower it by a cycle and
  gain nothing.
- **Why the layouts mispredict more in `sqlite3.c`** (3.0 to 4.0%, 24 to 32 K: by the rule 0.8 to 1.0 M of the 0.8
  to 1.7 M cycles they lose there) and not in RAD's units (within 1.2%).
- **A layout from each unit's own profile**, and a layout of the code outside the tape unit (libc, the object's
  writer). The experiment moved the tape unit's blocks by `sqlite3.c`'s trace and nothing else.
- **Loads.** The op samples have 0.708 M loads a compile that miss the first-level cache, 0.626 M of them with a
  latency of 200 cycles or less (median 12; 13.5 M cycles summed, and overlapping), and 0.082 M that report about
  3,800 cycles, 0.063 M of them in `front_lex_text`, which is not explained: they cannot each have cost that.
- **Sixteen compiles at once.** CPU 10 was offline on 2026-12-06; the row with every thread busy is fourteen
  compiles on seven cores.
- **Candidates 2 and 3 were not built.** They are read from the column study, the body machine and the prices.
