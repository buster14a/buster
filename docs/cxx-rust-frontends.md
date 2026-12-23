# C++ and Rust front ends

This is a design and a measuring plan. Nothing of it is built and the engine does not use it. It is tracked in
[#6135](https://github.com/buster14a/buster/issues/6135), under the wavefront engine
([#4961](https://github.com/buster14a/buster/issues/4961)). [The wavefront guide](commands/wavefront.md) describes the
engine as it is.

**Status: X0, the measuring step, is running.** No front-end code goes into this repository before its report, and each
later step starts only when the owner says so.

**What is measured and what is planned.** Counts are clang 23's, from a frozen set of sources and headers, in
[cxx-rust-x0-6135-2026-12-23](https://github.com/buster14a/buster-performance/tree/4de4283830/docs/measurements/cxx-rust-x0-6135-2026-12-23).
They were taken in a cloud container and are not timings. Cycle figures marked *measured* are the 9700X's, from existing
records of the C engine. Every other cycle figure is a guess with a range, and [X0](#x0-five-results-before-any-code)
says how it is tested.

## In brief

- **C++ is a different problem from C.** A unit is nearly all headers, the object needs little of them, and most of the
  work is checking the rest.
- **Work is done on request.** A class, a function's return type or a constant is worked out when something needs it, on
  an explicit work stack.
- **One reader, one typed tape.** Each body is read once. The `-O0` emitter, the IR emitter and the constant evaluator read
  the reader's output, not the source.
- **A lookup has a position.** A body read late sees what it would have seen in its place.
- **Tables hold 32-bit ids and no pointers,** so a header image or a Rust crate file is the tables themselves.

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
- How templates are instantiated is decided by measurement.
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
| Index | name, token, scope, kind and flags: 16 bytes | place in the unit |
| Names | a 64-byte bucket of eight 4-byte tags and eight chain heads, newest declaration first | scope and name |
| Types | a class byte ([numbered as C's](c-semantics-bytes.md#the-class-byte)), two ids, size, alignment. `const` and `volatile` are the id's low bits | the row's contents |
| Argument lists | a run of ids | its contents |
| Instances | state of each fact, position of first use | template and argument list |
| Typed tape | operation, flags, type and operand: 12 bytes | order of evaluation |

Types need ids of their own because C's 24-bit type word has room for 8,191 structs.

## How a C++ unit compiles

1. **Text.** C's lexer, interner and preprocessor (`wf_lex_tile`, `wf_intern_tile`, `wf_pp_expand_tile`), in a C++ mode,
   write one tape for the whole unit. It has no spacing bits: after preprocessing C++ never looks at the space between
   tokens, and the reader splits `>>`.
2. **Index.** Each namespace-scope declaration's name, kind and place, jumping over bodies through the bracket links and
   following reopened and inline namespaces. Angle brackets are matched only in template headers, with the names indexed so
   far, because `<` can't be matched without knowing which names are templates.
3. **Meaning.** The declarations in source order, then the bodies that the object needs, then every other body. A body that
   will be emitted or evaluated leaves a typed tape. This step also settles every implicit member, vtable, thunk and
   type-information object that the unit needs.
4. **Errors.** Reported in source order. If there are any, no object is written.
5. **Emission.** The typed tapes become micro-ops in batches that stay in L2, then `wf_encode_flush` and the object writer
   run. Emission never asks for meaning.

**Two tapes, two formats.** A typed tape is concrete: every type and declaration is known. A template tape, if X0 chooses
one, also has entries that wait for the arguments, and instantiating it gives a typed tape. Only typed tapes reach the
emitters and the evaluator.

**Locations.** A run is a stretch of tokens from one place in one file. It starts at a macro expansion, a directive or a new
file. By clang's counts of expansions and directives, that is at most 0.34 MiB of runs for the containers unit and 0.57 MiB
for llvm's. Error text finds the exact token by lexing the run again.

**The price of a separate emitter.** In C, separate passes lost to one fused loop: 73 cycles a body token against 49
([M1](https://github.com/buster14a/buster/issues/4961)). There, bodies are half of the compile. Here the object's bodies
are 1% to 28% of the tokens, and one reader's output serves three consumers, so the budget charges 40 cycles a token for
emission and accepts it.

### Work on request

| Fact | Gives | Needs first |
| --- | --- | --- |
| Parsed | a declarator, or a body's extent | the names visible at its position |
| Meaning | types, chosen declarations, a deduced return type, class layout, errors, the typed tape | the meaning of what it names, and the value of any constant that a type depends on |
| Value | a constant expression's result, or "not constant" | the meaning of every function that it runs |

A fact is not started, running, done or failed. Asking for one that isn't done puts it on the work stack at once, and the
asker resumes afterwards. There is no recursion ([coding style](coding-style.md#explicit-control-flow)). Only the reader
ever pauses, and what it saves is small: a tape position, a scope and the base of its operand stack.

Asking for a fact that is running is a cycle, and C++ says what each cycle means: a class that is still incomplete, or an
error for a return type used before it is deduced.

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

Every template is read at its definition, whether or not anything uses it, because the default check reports what clang
reports there.

### Constant evaluation

The evaluator runs typed tapes. A pointer is an object and a path inside it, never an address, so comparing unrelated
objects or leaving a member array is caught. It tracks lifetimes, the active union member, initialized parts and `constexpr`
allocations. Failing is a result and not an error, so overload resolution can drop a candidate. Step and depth limits
follow clang's. The IR interpreter of the optimizing path (`c_wavefront_opt_interp.c`) can't serve: it compares raw
addresses, and by then the unions and lifetimes are gone.

### What the object writer lacks

| Today | Needed |
| --- | --- |
| all 64 micro-op codes are used | no new code for a call that may throw: a side table maps it to its landing pad |
| one `.text`, no COMDAT groups | a group for each inline function, template instance, inline variable, guard, vtable, VTT and type-information object, and each function's exception table |
| one unwind header without a personality. The label-check build expects every function to end in `leave; ret` | a second header with personality and exception-table pointers, and functions that end in a landing pad |
| 16-bit section numbers, at most 65,536 symbols | the extended form, which `buster-ld` already reads, and a wider symbol field in the unwind writer |
| no GOT relocations ([#6106](https://github.com/buster14a/buster/issues/6106)) | GOT addresses for the personality, type information and library symbols in PIE programs |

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
| 64-byte vectors, one-uop byte permutes, masks | lexing, bracket links and declaration starts, 64 tokens a step | proven on C |
| two loads a cycle, 64-byte lines | a table probe is one line and one compare of eight tags | X0 |
| many misses in flight | prefetching a name's possible scopes or an overload set together | X0 |
| about 28 cycles a mispredict | overload candidates filtered in vectors by argument count and type, then one branch | X0 |
| 6 K-op op cache, 32 KiB L1I | emission is a phase of its own. The semantic code nests, so it must fit as a whole | the main risk |
| 1 MiB L2 | the tape doesn't fit (1.7 to 2.9 MiB). Bodies read after the index touch 0.2 to 0.8 MiB of it | X0 |

## Budget

**Rates.** On the six main stages of `sqlite3.c`, instructions divided by 4, plus 28 cycles a mispredict, comes within 14%
of the measured cycles. The guesses below are stated that way. The floor is the same instructions at 5.4 a cycle, the best
that the engine has measured, with no mispredicts.

| Work | Instructions | Mispredicts | Cycles (range) | Floor | Basis |
| --- | ---: | ---: | ---: | ---: | --- |
| text to tape, a token | 80 | 0.55 | 36 (25 to 45) | 15 | *measured* on C: `raddbg_main.c` 25, `sqlite3.c` 27, `radbin_main.c` 44 |
| a file | | | 5,500 (4,500 to 8,000) | | *measured*, kernel time |
| index, a declaration | 172 | 2 | 100 (60 to 200) | 32 | instructions *measured* in C's phrase reader (#5928) |
| declarations and template definitions, a token | 90 | 0.6 | 40 (25 to 80) | 17 | guess |
| body, a token | 180 | 1.25 | 80 (50 to 150) | 33 | twice C's *measured* 91, 0.69 and 41 |
| emission, a token | 90 | 0.6 | 40 (25 to 80) | 17 | guess |
| class instantiation | 5,600 | 39 | 2,500 (1,000 to 6,000) | 1,040 | guess |
| constraint check, repeated or new | 130, 800 | 1, 7 | 60, 400 (30 to 120, 200 to 1,200) | 24, 150 | guess |

**Units.** M cycles on one 9700X core, cold process, 5.46 GHz.

| Row | containers, default | `--unchecked` | llvm, default | `--unchecked` |
| --- | ---: | ---: | ---: | ---: |
| Text to tape | 13.4 | 13.4 | 21.6 | 21.6 |
| Files and start-up | 2.5 | 2.5 | 3.1 | 3.1 |
| Index | 1.2 | 0.6 | 2.3 | 0.7 |
| Declarations | 9.1 | 1.8 | 14.8 | 4.0 |
| Template definitions | 4.5 | 0 | 5.2 | 0 |
| Bodies | 4.6 | 1.4 | 21.4 | 0.3 |
| Emission | 0.7 | 0.7 | 0.1 | 0.1 |
| Class instantiations | 3.9 | 1.5 | 17.8 | 2.0 |
| Constraint checks | 5.1 | 1.0 | 0.7 | 0 |
| Object | 1.2 | 1.2 | 0.4 | 0.4 |
| **Total** | **46.3 = 8.5 ms (5.3 to 15.9)** | **24.1 = 4.4 ms (2.8 to 8.9)** | **87.3 = 16.0 ms (9.6 to 30.2)** | **32.1 = 5.9 ms (3.4 to 11.0)** |
| With a header image | 7.2 = 1.3 ms (0.8 to 2.9) | | 3.0 = 0.5 ms (0.4 to 1.0) | |

- **`--unchecked`** takes its declarations from what clang's debug information reaches. Its class counts come from two
  places: 614 classes that clang instantiated for the containers unit's own code, traits included, and the 782 classes in
  the llvm unit's debug information, of which 75 must be complete. Both can be off either way: debug information has classes
  that are only mentioned, and misses traits, rejected overload candidates and `constexpr` helpers.
- **The llvm unit is C++17,** so its 72 K constraint checks cost one flag test each, up to 60 cycles in the range.
- **The header-image row** uses the *measured* 1,500 to 2,700 cycles to `statx` a header.
- **In no row:** L1I, op-cache and L2 misses, page faults for new tables, pauses of the reader, error text.
- **Only the text and file rates are measured,** and they are 34% of the containers total.

## X0: five results before any code

Every run uses the record's frozen sources and headers, copied to the 9700X. clang reads the same files with the same flags,
and is timed there with `-O0 -c` and with `-fsyntax-only`.

### X0.1 Text speed

A patch to a pinned commit of the engine, kept in `buster-performance`, makes it answer `__has_builtin`,
`__has_cpp_attribute` and `__has_feature` as clang does, take clang's C++ predefines, and lex raw strings, digit separators,
literal suffixes, alternative operator names and `<::`. The queries matter most: clang says yes to 18 of the 24
`__has_builtin` names that libstdc++ asks about, and the engine says no to all.

- A unit counts only when its expanded tokens equal clang's in number and digest, with a listed mapping for operators that
  C's lexer splits, such as `::`.
- Text speed is the user cycles of lexing, interning, preprocessing and structure, in a cold process, from counters in its
  only pass. Repeated passes would teach the branch predictor the input. Opening and reading files is kernel time and
  belongs to the files row, for C and C++ alike.
- **Stop rule:** above 45 cycles a token over the C++ units together, C's preprocessor is no longer the plan as it is, and
  [the digest spine](preprocessor-digest-spine.md) is compared with it. Each unit's own rate is reported beside the total.

### X0.2 Templates

Every template is read at its definition, so every instantiated token is a second read. What can be saved is the part that
the definition already settled. By the budget's rates that is at most 3% of the containers unit and 10% of llvm's, or 12%
and 6% with a header image.

1. **The ceiling.** One prototype reads template tokens, decides which expressions wait for the arguments and settles the
   rest. If skipping all of that saves under 3% on every unit, from text and with an image, templates are read again each
   time and the question is closed.
2. **Otherwise** two more prototypes: reading again with the settled results in a side table, and a template tape, where an
   instantiation is one linear pass.

**Which expressions wait** follows from declared types, without overload resolution or deduction. An expression waits if an
operand waits, or if it names something whose declared type depends on a parameter. A call waits if its callee or any
argument does. `auto` takes its initializer's answer. A member of the template's own class waits only if its declared type
does. The prototype's answer for every expression is compared with clang's, and the result is valid only if under 1%
differ.

Calls that don't wait need their overload chosen at the definition. They are 6% to 8% of the calls there. The prototype
charges each one 1,000 cycles, so that the ceiling can't come out too low, and every result is reported with and without
that charge.

- Work that waits is the same in every method. It is left out, and reported as left out.
- The input is the preprocessed tokens alone. clang's syntax tree is only the answer key.
- The result is valid only if every method covers the same functions and at least 80% of each unit's template tokens.
  Otherwise it is inconclusive, and the choice stays open.
- A method that keeps results must save 3%, from text or with an image, and slow no unit by over 1%.

### X0.3 The request model

Which fact needs which is extracted from clang's tree, and this design's scheduler runs over that graph. clang's own order
isn't used.

- **The model is wrong if** a request has no C++ rule behind it, a body's meaning is worked out twice, or emission would need
  something that step 3 didn't settle.
- **It is too slow if** pauses pass 5% of the budget. At an assumed 100 cycles each, clang's nesting suggests 1.5% to 3.4%.

### X0.4 ABI feasibility

A one-off program drives the engine's encoder and a copy of its object writer with hand-written micro-ops. clang++ and g++
compile the other half. Every case links with ld, lld and `buster-ld`, as a PIE against `libstdc++.so.6` and with `-no-pie`.

- **Exceptions:** thrown on one side and caught on the other, by type and by base; cleanup in our frame; landing pads after
  calls with stack arguments; the personality through the GOT.
- **Sharing:** one copy and one address for inline functions, inline variables, statics and their guards; an object with
  over 65,280 sections and over 65,536 symbols.
- **Classes:** `dynamic_cast` and `typeid` across the boundary; virtual bases, VTTs and thunks; the constructor and
  destructor variants; 16-byte member pointers.
- **Calls:** types with a non-trivial copy or destructor, passed and returned by address.
- **Layout:** every class in the units, against clang's `-fdump-record-layouts`.
- **Names:** every mangled name in the units' objects, read into type rows and written back unchanged.

### X0.5 Budget and memory

The tables above with measured rates, the L1I, op-cache, L2 and kernel costs of each row, the cost of a pause, live bytes by
table, revisits to the tape, and a list of what is still unmeasured.

## Milestones after X0

Each starts only when the owner says so, keeps C's objects identical and keeps C within the 1% limit
([#5640](https://github.com/buster14a/buster/issues/5640)).

| Step | Builds | Passes when |
| --- | --- | --- |
| X1 | shared machinery, C++ text, the index | tokens and declarations equal clang's, at most 1.25 times X0's text rate |
| X2 | requests, C++ meaning, the constant evaluator, the default check | valid units are accepted and invalid tests rejected as clang does. Types and chosen declarations equal clang's. Within twice the revised budget |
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
