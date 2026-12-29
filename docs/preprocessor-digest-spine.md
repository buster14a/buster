# A data-parallel preprocessor: file digests and a directive spine

This is a design. A standalone prototype of its two lower layers matches clang's final macro tables and entered
headers on the six workloads. It does not expand ordinary text. The parallel engine is still to be built.
The design is tracked in [#5717](https://github.com/buster14a/buster/issues/5717), under the wavefront
engine ([#4961](https://github.com/buster14a/buster/issues/4961)), and it amends the first pass of
[#5265](https://github.com/buster14a/buster/issues/5265) ("run the directives first"), which is closed into it with
[#5231](https://github.com/buster14a/buster/issues/5231). [The wavefront guide](commands/wavefront.md) describes the
engine as it is.

**Status: parked.** It waits for bodies that lower from a fixed snapshot
([#5863](https://github.com/buster14a/buster/issues/5863)) and for a census of the order file scope needs
([#5865](https://github.com/buster14a/buster/issues/5865)).

**What is measured and what is planned.** Workload counts and cycle figures are from the 9700X, from the prototype's
record
([wavefront-5717-digest-spine-census-2026-12-21](https://github.com/buster14a/buster-performance/tree/782242fd9/docs/measurements/wavefront-5717-digest-spine-census-2026-12-21))
or from the two records it builds on (#5265's serial pass and the stock stage cycles in
[wavefront-moonshot-b-census-2026-12-17](https://github.com/buster14a/buster-performance/tree/782242fd9/docs/measurements/wavefront-moonshot-b-census-2026-12-17),
the engine's directive handlers in
[wavefront-5490-lex-directives-census-2026-12-18](https://github.com/buster14a/buster-performance/tree/782242fd9/docs/measurements/wavefront-5490-lex-directives-census-2026-12-18)).
No multi-thread run was made: every parallel figure is arithmetic on single-thread cycles, and says so. The six
workloads are `sqlite3.c`, the three RAD units (`raddbg`, `radbin`, `lnk`), Lua's 33 units and musl's 1,336.

**The verdict in one paragraph.** One thread gains nothing and must keep today's fused path. With workers, the part of
preprocessing that has an order shrinks from a pass over the unit's bytes (#5265: 12.21 M cycles on `sqlite3.c`) to a
step per directive event (5.16 M in the prototype, 2.56 M when operand tokens are kept with the file) plus any
[barriers](#barriers) discovered during expansion. A closed run of active text with no such effects can expand
independently against a snapshot. The census found no reason to serialize those runs in the six workloads, but
it can miss dependencies. With eight ideal workers the model gives a speedup of 3.6 to 4.8 on large units
compared with #5265's 2.5 to 3.3. With file scope and the object writer in order the estimate is 2.9 to 3.3
warm and 2.2 to 2.8 cold, before a worker costs anything ([below](#eight-ideal-workers-warm)). Three other ways to parallelize were
measured and do not hold.

## What a C preprocessor orders

A preprocessor looks sequential because a `#define` changes what later text means and an `#if` decides which text
exists. Sorting its work by what each part reads and writes leaves much less order than that.

| work | reads | writes |
| --- | --- | --- |
| finding lines, splices, comments and directive lines | the file's bytes; whether the position is inside a block comment | nothing |
| `#define`, `#undef`, `#pragma push_macro`/`pop_macro` | the old binding and saved bindings | the macro table and saved bindings |
| `#if`, `#elif`, `#ifdef`, `#ifndef` | the macro table for the names they test | which lines are active |
| `#include` | the file system; the macro table when the operand is not a literal; the `once` set | everything the file's directives write |
| ordinary text | the macro table for the names it uses; its position | tokens. Macro state only through `_Pragma`; the counter through `__COUNTER__` |

**The directive lines can be found before expansion.** C17 6.10p2 recognizes a leading `#` (also spelled `%:`)
on a logical line. Rescanning a replacement that looks like a directive never executes it (6.10.3.4p3).
This lets the digest find candidate directives without a macro table. It says nothing about the effects of
`_Pragma`, a separate C17 operator (6.10.9), or the `__COUNTER__` extension. Both can arise during rescanning.

**When can two pieces expand independently?** Given the same active tokens, bindings, invocation locations and
expansion context, each substitution and rescan makes the same next decision as the serial expander. Induction
over those decisions gives the same output for a run that consumes no neighbouring input and has no observable
state effects. Such a run is a leaf of the dependency graph. A byte boundary alone proves neither condition.
The worker checks them during expansion, and the stitch publishes results in source order.

## The four layers

| layer | input | order | output |
| --- | --- | --- | --- |
| 0. digest | one file's bytes | pieces compose at unspliced newlines | the file's directive table and text runs |
| 1. spine | digests, the command line | one ordered pass a unit, a step per directive event | the include instances, the active runs in order with a clock, a versioned macro store |
| 2. text | an active run and its snapshot | independent for closed, effect-free runs | staged tokens, diagnostics, continuations and effects |
| 3. stitch | the runs' outputs | prefix sums | the unit's token stream, locations and diagnostics in order |

### Layer 0: the digest of a file

The digest is a pure function of a file's bytes. It depends on no macro, no include path and no other file, so it
can be computed by any worker at any time, once for all the units of a batch, and kept between compiles under the
file's content hash.

**Masks.** One AVX-512 pass writes, for every 64 bytes, a newline mask, an event mask and the number of lines before
the block. An event is one of:

- a `#` that is the first non-blank byte after a line start or after a `*/` (a comment is white space, so
  `/* c */ #define X` is a directive). "First non-blank" is one addition: the carry of a line start runs through the
  blanks and stops on the first other byte.
- a newline that ends a line whose last comment marker is a `/*`. The markers of a block (each `/*`, each `*/` that is
  not the tail of `/*/`, each newline) are compressed with `pext`, shifted by one and expanded with `pdep`, which
  gives every newline the kind of the marker before it. This is conservative on purpose: a `/*` inside a string or
  after `//` makes an event, and the scalar step that takes the event decides.
- a newline after a backslash.

On the large units 10.2% to 12.0% of lines hold an event; no scalar instruction runs for the rest.

**Directive table.** A scalar step visits the events and writes one row a directive, as columns: the offset of the
`#`, the end of its logical line, its physical line (the block's line count plus a population count), its kind (a
perfect hash of the keyword), the name it defines, undefines or tests as a process-wide id, and a flag for operands
the spine can use without tokens (`#ifdef X`, `#if defined(X)`, a `#define` whose body nothing has asked for). A
block comment met at an event is skipped to its `*/` through the masks.

**Conditional links.** The depth of a directive is a prefix sum over the kind column (+1 for `#if`, `#ifdef` and
`#ifndef`, −1 for `#endif`). Each row links to the next row of its own group (`#if` to `#elif` or `#else` to
`#endif`): the next row at the same depth, an all-nearest-smaller-values problem on the depth column. With links a
skipped group costs the spine one jump whatever its length, and conditionals balance in each physical file, as the
engine requires (#5294).

**Text runs** are what lies between a directive's end and the next directive's `#`. The digest does not lex them.

**Lazy parts**, each still a pure function of the bytes and computed by whoever needs it first: the tokens of a
directive's operand (the spine reads the operands of 1,454 of `sqlite3.c`'s 15,855 events), a `#define`'s parameter
list and body, whether that definition is well formed, and the hash of its spelling for the redefinition rule
(6.10.3p2, parameter spelling included).

**Pieces.** The only state that crosses an unspliced newline is whether it lies inside a block comment. A piece of
a file, cut at an unspliced newline, is scanned under both states. Pieces join left to right by choosing each piece's
state from its left neighbour's end. A piece that starts inside a comment cannot know whether that comment began on a
directive line, so the rest of the line after the comment's end stays open until the join. Depths and links join as
parentheses do: a piece's unmatched `#endif`s and unmatched openers. Measured: the joined tables equal the serial ones
on all 3,759 files at 64 KiB and at 4 KiB pieces; at 64 KiB the bytes scanned under both states are 0.6% of
`sqlite3.c` (16% of whose pieces begin in a comment) and under 0.01% elsewhere.

**Cost** (prototype): 0.74 to 1.02 cycles a byte on the large units, 1.6 to 1.9 on Lua's and musl's directive-dense
headers. The masks are 0.34 to 0.42 cycles a byte of that, at 1.71 instructions a byte and no mispredicts; the
directive table is 290 cycles and 4.2 mispredicts a directive on `sqlite3.c`.

### Layer 1: the spine

The spine interprets directive tables in include order. It reads no ordinary text on the independent path.

- **State** includes the macro store, saved bindings for push/pop, the `once` set, include stack, line map
  (`#line`), counter and an event clock. A skipped group contributes no text or macro writes.
- **The macro store is versioned.** Publish a new binding at each active define, undef or restore. An undef
  records absence. A pop can restore absence as well as a definition. Keep bodies immutable. In a given
  [generation](#generations-and-the-ordered-commit), lookup at clock `c` returns the binding whose
  `start <= c < end`, including the initial gap before a first definition. End records are appended separately.
  The same physical header can have different bindings on each visit. 97.6% to 99.6% of macro names in the
  census have one version.
- **Directive steps.** `#ifdef` is a probe and a jump along a link. 75.4% of `sqlite3.c`'s conditionals are
  of the flagged simple forms. Evaluate the others from operand tokens with the ordinary expander, observing
  [barriers](#barriers). A define can store a reference to its line for lazy parsing. An include resolves the
  operand in its search context, tests the `once` set and descends into the selected file's digest.
- **Output** consists of the include tree and the unit's ordered list of items. An item can be an active
  run with its instance, generation, clock and source range, or a directive that later stages need in order
  (`#pragma pack` and the other pragmas that change the object, `#line`).

**Replaying a header's subtree.** While it interprets an include instance, the spine logs what the subtree read of
the state outside it: that a name was or was not defined, a definition's hash where a value was used, that a name was
not a macro, a file's `once` flag. The instance's effect is then a function of those answers alone, and it is stored
under them: its writes, its items, its nested instances. A later instance of the same file whose facts all hold
replays: the facts are probed, the writes are applied, the items are appended with their clocks shifted, and no
directive of the subtree is interpreted. Include reads of saved bindings and location-dependent builtins in
the key when used. If a counter or pragma effect cannot be validated and replayed in order, interpret the
subtree again. A transformer of a file contains its children's, so replay composes.

| | `sqlite3` | `raddbg` | `radbin` | `lnk` | `lua33` | `musl1336` |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| events replayed within a unit % | 5.5 | 14.7 | 8.8 | 9.9 | 9.7 | 0.9 |
| events replayed across a batch's units % | | | | | 75.7 | 67.4 |
| facts probed a replay | 3.0 | 4.0 | 3.6 | 4.0 | 23.9 | 76.1 |

Within one unit this is the guarded re-include, which a link already makes one jump. Across a batch it is what makes
the spine affordable at all: without it the prototype interprets 2.49 M events for musl's 16,077 directive lines,
354 M cycles against 112.9 M for the whole stock compile. The engine has facts of this kind for the segments of a recorded header: the names that
have to be defined, undefined or plain, 64 to a word, and the exact definitions of the macros that its text expanded
([headers on demand](commands/wavefront-throughput.md#headers-on-demand-4961)). They serve an include anywhere.

**Cost** (prototype, a hash-table interpreter in portable C): 257 to 326 cycles an event when it makes the operand
tokens itself, 146 to 178 when they are kept with the file; 415 to 1,016 instructions an event, which is its cost.

### Layer 2: text

A worker can start once the spine publishes an active run's snapshot. It needs the include instance and
line map as well as the store's generation and clock. The worker lexes, interns and expands against this
snapshot. A speculative result stays private until [ordered commit](#generations-and-the-ordered-commit).

- **Most identifiers never reach the store.** 70.9% to 91.0% of the identifiers in active text are on names that
  are never a macro in the unit. A bit can skip a probe only if it covers all bindings visible at the use.
- **Templates.** Save the reusable part of a replacement. A use requires the same answer to every lookup
  that the template folded, including those made during rescanning.
  - A lookup that found a definition holds from that version's start to its end.
  - **A lookup that found no macro holds for the gap it fell in.** If `A` expands to `B` while `B` is
    undefined, a later `#define B` invalidates the template although `A` did not change. A `#undef B`
    after that opens a new gap. Reuse requires validating the answers again.
  - Intersect the intervals of all consulted bindings. Treat absence like any other binding.

  A template holds only the lookups of the replacement lists. Identifiers that arrive in arguments, names that `##`
  makes, and a function-like name at the end of the expansion that takes its `(` from the text after the use are
  looked up at the use, under its clock. The census counts it this way: every identifier of the replacement lists a
  use can reach is a consulted name, a macro or not, and any `#define` or `#undef` of one rebuilds. `raddbg`'s
  331,729 uses are served by 2,187 templates; 0 to 0.39% of uses find a consulted name changed and build another. A
  use consults 1.65 to 4.71 names (the most is 784).
- **Use the serial expander's context.** Substitute arguments, stringify, paste and rescan with the same
  disabled macros (hide sets) and unconsumed input as at the call. A template that depends on any of these
  must check them or leave that step to the expander. Resolve `__LINE__`, `__FILE__` and `__INCLUDE_LEVEL__`
  at the invocation, including the effects of `#line`.
- **Tasks.** Runs are small (925 bytes on average in `sqlite3.c`, 31 in musl's units), so a task can batch
  consecutive runs, keeping each one's snapshot. See [#5231](https://github.com/buster14a/buster/issues/5231)
  for cuts within the two large generated tables in `raddbg`.

**A small check with the engine's expander.** In [four closed runs](https://github.com/buster14a/buster-performance/tree/b2c86739dd/docs/measurements/wavefront-5717-boundaries-2026-12-26),
`A` expands to `B`, `18`, `B` and `18` as `B` is defined, saved, undefined and restored. A second name
is made by paste. Rebuilding the visible definitions and line map for each run, expanding them in all
24 orders and joining in source order reproduced the serial token kinds and spellings every time.
Using the final table for all runs failed. This single-thread check supplies the clocks by hand.
[Gate 4](#gates-before-anything-is-built) still requires shuffled comparisons on real units.

### Where lookahead ends

The census saw no unfinished invocation or trailing function-like name in 6,878 (`sqlite3.c`) to 584,416
(musl) runs. It checks spelling in the source. An alias, a call or `##` can leave a function-like name
after rescan even when the last source token is `)`.

- **An ordinary cut** can be in a call or between its name and `(`. For `#define F(x) ((x)+1)`, `F` on one
  line and `(41)` on the next give `42`. Preserve an unfinished expansion, including its input stack and
  hide sets, or replay from the last closed point. Use the next *unexpanded* preprocessing token for
  lookahead (C17 6.10.3p10). If that token is a macro expanding to `(`, the earlier `F` stays a name.
- **A directive between the name and the opening parenthesis** ends that lookahead, even if it changes no
  bindings. So does returning from a header that ended on the name. For example, with the same macro and
  a real function `F` that adds 100, this calls the function and returns 141 in clang and gcc.

  ```c
  return F
  #if 1
      (41);
  #endif
  ```

  Joining the active tokens first would produce 42. The [serial fixture](../src/samples/compiler/values/pp_runs.c)
  checks both cases, aliases, a pasted name, a digraph directive and a header.
- **A directive inside an already open argument list** has undefined behavior in C17 (6.10.3p11). Where
  the engine accepts it, hand the stretch back to the serial path, starting before the call and including
  intervening directives. This preserves the engine's choice of bindings and avoids a cycle if a directive
  needs the counter while the run waits for more arguments. A single clock at the closing `)` cannot
  describe the whole computation. Calls opened by a replacement list also need the expander's continuation
  ([#6416](https://github.com/buster14a/buster/issues/6416)).

### Barriers

**`__COUNTER__`.** Count actual expansions after the rules for unused, stringified, pasted and repeated
arguments. The replacement list alone cannot tell how many increments a run takes.

```c
#define CAT(a,b) a##b
#define PICK(n) CAT(V,n)
#define V0 __COUNTER__
#define V1 41
int x = PICK(__COUNTER__);
```

With the counter at 0, `PICK` selects `V0`, emits 1 and takes two increments. Starting at 1 selects `V1`,
emits 41 and takes one. The count itself can depend on the incoming value. An exclusive prefix sum works
only if the number of increments is fixed and the values can be patched without changing expansion.
Otherwise use the actual incoming counter in source order or replay the run at commit if its assumed
value was wrong. Include directive operands in this order. A `#if` that expands the counter needs all
prior increments and contributes its own before any chosen branch runs ([#5317](https://github.com/buster14a/buster/issues/5317)).

**A missed dependency in the prototype.** In the [recorded source](https://github.com/buster14a/buster-performance/blob/782242fd9/docs/measurements/wavefront-5717-digest-spine-census-2026-12-21/scripts/ppspine.c),
`scan_text` scans identifiers and `closure_build` follows literal names in replacement lists. Try
`ppspine --census --dump-macros out choice.c` with this file.

```c
#define CAT(a,b) a##b
int a = CAT(__COUN, TER__);
int b = CAT(__COUN, TER__);
#if CAT(__COUN, TER__) == 2
#define CHOICE 1
#else
#define CHOICE 0
#endif
int c = CHOICE;
```

Clang, gcc and the serial engine give `0, 1, 1`. The prototype reports `counter_in_text 0`, no reachable
counter from a text macro, and `counter_in_if 1`. Its output has `CHOICE 0`. Even final macro tables can
differ when the text is skipped. Use reachability as a scheduling hint. Detect effects in the expander
after paste and rescan, including when expanding directive operands.

**`_Pragma`.** For example `CAT(_Pra,gma)("pop_macro(\"X\")")` can restore `X` before the next token
of the *same* run on implementations that accept it. Today's engine diagnoses `once`, `push_macro` and
`pop_macro` through this operator ([#5303](https://github.com/buster14a/buster/issues/5303)). Preserve that
diagnostic. Emit supported layout effects such as `pack` in token order. If a state-changing form is
supported, stop before committing any affected text. Replay from a closed checkpoint through the operator
on the serial path, apply it once, and reissue the remaining text of that run and later items under the
new generation. Starting only at the next directive would keep the wrong suffix.

In the six workloads the census saw a reference reaching the counter in each RAD unit, none in a
directive, and no use reaching `_Pragma`. These are observations of the spelling scan.

### Generations and the ordered commit

A worker may finish a later run before an earlier run discovers a barrier. Three rules keep speculative
work private.

- **Commit in item order.** Stage the tokens, counter assumptions and increments, diagnostics, new names
  and templates of each item. At item `i` all earlier effects are known. Check the incoming state and
  resolve any barrier or continuation before publishing the result to file scope. A counter read in a
  directive must also wait for this check or be subject to rollback. Never issue an irreversible diagnostic
  from a speculative branch.
- **Every item carries a generation, and the store is never changed in place.** The spine holds a generation number
  and stamps it on each item it emits, on each store row it writes (a version's start, and separately its end) and on
  each task it hands out. A rollback to clock `c` raises the generation and appends one record, (new generation, `c`),
  to a short list; it removes nothing. A reader's view is the pair (generation `G`, clock): a start or an end written
  under generation `g` at a clock after `c` does not exist for `G` when a record (`g'`, `c`) with `g < g' <= G` is in
  the list. Rows are written once and published by the item that follows them, so a reader needs no lock and sees
  one consistent table for its pair, whatever happens meanwhile: a rollback changes which pairs are current, not what
  any pair reads. With no rollback the list is empty and every row exists for every reader. The spine's own
  state at `c` (include and macro stacks, `once` set, line map and counter) is restored from a checkpoint
  and the accepted prefix of the logs.
- **The committing thread validates the generation when it accepts a result, and it is the thread that rolls back.**
  Each item slot holds the generation of its latest emission. A worker's result carries its task's generation and is
  staged whenever it arrives; the worker's own check is only a way to stop early. When the stitch reaches item `i` it
  accepts the staged result whose generation equals the slot's and no other, so a worker that checked just before a
  rollback and staged just after it is refused there. A barrier is acted on by the same thread at the same point:
  the stitch asks the spine to roll back and commits nothing more until the spine has re-emitted from `c`. Checking
  a generation and publishing an effect are therefore one step of one thread, with no window between them. Templates
  follow the same rule. Check that the lookups, including misses, still give the same answers under the
  consuming generation and clock. A row can still exist after a later definition has ended its interval.

A replay begins at a closed expansion boundary. If the spine has speculated past it, discard all affected
items, including choices about skipped branches and included files. Serial replay through the dependency
makes progress even if the spelling scan missed it. Resume independent work at the next closed boundary.

### Layer 3: stitching

- **Token order** is the order of the spine's items. Each run's tokens are in a buffer of its own; where a contiguous
  stream is needed its offsets are the exclusive prefix sum of the runs' counts.
- **Names.** Workers intern into tables of their own and a merge assigns ids; the id order does not reach the object
  (their record: 4,122 of 4,122 objects identical under a different order).
- **File scope and bodies** read the stream in order as today. They are the next serial part
  ([#5226](https://github.com/buster14a/buster/issues/5226) schedules bodies) and outside this design.

## Exact semantics, locations and diagnostics

**Semantics.** The prototype's final macro table and list of entered headers equal clang's on every unit of
the six workloads. Neither checks the tokens that uses of those definitions produced. In the census, using
the unit's final table gives the right binding for just 93.1% of `sqlite3.c`'s occurrences of macro names
and 43.6% of `raddbg`'s. The test for independence is expanded-token parity with the serial engine under
the [rules above](#layer-2-text).

**Locations.**

- A token of a file is (include instance, offset). Its physical line is the digest's line count for its block plus a
  population count, with no line table and no order.
- The presumed line and file after `#line` are a lookup by offset in the instance's line map, which the spine wrote.
- The include stack of a note ("in file included from") is the instance's chain of parents.
- A token from an expansion keeps the engine's form: the macro version, the index in its replacement, and the site of
  the use.
- The dependency file (`-MD`) is the spine's list of entered files.

**Diagnostics.** A serial preprocessor reports in the order it works, which is the order of the spine's items and of
offsets inside one. Every diagnostic carries that key; the stitch merges by it.

| found by | examples | condition |
| --- | --- | --- |
| the digest | a comment open at the end of a file, a directive name that is none, extra tokens after `#endif`, an ill-formed parameter list or `##` at an edge of a body | stored with the row; reported by the spine when the directive is active, or in skipped groups too for the kinds the engine reports there |
| the spine | `#error`, a header that cannot be found (#5316), an `#if` expression, an incompatible redefinition with its note at the earlier version's location, `#else` after `#else` | in order by construction |
| a text worker | an unterminated argument list, a wrong number of arguments, a `##` that makes no token, an unterminated literal | key of the run and offset |

- **A fatal error** (a header not found) cuts the merged list at its key. Work done past it is discarded and shows
  nowhere; the exit status is the serial one.
- **Diagnostic state** (`#pragma GCC diagnostic`, system headers) is a function of position: the spine records each
  change with its clock, a `_Pragma` in text records it in its run's output, and the merge applies them in order.
- **Definition-time diagnostics** do not depend on use: every active `#define`'s body is parsed by some worker, and
  a definition that is ill formed is known to the spine through the digest's bit before a later `#ifdef` asks.
- **Facts about use** (a macro never used) are a union over runs.

## What runs concurrently

| | order | measured |
| --- | --- | --- |
| the digest of each file | none | 0.74 to 1.85 cycles a byte; 9.57 M on `sqlite3.c`, 23.92 M on `raddbg` |
| the digest of each piece of a file | none; joined left to right | exact at 64 KiB and 4 KiB pieces; 0.6% of `sqlite3.c`'s bytes scanned twice at 64 KiB |
| opening, reading and digesting files before their `#include` is reached | none; speculative | the closure of literal `#include` lines is 1.0 to 2.0 times the bytes a unit enters; one or two computed operands a unit are outside it |
| the spines of a batch's units | none between units; they share digests and transformers | 67.4% to 75.7% of events replay |
| the spine of one unit | **serial** | 5.16 M cycles on `sqlite3.c`, 11.00 M on `raddbg` |
| lexing, names and expansion of each active run | closed runs without effects are independent | no open runs or state-changing pragmas flagged by the spelling scan |
| parsing macro bodies, flattening templates | none | 0 to 0.39% of uses rebuild a template |
| token offsets, line numbers, patchable counter values | prefix sums | |
| diagnostics | a merge by key | |

On a cold start the files' opens, reads and page faults leave the ordered path with the digests. #5265's serial pass
held them (263 to 775 faults and 2.5 to 11.9 M kernel cycles in their record), which is why its cold figure is lower
than its warm one.

## What does not, and the measurement that says so

**Speculative chunks of the spine.** Cut the main file's interpreted directives into chunks, run each against the
macro table as it was some chunks earlier, and check every read afterwards. With 64 chunks and a table one chunk old,
8.9% of `sqlite3.c`'s chunks read something wrong, and those chunks hold 11.7% of its events; with a table eight
chunks old, which is what eight workers have, 73.2%. On `raddbg` 99.7% of events are in wrong chunks, on `radbin`
82.6%, on Lua 30.6%, on musl 39.5%. The wrong chunks are the ones with the large headers: a header's guard and
feature macros are written just before they are read.

**The dependency graph by rounds.** Give each conditional a round, one more than the round of its context and of every
write it read; a round's conditionals have no order among themselves. The deepest round is 23 on `sqlite3.c`, 58 on
`raddbg`, 46 and 58 on `radbin` and `lnk`, 22 on Lua and 9 on musl, and a round holds tens to hundreds of events of
150 cycles each. A thread's hand-over costs more than a round.

**Final-state lookups.** Above: 43.6% to 93.1%. Versions are exact and one comparison for almost every name, so there
is nothing to speculate on.

The spine stays serial inside a unit, and the design's answer is to make it small, not parallel.

## Costs

### One thread, `sqlite3.c`, bottom-up

716,136 tokens after preprocessing; a mispredict is 25.6 to 35 cycles; measured rows are marked.

| stage it would own | instructions a token | mispredicts a token | cycles a token | |
| --- | ---: | ---: | ---: | --- |
| digest: masks | 24.4 | 0.0003 | 4.82 | measured |
| digest: directive table, links, names | 19.2 | 0.124 | 8.54 | measured |
| spine, making operand tokens | 22.5 | 0.065 | 7.21 | measured |
| spine, tokens kept with the file | 11.2 | 0.032 | 3.58 | measured |
| the engine's directive handlers today, which the two replace | | | 5.00 | measured (#5490's record) |
| the whole stock compile | | | 60.8 | measured (their record) |
| digest, planned | | 0.044 | 5.1 | estimate: masks at 0.196 cycles a byte (the loop without the comment reduction read that), 150 instructions and 1.5 mispredicts a directive |
| digest, floor | 7.4 | 0.030 | 2.1 to 2.4 | estimate: 25 instructions a block at 6 a cycle; 60 instructions and one mispredict a directive |
| spine, floor | 0.9 | 0.003 | 0.25 to 0.28 | estimate: 40 instructions an event; a mispredict every second conditional (2,350 of 4,646 are true) |

Digest and spine are 20.6 cycles a token today where the handlers they replace are 5.0, and 8.7 with the planned
digest. **One thread loses at every measured and planned row.** With one worker the fused path of today runs, as
#5265 already requires. The digest's masks are close to those `LEX` computes for its tiles; sharing them is the one
way a single thread might not pay, and it is not measured.

### Eight ideal workers, warm

`all = S + (stock − E + D) / 8`: the spine `S` in order; the stock compile less the directive handlers `E`, plus the
digest `D` as added work, shared out. #5265's column is their `T0_8x`.

| M cycles | stock | `E` | `D` | `S` | #5265 | **digest + spine** | file scope and the object writer serial too (#5265 so) |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| `sqlite3` | 43.55 | 3.58 | 9.57 | 5.16 | 2.60 times | **3.83** | 3.32 (2.35) |
| `raddbg` | 153.42 | 10.32 | 23.92 | 11.00 | 3.28 | **4.81** | 3.21 (2.45) |
| `radbin` | 43.57 | 4.46 | 7.22 | 6.20 | 2.53 | **3.63** | 2.92 (2.16) |
| `lnk` | 55.80 | 4.48 | 7.67 | 6.59 | 2.88 | **4.00** | 3.19 (2.43) |

**These are one schedule, not ceilings.** The spine runs alone and everything else follows on free, ideal workers. A
run can start once the spine has passed it, so the order alone does not hold a unit to these figures: the work of the
two passes and the rest over eight is 6.4 to 6.9 times. What makes them optimistic is what they leave out:

- **File scope and the object writer in order:** the last column. On `raddbg` they are 18.22 M cycles, more than the
  spine; [#5865](https://github.com/buster14a/buster/issues/5865) asks which of it needs an order.
- **Bodies are taken as independent.** They write shared tables today
  ([#5863](https://github.com/buster14a/buster/issues/5863)). Where a function is found only when its caller has been
  lowered, the last column falls from 3.21 to 2.67 on `raddbg` and from 2.92 to 2.71 on `radbin`, by the recorded
  schedules of [#5226](https://github.com/buster14a/buster/issues/5226).
- **A cold process.** With its start and kernel cycles in order (the moonshot B record's cold rows), the last column
  becomes 2.84, 2.31, 2.20 and 2.37 times for `sqlite3`, `raddbg`, `radbin` and `lnk`. All of this is arithmetic.
- **The workers themselves.** Their cost is not known. `--wf-pipe`'s second thread takes 6.6 M kernel cycles on
  `sqlite3.c`, but that pipe grows every table to its maximum and maps a second engine;
  [#5864](https://github.com/buster14a/buster/issues/5864) prices a worker with small memory that is already faulted in.
- **The host.** Eight independent warm `sqlite3.c` engines are 6.75 of 8 in cycles and 6.01 times one in time, as the
  cores run at 4.93 GHz together and 5.55 alone
  ([record](https://github.com/buster14a/buster-performance/tree/d7c1bf9dc/docs/measurements/wavefront-5709-warm-reset-page-policy-2026-12-21)).

## Gates before anything is built

1. **The spine at engine quality.** In the engine's tables, `sqlite3.c`'s spine at or under 3.6 M cycles, today's
   directive handlers, with identical objects. Refuted above 5.2 M, the prototype: the serial part would be no smaller
   than a tuned #5265.
2. **The digest in pieces on eight workers**, `raddbg`'s files: wall time within 1.25 times an eighth of the
   single-thread digest, tables byte for byte the serial ones. Refuted if handing out and joining pieces costs more
   than a fifth of the digest's own cycles.
3. **Batches: dropped.** This stays off in a batch. Its units can be divided among processes without it, and the
   engine's own header replay handles their directives in 17.56 M cycles on `musl1336`, where the prototype's spine
   takes 354 M without a replay.
4. **Text in any order** gives the serial engine's tokens on every corpus of `wf_gates` and under shuffled schedules.
   Compare spelling, token kinds, whitespace needed for stringification and source locations. The serial
   [`pp_runs`](../src/samples/compiler/values/pp_runs.c), [`counter_if`](../src/samples/compiler/values/counter_if.c)
   and [pragma checks](../src/tests/compiler/gates_values.c) supply inputs for a future shuffled test.
   - Force a tile cut before `(`, then put a directive or header end there instead. Exercise a name produced
     by rescan, and separately compare the engine's behavior on an already open call.
   - Change a nested lookup from absent to defined, undefined and restored without changing the outer macro.
   - Force [both counter examples](#barriers), including different incoming values and a pasted name in text
     before a directive. Check the chosen branch and next counter value.
   - Finish later runs first, then discover a pasted `_Pragma` in an earlier run. Check the serial refusal for
     unsupported forms. For a supported mutation check the suffix of that very run, and show that no stale
     tokens, diagnostics, counts or templates escape.
5. **Diagnostics**: the merged list byte for byte the serial engine's on its negative fixtures, a fatal error
   included.
6. **Concurrent scheduling**: gates 2 and 4 on real threads at 1, 2, 4 and 8 workers, TSan clean. The schedules
   include the two interleavings of a rollback: a worker that reads the store while the rollback is recorded, and a
   worker that checks its generation before the rollback and stages its result after it. No multi-thread run exists
   yet.

7. **One thread and the object.** With one worker the build is within 0.5% of `main`'s cold time, and in no case more
   than 1% slower on any of the seven corpora. Objects are the one-thread engine's at 1, 2, 4 and 8 workers. The gain
   is cold elapsed time against the same build with one worker, with total core time and peak memory beside it.

All of them but the dropped one are open. The prototype passes none of them: it checks final macro tables and entered
headers.

## What the prototype is, and its limits

`ppspine.c` in the record: the mask pass, the directive table and links, a reference scanner to check them, the spine
with an expander for directive operands, and counters for everything above. It never expands ordinary
text, so [the spelling scan can miss events](#barriers). It runs on one thread,
so no schedule, generation or commit rule was exercised. Its spine's instruction counts bound the design from above
and are not the engine's. Timing is warm and in memory. Diagnostics were not compared.
