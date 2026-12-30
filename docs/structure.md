# Structure: modules, builds, tests and CI

This is a design. [#6265](https://github.com/buster14a/buster/issues/6265) tracks it with [more hosts](hosts.md) and
[more targets](targets.md), which build on this structure. [The build guide](commands/build.md),
[the CI guide](ci.md) and [the wavefront guide](commands/wavefront.md) describe what there is today, and each step
changes the guides about its subject.

**Status.** Mod 1, 2 and 3 are built. Mod 1 brought `same-code` ([guide](commands/same-code.md)), the inventory and its check
([guide](commands/ci.md#the-inventory)), the linker's comparison ([guide](commands/linker-comparison.md)), the check
that the comparisons can build an old revision ([guide](commands/wavefront-timing.md)), and the comparison of build
times ([guide](commands/build.md#comparing-build-times)). With Mod 2 the files, directories and programs have
[their new places and names](commands/restructure.md). [Modules](modules.md) says which modules there will be, and what
each has and may use. Those of the base are there since [Mod 3](modules.md#mod-3-the-base). [Mod 4](modules.md#mod-4-the-linker)
is under way: its tool is there, and the linker's modules and [their build](#build) come next. [The steps](#the-steps) come
one at a time, with one pull request each, or three for Mod 3 and Mod 4.

**What is measured and what is planned.** Counts of files are from `main` at `a4b4b48f`. Counts of copied helpers and
all build times are from December 23, 2026, the times on a container with 4 CPUs ([Evidence](#evidence)). What a step
is to reach is a plan.

## In brief

- **Every `.c` file compiles alone.** What two files share is declared once, in a header.
- **The same files are built in two ways:** an object for each file, for development and sanitizers, and one file for
  each program, for Release.
- **One table lists the modules,** and one inventory what is checked. The inventory says what each test proves and who
  runs it.
- **One runner runs the tests,** the same on every host.
- **Restructuring changes no machine code.** A tool shows that at every step, and no build may get slower.

## Why

- **Editors don't work.** 93 of 145 source files can't be parsed alone, so clangd is blind there.
- **Shared code is compiled again and again.** `main.c` is compiled 4 times with another `BUSTER_UNIT`, and 7 more
  units each include the base's modules, most of them `import.c` and `link.c` too.
- **The build knows half of the project.** CMake builds the linker. The compiler is built by `wf_gates` and by
  commands in guides, and CI builds 84 small programs with a command each.
- **Helpers are copied.** There are 55 versions of "read a file", 61 of "write a file" and 219 of "run a process".

## Decisions

The owner's, of December 23, 2026:

| Question | Decision |
| --- | --- |
| Layout | Base modules directly in `src/buster/`, each area in its own directory, entry points in `app/`. Tests in `src/tests/` with the same paths, samples apart in `src/samples/` |
| Module form | Plain C, no linkage macros. The one-file build uses clang's `internal_linkage` pragma |
| One-file build | One object per program, moving toward one `buster` executable. A `--unity` switch, on by default for Release only |
| Build | CMake and Ninja, much simpler |
| Tests | One macro that registers itself. One test program per area, at `-O0`: base, linker, compiler, optimizer, tools. Tests share a process and are isolated when one crashes |
| Running tests | One runner for everything. `./build.sh test` runs what your changes can affect |
| Samples | Each says what to do in a comment at its top. Its directory gives the default |
| Names | Files, functions and programs are renamed (`buster-cc`, `buster-opt`, `buster-ld`). A prefix only where the bare name isn't clear |
| The engine's base layer | Its system-call layer becomes the shared one. Whether the engine moves fully onto shared modules is studied |
| Tools | `buster-ci`, built once per CI run for each system that needs it. `buster-dev` for benchmarks, profiling and the call-graph check |
| The IR splitters | Decided after a measurement on the 9700X |
| Big files | Split only where a module needs it, unless size becomes a problem |
| CI | Wall time first, runner minutes later, no test removed |
| The modules' interfaces | Designed before any file moves ([Modules](modules.md)). Of December 24 |
| Files that use each other in circles | Allowed inside an area, through headers. A list names each use, and it may only get shorter. Of December 24 |
| Functions that change their file | Allowed, under [three conditions](modules.md#what-the-owner-has-decided). Of December 25 |
| Uses between areas against their order | Only from the compiler into the optimizer, C++ and the state of both, each with a reason. Of December 25 |
| Mod 3 | In three pull requests: the tool, the modules, and `buster-ld` on `os.h` ([the design](modules.md#mod-3-the-base)). Of December 28 |
| Mod 4 | In three as well: the tool, the move with the build, and the tests ([the design](modules.md#mod-4-the-linker)). Of December 28 |
| Development builds | `-O1`, if the tests then take no longer. What ships stays at `-O3` and is tested there. Of December 28 |
| The splitters until Mod 9 | They stay, and are off by default. Of December 28 |
| Deleted | Guides about deleted code, the ownership checks, `link-foreign`, the performance web viewer, 26 dead functions |
| Kept for now | [Every other candidate](#editor-and-prune) |

## Layout and modules

```text
src/
  buster/
    base.h system.h os.{h,c} cpu.{h,c} isa.h elf.h
    os_linux.h os_macos.h os_windows.h       behind os.h, one for each system
    vec_generic.h vec_avx2.h vec_neon.h      behind isa.h, for hosts without AVX-512
    arena lane exit_helper string file process sha256 json   (.h and .c each)
    compiler/     lex pp intern lower encode number ...   c_wavefront_* until Mod 2
      target/     the parts of each target's description
      sem/ cxx/ rust/                                     the other front ends (#6135)
      opt/        ir b1 b2 ... and x86_64/ aarch64/       c_wavefront_opt_* until Mod 2
    linker/       import resolve place gc unwind debug write driver daemon inflate zstd ...
    app/          cc.c opt.c cxx.c ld.c ldc.c ...         entry points only
    unity/        buster-ld.c ...                         what each program is made of
    tools/        ci/  dev/  codegen/                     buster-ci, buster-dev
  tests/          test.{h,c}  runner.c  then the same paths as src/buster
  samples/        compiler/ linker/ tools/                data, never a build input
```

| Program | |
| --- | --- |
| `buster-cc`, `buster-opt`, `buster-cxx` | `buster-wf-cc`, `buster-wf-opt` and `buster-wf-cxx` until Mod 2 |
| `buster-ld`, `buster-ldc` | keep their names |
| `build/compiler`, `buster-wf` | go. Their commands go to the test programs, the runner and `buster-dev` |

[Modules](modules.md) has the list, what each may use, and who owns the state that they share. `modules check` holds the
code to it. The rules for every file:

- **`name.h`** has types, declarations and the very short hot functions as `static inline`. **`name.c`** includes what
  it uses and compiles alone. `name_internal.h` exists only where tests or a sibling need more.
- **A function is `static` or declared in its header.** Modules builds use `-Wmissing-prototypes`.
- **A header holds no state that changes.** With an object for each `.c`, each object would have a copy of its own.
  `wf_libc_late` and `wf_libc_late_init` were the only two cases, and stand in `os.c` since Mod 3b.
- **An inline function in a header has no static variable,** not even a table: [the one-file build](#build) couldn't
  make it internal.
- **Base modules need no AVX-512,** so tools run on any CPU, and CI compiles each for plain x86-64. Only modules with
  vectors include `isa.h`. `inflate` is one, so it stands in `linker/`, with `zstd`.
- **A text that is included more than once,** like the walk that `-O0` and the optimizer are to share
  ([#6089](https://github.com/buster14a/buster/issues/6089)), gets default hooks, so that it also compiles alone.
- **Reuse, don't rewrite.** `os.h` was `c_wavefront_sys.h`, `cpu.h` was `host_tier.h`, and `isa.h` was `host_isa.h`.
  Arena, lane and exit helper came out of `lane.c`, and buffers, SHA-256 and the reading of files out of the
  performance tools.
- **Licenses.** The files that came out of `lane.c` keep its MIT header, and `THIRD_PARTY_NOTICES.md` names them.
- **When size is a problem:** clang needs over 1 s to parse a file on the 9700X (0.4 to 0.9 s here today), or the
  file's compile takes over 40% of a clean Develop build's wall time. Then it is split.

**How files move.** [`restructure`](commands/restructure.md) applies a committed map from old to new to a checkout. It runs
again on the newest `main` just before a merge, and it merges `main` into an open branch from before the move. In Mod 3, 4
and 5 the same goes for definitions that change their file: a branch that has changed one brings its change along, or the
tool stops at that place ([how](modules.md#how-definitions-move)).

## Build

- **Each fact stands in one place.** `modules.txt` has the modules and what each may use. A program's file in
  `src/buster/unity/` says what the program is made of, and `BusterModules.cmake` in `cmake/` reads it there. CMake itself has
  the flags of each area and of each program, its [version](hosts.md#words), the optimizer's target, and the test programs.
- **A module is compiled once for each set of flags that uses it.** Compiler and linker keep their own sets, because
  the engine's IR changes under the linker's `-fwrapv` and `-funsigned-char`. So a base module may depend neither on
  the sign of plain `char` nor on wrapping, and its tests run under both sets.
- **Two ways to build a program that ships.** `./build.sh --unity` and `--unity=off` choose the other one, in every
  configuration and with every sanitizer:

| Build | Programs that ship | Tests and tools |
| --- | --- | --- |
| Release | One file each, `-O3` | An object for each file, `-O3`. The tests themselves at `-O0` |
| Develop, sanitizers | An object for each file, `-O1` | The same objects. The tests themselves at `-O0` |
| Debug | An object for each file, `-O0` | The same |

- **A program's file in `src/buster/unity/` is written by hand,** so one clang command builds the program. A modules build
  makes an object of each `.c` that this file includes, and `modules check` holds it against the modules: none may be missing
  or stand in another place. It holds no tests, because clang specializes the engine for its single instance, which is worth
  1%.
- **Develop compiles in two steps.** The first one reads the C file and writes LLVM's text, without optimizing it. The second
  one optimizes, and runs only if that text has changed. So after a new declaration in `base.h` clang reads all files again,
  in half a second, and optimizes and links nothing. The code is that of one command: 35 of 36 objects were the same files,
  and the last one differed in the name of a constant.
- **`system.h` is precompiled** in a modules build. Reading a file then takes 0.05 s instead of 0.16 s. A file includes what
  it uses all the same, so that it compiles without `system.h` too.
- **Tests can change what clang inlines** in the modules that they call. So samples and gates always run the shipped programs.
- **The IR splitters are off by default** (`BUSTER_PARALLEL_CODEGEN` is 0). Switched on, they work on Release's one-file
  programs, so that Mod 9 can time them.
- **`build.sh`** keeps build, test, clean, configure, the toolchain's choice and publication, and gains `dist`. macOS
  and Windows call CMake directly, since macOS's own Bash is too old for `build.sh`.
- **The table gives a program its switches,** such as `BUSTER_WF_OPT`. Today the entry file defines them, which a file
  that compiles alone doesn't see.
- **What goes away:** in Mod 4 the `main_unit_*.c` files, the `BUSTER_UNIT` guards, the `BUSTER_*_ENTRY` macros,
  `base_unity.c`, `link-foreign`, and the start order of `build/compiler`, which names functions by their unit. In Mod 5 the
  stand-in units, `wavefront-build.c` and `drivers.flags`. In Mod 7 `build/compiler`.

**The file of a one-file build**, in this order:

1. What clang refuses inside the pragma: `system.h`, the vector headers behind `isa.h`, `<cpuid.h>`, the sanitizers'
   headers, and each declaration of something that the program doesn't define, such as the link script's
   `buster_start_probe`. What is declared weak goes away or stands here too, as `inflate_zlib` does with its file.
2. The modules' headers, under
   `#pragma clang attribute push(__attribute__((internal_linkage)), apply_to = any(function, variable(is_global)))`.
   With functions alone, tables and state that are `static` today would become visible outside, and code could change.
3. The modules' `.c` files, under the same pragma with `apply_to = function`. What they define at their top is `static`,
   or internal by its header's declaration. The first form also covers static variables inside functions. Clang then
   asks the linker for them, and nothing defines them.
4. The entry file.

`no_builtin` is allowed on definitions alone. So `BUSTER_HOST_BASELINE`, which has it, gets a second form for
declarations.

**The linker's start order stays.** `cmake/BusterLdStartOrder.txt` has 297 names. The linker also takes the C library's
names from `cmake/BusterStartOrder.txt`, the list of `build/compiler`: 148, of which 115 are in both. That list goes in
Mod 4, and the other 33 move to the end of the linker's own, which gives the same 330 names in the same order.

## Tests and samples

### The inventory

[`src/tests/inventory.txt`](../src/tests/inventory.txt) has an entry for each test, gate and check of today:

```text
linker/corpus
  proves   C and C++ programs that buster links run, and look, like those of lld and mold
  owner    runner
  needs    x86-64
  today    correctness.tests: Test the foreign linker against lld and mold
```

- **A name stays.** When a program or command is renamed, replaced or deleted, the entry's `today` line changes and its
  name doesn't. Issues name entries and no commands, so a step means the same before and after Mod 7.
- **An owner runs it:**

| Owner | Its entries |
| --- | --- |
| `build` | CMake and Ninja: builds of products and tests, and what each build must contain |
| `runner` | Unit tests, samples, corpora, fuzzing, sanitizer runs |
| `ci` | `buster-ci`: workflow checks, qualification, coverage, the repository's rules, the hosts' lists |
| `dev` | `buster-dev`: benchmarks, profiling, the call-graph check |

- **It also says** what a machine has to have besides clang (`needs`), the result where a pass isn't all there is to say
  (`expects`), and the step that takes the entry away (`goes`). An adapter, such as `build/compiler` after Mod 4, gets
  an entry with its callers.
- **`src/buster/tools/ci/inventory.c` holds the file to what there is,** in both directions
  ([guide](commands/ci.md#the-inventory)). In CI an entry whose command is gone fails, and so does a test, gate or check
  without an entry. A workflow's step is known by its job and its name, and each one that runs a command is in an entry
  or in a list of those that check nothing.

**An entry says what it expects at each stage,** because "refused" has several meanings. Anything else fails, so there
are no unexpected refusals and no unexpected fallbacks:

| Case | Expected |
| --- | --- |
| A valid program that is supported | It compiles and gives the right output |
| An invalid program | Its error message |
| A valid program that this target doesn't support yet | Refused by name, and listed with the reason. Never one of c-testsuite, SQLite or Lua |
| Undefined behaviour in the IR's interpreter | The interpreter stops, as at c-testsuite's `00144.c`, which branches on an uninitialized variable |
| Undefined behaviour in native code | It compiles like any program. What it does when it runs isn't compared on a new target |
| A function that the optimizer can't do | With `--opt-strict` a failure. Without it `-O0`'s code on x86-64, and counted |
| A host or target that isn't offered | Refused by name, exit status 1 |

**A result that changes on purpose** stays tied to its property. Today a gate expects QEMU's Haswell to be refused, but
[the file with both versions](hosts.md#one-file-with-two-programs) has to run there. Forced versions, masked CPU
features and a missing program inside that file are entries too:

| Program | On Haswell | On Nehalem |
| --- | --- | --- |
| Zen 5 version alone | Refused | Refused |
| AVX2 version alone | Runs | Refused |
| Both in one file | Runs the AVX2 version | Refused |

### Tests

- **`test.h`** in `src/tests/`: `BUSTER_TEST(name)` registers through a linker section, with a form each for ELF, Mach-O
  and COFF. `BUSTER_CHECK(condition)` replaces more than 20 copied helpers. `BUSTER_EXPECT` is taken: `base.h` has it for
  [branch hints](coding-style.md). Both came with Mod 3, for the base's modules. Tests share a process of their own. If one
  ends it, that test has failed, and those behind it run in a new process.
- **The runner replaces** `compiler parallel`, `correctness.tests`, `wf_gates` and the programs in `src/tests/tools/ci`.
  It runs the longest first, filters and shards, prints the command that reproduces a failure, and never compiles a
  product. Expected times come from the `.costs` tables at first.
- **On other hosts** a sample can't run what Buster wrote, so its entry ends at the object. Every run writes a list
  with a line for each entry: target, flags, the object's hash, messages, exit status, or the reason for a skip. CI's
  last job compares it with Linux x86-64's. A missing line fails, and a skip has to be one that the entry allows.
- **Whose objects run?** Linux x86-64 links and runs its own. Equal hashes make them the other hosts' too. AArch64
  programs run on the arm64 runner once [Target 5](targets.md#the-steps) writes them.
- **What changes can affect** comes from Ninja's recorded dependencies and the table's dependencies between areas. If
  that can't be known, everything runs: in a clean checkout, after a deleted or renamed file, and after a change of the
  build, a workflow, a generator or a test's description. The merge queue always runs everything, so a failure that
  the choice missed shows there and is counted.
- **Samples:** the 206 that are named in C tables get their comment by script. A sample whose first line is part of
  what it tests keeps its bytes, and uses its directory's default or a `.test` file beside it. C++'s fixtures are such
  samples, since their first line names the dialect (`// std: c++17`).

## CI

Median wall time on December 23: 4.9 minutes for a pull request, 5.6 for the queue. The aim is about 3.5 and 4.5.

1. **Start.** `buster-ci` is built once for each system that needs it. Later jobs download it, or reuse it by a key of
   everything that went in: the sources' hash with all headers, generated files and their generators, compiler and
   linker versions, flags, sanitizer, CMake's files, the host that it is built for, the optimizer's target, and the
   sysroot. This job also works out what the change can affect.
2. **Build.** Programs and test programs are built once per configuration, beside the runner draws, since compiling
   needs no AVX-512 CPU. The object cache then covers the compiler too. That removes a build of 26 to 33 s from the
   wavefront items, and repeated builds of the same programs.
3. **Test.** Zen 5 code runs on drawn AVX-512 runners, and [the other hosts](hosts.md#ci) on theirs.
4. **Close.** One job replaces the verdict, qualification and coverage jobs that now run one after another, and compares
   the hosts' lists. `qualification.c`'s rule stays, with its self-test: a missing, invalid, failed or cancelled result
   can't pass. So do the two checks that `main` requires: `Integration qualification` for the results, and `Measurement
   storage policy` for the repository's rules.

- **Fewer draws.** Once there is an AVX2 version, a job that doesn't test Zen 5 code can run on any runner. Mod 7
  decides which.
- **If the IR splitters go,** vector jobs restore 302 MB of toolchain instead of 1.27 GB, about 16 s less each.

## Editor and prune

- **`compile_commands.json`** in `build/` always describes the modules build, with an entry for each `.c` under
  `src/buster/` and `src/tests/`. It is written at configure time and without the precompiled header, so it works before
  the first build and with any clangd version. A file with several sets of flags gets its main program's. Samples have
  no entry: they are data, and some are invalid C on purpose. clangd looks in `build/` by itself, so neovim needs no
  setup.
- **`.clangd`** turns off diagnostics and indexing for `src/samples/`. The style file moves to the root only if
  formatting the files that pass the style check already changes nothing.
- **A check for dead code** fails on a function that no program, test or tool reaches. What is kept although nothing
  reaches it stands in a reviewed list, with the reason and when to look again. An entry that has become reachable, or
  is gone, fails too.
- **Kept for now, and moved with the rest:** the T1 and T3 recognizers, the wide EVEX encoder, `wf_memtrace`, unused
  profiling commands, `ab`, `buster-ldc`, `benchmark-floors`, the shards' cost tables, build scenarios, CI drills,
  feedback records, switches that nothing sets, presets, frozen measurement guides, notices for deleted files, and
  `platform.info`.

## The steps

Each step changes its guides in the same pull request. Every new check first fails on a planted fault. *Code* and
*file* are [the two levels of "the same"](#the-same-code). They land in the order of their numbers.

| Step | Needs | Delivers | Done when |
| --- | --- | --- | --- |
| **Mod 1** | This document | `same-code`, with its levels and its list of allowed differences. The complete inventory and its check. Placement checks for the linker too. The linker's full comparison as a command. A test that `wf_bench --sweep` can build an old and a new revision. Baselines of clean and one-edit builds. [What Mod 2's proof needs](#the-move). [The design of the modules](modules.md) with its check | `same-code` finds a changed constant, branch target, relocation and data byte, two swapped functions, a hot function that moved, a changed binding, visibility, size of thread-local storage and section flag, and two start functions in another order. Placements that differ in the page but not in the cache line are found too. A check without an entry or an owner fails CI. The baselines are recorded |
| **Mod 2** | Mod 1, and the owner's OK to the modules' design | Files, directories and programs move, C++'s sources, driver, checker and fixtures among them. `.clangd`. A `.gitattributes` rule that keeps every sample's bytes | [All of this](#the-move) holds. Workflows, hooks, `changes.c`, `build_regression.c`, guides and notices use the new paths. A check refuses new files in old places |
| **Mod 3a** | Mod 2 | `restructure` moves definitions, accounts for them, and brings open branches over. The list of names is there, but not in force yet. No shipped code changes | Its tests make each kind of change before the move and after it, and both give the same tree. On a trial of 3b's move [every definition is accounted for](modules.md#every-definition-is-accounted-for) |
| **Mod 3b** | Mod 3a | [The base's modules](modules.md#mod-3-the-base), from `lane.c`, `os.h`, `cpu.h`, `string.h`, `json.c` and the performance tools' `core.c`. `test.h`, and a test for each module that has code. CI checks what the modules use, and that they compile for plain x86-64 | [The three conditions](#modules-that-stand-alone) hold for the base, and every definition is accounted for. `wf_libc_late` and `wf_libc_late_init` exist once. No build is slower |
| **Mod 3c** | Mod 3b | The base and the linker reach the system through [`os.h`](hosts.md#the-system-layer) | The other four programs have the same *code*. `buster-ld` links [the same files](modules.md#the-last-part-buster-ld-on-osh) and loses nothing in a full comparison. No build is slower |
| **Mod 4a** | Mod 3 | `restructure` learns what the linker needs, and the linker's list of names is there, not in force. A list that comes into force needs a receipt. `wf_bench --build-times` gets a build after a declaration in `system.h`, and `benchmark-link` starts `buster-ld`. A crash costs one test. No shipped code changes | On a trial of 4b's move every definition is accounted for, and each new file compiles alone. A planted crash and an `exit(0)` cost one test while the rest still run |
| **Mod 4b** | Mod 4a | [The linker's modules](modules.md#mod-4-the-linker), and [the build](#build) for base and linker in both ways, with `system.h` and the editor's database. CI checks what the linker's modules use. The ownership checks go, and `build/compiler`'s start order | The five programs have the same *code*, every definition is accounted for, and no build is slower: all of it for one base and one tree, with [a receipt](#the-move). An edit rebuilds only what depends on it |
| **Mod 4c** | Mod 4b | The test programs `test-base` and `test-linker`, `process` as a module, and a test for each module of the linker. Tests start the `buster-ld` that ships, and `link-foreign` goes | Every test of 4b is there by its name, with as many checks, in exactly one command. [The three conditions](#modules-that-stand-alone) hold for the linker, and [every build](#which-builds-are-tested) passes the inventory |
| **Mod 5** | Mod 4c | Compiler, optimizer and C++ driver as modules in the same build, with their test programs. CI checks what all modules use. `wf_gates` runs the build's programs instead of building its own | The same as Mod 4 for their modules, with `wf_gates` |
| **Mod 6** | Mod 5 | The runner, and the tools' test program | Every entry that the runner owns runs through it, and every other one still runs under its owner. A planted failure, crash and hang are reported in every area, and the run finishes |
| **Mod 7** | Mod 6 | `buster-ci`, `buster-dev`, the smaller workflows and the editor check. `start-order` and `start-trace` move to `buster-dev`. The old entry points go: `build/compiler`, `wf_gates`, `correctness.tests`. Benchmarks keep their rows' names, so the nightly's history still compares | Nothing that was deleted has a caller left. `buster-ld` is the same *file*. Median and 95th percentile of wall time, and runner minutes, over 20 runs before and after |
| **Mod 8** | Mod 7 | Functions and types renamed with the same tool and map, `cmake/BusterLdStartOrder.txt` included | *Code* is the same. No name clashes in any program |
| **Mod 9** | Mod 5 | Clean and edited builds timed on the 9700X with and without the IR splitters | The owner has the result, and they are kept or deleted |
| **Mod 10** | Mod 7 | The prune, and the check for dead code with its list. `docs/commands/build.md` rewritten, the module rules in `docs/coding-style.md` | The check fails on a planted function and on a stale entry of the list |
| **Mod 11** | Mod 5 | A study as an issue: the engine fully on shared modules. The second one, one `buster` file, has become [step 1 of one-process builds](one-process-builds.md#the-steps) ([#6704](https://github.com/buster14a/buster/issues/6704)) by the owner's decision of December 28 | It is filed, to be closed only with a measured recommendation |

- **Every pull request passes the whole inventory before it merges.** `build/compiler` stays from Mod 4 on, built from
  the modules, with the same command names for its callers in CI and the tools.
- **Only one of Mod 2, 4, 5 and 8 is open at a time,** because each touches most files. On December 22 alone 105 pull
  requests merged.
- **Tools that build two revisions** (`same-code`, `wf_bench --sweep`, `/bench`, the nightly's backlog) find programs
  under old and new names until the backlog is past the move.

**`wf_bench --sweep` needs more than that,** and the steps are measured with it. It builds both revisions itself, from
`drivers.flags`, `app/cc.c`, `app/opt.c`, `tools/dev/pad.c` and the optimizer's flags, and knows eight hot functions by
name. So it learns with each step:

| Step | What the sweep learns |
| --- | --- |
| Mod 1 | `wf_bench --check-builds` builds two revisions and checks their placements, without timing them ([guide](commands/wavefront-timing.md)). In every step below it pairs the current revision with each fixed old one that exists by then: the last before Mod 2, the last before Mod 5 and the last before Mod 8 |
| Mod 2 | Old and new paths and program names |
| Mod 5 | Each revision is built by its own build description. One from before Mod 5 still uses `drivers.flags` |
| Mod 7 | It becomes a command of `buster-dev` |
| Mod 8 | The hot functions' old and new names, from the rename map |

**What Mod 5's build table also needs:** `wf_cc_glibc.allow` is checked against the whole program, since a single object
also lacks what its neighbours define. Sanitizer builds keep `BUSTER_WF_CHECK_LABELS=1` and the normal start, without
`-static` and `wf_cc_start`. The table has `wf_cxx_check` and the sanitizer build of `buster-cxx`, too. The engine for
C++ is a set of flags of its own, with `BUSTER_WF_CXX` and `BUSTER_WF_NO_BAKED_PREDEFS`.

## What proves it

### The same code

[`same-code`](commands/same-code.md) builds the shipped programs from two revisions and compares them on two levels:

| Level | Means | Asked of |
| --- | --- | --- |
| *File* | The executables are byte-identical | Mod 7 for `buster-ld`, and some [host](hosts.md#the-steps) and [target](targets.md#the-steps) steps |
| *Code* | The same functions in the same order, instruction for instruction. The same data: constants, tables, initial values, and what each relocation points to. A reference may move if it still points to the same thing. The same [view from outside](#seen-from-outside). Otherwise only the program's own name and `assert`'s text may differ | Mod 2, 3, 4, 5 and 8, but for `buster-ld` in Mod 3c, and some host steps |

- **Allowed differences stand in a file** that the tool reads: the function, the reason, and what removes the entry. An
  entry proves nothing about its function. Wherever one is used, another comparison has to cover that function.
- **Code that only moves can still cost up to 1%.** So the tool also reports each hot function whose place in its
  64-byte line or its page has changed. Then a full comparison runs, although every instruction is the same. The exit
  status says nothing about that, so its report has to be read even when it passes.
- **It sees the five shipped programs alone.** Code that only sanitizer builds, tools or tests have is covered by
  [the account of the definitions](modules.md#every-definition-is-accounted-for).

#### Seen from outside

**What an executable shows to the outside has to stay the same too,** because a split into modules can change how a
program starts or links without changing an instruction:

- the entry point, and the order of the functions that run at start and at exit (`.init_array`, `.fini_array`);
- each name that the loader or another file can see, exported, weak or undefined, with its binding, visibility and type,
  and what the program asks of the C library;
- the sizes of `.bss` and of thread-local storage, with its initial values;
- each section's flags and alignment, and each segment's permissions.

The names of all other functions and variables don't count, because the steps rename them and make them internal.

### Modules that stand alone

Mod 3, 4 and 5 move definitions from file to file. Each of them is done only when, for the modules that it makes:

1. **The shipped programs have the same *code*,** with no allowed difference (`same-code --strict`).
2. **Each module that has code compiles alone and has a test of its own.** The test is linked with only the modules that
   this one may use. For the uses against the order that [the table](modules.md#uses-against-the-order) lists, the test
   brings a stand-in. A program that links everything proves neither.
3. **The tool that moves definitions converts an open branch,** also one with changes inside a definition that moves.
   Its tests make the same change before the move and after it, and both have to give the same tree. Where a change
   can't be carried over, the tool stops and names the place.

### The same output

Whether the objects that Buster writes stay the same is shown by the parent's drivers and the new ones side by side, in
every step that promises it. Both compile each unit of all eight corpora at `-O0` and at `-O2`, in the same directory
with the same flags. Then each unit must have exactly one object from each side, with the same hash, or be refused by
both with the same message. A missing, an extra and a double object fail, and so does an empty corpus. Equal objects,
units that both refuse and differences are counted apart.

**The corpora have one definition,** which the timings and the checks of objects share: for each corpus its files, their
hash, the directory, defines, include paths and flags. A check that has a file less or another define proves something
else, and nobody sees it. What a check compiles besides is counted apart.

### The move

**Mod 2 has two parents.** *The unchanged parent* is the commit before the move. *The renamed parent* is the same commit
with the programs' new names in the few lines that hold one. That patch is written by hand, without the move's tool, and
stands in the pull request. All of this holds on the revision that merges:

1. **Nothing is left to move.** The tool finds nothing, and a second run changes nothing. A new file that no rule covers
   fails.
2. **The code is the renamed parent's,** in all five programs, with no allowed difference.
3. **The objects are the unchanged parent's,** [as above](#the-same-output).
4. **The other outputs are too:** `buster-cxx`'s tokens and declarations on its fixtures, and what is linked from the
   ten inputs of the linker's full comparison: by `buster-ld`, by `buster-ldc` alone with the daemon, and by
   `buster-ldc` through its fallback.
5. **All tests pass.** Each message that holds a program's name is compared as a whole by a test, so a length that is
   wrong in both builds of point 2 shows here.
6. **No hot function has moved.** If one has, a full comparison on the 9700X shows no loss against the unchanged parent.
7. **Build times** stand beside the unchanged parent's, and none is worse.

**All seven are shown for one pair of revisions:** the `main` that the candidate starts from, and the candidate. If
`main` moves before the merge, both parents are made anew and all seven are shown again. An older timing or build time
doesn't count.

- **A receipt** goes into the record and the pull request ([guide](commands/receipt.md)): the base commit, the candidate's
  tree, the toolchain, the hashes of each executable that was compared or timed and of the corpora, and each result.
  Every report names the base and the tree that it saw, and all have to name the same. `receipt check` reads the reports
  again and compares them with a list of its own, so one that is missing is noticed.
- **The queue enforces it.** The candidate's commit has the lines `Measured-Base`, `Measured-Tree` and
  `Measured-Receipt`. The queue refuses a candidate that starts from another commit or has another tree, also if only the
  base differs, one whose receipt isn't good, and one whose run has skipped a check. If another pull request got in
  first, this one drops out and repeats.
- **What needs these lines** is a pull request that moves code: one that changes `restructure.map`, the map that the tool
  works from, or from Mod 4 on one that brings one of its [lists of definitions](commands/receipt.md#when-its-needed) into
  force. So it is every one of Mod 2, 4, 5 and 8, also a step that only renames. Mod 3 touches few files and needs none.
- **It happens in a quiet hour.** On December 24 no pull request merged between 01:00 and 05:00 UTC.

### A full comparison on the 9700X

It is this, in holds of under two minutes:

| Changed | What is timed |
| --- | --- |
| `buster-cc` | `wf_bench --sweep` with all eight corpora: `sqlite3`, `shell`, `lua33`, `musl1336`, `ctest220`, `raddbg`, `radbin` and `lnk`. Its default has only the first two. Four holds |
| `buster-opt` | The same eight at `-O2`, with `BUSTER_SWEEP_DRIVER=buster-opt`. About 20 holds, estimated |
| `buster-ld` | `wf_bench --linker` ([guide](commands/linker-comparison.md)): ten inputs, on the default lanes and on one, at all four 16-byte places of its code and constants, with a control that does identical work. **When a change can touch incremental links,** as in Mod 3 and 4 or anywhere in the daemon, memory or threads, its relinks count too: their time, and whether each edit is patched or linked in full as before |

**It counts only if its placements differ in fact.** In [#6103](https://github.com/buster14a/buster/pull/6103) three
paddings left a hot function at one place in its page. `wf_bench --check-placements` fails on that, for the compiler,
the optimizer and the linker, and `--line-places N` asks for a number of places in the 64-byte line too. Every record
keeps the addresses.

### Which builds are tested

| | Modules build | One-file build |
| --- | --- | --- |
| Develop | Every change | – |
| Release | Once, at the end of Mod 4 and Mod 5 | Every change: it ships |
| ASan with UBSan, MSan, TSan | Every change in the queue | Once, at the end of Mod 4 and Mod 5. It is too slow for every run |
| `check-call-graph` | Once, at the end of Mod 4 and Mod 5 | Every change |

Each of these runs the whole inventory that applies to it.

### Build times

Clean Develop, clean Release and five edits are timed on the 9700X with one toolchain. **Each step is compared with its
own parent,** so that other people's changes don't count.

- **`wf_bench --build-times` does it** ([guide](commands/build.md#comparing-build-times)), with the C compiler's
  hand-written commands beside `build.sh` until Mod 5.
- **The edits are the same on both sides.** The command has each as a text of today's tree and what replaces it, and Mod
  2's map says where it goes later: a new declaration in `src/buster/base.h`, which compiler and linker share (later in
  `system.h`, which is precompiled, so nearly everything follows), one beside the arena's in `arena.h` (`lane.c` before Mod 3b),
  and a changed function in `import.c` and in `compiler/lower.c`.
- **Rounds of base, head, head, base,** and every other one the other way around. A round's ratio is head's two times over
  base's two. A build passes if the 95% interval of the rounds' mean ratio ends at +1% or below, in wall time and in CPU
  time, and is slower if it begins above that. Anything else gets five more rounds, up to 15. What is undecided then
  doesn't pass, and goes to the owner with its numbers.
- **Only the wall time of a clean build may stay undecided,** by the owner's decision of December 26. It scatters by 2% to 3%
  between two equal trees. Its CPU time then decides, and a wall time that is shown to be slower still fails.
- **The first rule was another one:** slower by more than the median noise of five rounds. It called two equal trees
  slower ([record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/build-times-baseline-6269-2026-12-25)).
  With twelve times in each comparison it would have done so in more than half of them.
- **Small losses that hide in each step's noise could still add up:** eleven of 0.5% make 5.6%. So there are two
  checkpoints, after Mod 5 and after Mod 10, each on one day with one toolchain. They time the current tree and the
  tree from just before Mod 2 on the same programs, and each step's commit beside its parent.

| A checkpoint finds | Then |
| --- | --- |
| No scenario slower, in wall time or CPU time | It passes |
| One slower because of the restructuring | It is fixed before the next step, or before the work closes |
| One slower because of other work | The owner gets a report by pull request and decides. The steps go on meanwhile |
| One slower, and nothing explains it | The evidence is kept, and the owner decides |

If the steps' pairs don't explain a difference, their commits are put onto the old tree, as far as they apply, and the
two are built side by side.

## Evidence

Builds, in CPU time on a container with 4 CPUs, clang 23.1.8:

| | |
| --- | ---: |
| Linker side today, 11 units, `-O3` | 137 s |
| Linker, toolkit and tests as one object, `-O3` | 64 s, one thread |
| The same with tests unoptimized / the linker alone | 43 s / 35 s |
| `buster-cc` / `buster-opt`, `-O3` | 27 s / 37 s |
| Everything but the optimizer as one object, `-O0 -g` | 10.5 s |
| Linker, toolkit and tests as one object, ASan and UBSan, `-O1` | 151 s, one thread |

- **For one file per program:** about 40% less work in all, optimization of the whole program, no linkage macros.
  **Against it:** one thread, a full recompile on every edit, too slow under sanitizers. Hence Release only by default.
- **The pragma changes nothing:** 1,531 functions of `buster-ld` give the same IR as `static` and under
  `internal_linkage`, apart from source positions. All four programs, made of [the modules' files](modules.md#the-trial)
  and built as above, have the same machine code as today.
- **No name collides** when the toolkit, its tests, the daemon and the `-O0` engine compile together. The optimizing
  engine is the same source built a second time, and C++'s a third time, so each stays an object of its own.

