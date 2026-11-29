# The direct path, redesigned: what one core can reach, and a unit on every core (#2850): design

Status: design ([#3703](https://github.com/buster14a/buster/issues/3703)), with the kernels it rests on measured on
2026-11-28. Step 1, the emitter, is measured and refuted by its gate ([below](#step-1-measured)); step 3, the
two-pass front on one lane, is built and refuted by its gate too (["Step 3 as built"](#step-3-as-built)); the other
steps are unclaimed. The owner asked for a redesign that makes
[the direct path](one-core-path.md#fused-avx-512-direct-to-elf64-compiler-c_direct) (`c_direct`, the default for a
plain `-c` of one C file) "in the order of GB/s faster", on one core if it can be. This page is what the measurements
made for that question say: where today's compile spends its cycles, what one core can reach and why it stops there,
and the design that takes one unit past 3 GB/s on the cores a compile is given. Every figure is the 9700X's, under the
lock, on the frozen `sqlite3.c` (9,507,037 bytes) with the 9700X job's options, for main `cc7d4ffb`, from [the
record](https://github.com/buster14a/buster-performance/tree/35ea3af18fa4a01c784ade4ea698c7c5312bf06c/docs/measurements/direct-redesign-2850-2026-11-28)
unless a line says otherwise: its prototypes, the instrumentation as a patch, the scripts and every reading.

**In one paragraph.** `-c sqlite3.c` takes 15.97 ms on one core: 0.60 GB/s, 130 cycles for each of the 673,391
tokens of its stream. Three things measured for this page decide the design. **The front's text work has no second
design that is faster on one core:** built again from nothing as two passes of AVX-512 kernels, and checked token for
token against the direct path's own stream, it costs 16.2 M cycles where today's costs 15.1 M, a million of them the
recording's stand-ins; batching its lookups with prefetch bought 3%. **The generator's time is in reading, not in
making code:** compiled with no code made for a body's expressions, the generator still takes 69% of its cycles;
looking names up, typing, checking and walking statements is 34 M cycles of its 49 M, and all the x86 it writes is
15 M. **The front's text work divides over cores:** the same prototype on eight lanes, with its threads made inside
the timed run, reads 0.66 ms, 14 GB/s of source, and gives the same stream. From these, with the allocations the
budget below marks as such: one core's plan is **1.0 GB/s** and every row at its floor is about **1.4**; several GB/s
on one core would need the whole compile in the cycles the front's text alone takes, in both designs of it. One unit
on eight cores is estimated at about **3 GB/s** with today's cost a token behind the split and about **5** with the
one-core plan's; that is the redesign. Eight units at once are 3.0 to 3.3 GB/s today, each taking one and a half
times its time alone, and gain what one core gains.

## Today's compile

The harness of [the generator's record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/direct-generator-3581-2026-11-25)
around `c_direct_try_compile`, 31 compiles in a process on CPU 2, with this page's counters read at each stage's mark
(user mode), twice; its object is the product's. The parts of a stage are its share of TSC ticks in a build with
timers (3% to 4% slower), applied to the stage's cycles.

| | M cycles | a token | |
| --- | ---: | ---: | --- |
| **the front** (`fast_pp_run_file`) | **32.4** | 48 | 91.5 M instructions, 382 K mispredicted branches |
| the main file's text: comments, raw tokens, names, numbers, the stream | 13.0 | | 571,621 of the stream's tokens |
| its skipped groups (1,915) | 2.1 | | 663,524 of the file's 1,166,442 raw tokens are outside them and the directive lines |
| its directive lines (6,798 read) | 3.0 | | 441 cycles each |
| its macro calls: the stops (12,946) and the expansions | 6.5 | | 505 cycles a stop |
| the headers and the predefines (157 files, 697 KB, 6,456 directive lines) | 7.8 | | 101,770 tokens with the expansions' |
| **the generator** (`fast_cc_compile_unit`) | **48.6** | 72 | 119.0 M instructions, 608 K mispredicted branches |
| expressions (47,009; 352,614 tokens; 1,071,411 bytes of code) | 32.5 | 92 of theirs | |
| the rest of the bodies: statements, declarations (173,695 tokens) | 10.5 | 61 | |
| the file scope (147,082 tokens) | 5.6 | 38 | |
| the object's write | 0.1 | | |
| **user** | **81.2** | 121 | 210.8 M instructions, 991 K mispredicted branches |
| the kernel, a compile in a process that compiles again | 6.7 | 10 | 10.7 M in a process's first compile |
| **15.97 ms, 0.595 GB/s** | **87.9** | **130** | 5.50 GHz |

- The front's cycles have no op from the front end in 23% of them (perf's `stalled-cycles-frontend`), the
  generator's in 36%: 17.5 M cycles.
- The stream is 673,391 tokens; 2,675 bodies, a median of 76 tokens, the largest 23,634 (4.0% of the bodies' time).
- The text: 44.3% of the bytes are block comments' and 12.7% spaces; 148,548 blocks of 64 bytes, 30.6% of them all
  comment; 12,548 lines that start with `#`. Of the raw tokens 38.9% are identifiers (93% of them 16 bytes or
  shorter) and 54.5% punctuators. The stream's 163,324 identifier tokens are 7,967 names; the 1,024 most common hold
  77.3%. 17,340 names in the unit, 5,795 macros.

### The generator without its code

`c_direct` compiles a dead branch (`if (0)`) through `eval_only`: an expression is read, its names looked up, its
types and conversions made and its checks run, and no code is made for it; a statement's own jumps and labels still
are. The experiment sets that mode at every body's start (`BUSTER_DIRECT_NOCODE` in the record's patch) and lets the
94 refusals it causes pass (a placeholder value has no constant, and a check that asks for one refuses).

| the generator, 15 compiles | as it is | no code for expressions | |
| --- | ---: | ---: | ---: |
| cycles | 50.0 M | 34.6 M | 69.2% |
| instructions | 125.0 M | 92.6 M | 74.1% |
| mispredicted branches | 607 K | 427 K | 70.4% |
| cycles with no op from the front end | 17.4 M | 10.7 M | |
| expressions, TSC ticks | 23.04 M | 13.33 M | 57.9% |
| the rest of the bodies | 7.46 M | 6.65 M | 89.2% |
| the file scope | 3.89 M | 3.83 M | 98.4% |
| code | 1,254,526 bytes | 131,204 | |

So of the generator's 48.6 M cycles, **reading is 33.7 M** (expressions 18.8 M, 53 cycles a token; statements and
declarations 9.4 M, 54 a token; the file scope 5.5 M) and **making code is 15.0 M**, 12 cycles a byte. Reading runs
137 instructions a token at 2.7 a cycle with a mispredicted branch every 1.6 tokens. A faster emitter, by whatever
means, has 15 M cycles to work on: 17% of the compile. A design that leaves the reading as it is leaves 41% of the
compile as it is.

By function, the two token loops are 20 M cycles whether code is made or not: `fast_cc_expr` (the expressions')
12.9 M as it is and 13.3 M with no code, `fast_cc_compile_func` (the statements') 7.5 M and 5.8 M. What goes with
the code is `fast_expr_finish_call` (4.0 M to 1.5 M), `fval_emit_binary` (2.6 M to 0.9 M) and the values' moves
(`fval_to_gp_full`, `fval_store`, `fval_convert_full`: 5.1 M to 0.3 M).

Part of the reading is known from [the diagnostics' record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/direct-diagnostics-pr3597-2026-11-26):
the checks that decide whether the full pipeline would warn (the direct path refuses a unit where it would) cost
23 M instructions and 8.2 M cycles a compile, spread over twenty-odd places.

## What one core can reach

A compile's cycles at 5.5 GHz, over the stream's tokens:

| | ms | M cycles | cycles a token |
| --- | ---: | ---: | ---: |
| today | 15.97 | 87.9 | 130 |
| 1 GB/s | 9.51 | 52.3 | 78 |
| 2 GB/s | 4.75 | 26.1 | 39 |
| 3 GB/s | 3.17 | 17.4 | 26 |

Against that, what has been measured on this machine, each of them the best reading there is of its part:

- **The main file's text, 22 cycles a token** (15.1 M with its skipped groups), by today's code, and 16.2 M by
  [the prototype](#the-front-in-two-passes) for the same job with the recording's events copied in. A third of the
  prototype's is 257,242 lookups of 13,851 names at 22 cycles each: their slots are a megabyte, the text and the
  stream pass through the same caches, and a lookup waits for its line. In today's code perfect lookups, replayed,
  save 2.6 M cycles ([#3583's record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/ident-lookup-3583-2026-11-25)).
- **Typing and selecting an expression's node on records, 17 cycles a node with its lookups given** (step 0 of
  [the one-core path](one-core-path.md#step-0-the-lanes-on-the-real-nodes), baked rules), and **14 to 21 cycles a
  leaf or lookup** on top ([step 1's follow-up](one-core-path.md#step-1s-follow-up-a-lean-record-and-a-lookups-load-alone)):
  25 to 27 cycles a node, before a token is parsed into a record and before a byte of code.
- The directive lines, the macro calls and the headers have had no second design: 17.3 M cycles today.

3 GB/s leaves 26 cycles a token for all of it, and the text alone takes 22. 2 GB/s leaves 39: the text and the
typing of the expressions' nodes (about 267,000 of them, 10 to 11 cycles a token of the stream) take 33, with the
directives, the macros, the headers, the parser, the statements, the file scope, the code and the kernel still to
come. So several GB/s on one core is not a design this page can offer, and nothing measured here says another can.
What the rows below add to is 1.0 GB/s as a plan and 1.4 with every row at its floor.

### The budget

M cycles a compile. **Measured** is a reading on the 9700X of the thing itself or of a prototype that gives the same
answers; **allocated** is this page's figure, with the measurement nearest to it, and what its step's gate tests.

| | today | plan | floor | the plan's evidence |
| --- | ---: | ---: | ---: | --- |
| the main file's text, with its skipped groups | 15.1 | 13 | 10 | measured: the prototype, 16.2 M with 1.1 M of bindings and events' copies in it; a skipped group costs its scan alone |
| its directive lines | 3.0 | 1.5 | 1.0 | allocated: a `#define`'s body kept as text until its first use |
| its macro calls | 6.5 | 3.5 | 2.5 | allocated: arguments as the window's token ranges, bodies as copies |
| the headers and the predefines | 7.8 | 4.5 | 3.0 | allocated: the three rows above, in their ratios |
| **the front** | **32.4** | **22.5** | **16.5** | |
| reading expressions | 18.8 | 9.5 | 5.6 | allocated: 27 cycles a token for 53; step 0's and step 1's records |
| making their code | 13.7 | 6.4 | 4.3 | allocated: 6 cycles a byte for 13 |
| statements and declarations in bodies | 10.5 | 6.1 | 4.2 | allocated: 35 cycles a token for 61 |
| the file scope | 5.6 | 4.0 | 2.9 | allocated |
| **the generator** | **48.6** | **26.0** | **17.0** | |
| the object's write | 0.1 | 0.1 | 0.1 | |
| the kernel | 6.7 | 5.0 | 3.0 | [#3586](https://github.com/buster14a/buster/issues/3586)'s |
| **a compile** | **87.9** | **53.6** | **36.6** | |
| | 15.97 ms, 0.60 GB/s | 9.7 ms, **0.98 GB/s** | 6.7 ms, **1.43 GB/s** | |

The plan is 1.6 times today's speed, the floor 2.4. Nearly half of the plan's gain is the generator's reading, which
no measurement of this page has moved: its figure is the earlier records' for the same work on records, and
[its step](#the-steps-and-their-gates) starts with a prototype that can refute it. A profile-guided build is
4.4% outside this table ([#3582](https://github.com/buster14a/buster/issues/3582), the owner's call).

## The design

Three changes, each usable without the others:

1. **The front in two passes**, with the names' answers in their table's slots. On one core it costs what today's
   front costs. It is what lets the text be read by lanes, a skipped group cost nothing but its scan, and the
   directives' and the macros' work be redesigned apart from the text's.
2. **The generator reads a body as records**, typed by tables in rounds, and makes its code from templates; a
   statement outside the tables is today's generator's. This is the one-core gain.
3. **A unit on every core:** the scan by chunks, the text by tasks behind an ordered spine of directives, the bodies
   as tasks behind an ordered file scope, and the object joined by prefix sums. This is the gain of GB/s.

### The front in two passes

Today's front is one pass that stops: the window lexer converts 64 bytes at a time and stops at a byte that needs a
decision (a comment, a literal, a directive, a splice); the emitter's block stops at a macro's name, every 22 tokens.
The prototype (`prototype/` in the record: `scan.h`, `lex.h`, `table.h`, `front.c`) does the same work as two passes
that don't.

**Pass A, the scan** (`scan.h`), 64 bytes a step over the whole text, makes two words a block (the bytes that are a
comment's; the bytes that are a literal's after its opening quote) and the list of the `#` that start directive
lines.

- A block comment is set by `/*` and reset by the `/` of `*/`: an add carries the set through the bytes up to the
  reset, and across blocks by its carry. A block with nothing but that (88% of `sqlite3.c`'s) costs two loads, four
  compares, one `vpermi2b` test for the bytes the rare part is for (`"`, `'`, `\`, `#`) and that add.
- The rare part of a block: line comments by the same add with the newline as the reset, escaped bytes by two adds
  over the runs of backslashes, strings by a carry-less multiply's parity of the quotes, character constants the
  same way in a block that has no string.
- The three are computed as if none of the others' opening bytes were inside them, and checked: a `/*` inside a line
  comment or a literal, a newline in a literal, a backslash outside literals, a string and a character constant in
  one block, a `*/` that shares a byte with a `/*`. A block that fails a check is read by a scalar machine from the
  state the blocks before left: 696 of 148,548.

It reads **3.53 M cycles, 0.37 a byte, 14.9 GB/s**, and is exact against a scalar reference on `sqlite3.c`, 6,000
files of the frozen corpus, and six million random texts made of the bytes it decides on.

**Pass B** (`lex.h`, `front.c`) reads the text between two directive lines as windows of up to 2,048 raw tokens:

- **The raw tokens** from the masks, 64 bytes a step on a fixed grid: a comment's bytes are blanks, a literal is one
  token from its quote to its last byte, and no block stops. 835 tokens of the unit go to a scalar lexer (a number
  that goes on past its run, a splice).
- **The numbers:** up to eight decimal digits and `0x` with up to eight hexadecimal digits are both made, and one is
  taken (36,559 of 36,692).
- **The names:** a slot of the table (`table.h`: two slots a cache line, a name of up to 16 bytes inline as two
  words, a longer one by a 128-bit hash and its text) holds what an occurrence of the name emits: its kind and data
  as the stream has them, and flags. So a keyword, a macro whose body is one token, an empty macro and an identity
  macro are answered by the lookup (4,023 of the main file's 5,317 definitions are one of the three); a function-like
  macro's name with no `(` after it is an identifier by a look at the window's next token. The loop has no call and
  no branch on a name: misses and long names are set aside by an unconditional store and a conditional step, and done
  after the chunk.
- **The stream:** the window's flags are scanned 64 a compare, and the tokens between two flagged ones are copied.

**What stays ordered: the events.** A directive line, or a name whose flag says the stream's own tokens stop there (a
macro call), is an event: the directives' and the expansion's own work, in the text's order. The prototype takes
each event's tokens and bindings from a recording of `c_direct`'s own compile (the record's dump: each stream token's
place in the text, the bindings in order) and does everything else itself. Its stream is the recording's: 673,391
tokens' kinds, 207,612 names by a bijection of the two tables' ids, 42,797 values; 15,427 events, of which 11,666
resume inside the window they stopped.

| the front's text work, one core | cycles | instructions | mispredicted |
| --- | ---: | ---: | ---: |
| today: the text, the skipped groups, the scalar tokens (by the timers) | 15.1 M | | |
| the prototype, its first build that matched | 19.98 M | 53.9 M | 232 K |
| the scan's common blocks in a loop of their own; the names' loop without a call, its arrays one region, misses set aside | 16.71 M | 53.5 M | 116 K |
| ... and the keys and buckets of a chunk first, each bucket's line asked for | **16.19 M** | 57.0 M | 123 K |
| of which pass A | 3.53 M | | |

Its cycles by function: the scan 22%, the names 35% (22 cycles a name), the raw tokens 18% (40 cycles a block of the
text read), the flags and copies 8%, the numbers 8%, the misses' and long names' full lookups 3%, the events' copies
and the bindings the rest.

**What did not pay.** A table of 1 MB or 0.5 MB in place of 2 MB: 17.14 M and 19.53 M (names past their bucket's two
slots, 25,051 and 51,101 against 16,680, cost more than the smaller table saves). Keys and buckets ahead of the
compares, with prefetch: 3%, though it is the change both this page's first sketch and [#3583](https://github.com/buster14a/buster/issues/3583)'s
conclusion expected most of. A scan whose common blocks share a loop with the rare part and a call: the state it
carries goes to the stack (3.94 M cycles with 1,847 blocks left to the scalar machine, against 3.53 M with 696).

**What it means.** On one core the two-pass front is no faster than today's: the text's work is at its cost in both.
It is built for the two things the one pass cannot give. A skipped group is a jump along pass A's list (today 2.1 M
cycles, a scan of every line for its `#`). And nothing in pass B depends on where another window stands, but the
table's content: with [versions](#the-names-versions) the text is the lanes'.

**Not prototyped,** and allocated above: a directive's kind by a table over the eight bytes after its `#`; a
`#define` that records its body's place and lexes it at its first use (the 1,294 of the main file's whose bodies a
slot can't hold); a call's arguments as ranges of the window's tokens (the `)` and the commas from the kinds as bits,
as [#3584](one-core-path.md#macro-calls-and-directives-in-bulk-2026-11-25-3584) finds them) and its body as copies
with the nested names' slots already known.

### The generator: reading on records

The fused generator reads one token at a time through 100 KB of code and makes the token's code before the next:
every token's kind and every value's kind is a branch (0.9 mispredicted a token), and the checks, the types and the
code share one loop. Its measured split says what a redesign has to do: make the reading cheap, and then the code.

**A body as records, the body machine.** A body's tokens are complete before its first is compiled (the front
finished the unit; with lanes, the body's task starts when its tokens exist). Its work in passes, each a loop of one
kind of work over the whole body, and each the vector kernel where the earlier records measured one:

1. **The index:** from the body's kinds, 64 a step: the ends of statements, the braces' depth by a prefix sum, the
   control keywords, the starts of declarations. `fast_cc_prescan_body` walks a body once today for what it
   refuses.
2. **The leaves' facts:** 16 bytes by identifier (type class, storage, place, the bits that send a statement
   elsewhere: volatile, a bit-field, a 128-bit or floating type, an array, a typedef's name), loaded in one loop.
   Today's symbol is 64 bytes behind an index. 85% of the expressions' identifiers are locals.
3. **The expressions as postfix records** (operator, the operands' distances, a leaf's fact or constant): the
   tokens' classes, unary or binary by the class before, the parentheses' depth by a prefix sum, and the reduction
   order from the depths and precedences as keys.
4. **Types and conversions in rounds** over all the body's records, a record waiting only for the operands its rule
   reads: step 0's T and C, 2.6 and 2.4 cycles a node. **The checks are bits of the same tables:** whether an
   operator on two classes is one the full pipeline questions is read with the result's class, where today it is
   code at each node.
5. **A template a node** by the operator and the classes, the code's length with it, the code's places by a prefix
   sum, and the bytes by copies of eight with their fields patched.
6. **Refusal by statement:** a statement with a bit outside the tables is compiled by today's generator, in its
   place. Both make the same bytes, so the corpus's objects stay the gate, and the tables grow by what the refusals'
   census says.

**Making code.** With or without the machine: the emitter's cursor in a register (a byte stored through the object's
struct reloads the length and the limit at each byte, as the prototype's names' loop did until its region was one
local pointer); an instruction as one stored word; a call's argument classes made once at its prototype
(`fval_emit_call`'s four passes are 4.5% of the compile's ops).

**What is and is not measured.** The split is. That typing and selecting on records costs 17 cycles a node, and a
leaf's or a lookup's facts 14 to 21, is, on the full pipeline's records and not on the direct path's stream. That a
body's tokens become those records for less than the 53 cycles a token of today's reading is not: it is the first
step's prototype, on a recording that has each leaf's fact and each expression's type.

### A unit on every core

`c_direct` compiles a unit on one lane. Its two halves each have an ordered part that is small and a rest that is
not ordered at all.

#### The scan by chunks

A chunk of blocks that is not the text's first needs the state the bytes before it leave. The last line start at or
before its first byte is outside every line comment and literal (its newline is no splice's), so it is in a block
comment or in none: the chunk guesses which by the nearer of the last `/*` and the last `*/` before it, and reads
from the line's start to its first block by the scalar machine. The join compares each guess with what the chunk
before left, scans a chunk again where they differ, and decides the one `#` a chunk could not (its line starts in the
chunk before). On `sqlite3.c` in 32 chunks no guess is wrong; on the 6,000 files in 2, 3, 5, 8 and 13 chunks, 12 of
156,000 are; on two million random texts 6 million of 52 million are, and every joined scan is the single scan's.

#### The names' versions

A macro's binding (a `#define`, an `#undef`) has a number, its place in the order the directives made them. A lane's
version is the number of bindings before the text it reads. A slot holds what the name is without a binding and what
its first binding makes of it, with that binding's number: a lookup takes one or the other by a compare of two
numbers, no branch. A name bound more than once (145 of the unit's) has a list, and its lookups are set aside with
the misses (38 of 257,242). A new name's slot is made by a compare-and-exchange on its first key word, the key
written last; a name's id is its slot's place, so no counter is shared.

#### The text by tasks: measured

`front_par.c`: the bindings made by one lane; pass A in 4 chunks a lane; the text cut at directive lines into 16
tasks a lane, each lexed, looked up at its version and written to its lane's arena; the stream's places by a prefix
sum of the tasks' counts, and the lanes' copies. The events are the recording's, as before. Every run's stream is the
recording's. Medians of 51 runs, each lane on a core of its own:

| lanes | wall | GB/s of source | bindings and scans | join and cut | tasks | copies | the tasks' work, summed |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| the sequential prototype | 2.95 ms | 3.2 | | | | | |
| 1 | 3.43 ms | 2.8 | 0.81 ms | 0.01 | 2.57 | 0.04 | 2.57 ms |
| 2 | 1.82 ms | 5.2 | 0.44 | 0.01 | 1.34 | 0.03 | 2.64 |
| 4 | 0.97 ms | 9.8 | 0.22 | 0.01 | 0.71 | 0.02 | 2.77 |
| 6 | 0.73 ms | 13.1 | | | | | |
| **8** | **0.66 ms** | **14.4** | 0.20 | 0.01 | 0.42 | 0.03 | 3.27 |
| 8, threads kept between runs | 0.60 ms | 15.9 | | | | | |
| 15, every thread of the machine | 0.68 ms | 14.0 | | | | | |

- One lane costs 17% more than the sequential prototype: the versions' selects, the bindings made apart (0.15 ms),
  the copies.
- Eight lanes are 5.2 times one, and 4.5 times the sequential prototype, with seven threads made in the run
  (0.06 ms). The first part is the bindings' lane's (0.16 ms of bindings, which the design's spine makes as it goes);
  the tasks' part is its work over eight within 3%. A second run of four and of eight read within 0.3%.
- The tasks' work grows 27% from one lane to eight: eight cores' clock (5.28 GHz at eight workers against 5.55,
  [the all-core page's](all-core-path.md#what-eight-workers-cost-a-compile) table), and one table and one text in
  every core's caches. A second thread on each core gains nothing here.

#### The spine, and what a task cannot do alone

The directives are read in order by one lane, the spine: conditions, definitions, includes. It needs no token of the
text between them, so it runs ahead of the lanes and gives them tasks as it goes (a stretch of text, its version).
Macro calls inside a stretch are the stretch's own work.

- **A header's text** is tasks like the main file's; its directive lines are the spine's (5,983 in the unit's 157
  files).
- **A call whose arguments cross a directive line** (undefined in C, and read today): the spine reads that stretch
  itself, in order.
- **`__LINE__`** is the newlines counted from a known place (pass A counts a chunk's as it goes). **`__COUNTER__`**
  is ordered: a unit that names it outside a directive stays on one lane.
- **The pools** (strings, 64-bit literals) are a task's own, and their indexes in its tokens are rebased when the
  join gives the pools their places.
- **A name's id** is not the same from run to run. Nothing in an object may depend on its value: the gate is the
  same object at 1, 2, 4 and 8 lanes and over repeated runs.

#### The file scope and the bodies

The generator's ordered part is the file scope: a declaration is visible from its place on. One lane reads it in
order (5.6 M cycles today). At a function's definition it declares the function, finds the body's end by the
braces' depth, and gives the body to a lane as a task with the file scope's version: declarations are numbered as
bindings are, a body's lookups take what was declared before it, and a type completed or a prototype refined later
is a new entry, not a change to the one a running body reads.

A body's task has its own code, data, read-only data, strings, relocations and symbols, and the set of file-scope
symbols it referenced. The join: the sections' places by prefix sums over the bodies in order; the calls and the
relocations rebased, each lane its own; the inline bodies that became referenced, as a second round of tasks; the
object written from the lanes' buffers.

The bodies are not what bounds it. By the timers' line a body (`results/bodies-timers-1.txt`), 2,675 bodies are
8.03 ms of today's generator; given to lanes in order as an ordered reader reaches them, they end at 1.01 ms on eight
lanes with nothing ordered before them, at 1.10 ms behind an ordered reader of 1 ms, and at the reader's end behind
one of 2 ms.

#### One unit on eight cores: the estimate

Not measured: the generator has no second lane to measure. From the parts that are:

| | today's cost a token, split | the plan's |
| --- | ---: | ---: |
| the ordered path: the spine (the headers' whole time and the main file's directive lines), at eight cores' clock | 2.26 ms | 1.15 ms |
| ... the file scope behind it as its tokens come, and the last bodies behind that (this page's allowance) | +0.35 ms | +0.35 ms |
| the work's path: all of a compile's cycles, 1.27 times one lane's, over eight lanes | 2.54 ms | 1.55 ms |
| the join and the object's write | +0.25 ms | +0.25 ms |
| **one unit: the longer path and the join** | **about 2.9 ms, 3.3 GB/s** | **about 1.8 ms, 5 GB/s** |

With today's cost a token the spine bounds it, and the headers are most of the spine (their text could be tasks too;
the row counts all of their time as ordered). With the plan's, the work does. Either is five to eight times today's
one lane, and the first needs no kernel to be faster than it is: it needs the split.

Eight lanes on one unit are also not eight units. Eight harness processes at once, a core each, read 3.0 to
3.3 GB/s together (3.8 on every thread): a compile beside seven others takes 1.45 to 1.56 times its time alone, each
with a text, a stream and tables of its own. The lanes of one unit share one of each, and the prototype's tasks cost
1.27 times.

A unit below a size (256 KB of text is the first guess) stays on one lane: seven threads cost 0.06 ms to make and
have nothing to divide in a unit of a few thousand tokens.

## The steps and their gates

The one-core steps (1, 2) and the lanes' steps (3 to 5) don't wait for each other. Every step keeps the corpus's
objects and `test-direct`; a step that changes what a unit emits is not one of these.

| | step | gate on the 9700X, `sqlite3.c` | refuted if |
| --- | --- | --- | --- |
| 1 | The emitter: the cursor in a register, an instruction as a word, a call's classes at its prototype | the generator's stage −4 M cycles | under −2 M with the first two in |
| 2 | The body machine's reading, as a prototype on a recording with each leaf's fact and each expression's type | 30 cycles a token or fewer over the expressions it takes, 90% of their tokens, every type the recording's | above 40, or under 80% taken |
| 2b | ... in the compiler, a statement at a time, today's generator for the refused | the generator's stage −10 M cycles | under −5 M |
| 3 | The two-pass front in the compiler, one lane: the scan, the windows, the slots' answers, events for the rest | the front's stage no slower than today's (the skipped groups' jump is worth 0.3 ms of it) | slower than today's by 2% |
| 3b | A `#define`'s body at its first use; a call's arguments and body as ranges and copies | the front's stage −1 ms more | under −0.4 ms |
| 4 | The front on lanes: the spine, the versions, the tasks | the front's stage 3 ms or less on eight lanes (6.5 today) | above 4 ms |
| 5 | The bodies as tasks: the file scope's versions, a lane's sections, the join | one unit 3.2 ms or less on eight lanes; the same object at 1, 2, 4 and 8 | above 4.5 ms, or one differing object |

### Step 1, measured

[Its record](https://github.com/buster14a/buster-performance/tree/22edd18f5453a2542b5efa84ef5dc0711af889a8/docs/measurements/direct-emitter-3703-2026-11-28) (2026-11-28,
#3703): the text's cursor and limit as pointers with one test an instruction, each instruction stored as words, and
the frame's loads and stores (a third of a unit's instructions) from templates with the displacement patched in cut
the generator's stage from 48.67 to 46.81 M cycles on `sqlite3.c`: **−1.86 M**, under the −2 M that refutes the step,
with the same objects and the same instructions. Two throwaway builds bound any emitter: with no instruction encoded
the stage is 5.0 M cycles lower, and with no emitter at all 7.2 M, so making code's 15 M is about half emitting it and
half the value machine's decisions around it. A call's argument classes made once at its prototype cost more than the
classification they replaced (+1.25 M instructions); holding the cursor in a register across a body would mean
passing it through every emitting function, since most write one instruction between calls to the others. The
generator's plan therefore rests on step 2's reading and on fewer decisions a node, not on the emitter.

### Step 3 as built

The two-pass front is in the compiler's tree as [#3703](https://github.com/buster14a/buster/issues/3703)'s step 3
(`c_direct_lex.c`; [its record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/direct-front-3703-step3-2026-11-28)
has every reading below, the scripts and the tools). **Its gate is refuted: the front's stage on `sqlite3.c` is
7.27 ms and 36.74 M user cycles against today's 6.51 ms and 32.55 M (main `5fec6ce`), 13% slower, with the same
object, and a small unit is slower too** (below). What was built, what it costs and why:

- **Pass A by steps.** The prototype scanned the whole file first; here the scan takes 256 blocks (16 KB) a step and
  the windows follow it, so that its words and the text are in the first-level cache when pass B reads them and a
  small unit touches no page for a file's worth of words. A file on the include stack keeps its own scan and two
  steps' words; a reader that stands where the scan has no words, or where the words read the place otherwise,
  starts the scan again there. The directive lines' `#` are found in the rare part by one more carry (a line's start
  through its blanks and comments to its first character), and a block with no quote, apostrophe or backslash
  outside block comments takes neither the escapes nor the literals' parities. A backslash in code is no failed
  check unless a quote follows it: the blocks of `sqlite3.c` and its headers that the byte machine takes went from
  1,498 to 418 of 163,000. The quotes' parity is a deposit of alternating bits into the quotes' places and a
  subtraction (BMI2), where the prototype's is a carry-less multiply: the host's feature set (`host_isa.h`) has
  none, and CI's `vector` target does not build one.
- **Pass B** as designed, with two additions: a block of nothing but a comment's bytes is passed by its words alone
  (39,677 of the 126,848 blocks the windows read), and the window's loop asks for the text one step ahead of the
  block it lexes, never past the text's last byte. Pass A is the text's first reader and reads faster than memory
  delivers it: its common blocks took 22 cycles each waiting, and the wait is now behind the windows' work (0.9 M
  cycles).
- **The names' table** as designed, with the long names their bucket holds compared in the loop that sets them
  aside, and a macro call's plain identifiers taken from the resolved window where its arguments are converted. A
  small unit's table starts at 2,048 buckets with its pages asked for at once (see the small units below).
- **The events** are today's handlers, as the step asked: a directive's line is read through a window of its own,
  an expansion by the engine. A window carries nothing to the next but the table, and whether its last name's `(`
  is an identity macro's.
- **A skipped group** is the walk along the list; a directive whose name starts with another letter than `i` or `e`
  is passed by that letter.

| the front's stage, `sqlite3.c`, one core | ms | user cycles | instructions | mispredicted |
| --- | ---: | ---: | ---: | ---: |
| today, main `5fec6ce` | 6.51 | 32.55 M | 91.5 M | 384 K |
| the first build that passed every check | 7.69 | 39.11 M | 131.9 M | 324 K |
| as built | **7.27** | **36.74 M** | 121.3 M | 328 K |

**Why it is slower,** by function (cycles sampled, a compile's):

| cycles a compile, by function | today | as built |
| --- | ---: | ---: |
| pass A: `fast_scan_blocks`, `fast_scan_block_bytes`, `fast_scan_step`, `fast_pp_scan_at` | | 5.0 M |
| a skipped group: `fast_pp_skip_inactive`; `fast_pp_skip_group` | 2.5 M | 0.9 M |
| the window's lexer, `fast_pp_lex_window` | 5.6 M | 5.7 M |
| the drain (the names' loop, the flags' scan, the copies), `fast_pp_drain` | 9.8 M | 10.1 M |
| the names past the loop: `fast_ident_intern`, `fast_ident_lookup`; `fast_ident_find`, `fast_ident_lookup` | 2.5 M | 2.2 M |
| the expansion engine: `fast_pp_run_calls`, `fast_pp_expand_buffer`, `fast_pp_try_expand_*`, `fast_pp_paste` | 3.5 M | 3.9 M |
| a macro's call in a window: `fast_pp_window_macro`, `fast_pp_window_convert`, `fast_pp_window_goto` | 3.1 M | 3.3 M |
| a directive's line: `fast_pp_handle_*`, `fast_pp_read_tok`, `fast_pp_read_line`, `fast_pp_eval_if_line` | 4.1 M | 4.3 M |
| `fast_lex_one`, `fast_lex_number`, `fast_lex_string` | 1.0 M | 1.0 M |
| the stage | 32.5 M | 36.9 M |

(Each build's samples over the front's functions, scaled to its stage's counter; taken with the quotes' parity still
the multiply's, 0.1 M cycles more in pass A than as built.) Pass A is a second reader of every byte: 5.0 M cycles,
most of it waiting for the text, of which it is the first reader, where the skip it replaces cost 2.5 M and the walk
along its list costs 0.9 M. Nothing comes back for it: the window's lexer without its stops costs what today's with
them does (it reads 126,848 blocks, 39,677 of them by their words alone, where the prototype read 73,000: the headers'
text, a window for each directive line and each window's first block again), and the names' loop costs what today's
cache does. The prototype had measured this already on the main file's text alone, with its events replayed from a
recording: 16.19 M cycles beside today's 15.1 M.

**Small units** (the harness, a process a unit as a build runs them; user cycles, kernel cycles and page faults of
the whole loop):

| | user cycles | instructions | kernel cycles | page faults | time |
| --- | ---: | ---: | ---: | ---: | ---: |
| musl's 1,355 units, today | 1.922 G | 5.250 G | 1.705 G | 394,355 | 659 ms |
| ... as built | 2.320 G (+21%) | 6.625 G (+26%) | 1.820 G (+7%) | 398,923 | 752 ms (+14%) |
| Lua's 35 units, ten times, today | 1.733 G | 4.197 G | 0.903 G | 133,529 | 477 ms |
| ... as built | 2.062 G (+19%) | 5.233 G (+25%) | 0.934 G (+3%) | 133,994 | 543 ms (+14%) |
| a one-function unit, 1,000 times, today | 334.5 M | 682.7 M | 768.6 M | 218,244 | 202 ms |
| ... as built | 367.2 M (+10%) | 815.7 M (+19%) | 793.5 M (+3%) | 210,645 | 212 ms (+5%) |

A small unit is its headers, and a header is directive lines: each is a window of its own here, lexed on whole
blocks (a unit of musl's is 1,504 windows, 1,087 of them a directive line's, of 35 bytes on average: 2,273 blocks
lexed for 824 blocks of text, the window's lexer 752,000 instructions a unit where today's is 353,000), and pass A
reads the text a second time (354,000). The first reading was worse (musl's user cycles 31% over today's,
its page faults 44%), for three reasons that are gone: the names' table was made again two to five times a unit
(a unit of musl's has 670 to 6,325 names, and the table started at 256 buckets), each of its pages faulted twice (a
slot is read before it is written; the block is now asked for whole), and the look-ahead asked for addresses past
a header's end.

**What it gives beside its speed.** The stream is today's on every unit that both fronts take: the corpus's objects
(`sqlite3.c`, musl's 1,355 units, the 4,793 files under `tests/`) and their diagnostics are the same bytes, the
token streams of those units and of the compiler's own sources are the same at five sizes of the scan's step, and
126,000 random texts through both fronts in one process gave 76,466 whole streams with none differing but where
today's front misreads, by clang's reading of the same text:

- a line's number after a string's line splices, where `fast_lex_one` lexed the string (a file's last 79 bytes, a
  macro's argument read a token at a time): today's is one short for each splice;
- a skipped group's string that a splice carries on (`"\` and `\r\n`, or blanks before the newline) with a comment's
  start on its next line: today's takes the comment for one, and loses the group's end, silently or to a stray
  `#endif`;
- a literal's prefix (`u8`, `L`, `u`, `U`) whose last byte ends the last block today's windows lex, with its quote
  the first byte after it: today's reads a name and a plain string (`const char* s = u8"..."` then leaves the direct
  path for an unknown identifier);
- a `//` comment that ends in a backslash, blanks and a newline: today's compiles the next line, which clang takes
  for the comment's (with a warning); the two-pass front leaves the unit to the full pipeline;
- an identifier longer than a window's 64 KB: today's does not return;
- C23: a quote after a name's character in a skipped group leaves only where the rest of its line holds what one of
  the two readings hides; today's also leaves at an escaped backslash after it.

A lone carriage return, a `\r` with no `\n` after it, ends a line for clang and the full pipeline (they count it,
and a line comment ends there) where both fronts read it as a blank: a unit with one anywhere leaves the direct path
([#3719](https://github.com/buster14a/buster/issues/3719)). Pass A's common part takes a `\r` against the byte after
it, three mask operations a block, so that a block with a lone one goes to the rare part, which leaves, and `"\r\n"`
stays on the common loop; the byte machine reads its blocks for one; and the bytes no scan reads (a file's last
bytes, a small file whole, what a reader passed after a scan's end) are read for one when the file is done.

What a file's last bytes are is the one place where the two fronts differ by design: `fast_lex_one` takes the last
79 to 142 bytes (the windows end at a block's first byte) where today's takes 79, and what a macro's call or a `##`
at a line's start there becomes follows `fast_lex_one`'s path in both.

**What would close it.** What the record measures the size of, none of it built: the directive lines read from the
window they stand in, one window for a block's lines (12,749 of the 19,887 windows of a `sqlite3.c` compile are a
directive line's, and a header is little else: it is most of a small unit's cost); pass A's rare part by the bytes
a block has (its 24,500 rare blocks cost 76 cycles each in the first build); the window lexer's 175 instructions a
block; and a header a unit includes again, which is scanned again (29% of the text a unit of musl's reads), where
its words could be kept with its bytes. Step 3b's bodies and calls as ranges change the same events: most directive
lines are a `#define`'s, which would then need no window.

## What stays scalar, and why

- **The scan's failed blocks** (0.47%) and the 835 tokens the block lexer leaves: a literal's or a number's bytes
  that the masks can't settle. A block of them costs the scalar machine about 260 cycles; they are 0.2 M of 16 M.
- **The events:** a directive's and an expansion's work is ordered by C. The spine is the ordered part kept small;
  what it costs after step 3b is that step's measurement.
- **The names' misses** (16,680 past their bucket's two slots or new, and the 6% of names longer than 16 bytes):
  each is the full lookup. A gather for the slots was measured for #3583 and cost more than the scalar loads.
- **The file scope:** ordered by C (a typedef's visibility, a declaration's place); vector within a declaration is
  step 2b's tables.

## What would refute it

- Step 2's prototype above 40 cycles a token: the generator's plan falls to its emitter's row, and one core's plan
  to about 0.78 GB/s.
- A spine that cannot run ahead: if the text between directives must be expanded before the next directive can be
  read more often than the undefined case above, the lanes wait for it. `sqlite3.c` and the corpus's units say how
  often before step 4 is built.
- An object that depends on a name's id, or on which lane compiled a body.
- The tasks' work growing with lanes by much more than the 27% measured, once the generator's tables are shared as
  the names' table is here.

## What it leaves out

- **Small units.** musl's and Lua's are bounded by a compile's start ([#3592](https://github.com/buster14a/buster/issues/3592)),
  not by any row above.
- **The kernel's row** is [#3586](https://github.com/buster14a/buster/issues/3586)'s.
- **Header images** ([#3070](https://github.com/buster14a/buster/issues/3070)) answer a header a build has read
  before, and would take most of the spine away from a unit of a build. A lone unit's first compile reads its
  headers, and this page's figures are that compile's.
- **Builds of many units** already use every core. They gain what one core gains, and nothing from lanes.

## Related

- [#3703](https://github.com/buster14a/buster/issues/3703): this design's issue, where its steps are claimed.
- [#2850](https://github.com/buster14a/buster/issues/2850): the one-core design this follows, and
  [its page](one-core-path.md), where the direct path's own sections are.
- [The record](https://github.com/buster14a/buster-performance/tree/35ea3af18fa4a01c784ade4ea698c7c5312bf06c/docs/measurements/direct-redesign-2850-2026-11-28): the prototypes, the patch, the scripts, the readings.
- [The all-core path](all-core-path.md) (#2536): eight units at once, and why their memory bounds them.
- [#3581](https://github.com/buster14a/buster/issues/3581), [#3583](https://github.com/buster14a/buster/issues/3583),
  [#3584](https://github.com/buster14a/buster/issues/3584): the generator's common cases, the lookups' ceiling, and
  directives and calls in bulk, whose measurements this page builds on.
