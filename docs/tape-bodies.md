# Function bodies on more than one thread (#3743): the design, its measurements, and why it is not built

Status: measured in emulation, **not built**.
[The tape path's document](tape-path.md#the-front-on-a-thread-of-its-own-3743) leaves the pipe (the front on a
thread of its own) at 1.14 to 1.17 times one thread on one core, and reads the rest of the way as function bodies
compiled on both threads, which "would go on to more cores as this pipe cannot". This page is that design taken as
far as the measurements that decide it ([#3743](https://github.com/buster14a/buster/issues/3743)). They say:

- **It can be done, to the same object.** With every body recorded as the walk passes it, compiled after the
  unit's last token in source order, in reverse or shuffled, and merged back by key, 54 of 54 compiles of
  `sqlite3.c` and RAD's five units are the one-thread path's bytes, and so are 507 of the 512 test programs the
  tape path writes (5 stop in the instrument with a reason; none writes another object). It took six hooks in the
  generator and a merge. Two things it does not give: the file scope as of each body's own position, which decides
  the verdict (not the bytes) of three of six units written to probe it, and `-g`.
- **Bodies are 25 to 49% of a compile's cycles** and 58 to 85% of the generator's. The front is 43 to 57% and the
  file scope, which stays in order, 8 to 19%.
- **Passing a body costs about a cycle a token**, 1 to 2% of compiling it; recording it as much again.
- **Compiling the bodies away from their place costs 4 to 12% of the one-thread time** (2 to 8% of the cycles): the
  record, the merge (0.5 ms of `sqlite3.c`'s 13, 2.3 of the GUI unit's 56), the tied bodies entered cold, and the
  bodies themselves when out of order.
- **On one core it gains nothing** (the model, fitted to the pipe on one core and checked against it on two). The
  pipe measures 11.41 ms for `sqlite3.c`'s 13.38 on one thread. With every cost of the design at zero, bodies on
  both threads would reach 10.69 ms, 6% under the pipe (2 to 4% in RAD's units); with the costs measured, form A
  reads 11.50 to 11.76 ms, 1 to 3% behind the pipe, and 2 to 7% behind it in RAD's units. Form B is no faster
  than one thread there.
- **On more cores it gains on the third and stops** (the model alone). Against the pipe on two cores (measured:
  9.49 ms), form A on three reads 7.28 to 7.38 ms for `sqlite3.c`, 22 to 23% under, and 4 to 11% under in RAD's
  units; four and eight cores add nothing, because the front is one thread. Whole walkers run at once as
  processes, which is measured, stay behind the two-core pipe on any number of cores.
- **A build of several units has a better use for the threads** (measured): two plain compiles of `sqlite3.c` at
  once on one core's two threads take 10.0 ms a unit where the pipe takes 11.41, and eight on eight cores 2.2.

So [the recommendation](#the-recommendation) is **to leave it**: not to build bodies on more threads for the
one-core goal, where it gains nothing over the pipe, and not to start a several-core build with it, where the
front and the file scope bound every unit measured. The rest of this page is the evidence.

Every figure is the 9700X's, under the lock, from Release builds at `fe606dc7`, unless a line says otherwise: one
thread is CPU 3, one core is CPUs 3 and 11 (its two hardware threads), two cores are CPUs 3 and 4. The units are
the frozen `sqlite3.c` and the RAD Debugger's five (metagen, the server, radbin, radlink and the GUI), compiled
with `--tape -c`. **Measured** means measured; a **model** figure is computed from one-thread measurements by the
schedule model [described below](#schedules), which no threaded build has checked beyond the pipe.
[The record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/tape-bodies-3743-2026-12-06)
has the instrument, the scripts and every reading.

## The design

Today's generator meets a function's `{` and compiles the body where it stands: code at the end of `.text`,
relocations and strings at the ends of their tables, with whatever the file scope has declared so far. The design
takes the body out of that walk:

1. **The front**, unchanged: windows of final tokens.
2. **The ordered walk.** The generator as it is at file scope: declarations, types, typedefs, initializers, the
   data sections. At a function's `{` it does not go in. It gives the body a number, marks the function defined
   (its place not yet known) and passes to the matching `}` with compares over 64 token kinds at a time.
3. **Bodies**, each compiled into a fragment of its own: code from offset zero, its relocations, the calls whose
   target has no place yet, its strings in a journal.
4. **The merge.** The fragments in source order: code placed and padded as the one-thread path pads it, every
   record that names a place in `.text` moved with it, the strings sent through the pool in source order, calls
   resolved, symbols put in the order the one-thread path makes them. Then the layout and the file, as today.

A body needs the file scope **as of its own position**, and there are two ways to give it that:

- **A. One walker, versioned tables.** One thread walks the file scope; the others compile the bodies it hands
  over, reading its tables. No work is done twice, but a body is compiled while the walker moves on (or after it),
  so every table a body reads has to answer "as of token N", and everything a body writes into those tables today
  (block scopes overwrite the file scope's bindings and undo them; every string literal and array declarator
  appends a type) has to go somewhere private.
- **B. Replicated walkers.** Every body thread is a whole generator with tables of its own. Each walks the unit's
  whole file scope and compiles only its own bodies, where they stand; the others it passes. The state at a body's
  position is exact by construction and the generator's tables stay as they are, at the price of the file-scope
  work done once a thread.

Both end in the same merge, and both leave on the ordered walk the bodies that are **tied to their place**: those
that make objects with static storage or declarations with linkage, whose data, names and symbols are laid out by
rules that read what is already there.

The instrument (`BUSTER_STUDY`, a throwaway build of the generator, in
[the record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/tape-bodies-3743-2026-12-06)
as a patch) emulates this on one thread, inside the existing generator, before any threading:

| mode | what it does |
| --- | --- |
| `marks` | the unchanged compile with a time stamp and a counter reading at every window, body and file-scope stretch |
| `skip` | the walk alone: every body passed, none compiled, no object |
| `own:K:N` | one of form B's N walkers: the whole walk, and every N-th body compiled in its place |
| `defer:B` | bodies recorded as they are passed and compiled after every B of them (`0`: all at the unit's end), with nothing merged: the control, whose object differs |
| `deferkeyed:B:ORDER:SEED` | the same with the merge: the recorded bodies compiled in source order, in reverse or shuffled, tied bodies as the walk passes them, and the object put back in order |

## What a body shares

By reading every writer of every field of the generator's state at `fe606dc7`
([the inventory](https://github.com/buster14a/buster-performance/blob/main/docs/measurements/tape-bodies-3743-2026-12-06/results/shared-state-inventory.md),
with line numbers), and then by making the object come out the same. What is private to a function already (its
frame, labels, cases, registers, the replay tables: all reset in `tape_cc_function`) needs a copy a thread and
nothing else. The rest:

| what | why a body's place matters | the state as of its position | the object's bytes | in the emulation |
| --- | --- | --- | --- | --- |
| a callee's definition (`BUSTER_TAPE_SYM_DEFINED`, its value) | a call of a function defined earlier is a `rel32` written in place; of one defined later, a `R_X86_64_PLT32` relocation (not static) or a fixup (static). 1,510 of `sqlite3.c`'s 2,199 `PLT32` relocations name a function the unit defines later; RAD's five have 0, 0, 3, 31 and 87 | the walk numbers each definition; a body asks whether the callee's number is below its own | a call of an earlier definition becomes a fixup, filled at the layout when the callee has its place | done: 9,968 such calls in `sqlite3.c` |
| `.text` | functions in source order, each aligned to 16 with `0xcc`; every relocation, fixup, symbol value, unwind entry and label address is an offset in it | none needed: a body's code is relative but for those records | fragments placed in order, the records moved | done: 2,673 functions moved |
| `.rela.text` and the unwind table | written in the order made | none needed | concatenated in the functions' order | done |
| the string pool (`.rodata.str1.1`) | a literal's offset depends on every literal before it: the pool is a two-way cache that forgets, so a duplicate is stored again after two others hit its set; `__func__` is appended at every use | none needed: the pool is write-only for a body | each body journals its literals; the merge sends them through the real pool in source order and rewrites the addends | done: 1,903 literals in `sqlite3.c` |
| symbols | creation order is `.symtab`'s and `.strtab`'s order and the order of `.bss`; the index is in every relocation | a body makes one only for a static local or a block-scope declaration with linkage | a key a symbol (the file-scope stretch or body that made it), sorted at the merge, every reference renumbered | done, and then not needed: with tied bodies on the walk no late body makes a symbol |
| static locals: bytes, names (`x.N` from one counter), placement | where the bytes go reads the section's running end (the move to `.bss`, the small array realigned, `.data.rel.ro`), and the counter numbers every later static | the body is **tied**: compiled by the ordered walk as it passes | as today | tied: 79 of `sqlite3.c`'s 2,674 bodies with 15.5% of the body tokens; RAD's units below |
| block-scope `extern` and function declarations, `_Thread_local` | `globals[]` is never undone, and a redeclaration changes the symbol's fields for every later use | tied | as today | tied: none in the six units |
| `#pragma pack` inside a body, `_Alignas` | both leave unit-wide state behind (`pack`, `declared_alignment`) | tied (`#pragma pack` is a token; `declared_alignment` only ever decides whether the unit is left) | as today | `#pragma pack`: 8 bodies in RAD's units, 5 of them with no `static`; `_Alignas` in a late body is not covered |
| `long double` constants | 16 bytes each at the end of `.rodata`, live code only | none needed | a journal, as for strings | not covered: the instrument stops (3 of 512 test programs) |
| file-scope bindings and tags | a later declaration can change what a name means to an earlier body | A: versions and a private overlay for block scopes; B: the walker's own tables | not in the object | **not emulated**: late bodies read the unit's final file scope |
| types, members, parameters, enum values | append-only, and bodies append all the time; no index reaches an object without `-g` | A: a region a thread; B: private | not in the object | appended in compile order |
| `REFERENCED` on a symbol | decides which symbols are written and which set-aside bodies are compiled at the end | a set: any order | the union, before the set-aside bodies | the same thread |
| a symbol's first call (`sym_calls`, the library's marks) | asked once, and only if the symbol is neither static nor defined at that moment | the definition number again | decides only whether the unit is left | asked with the flags as of the body |
| the reason a unit is left | the first reason in source order is the one reported | the lowest position among the threads' | not in the object | the same thread |
| debug information | one line program for `.text`, each row a difference from the row before; a type's entry is written where it is first named; address indices are variable-length | not designed | not designed | not emulated: `-g` stays on one thread |

## The same object, with the bodies out of order

`deferkeyed` is the whole design on one thread: every body recorded as the walk passes it, the tied ones compiled
at once, all the others compiled after the unit's last token in source order, in reverse or shuffled, then the
merge. Inside the generator it needed six hooks: the two places that write a direct call and the one that asks
about a callee the first time it is called (each reads the callee's definition as of the body, and a call of an
earlier definition becomes a fixup where today's code writes the distance in place), the string store, `__func__`,
and a key at each function's end. Everything else is the merge.

| | units | the object |
| --- | --- | --- |
| `sqlite3.c` and RAD's five, nine ways each (after each body; all at the end in source order, reversed, shuffled by three seeds; in batches of 7 shuffled and of 100 reversed; `defer:1`) | 54 compiles | **54 the unchanged compile's bytes**, each side written by the tape path (and 48 of 48 again with the leaner merge the timings below are of) |
| the same, compiled late with no merge (`defer:0`) | 6 | 6 differ: the control |
| `tests/`: 5,227 `.c` files, 512 of them written by the tape path, three orders each | 1,536 compiles | 507 files the same bytes in all three orders; 5 stop in the instrument: 3 for a `long double` constant in a late body, 1 for a `#pragma pack` inside a body, 1 for a relocation form the merge does not move |
| the same with no merge | 512 | 11 differ, 1 stops |

A compile that the instrument cannot keep identical stops with a reason; none wrote a different object. (The check
compares both sides' `.comment`: with `SOURCE_DATE_EPOCH` set the tape path was not taken at all then (#4251 takes it
since), and an earlier
42 of 42 compared the full pipeline with itself.)

What the six units needed, by count:

| | `sqlite3.c` | metagen | server | radbin | radlink | GUI |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| bodies | 2,674 | 973 | 1,065 | 1,689 | 2,623 | 3,494 |
| tied to their place by a `static` | 79 | 15 | 16 | 20 | 31 | 74 |
| tied by a `#pragma pack` alone | 0 | 0 | 0 | 0 | 0 | 5 |
| tied by `extern` or `_Thread_local` | 0 | 0 | 0 | 0 | 0 | 0 |
| the tied bodies' share of the body tokens | 15.5% | 5.0% | 10.1% | 14.0% | 9.1% | 25.0% |
| calls of an earlier definition, made fixups | 9,968 | 2,179 | 2,787 | 10,101 | 14,462 | 34,800 |
| string literals journaled | 1,903 | 795 | 1,138 | 7,871 | 7,121 | 30,747 |

The emulation is not the design in three ways, and a build has to close each:

- **The file scope a late body reads is the unit's last, not its own position's.** For the bytes of valid code that
  was the same in every unit above, because C lets a later file-scope declaration change little of what an earlier
  body means. It is not the same for the verdict. Of six small units written to probe it, three differ: a call
  through a declaration without a prototype that a later definition completes leaves the path either way but for
  another reason, and `&x != 0` on an `x` that a later declaration makes weak leaves the path in its place (clang
  warns there) and is **compiled without the warning** when the body is late. Form A needs versions for this; form
  B has it by construction.
- **Tables are one thread's.** Block scopes overwrite the file scope's binding slots and undo them; types, members
  and parameters are appended by every body. On one thread that is harmless.
- **`-g` is off.** The line program and the type entries are ordered across functions; the instrument is compiled
  out of the `-g` unit.

## Where a compile's work is

`marks` is the unchanged compile with a reading of the time and of the user-mode cycle counter at every window
refill, at every body's `{` and `}`, and at each end stage. One thread, medians of seven compiles; ms is the time
inside the process, M is millions of user-mode cycles, with each part's share of the compile's:

| | tokens | bodies | their tokens | ms | M cycles | the front | file scope | bodies | layout and file | bodies' share of the generator |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| `sqlite3.c` | 716,136 | 2,674 | 568,641 | 13.04 | 66.96 | 28.47 (42.5%) | 5.34 (8.0%) | 32.90 (49.1%) | 0.36 (0.5%) | 85.3% |
| metagen | 586,884 | 973 | 196,668 | 9.59 | 44.52 | 25.34 (56.9%) | 7.49 (16.8%) | 11.06 (24.8%) | 0.53 (1.2%) | 58.1% |
| server | 645,039 | 1,065 | 232,227 | 10.77 | 50.52 | 28.14 (55.7%) | 8.55 (16.9%) | 13.26 (26.2%) | 0.53 (1.1%) | 59.4% |
| radbin | 997,795 | 1,689 | 542,261 | 16.88 | 80.93 | 41.15 (50.9%) | 10.03 (12.4%) | 28.06 (34.7%) | 0.70 (0.9%) | 72.4% |
| radlink | 1,172,709 | 2,623 | 696,721 | 20.25 | 98.53 | 46.99 (47.7%) | 11.06 (11.2%) | 39.76 (40.3%) | 0.77 (0.8%) | 77.1% |
| GUI | 6,302,683 | 3,494 | 1,654,228 | 56.37 | 278.47 | 134.03 (48.1%) | 52.60 (18.9%) | 89.55 (32.2%) | 1.88 (0.7%) | 62.2% |

The front is everything inside a refill: files, directives, macros, the lexer. The file scope is the generator
between bodies: declarations, types, static tables' initializers. Three things follow, before any design:

- **Bodies are the larger part of the generator, not of the compile.** They are 85% of `sqlite3.c`'s generator
  but 49% of its compile; in RAD's units, with their generated tables and long headers, 58 to 77% of the
  generator and 25 to 40% of the compile.
- **The front is the largest single piece of every unit but `sqlite3.c`**, 43 to 57% of the cycles, and stays one
  thread in this design. What must stay in order behind it, the file scope, is another 8 to 19%.
- **The work is not spread evenly.** `sqlite3.c`'s first eight windows take the front 2.6 ms and hold 0.7 ms of
  bodies; from there on a window takes the front 0.09 ms and holds 0.15 ms of bodies. RAD's GUI unit has 0.07 ms
  of bodies in its first 178 windows (10.6 ms of the front, 3.1 ms of file scope), and 7.8 of its 16.8 ms of
  bodies behind its last 41 windows. And a body is small: 1 us at the median and 2.2 us on average in `sqlite3.c`
  (4.8 us in the GUI unit, whose largest is 1.3 ms), so bodies can only be handed over in batches.

## Passing a body

At a function's `{` the walk has to find the matching `}`. The instrument does it on the token kinds, 64 at a time:
two compares for the braces, two counts, and where a block may hold the end, the prefix count at each `}`. In the
same step it looks for the tokens that tie a body to its place (`static`, `extern`, `_Thread_local`, a
`#pragma pack`), four more compares, and to record a body it copies the block's kinds and data to a buffer.

| | body tokens | passed: M cycles | a token | a body | passed and recorded: M cycles | a token | a body | the walk alone, M cycles | of it the front | the walk less the front, ms |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| `sqlite3.c` | 568,641 | 0.74 | 1.30 | 277 | 1.31 | 2.31 | 491 | 33.57 | 27.79 | 1.14 |
| metagen | 196,668 | 0.22 | 1.11 | 224 | 0.43 | 2.18 | 441 | 32.84 | 24.95 | 1.62 |
| server | 232,227 | 0.25 | 1.06 | 232 | 0.49 | 2.10 | 458 | 36.58 | 27.77 | 1.81 |
| radbin | 542,261 | 0.49 | 0.90 | 289 | 0.99 | 1.83 | 588 | 51.04 | 40.44 | 2.15 |
| radlink | 696,721 | 0.72 | 1.04 | 276 | 1.41 | 2.03 | 539 | 58.04 | 46.07 | 2.46 |
| GUI | 1,654,228 | 1.25 | 0.75 | 357 | 2.58 | 1.56 | 740 | 184.93 | 131.15 | 10.54 |

So the walk can pass a body for about a cycle a token, 220 to 360 cycles a body with the instrument's two events:
1 to 2% of what compiling the bodies costs. Recording doubles it, and in wall time costs more than its cycles: the
buffer is new memory, and `sqlite3.c`'s 2.8 MB of recorded tokens take 0.49 ms where the cycles are 0.27 ms (the
rest is the kernel's page faults; into a buffer that is used again, every 64 bodies, it is 0.87 M cycles for
1.31 M). A build would not copy: it would keep the front's windows until their bodies are compiled, which costs
the same pages once. A token at a time, counting braces in a loop, the same walk reads 34.64 M cycles and 109.3 M
instructions for the scan's 33.60 M and 99.1 M (7.18 ms for 7.00, whole processes): the loop passes the bodies for
1.8 M cycles where the scan takes 0.74 M.

The walk alone (`skip`: the front, the file scope, every body passed, no object) is 33.57 M cycles and 7.08 ms of
`sqlite3.c`'s 66.96 M and 13.04 ms. That is what each of form B's walkers would repeat, less the front: 5.8 M
cycles (1.14 ms) for `sqlite3.c`, 53.8 M (10.5 ms) for RAD's GUI unit.

## A body away from its place

The same bodies, compiled seven ways on one thread (`sqlite3.c`; M cycles in each part, and the compile's total):

| | bodies | recording | switching to the record | the merge | layout | file scope | total | ms |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| in place (the unchanged compile) | 32.90 | | | | 0.28 | 5.34 | 66.96 | 13.04 |
| each body recorded, then compiled at once, nothing merged (`defer:1`) | 33.02 | 0.91 | 0.49 | | 0.29 | 5.57 | 69.38 (+3.6%) | 13.73 |
| all at the unit's end, in source order, nothing merged (`defer:0`; the object differs) | 31.69 | 1.41 | 0.51 | | 0.28 | 4.99 | 67.32 (+0.5%) | 13.56 |
| each body recorded, compiled at once and merged (`deferkeyed:1`) | 33.21 | 0.91 | 0.59 | 1.85 | 0.34 | 5.63 | 71.26 (+6.4%) | 14.12 |
| all at the unit's end, in source order, merged (`deferkeyed:0`) | 32.22 | 1.31 | 0.53 | 1.86 | 0.34 | 5.17 | 70.17 (+4.8%) | 14.31 |
| in batches of 64, each batch shuffled, merged (`deferkeyed:64:x:1`) | 33.37 | 0.87 | 0.58 | 1.88 | 0.33 | 5.10 | 70.97 (+6.0%) | 14.04 |
| all at the unit's end, shuffled, merged (`deferkeyed:0:x:1`) | 34.01 | 1.31 | 0.74 | 1.96 | 0.35 | 5.17 | 72.25 (+7.9%) | 14.65 |

- **Apart from the file scope both are cheaper; out of order a body is dearer.** With every body compiled after
  the unit's last token, in source order and nothing else changed, the bodies take 3.7% fewer cycles than in place
  and the file scope 6.6% fewer: the generator's tables and branch history are not shared between the two. The
  hooks that keep the object (calls made fixups, strings journaled) cost nothing that shows: the bodies that are
  not tied read 26.69 M with them and 26.91 M without, for 27.86 M in place. Shuffled, the same bodies read
  28.44 M: 6.6% more than in source order, 2.1% more than in place. Real schedules are in between: a thread takes
  the next bodies of a queue in order.
- **The bodies tied to their place cost 11% more on the walk** than where they stand today (`sqlite3.c`: 4.97 M
  in place, 5.52 M when the walk compiles only them, between stretches of file scope and passed bodies; with every
  body compiled as soon as it is recorded they read 5.01 M, so it is the body compiler entered cold each time, not
  the record). 10 to 35% in RAD's units.
- **The merge** is 1.96 M cycles and 0.51 ms for `sqlite3.c`: the code moved function by function with its
  relocations and fixups (1.22 M, 0.34 ms), the journaled strings sent through the pool and their addends
  rewritten (0.74 M, 0.17 ms), the symbols checked to be in order already (under 0.01 M). The instrument's first
  merge found each record's function by binary search and read 4.2 M cycles (0.95 ms); walking the records in
  step, as their offsets ascend, is the figure here. It is serial, after the last body, and it grows with the
  unit's strings: 9.0 M cycles and 2.3 ms for RAD's GUI unit, 5.6 M of it for 30,747 literals.
- **Calls.** With bodies in any order, a call of a function defined earlier cannot be written in place: 9,968 of
  `sqlite3.c`'s calls become fixups, filled at the layout (0.07 M cycles more there).
- **All of it on one thread is 2 to 8% more cycles and 4 to 12% more time** than compiling the bodies where they
  stand (`sqlite3.c`: 14.31 ms in source order and 14.65 shuffled for 13.04; the time grows more than the cycles
  because the record and the fragments are new memory, which the kernel clears). That is what the threads have to
  win back before they gain anything.

Per unit (M cycles; the free bodies are those not tied, compiled after the unit's last token):

| | tied bodies | their tokens | their cycles in place | on the walk | free bodies in place | in source order | shuffled | merge, M | merge, ms | the compile's cycles in source order | shuffled |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| `sqlite3.c` | 79 of 2,674 | 15.5% | 4.97 | 5.54 (+11.4%) | 27.86 | 26.69 (-4.2%) | 28.44 (+2.1%) | 1.96 | 0.51 | +4.8% | +7.9% |
| metagen | 15 of 973 | 5.0% | 0.76 | 1.03 (+35.2%) | 10.22 | 9.89 (-3.3%) | 11.06 (+8.2%) | 0.95 | 0.26 | +2.7% | +5.1% |
| server | 16 of 1,065 | 10.1% | 1.69 | 2.16 (+27.6%) | 11.54 | 10.97 (-5.0%) | 12.36 (+7.1%) | 1.03 | 0.29 | +2.3% | +5.8% |
| radbin | 20 of 1,689 | 14.0% | 3.65 | 4.16 (+13.8%) | 24.41 | 23.61 (-3.3%) | 26.26 (+7.6%) | 2.68 | 0.69 | +3.3% | +7.1% |
| radlink | 31 of 2,623 | 9.1% | 3.50 | 3.86 (+10.4%) | 36.09 | 34.73 (-3.8%) | 38.81 (+7.6%) | 2.95 | 0.77 | +3.9% | +8.4% |
| GUI | 79 of 3,494 | 25.0% | 20.48 | 22.61 (+10.4%) | 68.97 | 67.32 (-2.4%) | 75.91 (+10.1%) | 9.02 | 2.26 | +4.9% | +8.1% |

And the whole compile on one thread, ms inside the process:

| | in place | every free body at the end in source order, merged | shuffled, merged |
| --- | ---: | ---: | ---: |
| `sqlite3.c` | 13.04 | 14.31 (+9.7%) | 14.65 (+12.3%) |
| metagen | 9.59 | 10.05 (+4.8%) | 10.22 (+6.6%) |
| server | 10.77 | 11.17 (+3.7%) | 11.55 (+7.3%) |
| radbin | 16.88 | 18.10 (+7.3%) | 18.66 (+10.6%) |
| radlink | 20.25 | 21.84 (+7.8%) | 22.57 (+11.4%) |
| GUI | 56.37 | 60.62 (+7.5%) | 62.06 (+10.1%) |

## Schedules

No threaded build exists, so a schedule's time is computed. The model (`schedule.py` in the record) replays a
unit's one-thread trace on several threads: every window's front work, every stretch of file scope, every body
(its cost in place, its cost away, whether it is tied), its recording, the merge, the layout and the file, each
as long as the 9700X measured it on one thread. Its rules:

- a thread works at full speed while its core's other thread sleeps and at **σ** of it while both work; with more
  than one core at work every thread is slower again, by a factor **κ** that depends on how many are; a thread
  with nothing to do sleeps, and is at work 2 us after there is something;
- the front fills a window when the ring has room (four windows in the pipe as built; sixteen in the designs,
  which have to let the front run ahead);
- the walk takes each window in order, does its file scope, passes and records each body and compiles the tied
  ones; the others go to a queue in source order; the merge, the layout and the file come last, on one thread,
  when every body is in.

| schedule | threads | who compiles the bodies |
| --- | --- | --- |
| the pipe, as built | the front; the generator | the generator, in place |
| A on one core | the front; the walk | both, whenever they have nothing else to do: the front's thread when the ring is full or the unit is read, the walk's when it waits for a window or has passed every body |
| A on N cores | the front; the walk; N - 2 body threads | the body threads, and the other two when they have nothing else |
| B on one core | two walkers, the first with the front inline (today's one-thread path, publishing its windows) | the first the tied bodies, the second all the others |
| B on N cores | the front; N - 1 walkers | each walker its own, dealt by number; the first the tied ones too |

Form A's bodies cost what the emulation measured for each of them compiled after the unit's last token, in source
order and shuffled (the two ends of each range below); the tied ones what they cost on the walk. Form B's walkers
each repeat the file scope and the passing, and compile their own bodies at the same costs.

### The model's two numbers, and its check

**σ, a thread beside a busy sibling.** Measured with processes on CPUs 3 and 11: two whole compiles of `sqlite3.c`
at once take 20.01 ms each for 13.36 alone (0.668), two half-walkers 0.664, two walks 0.633, two compiles of the
GUI unit 0.606. By part, from a trace taken beside a compile on the sibling: the front 0.638, the file scope
0.634, the bodies 0.705. The model takes one number a unit, the one at which its pipe on one core is that unit's
measured pipe: 0.656, 0.612, 0.608, 0.628, 0.648 and 0.616 in the tables' order. So the model's pipe on one core
is a fit and checks nothing.

**κ, a thread's speed by the number of cores at work.** Whole compiles of `sqlite3.c` at once, a core each, against
one alone (13.36 ms):

| cores | ms each | κ | user cycles, M | the kernel's, M | page faults | clock, GHz |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | 13.36 | | 66.93 | 5.25 | 963 | 5.50 |
| 2 | 14.32 to 14.36 | 0.931 | 68.76 | 8.43 | 1,222 to 1,414 | 5.50 |
| 3 | 14.66 to 14.67 | 0.911 | 68.61 | 9.07 | 1,763 | 5.47 |
| 4 | 15.38 to 15.40 | 0.868 | 69.17 | 10.53 | 1,800 | 5.38 |
| 8 | 17.02 to 17.66 | 0.761 | 71.47 | 12.58 | 1,764 | 4.99 |

About half of the loss up to four cores is the kernel's, whose cycles double (pages cleared and mapped, a process
each); at eight the clock is 9% lower too. Two compiles of the GUI unit on two cores read 0.935. The model slows
every thread by κ, which is the largest thing it takes on trust: it was measured on whole compiles, front and
all, as processes; threads of one process share an address space, and what that costs them was not measured.

**The check** is the pipe on two cores, a thread each, which nothing was fitted to (ms):

| | `sqlite3.c` | metagen | server | radbin | radlink | GUI |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| measured | 9.49 | 6.87 | 7.93 | 11.42 | 13.61 | 38.82 |
| the model | 9.55 | 6.91 | 7.88 | 11.58 | 13.90 | 39.74 |
| the model over the measurement | +0.7% | +0.7% | -0.6% | +1.3% | +2.1% | +2.4% |

And with processes: four quarter-walkers on two cores' four threads take 13.9 to 14.1 ms each for 8.61 alone,
0.618, where σκ is 0.611.

### What the model says

Milliseconds for the whole process; **measured** rows are measured, every other row is the model's:

| | `sqlite3.c` | metagen | server | radbin | radlink | GUI |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| one thread, **measured** | 13.38 | 9.42 | 10.71 | 16.57 | 20.29 | 57.05 |
| **one core** (CPUs 3 and 11): the pipe, **measured** | 11.41 | 8.43 | 9.63 | 14.38 | 17.14 | 50.01 |
| bodies on both threads at no cost | 10.69 | 8.29 | 9.43 | 14.04 | 16.52 | 48.04 |
| form A: bodies on both threads | 11.50 to 11.76 | 8.68 to 8.85 | 9.86 to 10.07 | 15.01 to 15.43 | 17.64 to 18.24 | 51.43 to 52.73 |
| form B: two walkers, the front inline in the first | 13.10 to 13.44 | 10.47 to 10.63 | 11.82 to 12.03 | 17.59 to 17.96 | 20.63 to 21.20 | 63.57 to 64.62 |
| **two cores** (CPUs 3 and 4): the pipe, **measured** | 9.49 | 6.87 | 7.93 | 11.42 | 13.61 | 38.82 |
| form A, a thread on each | 8.84 to 9.03 | 6.91 to 7.02 | 7.75 to 7.90 | 11.68 to 11.97 | 13.66 to 14.09 | 37.89 to 38.76 |
| form A on their four threads | 8.21 to 8.31 | 6.89 to 6.96 | 7.77 to 7.83 | 11.47 to 11.62 | 13.35 to 13.42 | 37.56 to 38.06 |
| form B on their four threads (the front and three walkers) | 9.64 to 9.76 | 8.19 to 8.25 | 9.25 to 9.32 | 13.48 to 13.65 | 15.48 to 15.68 | 47.16 to 47.62 |
| **three cores**: bodies at no cost | 6.64 | 6.26 | 6.98 | 9.99 | 11.34 | 32.21 |
| form A (the front, the walk, one body thread) | 7.28 to 7.38 | 6.57 to 6.60 | 7.30 to 7.33 | 10.68 to 10.76 | 12.12 to 12.23 | 34.87 to 34.98 |
| form B (the front and two walkers) | 8.18 to 8.37 | 6.69 to 6.73 | 7.56 to 7.64 | 10.77 to 10.84 | 12.61 to 12.76 | 37.42 to 37.83 |
| **four cores**: form A | 7.16 to 7.20 | 6.51 to 6.54 | 7.29 to 7.34 | 10.68 to 10.75 | 12.06 to 12.14 | 34.80 to 34.93 |
| form B (the front and three walkers) | 7.75 to 7.87 | 6.75 to 6.79 | 7.55 to 7.60 | 10.90 to 10.97 | 12.43 to 12.53 | 36.33 to 36.57 |
| **eight cores**, a thread each: form A | 7.14 to 7.18 | 6.46 to 6.46 | 7.28 to 7.31 | 10.67 to 10.74 | 12.04 to 12.11 | 34.64 to 34.73 |
| form B (the front and seven walkers) | 7.55 to 7.59 | 6.88 to 6.90 | 7.79 to 7.82 | 11.14 to 11.21 | 12.78 to 12.86 | 37.96 to 38.09 |
| the floor: the front alone on a core, then the layout and the file | 6.20 | 5.83 | 6.49 | 9.30 | 10.62 | 29.36 |

"At no cost" is the bound: every body free to go to any thread, compiled at its cost in place, with no record and
no merge. The ranges are the bodies' two measured costs away from their place (in source order, and shuffled).
Form B's walkers are charged the record as well as the pass, which a build that keeps the windows could spare
them: 0.35 ms of `sqlite3.c` a walker.

### Whole walkers at once, measured

One thing of form B can be run today: its walkers, as processes. `own:K:N` is one of N, with a front of its own and
no merge, so N of them at once on N cores are form B without the shared front and without its last step:

| at once | on | ms each | one alone | speed beside the others |
| --- | --- | ---: | ---: | ---: |
| `sqlite3.c`: two walkers | two cores | 10.82 to 10.91 | 10.29 to 10.42 | 0.953 |
| four walkers | four cores | 9.86 to 10.01 | 8.61 | 0.873 |
| four walkers | two cores' four threads | 13.93 to 14.12 | 8.61 | 0.618 |
| eight walkers | eight cores | 10.77 to 10.86 | 7.92 to 8.00 | 0.737 |
| GUI: two walkers | two cores | 49.77 to 50.17 | 48.56 | 0.968 |
| four walkers | four cores | 50.26 to 50.49 | 44.28 | 0.877 |

Every one of them repeats the front, so none can pass the walk alone (7.00 ms for `sqlite3.c`, 38.29 for the GUI
unit), and each is slower for the others' company. On any number of cores they stay behind the pipe on two
(9.49 and 38.82 ms), before any merge.

### One core

The pipe is what there is to beat: 11.41 ms for `sqlite3.c`, 1.17 times one thread, and 1.11 to 1.18 times in
RAD's units.

- **The bound is 2 to 6% under it.** With every body free to run on either thread at its cost in place, no record
  and no merge, the model reads 10.69 ms for `sqlite3.c` and 1.7 to 3.9% under the measured pipe in RAD's units.
  The pipe already has both threads at work for most of the compile (in the model, for 6.2 of `sqlite3.c`'s
  10.9 ms from the front's start to the file; one thread works alone for the other 4.7), a core gives two busy
  threads 1.31 times what it gives one, and where one thread is alone there is often no body to give the other:
  a unit begins in its headers, where the generator waits and the front has passed few bodies or none.
- **Form A is behind the pipe**: 11.50 to 11.76 ms for `sqlite3.c`, 0.7 to 3.1% more, and 2.4 to 7.3% more in
  RAD's units. What compiling apart costs on one thread (4 to 12% of the compile) is more than what the second
  thread has left to give.
- **Form B is no faster than one thread** (13.10 to 13.44 ms for `sqlite3.c`'s 13.38, and 2 to 12% slower than one
  thread in RAD's units): on one core the front is inline in the first walker, and the second repeats the file
  scope.

No better merge or cheaper record turns this: with both at zero the bound is still within 6% of the pipe.

### More cores

These rows need cores the one-core goal does not have, and every one of them is the model's.

- **Two cores.** The pipe measures 9.49 ms for `sqlite3.c`, and 1.35 to 1.49 times one thread over the six units.
  Form A with a thread on each reads 8.84 to 9.03 ms for `sqlite3.c`, 5 to 7% under the pipe, and between 2% under
  and 5% over it in RAD's units; on all four threads 12 to 14% under it for `sqlite3.c` and between 3% under and
  2% over for RAD's. Form B on the four threads is behind the pipe in every unit.
- **Three cores** are where the design gains: the front, the walk and one body thread read 7.28 to 7.38 ms for
  `sqlite3.c`, 22 to 23% under the two-core pipe and 1.81 to 1.84 times one thread; RAD's units read 4 to 11%
  under their two-core pipe, 1.43 to 1.67 times one thread. Form B there (the front and two walkers) is 12 to 14%
  under the pipe for `sqlite3.c` and 2 to 7% under it for RAD's units.
- **From the fourth core on, nothing.** Form A on four and on eight cores reads within 3% of three in every unit.
  The front is one thread, 43 to 57% of every unit's cycles, and the file scope behind it is ordered: the floor
  is 1.62 to 2.16 times one thread, and form A on three cores is already within 12 to 19% of it. Form B is at its
  best on three or four cores and slower again on eight in RAD's units: every walker repeats the file scope, and
  every core at work slows the others.

So for one unit alone on an idle machine, the most this design reaches is 1.4 to 1.9 times one thread, on three
cores or more, where the pipe as built measures 1.35 to 1.49 on two.

### A build of many units

The schedules above are for one unit with the machine to itself. A build has many, and then the threads have a
better use, all of it measured: plain compiles of `sqlite3.c` at once, one to a core (to a thread in the first
row).

| | ms a unit | the best schedule above for one unit on the same cores |
| --- | ---: | ---: |
| two at once on one core's two threads (20.01 ms each) | 10.01 | 11.41 (the pipe, measured) |
| two at once on two cores (14.32 to 14.36 each) | 7.17 | 8.21 to 8.31 (form A on the four threads, the model) |
| three on three cores (14.66 to 14.67) | 4.89 | 7.28 to 7.38 (form A, the model) |
| four on four cores (15.38 to 15.40) | 3.85 | 7.16 to 7.20 (form A, the model) |
| eight on eight cores (17.02 to 17.66) | 2.19 | 7.14 to 7.18 (form A, the model) |

Whenever a build has as many units as threads, one compile a thread is ahead of every schedule here, the pipe
included, and none of them should be on. What this design could serve is the one large unit compiled alone.

## The recommendation

**Leave it.** Neither form is worth building now, for these reasons in order:

1. **On one core, which is the goal's scope, it cannot gain.** In the pipe the second thread is already at work
   for most of the compile, and the bound on putting bodies on both threads (2 to 6% under the pipe, with every
   cost of the design at zero) is smaller than the design's measured cost on one thread (4 to 12%). Form A reads
   1 to 7% behind the pipe in all six units. This does not turn on how the merge or the record is written.
2. **On more cores it gains on the third core and stops**, and only for a unit compiled alone. The front is one
   thread and 43 to 57% of every unit; the file scope behind it is ordered and another 8 to 19%. The most the
   design reaches is 1.4 to 1.9 times one thread where the pipe on two cores measures 1.35 to 1.49: a third core
   buys 22% of `sqlite3.c`'s two-core time and 4 to 11% of RAD's units'. A build with as many units as threads
   does better with one compile a thread than with any of it.
3. **Its price is in the generator's hottest paths.** Form A needs every table a body reads to answer as of a
   token, and a private place for everything a body writes (block scopes overwrite the file scope's slots; every
   string literal appends a type): none of that is built or measured, and all of it is on the path of every name
   looked up. Form B avoids it and is exact by construction, but pays a walk a thread: it is no faster than one
   thread on one core and 1 to 13% behind form A on three. `-g` has no design in either.

What would change this is a front that is not one thread. With the front's work split, the bodies become the
largest ordered piece left, and then what this page found is what is needed: the object comes out the same with
six hooks and a merge that costs 0.5 ms of `sqlite3.c`'s 13. Form B would be the one to build then (a ring with
several readers, a generator's state a walker, the tied bodies on the first), for what it leaves alone.

Two things from the study stand on their own:

- **Passing a body by its token kinds, 64 at a time**, costs 1.3 cycles a token where a loop costs about 3.
  `tape_cc_defer`, which sets aside the intrinsic headers' functions for their first use, copies them a token at a
  time today; what the scan would save there was not measured.
- **Found in passing:** a body that `tape_cc_defer` sets aside is compiled at the unit's end with the parameter
  masks of the unit's last declarator, so
  `static __attribute__((nodebug)) int f(register int a) { return *&a; }` with a caller is written with no
  diagnostic, where the path leaves the unit without `nodebug` (reported on
  [#3743](https://github.com/buster14a/buster/issues/3743)).

## What was not measured

- **Threads.** Beyond the pipe, every schedule is the model's: one thread's costs, with warm tables, replayed. Its
  check is one schedule (the pipe on two cores, within 2.4%); its κ comes from whole compiles at once, as
  processes; nothing in it knows what several threads compiling bodies do to each other's caches.
- **Form A's tables**: no versions, no overlay for block scopes, no private regions. The emulation reads the unit's
  last file scope, which three constructed units show is not always the body's own.
- **`-g`**, a `long double` constant or an `_Alignas` in a late body, and one relocation form: the instrument is
  compiled out or stops with a reason.
- **Static locals off the walk.** A body with a `static` is tied (15.5% of `sqlite3.c`'s body tokens, 25% of the
  GUI unit's); laying its data out by key at the merge would free it, and was not tried.
- **Other units.** Six units from two code bases, of 9 to 57 ms each; a small unit (Lua's, musl's) was not looked
  at.
- **One run a hold.** After the first three scripts the readings were taken in rounds: one hold of the 9700X's
  lock for 1 to 18 seconds of short processes, each its own measurement, because the lock had 10 to 27 waiters.
  [The record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/tape-bodies-3743-2026-12-06)
  says which, and its logs give each round's length.
