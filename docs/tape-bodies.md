# Function bodies on more than one thread (#3743): the design, its measurements, and why it is not built

Status: measured in emulation, **not built**.
[The tape path's document](tape-path.md#the-front-on-a-thread-of-its-own-3743) leaves the pipe (the front on a
thread of its own) at 1.14 to 1.17 times one thread on one core, and reads the rest of the way as function bodies
compiled on both threads, which "would go on to more cores as this pipe cannot". This page is that design taken as
far as the measurements that decide it ([#3743](https://github.com/buster14a/buster/issues/3743)). They say:

@@SUMMARY@@

So the recommendation is **to leave it**: not to build bodies on more threads for the one-core goal, where it
gains nothing over the pipe, and not to start a several-core build with it, where the front and the file scope
bound every unit measured. The rest of this page is the evidence.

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
compares both sides' `.comment`: with `SOURCE_DATE_EPOCH` set the tape path is not taken at all, and an earlier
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

@@SCHEDULES@@

@@RECOMMENDATION@@
