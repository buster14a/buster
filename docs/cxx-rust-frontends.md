# C++ and Rust front ends

This is a design. The engine compiles only C today, and the first step of code, X1, is being written. It is tracked in
[#6135](https://github.com/buster14a/buster/issues/6135), under the wavefront engine
([#4961](https://github.com/buster14a/buster/issues/4961)). [The wavefront guide](commands/wavefront.md) describes the
engine as it is.

**Status.** X0, the measuring step, is done, and [its five results](#x0-the-five-results) changed six things here. X1 (C++
text and the index) has started. Each later step starts only when the owner says so.

**What is measured and what is planned.** Counts are clang 23's, from a frozen set of sources and headers in
[cxx-rust-x0-6135-2026-12-23](https://github.com/buster14a/buster-performance/tree/4072339cc3/docs/measurements/cxx-rust-x0-6135-2026-12-23).
Cycle figures marked *measured* are the 9700X's, from the same record. Those for reading and copying come from X0's
prototype, which chooses no overloads and evaluates no constants. Every other cycle figure is a guess with a range.

## In brief

- **C++ is a different problem from C.** A unit is nearly all headers, the object needs little of them, and most of the
  work is checking the rest.
- **Work is done on request.** A class, a function's return type or a constant is worked out when something needs it, on
  an explicit work stack.
- **One reader, one typed tape.** Each body is read once. The `-O0` emitter, the IR emitter and the constant evaluator read
  the reader's output, not the source.
- **A template is read once, at its definition.** An instance is a copy of the tape that the definition left, with what
  waited for the arguments filled in.
- **A lookup has a position.** A body read late sees what it would have seen in its place.
- **Tables hold 32-bit ids and no pointers,** in one packed area, so a header image or a Rust crate file is the tables
  themselves.

## What C++ units contain

A unit is a source file with its headers.

| Unit | Tokens | In declarations | In template bodies | Body tokens read for the object | Body tokens read to check | Classes instantiated (by headers alone) |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| containers: 12 lines using vector, map, string | 373 K | 227 K | 113 K | 18 K | 58 K | 1,566 (952) |
| regex: 3 lines using `<regex>` | 356 K | 208 K | 128 K | 100 K | 151 K | 3,264 (1,169) |
| ranges: 6 lines using `<ranges>`, `<format>` | 400 K | 223 K | 146 K | 47 K | 124 K | 2,784 (2,033) |
| llvm: 4 lines on LLVM's headers | 599 K | 369 K | 129 K | 3.6 K | 267 K | 7,115 (7,033) |

"Read to check" is what a compiler that checks everything reads: plain bodies and instantiations, not template
definitions. Three more counts shape the design:

- **Work nests.** 94% to 98% of class, function and constant work starts inside other such work, up to 20 deep. 17% to 46%
  of instantiated bodies are needed before the end of the unit, for a deduced return type or a constant.
- **Class templates repeat, functions less so.** The containers unit's 1,566 class instantiations come from 247 templates,
  mostly traits. Function tokens are read 1.5 to 2.5 times each when everything is checked.
- **A template's definition settles most of its names:** 63% to 69% don't depend on the arguments.

## Decisions

The owner's, of 22 and 23 December 2026:

- C++ first, then Rust. The first C++ targets are nlohmann/json, fmt and pugixml, with exceptions and RTTI, then LLVM.
- Both languages check by default, system headers included. `--unchecked` skips what the object doesn't need.
- Compiling from text comes first. A header image
  ([#5254](https://github.com/buster14a/buster/issues/5254)) comes second.
- How templates are instantiated is decided by measurement. X0 chose the [template tape](#templates).
- Rust works as rustc under cargo first. Building a whole project in one process comes later.

## Shared machinery

Only machinery is shared: arenas, hash buckets, interning, the work stack, the typed tape's format, the emitters and the
object writer. C++ and Rust each keep their own types, declarations and instances. Anything else is shared only once R0
shows that both need it. New files go in `src/buster/compiler/` as `wf_sem*.c`, `cxx_*.c` and `rs_*.c`. Separate drivers
build `buster-wf-cxx` and `buster-wf-rs`, so C's executable doesn't grow.

Proposed rows, which X1 fixes:

| Table | Row | Key |
| --- | --- | --- |
| Token tape | a kind byte and 4 bytes of data. A bracket's data is its partner's place | place in the unit |
| Runs | first token, file, offset: 12 bytes | first token |
| Index, with `--unchecked` only | name, token, scope, kind and flags: 16 bytes | place in the unit |
| Names | a 64-byte bucket of eight 4-byte tags and eight chain heads, newest declaration first | scope and name |
| Types | a class byte ([numbered as C's](c-semantics-bytes.md#the-class-byte)), two ids, size, alignment. `const` and `volatile` are the id's low bits | the row's contents |
| Argument lists | a run of ids | its contents |
| Instances | state of each fact, position of first use | template and argument list |
| Typed tape | operation, flags, type and operand: 12 bytes | order of evaluation |

Types need ids of their own because C's 24-bit type word has room for 8,191 structs.

**One packed area.** All tables of a unit lie in one reserved stretch of address space, one behind the other. X0's
prototype left gaps between and inside its tables and used 4 KiB pages, and the kernel took 5.3 to 6.8 M cycles to supply
them (*measured*). Packed into 2 MiB pages, the same data should cost 0.6 to 1.1 M. That is an estimate from timings of the
pages alone. The lookup tables are sized from what the text stage has counted, so that their lines fill up: the prototype's
held 1.1 to 1.3 names where five fit.

**A small unit doesn't pay for large pages.** A 2 MiB page costs the kernel about 101 K cycles to supply and take back, a
4 KiB page 1,500 (*measured*), so it pays only where about 70 small pages, 270 KiB, would be touched. The area therefore
starts in small pages and goes on in 2 MiB ones once a unit has grown past that.
[#6142](https://github.com/buster14a/buster/issues/6142) shows the cost of doing otherwise: Lua's small units take 2.1 times
as long at `-O2`.

## How a C++ unit compiles

1. **Text.** C's lexer, interner and preprocessor (`wf_lex_tile`, `wf_intern_tile`, `wf_pp_expand_tile`), in a C++ mode,
   write one tape for the whole unit. It has no spacing bits: after preprocessing C++ never looks at the space between
   tokens, and the reader splits `>>`.
2. **Meaning.** The declarations in source order, then the bodies that the object needs, then every other body. The reader
   enters each name as it reads the declaration. A body that will be emitted or evaluated leaves a typed tape. This step also
   settles every implicit member, vtable, thunk and type-information object that the unit needs.
3. **Errors.** Reported in source order. If there are any, no object is written.
4. **Emission.** The typed tapes become micro-ops in batches that stay in L2, then `wf_encode_flush` and the object writer
   run. Emission never asks for meaning.

**With `--unchecked` an index comes before step 2:** each namespace-scope declaration's name, kind and place, jumping over
bodies through the bracket links and following reopened and inline namespaces. Angle brackets are matched only in template
headers, with the names indexed so far, because `<` can't be matched without knowing which names are templates. The reader
then takes only the declarations that the object needs, with 15% to 18% of their tokens. The default check reads them all,
so a pass that only finds them would gain nothing.

**Two tapes, two formats.** A typed tape is concrete: every type and declaration is known. A [template tape](#templates)
has the same entries, and marks the ones that wait for the arguments. Instantiating it gives a typed tape. Only typed tapes
reach the emitters and the evaluator.

**Locations.** A run is a stretch of tokens from one place in one file. It starts at a macro expansion, a directive or a new
file. By clang's counts of expansions and directives, that is at most 0.34 MiB of runs for the containers unit and 0.57 MiB
for llvm's. Error text finds the exact token by lexing the run again.

**The price of a separate emitter.** In C, separate passes lost to one fused loop: 73 cycles a body token against 49
([M1](https://github.com/buster14a/buster/issues/4961)). There, bodies are half of the compile. Here the object's bodies
are 1% to 28% of the tokens, and one reader's output serves three consumers, so the budget charges 40 cycles a token for
emission and accepts it.

### Templates

A template is read at its definition, whether or not anything uses it, because the default check reports what clang reports
there. That leaves its template tape. An instance is one pass over that tape, which copies the settled entries and works out
the marked ones. X0 measured this at 0.39 to 0.62 of reading the tokens again, and at 0.15 to 0.20 after a header image.

**What waits.** An expression waits if its type or its value depends on a parameter, and the two are kept apart. A waiting
type needs lookup and overloads in the instance. A waiting value needs only the value.

- A value waits if it names a non-type parameter, a constant whose initializer waits, a static member of a template's class,
  or a member reached through `this`, or if it asks for the size or another property of a type that waits.
- From outside, members of a class nested in a template always wait, because it can be specialized.
- Whatever the reader can't tell waits. Waiting for nothing costs some time. Taking for settled what waits is an error, and
  the gate for it is zero against clang.

```cpp
template<class T, int N> struct Buffer {
    static constexpr int length = N + 1;  // an int. Its value waits
    T items[length];                      // the type waits, for T and for the value of length
    int size() const { return length; }   // an int. Its value waits
};
```

### Work on request

| Fact | Gives | Needs first |
| --- | --- | --- |
| Parsed | a declarator, or a body's extent | the names visible at its position |
| Meaning | types, chosen declarations, a deduced return type, class layout, errors, the typed tape | the meaning of what it names, and the value of any constant that a type depends on |
| Value | a constant expression's result, or "not constant" | the meaning of every function that it runs |

A fact is not started, running, done or failed. Asking for one that isn't done puts it on the work stack at once, and the
asker resumes afterwards. There is no recursion ([coding style](coding-style.md#explicit-control-flow)). On X0's five units
the stack got 23 to 90 deep. Only the reader ever pauses, and what it saves is small: a tape position, a scope and the base
of its operand stack.

**A pause is dear all the same.** It costs 119 to 630 cycles (*measured*), and little of that is the saving: its code has to
come back into the instruction cache, and branches are mispredicted. On the llvm unit pauses take 9.7% of the budget. So:

- **The reader stops once for all that a call needs.** It reads the whole call first, then asks for its arguments' classes
  together, and for its candidates' signatures and constraints together. With four instances a pause, each costs 0.53 to
  0.65 as much.
- **An instance that needs another goes on in the same loop,** with its own place on the work stack. It doesn't go back to
  the reader, and costs 32 to 95 cycles. Most requests are of this kind: 11,276 of 15,936 on the containers unit.

Asking for a fact that is running is a cycle, and C++ says what each cycle means: a class that is still incomplete, or an
error for a return type used before it is deduced. A function that calls itself in a constant expression is no cycle
([below](#constant-evaluation)).

```cpp
constexpr auto width() { return 3; }
int table[width()];              // the value of width(), which needs its meaning
inline auto f() { return 42; }
using Number = decltype(f());    // only the meaning of f
```

Neither function has to be emitted, and both are needed while declarations are still being checked.

### What a lookup sees

A declaration keeps its token position, and a lookup ignores later ones. The exceptions are C++'s own:

| Use | Ordinary lookup | Argument-dependent lookup |
| --- | --- | --- |
| Anything at position P | declarations before P, through using-directives too | the same limit |
| Member bodies, default arguments, member initializers, `noexcept` | also every member of the class | the same limit |
| Independent name in a template | before the definition, bound once | before the definition |
| Dependent call | before the definition | up to the point of instantiation |
| Dependent member or qualified name | the instance's members, when instantiated | |
| Partial and explicit specializations | up to the point of instantiation | |
| Hidden friends | never | yes |

A redeclaration that adds default arguments keeps its own position, so a use sees only the ones added before it.

```cpp
constexpr int g(long) { return 1; }
template<class T> constexpr int f() { return g(0); }  // binds g(long) here
constexpr int g(int) { return 2; }
static_assert(f<int>() == 1);
```

### Constant evaluation

The evaluator runs typed tapes. A pointer is an object and a path inside it, never an address, so comparing unrelated
objects or leaving a member array is caught. It tracks lifetimes, the active union member, initialized parts and `constexpr`
allocations. Failing is a result and not an error, so overload resolution can drop a candidate. The IR interpreter of the
optimizing path (`c_wavefront_opt_interp.c`) can't serve: it compares raw addresses, and by then the unions and lifetimes are
gone.

**An evaluation is not a fact.** Each call in it has its own frame, arguments, local objects and lifetimes, so a `constexpr`
function can call itself, and can run again with other arguments. From the facts it needs each function's meaning, which is
worked out once. Only the value of the whole constant expression is kept. Clang's limits on steps and depth end an
evaluation that doesn't stop.

### What the object writer lacks

X0 made C++ objects from hand-written micro-ops, with the engine's unchanged encoder and a throwaway object writer. They
work with clang++'s and g++'s, so no new micro-op code is needed. This is:

| Today | Needed |
| --- | --- |
| a call is one micro-op | a label on each side of a call that may throw, and a side table with its landing pad and action |
| `LOAD_RIP` reads the symbol itself, and there are no GOT relocations ([#6106](https://github.com/buster14a/buster/issues/6106)) | a mark for "through the GOT", for the personality, type information and library symbols in PIE programs |
| every function has a frame and ends in `leave; ret`, which the label-check build expects | thunks without a frame that end in a jump, and functions that end in `__cxa_throw` or a landing pad |
| one `.text`, no COMDAT groups | a group for each inline function, template instance, inline variable, guard, vtable, VTT and type-information object, and each function's exception table |
| one unwind header without a personality | a second header with personality and exception-table pointers |
| 16-bit section numbers, at most 65,536 symbols | the extended form, which `buster-ld` already reads, and a wider symbol field in the unwind writer |

## Rust

- **Bodies.** Inference writes a typed tape. That becomes a control-flow form with places and their projections, moves,
  borrows, reborrows and two-phase borrows, region constraints at program points, drops, and an unwind edge on every call
  that can panic. Drop handling, the borrow checker and the emitters all use it.
- **The borrow checker** is on by default: initialization and moves, region solving, loans in scope, conflicting accesses,
  drop check.
- **std** is built by buster from the source of the release that it claims to be (1.97.0), since rustup's prebuilt std is in
  rustc's private format. core, alloc and std have 1.44 M tokens and use the compiler's internal features: lang items,
  intrinsics, specialization, auto traits, built-in macros. R0 lists them.
- **Proc macros** are built as ordinary executables under the file name that cargo expects. buster runs one and exchanges
  tokens through shared memory, so neither `-fPIC` nor `dlopen` is needed. These files work only with buster and need a
  small `proc_macro` runtime of its own.

## What `--unchecked` promises

- A program that passes the checks gives the same object, byte for byte, in both languages. This is a gate.
- **C++:** errors in code that the object doesn't need go unreported. Errors in code that it needs are still reported.
- **Rust:** only region solving and loan conflicts are skipped. Moves are still checked, because drops need them, and so are
  privacy, coherence, `unsafe` and exhaustiveness. A crate that the borrow checker would reject has undefined behaviour,
  like wrong `unsafe` code. Its crate file is marked, a checked build refuses it as a dependency, and a program linked with
  it carries a note. R0 measures what the option saves.

## Files kept between compiles

A header image and a crate file are the tables, written out and mapped. Both need more than that:

- **Identity.** A 128-bit hash of each item's path, crate and disambiguator. The 32-bit ids are local to one file, and a
  table maps a dependency's ids when it is loaded.
- **Validity.** Format version, compiler build, target, every option that changes meaning or ABI, `cfg`s, features, panic
  strategy, the checks passed, and each dependency's content hash. A mismatch means a rebuild, never a conversion. Header
  images also follow #5254's rules for stale files.

## How it uses Zen 5

| Zen 5 has | Use | Status |
| --- | --- | --- |
| 64-byte vectors, one-uop byte permutes, masks | lexing, bracket links and declaration starts, 64 tokens a step | *measured*: C's text stages read C++ at 30.8 cycles a token |
| two loads a cycle, 64-byte lines | a table probe is one line and one compare | works in the prototype. Its tables must be fuller |
| 6 K-op op cache, 32 KiB L1I | emission is a phase of its own. The semantic code nests, so it must fit as a whole | the main risk: in the text stages and in the reader, 27% to 38% of the dispatch slots are empty because the front end delivers nothing (*measured*) |
| 1 MiB L2 | the tape doesn't fit (1.7 to 2.9 MiB). While declarations are read, 68% to 73% of the visits to it go to L3 | open |
| 2 MiB pages | all tables in one packed area, from about 270 KiB on | X1 |

Two ideas were measured and dropped. Prefetching the lines where the next names will be looked up gains nothing in
declarations and costs 2% to 3% in bodies. Filtering overload candidates in vectors has too few to work on: 2.2 to 3.6 a
call, and more than eight in 2% to 12% of the calls.

## Budget

| Work | Cycles (range) | Basis |
| --- | ---: | --- |
| text to tape, a token | 30.8 (25.7 to 37.9 by unit) | *measured* on 17 C++ units |
| a file | 17,600 | *measured*, all the kernel's time |
| a declaration, a token | 66 to 71 | *measured* on the prototype |
| a template definition with its tape, a token | 61 to 65 | *measured* on the prototype |
| a plain body, a token | 58 to 67 | *measured* on the prototype |
| a class instance, copied | 420 to 620 | *measured* on the prototype |
| a pause | 32 to 630 | *measured* on the prototype |
| an overload chosen, with its conversions | 500 (300 to 1,000) | guess |
| finding a class's specialization and setting it up | 1,000 (500 to 2,000) | guess |
| a constraint check, repeated or new | 60, 400 (30 to 120, 200 to 1,200) | guess |
| a constant | 500 (200 to 1,500) | guess |
| emission, a token | 40 (25 to 80) | guess |

M cycles on one 9700X core, cold process, 5.46 GHz:

| Row | Basis | containers, default | `--unchecked` | llvm, default | `--unchecked` |
| --- | --- | ---: | ---: | ---: | ---: |
| Text to tape | *measured* | 12.9 | 12.9 | 21.7 | 21.7 |
| Files and start-up | *measured* | 4.7 | 4.7 | 6.5 | 6.5 |
| Index | guess | 0 | 0.6 | 0 | 0.7 |
| Declarations | *measured* | 14.5 | 2.6 | 24.1 | 3.5 |
| Template definitions | *measured* | 8.3 | 0.7 | 9.8 | 0.2 |
| Plain bodies | *measured* | 0.8 | 0.1 | 5.8 | 0.1 |
| Instances copied | *measured* | 1.6 | 0.8 | 4.5 | 0.3 |
| Arguments put into declarations | *measured* | 1.6 | 0.7 | 4.8 | 0.3 |
| Pauses | *measured* | 2.4 | 1.2 | 10.5 | 0.9 |
| Fresh memory, packed | guess | 0.6 | 0.4 | 1.1 | 0.7 |
| Overloads and conversions | guess | 1.6 | 0.3 | 8.0 | 0.2 |
| Classes found and set up | guess | 1.5 | 0.7 | 7.1 | 0.6 |
| Constraint checks | guess | 5.1 | 1.0 | 0.7 | 0 |
| Constants | guess | 0.6 | 0.3 | 2.4 | 0.3 |
| Emission and object | guess | 1.9 | 1.9 | 0.5 | 0.5 |
| **Total** | | **58.1 = 10.6 ms (8.8 to 17.7)** | **28.8 = 5.3 ms (4.1 to 7.9)** | **107.4 = 19.7 ms (16.0 to 31.1)** | **36.5 = 6.7 ms (5.3 to 8.8)** |
| Before X0 | | 8.5 ms | 4.4 ms | 16.0 ms | 5.9 ms |
| With a header image | | 7.8 = 1.4 ms (1.0 to 2.7) | | 2.6 = 0.5 ms (0.3 to 0.8) | |

- **81% of the default totals rests on measured rates,** 34% before X0. The prototype leaves out checks that a real reader
  makes (access, redeclarations, attributes), so its rows may cost half as much again. The ranges allow for that.
- **Reading declarations costs more than the text.** Only `--unchecked` or a header image avoids it.
- **`--unchecked`** takes its counts from X0's graph of what the object needs: 1,007 classes on the containers unit, 836 on
  llvm's.
- **The largest guess is choosing overloads,** with deduction and conversions: 15,962 choices on the llvm unit. It should be
  measured before X2 is built.
- **In no row:** the instruction-cache misses of a reader several times the prototype's size, and error text.
- For scale, `clang -fsyntax-only` takes 244 and 589 ms on the two units, and `clang -O0 -c` 281 and 634 ms.

## X0: the five results

The record has the method, the checks and the scripts of each.

| | Result |
| --- | --- |
| X0.1 Text | 30.8 user cycles a token over 17 C++ units. The stop rule was 45, so C's lexer, interner and preprocessor stay. Every unit's expanded tokens equal clang's |
| X0.2 Templates | The template tape wins on all five units. A table of settled results beside the tokens loses. Of 1,093,874 expressions in 17 units, none that clang lets wait was taken for settled, and 0.17% wait for nothing |
| X0.3 Requests | The model is sound: nothing is missing at emission, and no body is worked out twice. **Pauses fail their limit on one unit of two:** they take 4.2% of the containers unit's budget and 9.7% of llvm's, and the limit is 5%. X2 has to meet it |
| X0.4 ABI | Feasible. 64 of 72 links with clang++'s and g++'s objects pass, and the other 8 are `buster-ld` with `-fno-pie` objects ([#6147](https://github.com/buster14a/buster/issues/6147), [#5885](https://github.com/buster14a/buster/issues/5885)). 205,985 class layouts and 55,381 mangled names equal clang's |
| X0.5 Budget | [Above](#budget) |

**What they changed here:**

1. The reader stops once for all that a call needs, and instances that need others don't go back to it
   ([work on request](#work-on-request)).
2. All tables share one packed area, in 2 MiB pages where a unit is large enough ([shared machinery](#shared-machinery)).
3. The default check has no index pass ([how a unit compiles](#how-a-c-unit-compiles)).
4. Prefetching later names and filtering overload candidates in vectors are dropped ([Zen 5](#how-it-uses-zen-5)).
5. A value can wait while its type is settled ([templates](#templates)).
6. An evaluation is not a fact ([constant evaluation](#constant-evaluation)).

## Milestones

Each starts only when the owner says so, keeps C's objects identical and keeps C within the 1% limit
([#5640](https://github.com/buster14a/buster/issues/5640)).

| Step | Builds | Passes when |
| --- | --- | --- |
| X1 | shared machinery, C++ text, the index for `--unchecked` | tokens and declarations equal clang's. The text costs at most 1.25 times X0's rate, 38.5 cycles a token. A tiny unit gets no 2 MiB page for the tables |
| X2 | requests, C++ meaning, the constant evaluator, the default check | valid units are accepted and invalid tests rejected as clang does. Types and chosen declarations equal clang's, and no expression that waits is taken for settled. Recursive `constexpr` functions, and one function evaluated with different arguments, give clang's values. **Pauses take at most 5% of the cycles on the containers and llvm units,** measured, or the owner approves another limit with its reason. Within twice the budget above |
| X3 | `-O0` emission, exceptions, objects | json, fmt and pugixml pass their own tests, and objects mix with clang's and g++'s. `--unchecked` gives the same bytes |
| X4 | LLVM with clang: PIC, EH, RTTI and the LLVM dylib off | the same `check-llvm` tests pass as in a clang build with the same flags, and both clangs compile `sqlite3.c` to the same object |
| X5 | the header image | #5254's stale-file tests pass, and objects are identical |
| X6 | IR emission, once C's `-O1` has settled ([#5520](https://github.com/buster14a/buster/issues/5520)) | the libraries pass with `--opt-verify` |
| R0 | a Rust census: std's internal features, the control-flow form, the crate file, what `--unchecked` saves | the owner approves the report. It can start after X3 |
| R1 to R3 | names and macros; types and traits; code and crate files | expansion and types equal rustc's on core, alloc and std, and std's own tests pass |
| R4 | the borrow checker | the same verdict as rustc on its `tests/ui` for the covered errors. Rust isn't offered for use before this |
| R5, R6 | cargo with proc macros, then whole-project builds | ripgrep and a serde_json program pass their tests |

## Left out

C++20 modules and coroutines, shared libraries, debug information, several cores, and targets other than x86-64 Linux.
