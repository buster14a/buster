# build

Run commands and resolve source paths from the repository root. Follow the
[shared agent rules](../../AGENTS.md), including the 9700X lock and `cores`
requirements. [Command index](README.md).

## Module overview

The build is CMake's, with the Ninja Multi-Config generator: `CMakeLists.txt`
applies the description in `cmake/BusterSettings.cmake` (the sources, in link
order, and the flags each setting selects), `CMakePresets.json` names the
common trees, and Ninja schedules the work by its dependencies. `./build.sh` is
the convenient front end: it configures a tree when needed, builds, publishes
`build/compiler`, and keeps the print and experiment commands. Nothing else
lists the sources or the flags; CI and the inventory read them from
`./build.sh print-sources` and `print-compile-flags`.

Prerequisites: Linux/x86-64, Clang, CMake 3.25 or later (the presets' schema 6
and `find_program(NO_CACHE)`), Ninja 1.10 or later (Ninja Multi-Config; 1.12
and later start the longest compiles first from their log), Bash, `flock` and
the binutils `nm` and `readelf`. CI stages the official Clang 23.1.4, CMake
4.4.3 and Ninja 1.13.2 (`tools/ci/setup-build-tools.sh`, by SHA-256).

## Commands

```sh
./build.sh [build] [--config Debug|Release|Develop] [--target TARGET]... [--jobs N] [--verbose]
./build.sh test [--config Debug|Release|Develop] [--jobs N] [-- CTEST_ARGUMENT...]
./build.sh clean [--config Debug|Release|Develop | --all]
./build.sh configure
./build.sh print-sources | print-compile-flags [--config C] | print-sanitizer-flags | print-host-flags | print-output [--config C]
./build.sh check-call-graph [--config C] [--jobs N]
./build.sh lexer-variant [--config C] [--jobs N] NAME=SOURCE...
./build.sh lexer-variant-assembly NAME SOURCE OUTPUT.s
./build.sh shifts [--checker-placements] [--config C] [--jobs N] DIRECTORY SOURCE SHIFT...
```

- **build** (the default) builds Develop, the edit loop's configuration
  (the owner's default since #2559), unless `--config Release` or `--config
  Debug`, the executable unless `--target` names CMake targets, then publishes the
  configuration's executable, `build/cmake/VARIANT/CONFIG/compiler`, as
  `build/compiler` and its compile commands as `build/compile_commands.json`.
  **Every timing, benchmark and `perf` run measures Release**: build it with
  `./build.sh --config Release`. `shifts` and `lexer-variant`, which exist to
  measure, and a `BUSTER_PGO` tree, which has Release alone, default to
  Release; so do the CI jobs, which name `--config Release` wherever they
  build, print the compile flags or check the call graph.
- **test** builds and publishes as `build` does, then runs the tree's CTest
  tests for the configuration (below) without holding the tree's lock.
- **clean** removes this environment's tree; with `--config`, that
  configuration's objects and outputs in it, not those both share (the call
  graph's IR); with `--all`, every tree and the published files, once no
  build or clean is using a tree. Nothing else under `build/` (fixtures, `predefines.h`) is touched, and
  no ordinary build deletes anything.
- **configure** configures this environment's tree and builds nothing.
- **print-sources**, **print-compile-flags** and **print-sanitizer-flags** print
  NUL-delimited argv without configuring a tree (`cmake/BusterPrint.cmake`):
  the sources in link order; a unit's compile arguments but `-c`, the source
  and the output (`-g`, the flags with `-Isrc`, `-O3`, `BUSTER_BUILD_DEFINES`;
  Debug's with `--config Debug`); and a sanitizer build's optimization, debug
  information, sanitizer flags and link mode, or nothing (Develop's flags with
  `--config Develop`, its units' own: the mechanics of its parts, below, aside).
  **print-host-flags**
  prints the host target alone, `-march=$BUSTER_HOST_ARCH` or the explicit
  vector target's flags (below), which the inventory's commands that compile for
  the build's host pass to clang and to the compiler. Consumers read arrays
  rather than shell text. **print-output** prints the configuration's executable's
  path, built or not.
- **check-call-graph** captures each unit's LLVM IR in the tree
  (`call-graph-ir`) and checks the no-recursion rule with `BUSTER_COMPILER`,
  which the parallel runner sets, or else the configuration's built executable
  ([call-graph](call-graph.md)).
- **lexer-variant**, **lexer-variant-assembly** and **shifts** are the
  layout and lexer experiments below.

`--jobs` caps the compiles that run at once; by default one per core of the
CPUs the process may run on, read from `/sys` (the logical CPU count where it
doesn't say), since two compiles on one core's threads slow each other down,
the longest among them: on the 9700X before `main.c`'s homes, its 15 threads
compiling at once took 40.0 s and 331 s of CPU, and its 8 cores one compile
each, the longest first, 32.3 s and 233 s; with the homes, 25.3 s and 200 s
(#270). Under `cores`, that is the grant. From Ninja's log, the build reports
the number of units and source pieces compiled, the total build time and the
three longest compiles.

For per-step build timings and verbose Clang traces of units and IR partitions,
see [measuring build latency](profiling.md#build-latency-and-clang-passes).

## Configurations

One tree holds **Release**, **Debug** and **Develop**, in `CONFIG/`
subdirectories of their own; switching between them builds nothing that is up to
date. Release is for the product and every timing, Develop for edits and tests
(and the default), Debug for a debugger.

- **Release** is the production build, with the flags the build has always had:
  `-g` (none with `BUSTER_DEBUG_INFO=0`), the host target (`-march=$BUSTER_HOST_ARCH`), `-Isrc
  -fwrapv -funsigned-char -fno-strict-aliasing -Wall -Werror
  -fno-stack-protector`, the host Clang's stack-protector default and default
  triple as definitions, `-DBUSTER_EXECUTABLE_UNIT` (a unit of its own, such
  as `c_lexer_benchmark.c`, then calls the driver unit's Unicode names rather
  than compiling its own copy, which it has when compiled without it to be
  linked alone), `-Wno-unused-function -Wno-psabi` for a scalar host,
  the sanitizer and fuzzing flags, `-O3` (or the sanitizers' level), then
  `BUSTER_BUILD_DEFINES`. CMake's own defaults take no part: no `-DNDEBUG`
  (`assert` stays), no other optimization, no PIE, and `CFLAGS` and `LDFLAGS`,
  which CMake would read once and keep, are ignored as before.
  The policy applies before CMake enables C, including its compiler probes,
  for `build.sh`, direct CMake and presets. Cached or `-D` overrides of
  `CMAKE_C_FLAGS*` and `CMAKE_EXE_LINKER_FLAGS*` are also cleared; select the
  flags through the `BUSTER_*` settings below. Its checker's and backend's
  units generate their native code in parallel parts after the optimizer
  ([Parallel native generation](#parallel-native-generation)). With
  `BUSTER_RELEASE_PARTS=1` its `main.c` units are optimized in parts instead,
  as Develop's, for a short edit: a tree of its own, whose code measured
  outside the 9700X job's floor of the whole units' ([Release in
  parts](#release-in-parts), #2559).
- **Debug** is the same flags with `-O0 -g` in place of the debug information
  and optimization: the same language and aliasing contracts, host ISA,
  sanitizers and definitions, with every variable readable in a debugger.
  It compiles in a fraction of Release's time, and its tests run several times
  slower. The bake and the canary check run on it as on Release.
- **Develop** is Release's flags and optimization with DWARF 4 line tables
  (`-gdwarf-4 -gline-tables-only`, whatever `BUSTER_DEBUG_INFO` says) in place
  of `-g`, its `main.c` units optimized in parts ([Units in
  parts](#units-in-parts)), the tests' own functions unoptimized and the
  benchmark units left out ([Develop](#develop), #2559):
  the edit loop's configuration. Its executable runs the compile path about 1%
  to 2% slower than Release's, writes the same outputs, and has lines, not
  variables, for a debugger. The bake and the canary check run on it too.
  With `BUSTER_SELF_BUILT`, the units it names are the previous stage's,
  compiled by the compiler itself ([Self-built units](#self-built-units)).

The flags differ from a direct clang command only in the build's mechanics:
CMake's depfile options, `CMAKE_INTDIR`, a definition no source reads, the
include directory and the source as absolute paths,
`-fmacro-prefix-map=SOURCE_DIR/=`, which keeps `__FILE__` (assert's messages)
relative to the source directory, as it is when clang runs from there, and,
where the debug information is line tables alone (Develop, and a sanitizer
build's Release), [the code generator's variable-location
option](#line-tables-variable-locations). With
`BUSTER_DEBUG_INFO=0` the Release executable is the old `build.sh`'s byte for
byte (the CI configuration, checked at `x86-64`); with `-g`, its allocated
sections are, and only `.debug_str` and `.debug_line_str` (source paths) and
the build ID, a hash over the whole file, differ. Release in parts
(`BUSTER_RELEASE_PARTS=1`) is another executable.

### Line tables' variable locations

A compile whose debug information is line tables alone has no variables to
locate, yet LLVM's default variable-location pass, the instruction-referencing
LiveDebugValues, still analyzes every function's machine values: in a clean
x86-64 MSan build, its "Live DEBUG_VALUE analysis" took 188 s of the units'
and parts' 1,815 s of compiles (`-ftime-trace` on each compile, #2739), 17% of
a part of the checker's unit, whose instrumented functions are long. So
Develop and a sanitizer build's Release compile with `-mllvm
-experimental-debug-variable-locations=false` (`BUSTER_LINE_TABLES_CODEGEN` in
`cmake/BusterSettings.cmake`), units and parts' jobs alike: the older pass,
which has nothing to track either, takes none of that time, and the objects
are the same, byte for byte. A `-g` compile keeps LLVM's default, since the
two passes locate variables differently. It is a build option rather than a
flag of the code, as `-fmacro-prefix-map` is, so `print-compile-flags` leaves
it out (the correctness inventory hands those flags to the compiler's own
driver).

**Measured** in a 4-CPU container (Intel Xeon, 2.1 GHz) with CI's toolchain,
clean builds at `c471f32f`, before and after
([the record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/build-trace-2739-2026-11-14)):

| Build | Before | After | CPU time (Ninja's steps) |
| --- | ---: | ---: | ---: |
| x86-64 MSan Release, 4 jobs (a hosted row's product) | 450.3 s | 399.9 s | 1,737 → 1,582 s |
| native Develop, 4 jobs (`./build.sh`'s default) | 124.7 s | 125.8 s | 484 → 489 s |

Both executables' allocated sections are the same before and after, byte for
byte (the debug strings differ by the checkouts' directory names). The pass
costs what the instrumented code's long functions make it cost: an
uninstrumented Develop build gains nothing measurable.

## The toolchain

`build.sh` builds with CI's toolchain (#2628): the official LLVM release, CMake
and Ninja that `tools/ci/hosted-tools.lock` pins (LLVM 23.1.4, CMake 4.4.3,
Ninja 1.13.2), so that a session's executable is the product CI builds and
measures, and its build is faster: a Release build without debug information
took 54.9 s with the release's clang on the 9700X, and 69.5 s with the host's
23.1.1 ([buster-performance#482](https://github.com/buster14a/buster-performance/pull/482)).

- **Where `PATH`'s clang is the release's** (its `--version` names the
  release's commit), `build.sh` builds with `PATH`'s tools as they are: CI's
  setup steps (`setup-hosted.sh`, `setup-benchpress.sh`) put them first.
- **Elsewhere `tools/ci/session-toolchain.sh stage`** finds or stages them under
  `${XDG_CACHE_HOME:-~/.cache}/buster`, and `build.sh` puts its directories
  first on `PATH` for its own commands. On the 9700X that is the job's own tree,
  `benchpress-clang/DIGEST` with `build-tools/`, and the host's linkers, as the
  9700X job builds. Elsewhere it is the hosted rows' layout, `toolchain/KEY`
  (`install-hosted-tools.sh`: clang and LLVM's tools, CMake, Ninja, mold and
  wild), staged once from the verified inputs (`hosted-release.sh prepare`:
  the pinned GHCR mirror, then upstream, each file checked against the lock's
  SHA-256): 1.27 GB to download, 1.9 GB staged, 91 s in a cloud container.
  Staging needs `curl`, `zstd`, `tar`, `sha256sum` and `flock`, and the network
  once; afterwards a staged tree is used by its marker, about 30 ms a command.
- **`BUSTER_TOOLCHAIN=path`** builds with `PATH`'s tools as found, as
  `build.sh` did before: for a stand-in clang (the PGO refusals' workflow), an
  offline host with nothing staged, or another compiler on purpose.

The configure step names the toolchain it configures with, CI's or `PATH`'s,
and a tree configured with another clang starts afresh, as below: the first
build after the switch rebuilds the tree. `BUSTER_PGO`'s `llvm-profdata` is
the one beside clang or on `PATH`; the staged release leaves it out, so a
profile-guided build merges with `PATH`'s. The tools a session runs itself
(`clang` oracles, `llvm-*`) are still `PATH`'s; `PATH="$(bash
tools/ci/session-toolchain.sh stage):$PATH"` gives a shell CI's, and so
the presets ([Presets and CTest](#presets-and-ctest)), which configure with
`PATH`'s clang: with another first, they and `build.sh` start each other's
tree afresh. `build-regression` puts CI's first on its own `PATH` for that
reason, and checks the selection with a stand-in release in a cache of its own.

## Trees, settings and publication

`build.sh` keeps a tree per toolchain and variant, `build/cmake/VARIANT`: the
host ISA, then `-SANITIZER-ON` (the sanitizer and its optimization), `-fuzz`
and `-g0` (`BUSTER_DEBUG_INFO=0`, but in a sanitizer build, whose units have
line tables either way) where they apply, and `-lexer` for lexer variants:
`native`, `vector-g0`, `native-address-O3`, `native-address-O1-fuzz`. These change every unit's flags,
so each has its objects apart and switching between them rebuilds nothing.
`BUSTER_FUZZ_ENTRY` names no tree: it is a definition of `main.c`'s unit
alone, the driver that includes the entry, so switching it in a fuzzing tree
recompiles `main.c` and relinks, and every other unit's command stays the same
(#4616). `print-compile-flags` prints every unit's flags, without it.

It passes every setting to CMake explicitly, so unsetting an environment
variable restores the default rather than leaving a tree's cached value, and
configures only when the arguments, the tools and linkers `PATH` finds for it,
the files those linkers and an absolute `BUSTER_LINKER` resolve to (by path,
size and modification time, since CMake chooses a linker's flags by its
`--version`: a symlink retargeted from lld to GNU ld must not keep lld's,
#4212; not by device or inode, which differ where CI unpacks the same tools on
another runner, whose shards check a product's configuration against their
own) or the toolchain changed since it last did
(`build.sh.configuration` in the tree). A different `clang` (its path, its file or its version) starts the tree
afresh, since its objects and CMake's cache can't be reused; any other change
reconfigures in place, and Ninja reruns exactly the steps whose commands
changed: `BUSTER_BUILD_DEFINES` recompiles every unit, `BUSTER_LINKER` relinks
(and joins the split units' parts again where it changes whether the link merges
constants, below),
and `BUSTER_BAKE` reruns the post-link step alone. A tree that a preset
configured is reused when its clang is the one it records
(`buster-toolchain.txt`). CMake alone notices a compiler at another path, but
not another file or version at the same one: after such an upgrade, configure
a preset's tree with `cmake --fresh --preset NAME`, or build it with
`build.sh`. An interrupt or termination of `build.sh` stops the build it runs
(its own process group) at once.

| Variable | Default | Effect |
| --- | --- | --- |
| `BUSTER_HOST_ARCH` | `native` | `-march`: `znver5` for benchmark builds; `vector` is the explicit vector target, `-march=x86-64-v4` and host_isa.h's other features (`-maes -mgfni -mvaes -mavx512vbmi -mavx512vbmi2 -mavx512vpopcntdq -mavx512bitalg -mavx512vnni`; #2033, the hosted vector row's). Configuring fails for a target `host_isa.h` refuses, one without every AVX-512 feature it names (#2924): `x86-64`, the scalar baseline, is gone |
| `BUSTER_SYSROOT` | none | An absolute, immutable Linux/x86-64 build root for hosted measurement preparation; pins the target to `x86_64-unknown-linux-gnu` and supplies headers and link inputs to target compiles, configuration probes and links |
| `BUSTER_GCC_TOOLCHAIN` | the sysroot's `usr` | GCC prefix inside `BUSTER_SYSROOT`, with `lib/gcc`; requires a sysroot and prevents selecting the preparation host's GCC startfiles and libraries |
| `BUSTER_DEVELOP_SOURCE_PIECES` | `1` | Compile the checker and backend in [separate source pieces](#develop-source-pieces) when Develop uses the parallel codegen tools. `0` restores the whole-unit front ends |
| `BUSTER_DEBUG_INFO` | `1` | `0` leaves `-g` out of Release, a fifth of its build time; Develop keeps its line tables |
| `BUSTER_LINKER` | `auto` | `auto` (wild, then mold, then clang's; for a static link lld, then mold, then clang's), `system`, `wild`, `mold`, `lld`, `bfd` or a path; lld links at `-O0` |
| `BUSTER_BUILD_DEFINES` | none | whitespace-separated arguments every unit's compile adds |
| `BUSTER_SANITIZER` | `none` | `address` (with UBSan and bounds), `undefined`, `thread`, `memory`; `thread`, `memory` and fuzzing builds link a PIE, the others link at a fixed address |
| `BUSTER_SANITIZER_OPTIMIZATION` | `3` | a sanitizer build's Release optimization, `1` to `3` |
| `BUSTER_FUZZ_AVAILABLE` | `0` | `1` adds libFuzzer and `--fuzz`, with AddressSanitizer unless a sanitizer is given |
| `BUSTER_FUZZ_ENTRY` | `fuzz.c` | the fuzzing entry's C file, with `BUSTER_FUZZ_AVAILABLE=1` alone; `main.c`'s definition, not every unit's |
| `BUSTER_BAKE` | `1` | `0` leaves the tables to be built when the executable runs |
| `BUSTER_OMIT_BENCHMARKS` | `0` | `1` leaves the benchmark units a sanitizer tree leaves out of every configuration's executable, in an uninstrumented tree too: a `-nobench` tree, for builds that run none of their commands (the hosted rows'; [below](#develop)). A sanitizer tree is the same either way; `BUSTER_PGO` refuses it |
| `BUSTER_PGO` | `0` | `1` builds Release with a profile of the compiler's own compiles (below): a `-pgo` tree, Release alone |
| `BUSTER_PGO_TRAIN` | none | with `BUSTER_PGO=1`, a bash script that trains the profile in place of those compiles |
| `BUSTER_PGO_CORPUS` | none | with `BUSTER_PGO=1`, the frozen corpus `tools/ci/fetch-corpus.sh` writes, whose `sqlite3.c` trains the tape path's own profile (below) |
| `BUSTER_TOOLCHAIN` | `ci` | `build.sh`'s alone: `ci` builds with CI's clang, CMake and Ninja ([The toolchain](#the-toolchain)), staged once where `PATH` hasn't them; `path` with `PATH`'s as found |
| `BUSTER_PARALLEL_CODEGEN` | `auto` | CHECKER's and BACKEND's Release native code (a sanitizer build's too), and Develop's `main.c` units, in parallel parts (below): `auto` where the tools are, `1` requires them, `0` never |
| `BUSTER_RELEASE_PARTS` | `0` | `1` builds Release's `main.c` units in parts before the optimizer, as Develop's, for a short edit with Release's optimization: a `-parts` tree, outside the 9700X job's floor ([Release in parts](#release-in-parts)) |
| `BUSTER_SELF_BUILT` | none | `tests`, or units' file names: Develop compiles them with the previous stage, at Tier 1 ([Self-built units](#self-built-units), #2630); Release and Debug stay clang's |
| `BUSTER_SELF_COMPILER` | the tree's Release executable | `BUSTER_SELF_BUILT`'s previous stage, an absolute path; never the Develop executable the build makes |

An empty value is the default, but for `BUSTER_DEBUG_INFO` and `BUSTER_LINKER`,
which reject it; the incompatible combinations fail as they always have
(fuzzing with ThreadSanitizer). With CMake directly, they are cache variables of the same
names.

For hosted Zen 5 preparation, set `BUSTER_HOST_ARCH=znver5`,
`BUSTER_SYSROOT=/absolute/verified/root` and `BUSTER_BAKE=0`. The root must carry
the selected GCC installation and the Linux headers and static runtime used by
the link. Configuration refuses required startup objects or libraries that are
missing or resolve outside it. The caller verifies the root's complete contents
and keeps them immutable; the build settings alone are not a content signature.
Its flags and root are recorded in the configuration, and a root has a separate
build tree. Ordinary builds without a root retain their existing flags.

Target code, including custom native-code parts and placement links, uses the
private root. The LLVM splitters run on the preparation machine and keep its
ordinary host flags. CMake's root-specific compiler probes compile and archive
without needing a dynamic runtime. PGO and self-built units are rejected with
this option because their preparation executes target compilers. An unbaked
product still needs its bounded bake and sanity checks on a qualified CPU
before it is measured; it is not equivalent to a baked production executable.
`bash tests/ci/zen5-sysroot.sh` checks the root contract with a tiny real ELF and
the generated build graph, without running a target executable. On the hosted
Debian/Ubuntu producer, add `--packages` to also snapshot its package-owned
headers and archives, check a real static libc/libm/libgcc link for host fallback,
and configure the repository with that snapshot.

`build/compiler` is a hard link to the configuration's executable (a copy where
the file system has none): the same file, so a benchmark through it starts
exactly as through the tree's path, renamed into place only after the build
succeeded, and only when it is another file. Publications wait for each other
(`build/.publish.lock`), as do builds and cleans of one tree
(`build/cmake/VARIANT.lock`); every command on a tree holds
`build/.trees.lock` shared while it holds the tree's, and `clean --all` waits
for it exclusively, so it removes no tree a build is using. Each command takes
these locks in that order, the trees', the tree's, then the publication's, so
none waits for another that waits for it. An interrupted, failed or partial
build publishes nothing, and an unchanged one nothing again. CI runs the configuration's own path (`print-output`, exported
as `BUSTER_COMPILER`) and checks that `build/compiler` is that file. Ninja
Multi-Config's `compile_commands.json` has every unit once per configuration;
`build/compile_commands.json` has the published configuration's alone, which
editors and static analyzers read (Develop's after a plain `./build.sh`). Ninja
keeps that filtered database in `CONFIG/compile_commands.json`, rebuilding it
when CMake regenerates the multi-config database, its filter changes, or the
cached file is missing. Unchanged builds and source edits reuse it. Publication
compares it with the published database under the publication lock and stages a
copy only when the contents differ or the published file is missing. Unchanged
builds and source edits therefore write no temporary database. A needed copy is
completed before replacing the published compiler, so a failed build or staging
copy leaves both published files intact even when a new cached database exists.

## Targets and outputs

In `build/cmake/VARIANT/` (a preset's tree is the same):

- `buster_UNIT`, an object library per source, defined in the compile order
  (`BUSTER_COMPILE_ORDER`, the longest first by their times on the 9700X, which
  is the order a clean build starts them in; Ninja 1.12 and later then order
  them from their logged times), and `compiler_link`, which links their objects
  in the sources' order into `CONFIG/compiler.link`: the same executable as one
  clang command for all of them. A new source goes in `BUSTER_SOURCES` and where
  its time puts it in the order; configuring fails for one the order doesn't
  name.
- `compiler` (built by default): `CONFIG/compiler`, the post-link step's output
  (`cmake/BusterPostLink.cmake`), which bakes the tables and checks the canary.
  The step writes a new file and renames it into place, removing the old one
  first, so that a failed step leaves no executable there.
- `compiler_compile_commands`, when `CMAKE_EXPORT_COMPILE_COMMANDS` is enabled:
  `CONFIG/compile_commands.json`, the configuration's filtered database. The
  `compiler` target depends on it; direct CMake builds with export disabled
  need no compilation database.
- `call-graph-ir` and `check-call-graph`: `call-graph/NAME.ll`, the units' IR,
  one capture for both configurations, and the check by `CONFIG/compiler`.
- `shifts`, with `BUSTER_SHIFTS`: `CONFIG/shifts/compiler-SHIFT`.
- In Develop (and Release in parts): `CONFIG/parts/UNIT/`, each `main.c`
  unit's parts (`partN.bc`, `partN.o`) and their join (`native.o`); in Release
  otherwise, `Release/codegen/UNIT/`, the two longest units' native parts; and
  `Develop/develop/absent.o`, the stand-ins for the benchmark units Develop
  leaves out.

The executable is linked at a fixed address (`-no-pie`), from the same code: as
a PIE, its pointer tables' 366,684 relative relocations made every start take 8
to 13 ms of page faults, which `link-foreign` and the tests pay per process
(#86). The sanitizers' builds are PIEs.

It is also linked statically (`-static`, #652): the dynamic loader took 8% to
12% of a small compile's task-clock on the 9700X. The sanitizers' PIEs, a
fuzzing build (libFuzzer's runtime needs C++'s shared libraries) stay dynamic,
and so does a link by
wild: wild 0.10.0's static executables fault in glibc's `__ctype_init`, at
their first TLS access, against Ubuntu's glibc, so a static build's `auto`
linker is lld, then mold (or clang's default without either), and an explicit
`BUSTER_LINKER=wild` links dynamically. lld links at `-O0`, which keeps each
object's strings in its order rather than merging the objects' in their hashes'
order: a compile's comparisons of its options against their names then read a
few pages of the pool, which took 7% to 14% off a small compile from a cold
start on the 9700X, for 1.8 MB more of the executable. The configure step's status line
says which (`static: TRUE`), and the units see it as `BUSTER_HOST_STATIC`. A static executable's `dlsym(RTLD_DEFAULT, ...)`
finds nothing, so the host functions that the interpreter's programs and the
tests' libm oracles name come from `test_libm.c`'s table there and nothing else:
a `dlopen`ed library would bring a C library of its own, whose `tmpfile`'s
`FILE` this one's `fclose` can't free. Nothing can be preloaded into it either:
the tests that count a command's threads read the count its lanes write at exit
to the file `BUSTER_TEST_THREADS` names (`lane_threads_report`), which a
dynamic executable's preloaded counter of `pthread_create` must match. Its start doesn't register its
`.eh_frame` with libgcc's unwinder, as `crtbeginT.o` would where glibc's
`pthread_exit` links the unwinder in: libgcc 13 and later sort every FDE at
that registration, 1.16 million instructions of an empty file's 1.41 million.
The link wraps `__register_frame_info` and `__deregister_frame_info` into
`main.c`'s functions that do nothing (`--wrap`), libgcc finds the frames
through `_dl_find_object` instead, as in a dynamic executable, and `test-lanes`
checks that `backtrace` walks them. The compiler needs no libm either way
(`host_math.h`); a dynamic link takes it only as needed.

The post-link step has each executable write itself with the backend's tables
built (`bake-tables`, `baked.c`, #590): the state that `x86_encoder_initialize`,
`x86_semantics_initialize`, `x86_zen5_initialize`, `tier0_initialize`,
`unwind_initialize`, `tier1_select_initialize`,
`check_lower_runtime_names_initialize` (the lowering's runtime functions' names'
lengths and hashes, #442), `check_asm_index_initialize` (the asm matcher's
index of every form, #2532), `builtin_intrinsic_table_initialize` (the
intrinsic catalogue's exact table, #2654), `x86_disassembler_initialize` (the
disassembler's decoder and formatter tables, #3451) and
`assembly_forms_initialize` (what each form prints as assembly, #4277) write is
in a section of its own (`buster_baked`:
`BUSTER_BAKED` for state main.c's units share, `BUSTER_BAKED_UNIT` for a
module's statics, baked in the checker's unit, the C driver's), so a compile
starts with them built; the file's build ID is recomputed over the baked
bytes. Where lld's start order script placed the section in a segment of its
own (["The executable in huge pages"](#the-executable-in-huge-pages)), the
bake also makes that segment read-only (`bake_seal`, #2886): a compile only
reads the tables, and every other command makes their pages writable as it
starts (`main_baked_writable`, `main.c`), since tests and benchmarks build
them again or reset them. A new table those initializers write goes there too: the bake fails
the build when they write anything outside it, including when its own
tracking arrays fill. A TSan or MSan PIE runs the prospective executable at a
different load address. That process checks the loaded table bytes against the
file, rebuilds them twice and verifies the build ID before publication. The build starts the verifier independently of the baker.
When their load addresses coincide, it tries up to 32 independent starts in total, then uses the cold
executable. A mismatched table, incomplete initialization or stale build ID fails immediately. Fuzzing builds and
`BUSTER_BAKE=0` also initialize their tables at startup. `test-baked-tables`
checks either kind and fails when the section is missing (the compile-time guide's "Baked
tables"). The stack-protector policy is pinned (#916): `-fno-stack-protector`,
and the step fails an executable whose objects reference `__stack_chk_fail`,
which the toolchain's configured default would have added back (in the
objects, since a static link's libc.a defines and calls it itself).

`BUSTER_DEBUG_INFO=0` builds without `-g`, which took a fifth of the build's
time; CI builds so, since nothing there reads it (clang's code then differs in
a few functions' stack slots). The checker's unit takes longest: `check` and
the default driver, `test-checker`, and its other commands each reach the whole
compiler, and before the homes a unit for any one of them took 84 to 88% of its
time (clang 18, locally).

### Unity test dependencies

**Regression programs are runtime data** (#2053, #3629): a suite's ordinary inputs,
expected outputs and case list live under `tests/`, which the tests read when
they run, so that editing a case or adding one compiles, links and bakes
nothing. A new ordinary regression program goes there, not into a C string.
The checker's suites are its shared source fixtures, `tests/checker/sources/`,
and thirteen test files' own tables beside them ([the checker
guide](checker.md#runtime-fixtures)); Tier 1's mask IR is `tests/tier1/masks/`
and the IR parser's canonical, invalid, overflow, reachability and diagnostic
fixtures live under `tests/ir/`. The warning driver reads its case inventories
and source bytes under `tests/driver/warnings/`; specialized driver programs
and their frozen expectations live under `tests/driver/programs/`. Named-UCN
preprocessor cases and their diagnostic goldens are under
`tests/preprocessor/named-ucns/`.
C keeps what isn't data: independent oracles, generated inputs, guarded
memory and the checks themselves. Nothing under `tests/` is a build input:
no generated C array, `#include` or `#embed` brings it back.

The checker, checker driver, preprocessor, IR parser and mask commands accept
`--fixtures DIR`. The selected root supplies inputs, catalogs and recorded
expectations, including the checker and preprocessor digest tables. An absolute
root works from another working directory. Catalogs reject malformed metadata,
duplicate identities, missing inputs, orphan files and empty inventories.
Special structural checks require their named cases; they do not freeze a
catalog's total. `tools/ci/runtime-fixtures.c`, run by the correctness inventory,
tests these contracts against an already built compiler using private copies
of the data. A fixture edit or added ordinary case must leave Ninja with no
compile, link or table-bake work; editing a runner still rebuilds its owner.
The hosted producer checks those build dependencies synchronously before
packing its product or starting runtime suites, using the focused mode below.

The eleven `main.c` units share the compiler interfaces and the fixtures
used across test families. Production bodies are limited to their consumers,
as described below. Independent test files are included only by the unit
that runs them, with the same guard around their command branches. This avoids
parsing those tests in the other ten units during a clean build, and Ninja's
depfiles keep their edits local: for example, `c_check_builtin_bits_test.c`
rebuilds only `main_unit_check_builtins.c`, `profile_test.c` only `main.c`,
`c_files_test.c` only `main_unit_frontend.c`, and `tier1_wide_test.c` only
`main_unit_backend.c`, followed by the link and post-link checks.

The checker keeps `c_checker_test.c` shared for its value and stream comparison
helpers, while its private fixtures, test routines and nested test files are
compiled only by `main_unit_checker.c`. Editing `c_check_program_test.c`,
`c_check_generic_test.c`, `c_check_attribute_test.c`, or the program tests'
nested `c_check_program_amx_test.c` therefore rebuilds that unit alone. Editing
the checker driver suite `c_checker_driver_test.c` or the debug test
`c_check_debug_tier1_parameters_test.c` also rebuilds only that unit. Editing
the shared `c_checker_test.c` root rebuilds the checker semantic consumers
pinned in the ownership table. Unrelated units no longer include that root;
a configured fuzz DRIVER retains its helpers.

The backend similarly owns the private IR, interpreter, optimizer and Tier 1
fixtures. Edits to nested files such as `ir_simd_model_test.c`,
`interpreter_wide_test.c`, `ir_optimize_simd_test.c`, `tier1_call_probe_test.c`
and `tier1_address_coalesce_test.c` rebuild only `main_unit_backend.c`.
The optimizer roots `ir_optimize_test.c` and `ir_optimize_text_test.c`, including
their nested if-conversion and verified-pass fixtures, also belong to BACKEND.
`__builtin_convertvector`'s row producer, `c_check_program_vector_convert.c`, is
shared the same way: the checker reaches it through
`c_check_program_vector_builtins.c`, and BACKEND includes it beside
`c_check_program_vectors.c` and `c_check_program_x86.c` so that the IR decoder's
conversion tests (#1840) check the real producer. Production pass includes retain their positions within the units that consume
them, so narrowing the test roots does not reorder emitted code. Source
preparation and the BURS/selection helpers serve BACKEND and CHECKER. The
production IR and code-generation families are also guarded for their actual
consumers; their exact owner sets are pinned in the build regression. Narrow
semantic references retain production unused-function checking without emitting
code in units that omit the associated fixture callers.

The backend also owns the private Tier 0 fixtures, their nested tests and vector
baseline, the mask tests and the streaming tests and benchmark. Editing those
files rebuilds only `main_unit_backend.c`. `tier0_test_same_code` and its unwind
consumer belong to that same unit, so the entire `tier0_test.c` root is private,
as is the harness it shares with the IR's and Tier 1's tests,
`typed_stream_interpret_test.c` (#5003).
Production `typed_stream_generate.c` and `streaming.c` follow the code-generation
consumer guards rather than making unrelated units parse their bodies.

Nonstandard support names follow the same rule. The differential command's
`differential.c` belongs to BACKEND. `test_tool.c` keeps probing helpers for
DRIVER, TYPES, X86, FRONTEND, LINK and BACKEND, while `test_tool_test.c` belongs
to DRIVER. `test_process.c` keeps the CPU-limit and capture-file helpers shared;
its process-worker functions and `test_process_test.c` belong to FRONTEND.
Standalone inclusion of either support root retains its complete self-tests.

The frontend owns the private preprocessor, parser, GNU, bindings and lowering
fixtures and their fixture-consuming commands. Edits to
`preprocessor_fuzz_generate.c`, `c_preprocessor_directives_test.c`,
`c_predefines_test.c`, `c_gnu_test.c`, `c_parser_bindings_test.c` or the nested
`x86_target_policy_test.c` rebuild only `main_unit_frontend.c`.
`c_preprocessor_history_test.c` is included by the frontend and checker units:
the checker shares its diagnostic scratch-location normalization, while the
frontend alone includes its private tests. The shared helper spans in
`c_preprocessor_test.c`, `c_preprocessor_oracle.c` and `c_parser_test.c` stay at
their original positions, so editing those roots still rebuilds all eleven
units, as does editing the production `c_parser_bindings.c` or
`c_builtin_intrinsic_catalog.c`. The intrinsic catalog keeps its first inclusion
position in every unit, including those that omit the feature tests. On vector
hosts, editing it also rebuilds the standalone `c_checker_benchmark.c`, which
includes the catalog itself.

The executable unit owns the private foreign input fixtures and the benchmark
commands that use them. Editing `foreign_unwind_runtime_test.c`,
the nested `foreign_driver_symbols_test.c`, `foreign_strings_output_test.c`
or the directly included `foreign_gc_benchmark.c` rebuilds only
`main_unit_executable.c`. The checker shares helpers that read and write ELF files
and link test programs in `foreign_test.c`; their definitions stay at their original positions,
and editing that root rebuilds exactly the checker and executable units. The
production `foreign_link.c` and `foreign_unwind.c` remain shared by all eleven
main units.

The frontend roots with internal guards, `foreign_test.c`, `tier0_test.c` and
`tier1_select_source_benchmark.c` also preserve standalone preprocessing. Without
`main.c`'s unity-unit definitions, their guards keep the complete source. The
correctness inventory preprocesses `main.c` (with `-DBUSTER_COMPLETE_DRIVER=1`)
and every `*_benchmark.c` as independent inputs and compares them with Clang. The build regression also preprocesses the
guarded roots directly, checking that their private entry points remain in the
output.

The remaining independent diagnostic, dataflow, SSA, allocation, builtin-lowering,
frame, unwind, intrinsic, measurement and source-benchmark fixtures follow the
same rule. In particular, the allocator's nested `tier1_allocate_test_cases.c`
and the scheduler's `tier1_schedule_fixture.c` belong to BACKEND; the lowering
inventory belongs to CHECKER; and the driver owns the process measurements and
SQLite harness. The row-source header is shared by DRIVER and CHECKER alone.
The benchmark counter utilities have exactly BACKEND and CHECKER as consumers;
the debug benchmark keeps only its clock available to BACKEND beside its LINK
owner. Intrinsic object-reading helpers remain available to the checker's AMX
fixtures and X86. Standalone benchmark translation units retain their own
includes and dependency sets.

The type fixtures keep table allocation available to TYPES, FRONTEND, BACKEND
and CHECKER, with the generated-world helpers restricted to TYPES and CHECKER.
Their private type tests, including the deferred and lookup suites, belong to
TYPES. The ABI root similarly shares only its generated-world builder with
CHECKER; `calling_convention_test_limits.h` supplies its three contract bounds
to the backend without including that fixture root. Integer builtin oracles
serve TYPES and CHECK_BUILTINS; environment jobs serve FRONTEND and CHECKER.
Lane topology helpers serve DRIVER, CHECKER and EXECUTABLE, while the VM helpers
serve DRIVER and CHECKER alone. Private bodies retain complete standalone
preprocessing.

X86 owns the encoder and intrinsic fixtures, with their printing, generation
and object-reading helpers retained for other families. The branch-sizing
root shares its process runner with DRIVER. The semantics root deliberately
keeps six `used` globals in every unity object at their original positions;
its form names also serve BACKEND, and only DRIVER reads the fixture bodies.
The lexer and Tier 0 roots now belong wholly to DRIVER and BACKEND respectively.
The BURS and source-corpus helper roots have exactly BACKEND and CHECKER as
consumers. The c-testsuite command's fixtures belong to DRIVER; BACKEND shares
only its process/file helpers for the SSA source tests.

ELF fixtures use the same boundaries. LINK owns private object/DWARF/import
and binding checks; EXECUTABLE owns executable, symbol and snapshot checks;
DYNAMIC owns its PIE, library, bounds and static-link suites. Their small
constructors, readers, runners and shared inputs remain at their original
positions, with individual helper guards matching their actual consumers.
The linker, import and binding roots have LINK, DYNAMIC and EXECUTABLE as
consumers; the debug native helpers have LINK and BACKEND; snapshot's patching
helpers also serve CHECKER. The shared object-view declarations and helpers in
`object_writer_test.c` remain available to the production symbol reader.
All owning commands and their emitted code stay in the same units, and the
importer's five assertion coordinates are preserved.

The test commands, their owning units and compiler optimization flags stay the
same. The checker's common helpers retain their callers; the driver's
`oracle_cache_test.c` is private. Narrow semantic references keep production
helpers checked in units that omit their fixture callers and emit no code.
Check every unit with scalar and vector flags
after changing these guards; the build regression harness checks representative
private-test edits against their exact owning units and keeps shared helper and
production dependencies explicit.

### Production parsing and implementation dependencies

`c_parser.c` holds the parser's shared types, declarations and small helpers;
`c_parser_impl.c` holds its private data and function bodies. Only FRONTEND
includes those bodies in the unity build. Other units call the same frontend
entry points through ordinary external declarations. Standalone inclusion of
`c_parser.c` keeps the complete implementation, including the vector parser
benchmark. An implementation edit therefore rebuilds FRONTEND alone on a scalar
host, and FRONTEND plus `c_parser_benchmark.c` on a vector host. Shared interface
edits still rebuild their consumers.

The preprocessor follows the same interface/body boundary. Shared state,
declarations, feature tables and reader helpers remain in `c_preprocessor.c`;
`c_preprocessor_impl.c` holds the private bodies, private tables and generated
predefines. `c_preprocessor_history.c` keeps the shared history reader and
diagnostic declarations; `c_preprocessor_history_impl.c` holds history writers
and diagnostic rendering. The literal evaluator in `c_preprocessor_literal.c`
is included through the private implementation. Ordinary unity builds read
these private files only in FRONTEND and keep the same externally emitted entry
points there. Standalone preprocessor, parser and files benchmarks keep the
complete source through the shared interface.

`executable.c` retains the writer's public types and declaration, section names,
hash helpers and unwind/debug readers. `executable_impl.c` contains layout,
patching, file output and the original `executable_write` body. DYNAMIC remains
the externally emitted writer's home; EXECUTABLE also reads the private bodies
for its direct tests, retaining the existing entry-point linkage. Other unity
units read the shared interface. The standalone executable, snapshot and link
benchmarks retain the complete implementation.

Source checking and code-generation dependencies are guarded separately.
CHECKER owns the source reader, graph checking, whole-program checking and
source lowering. BACKEND calls its existing `ir_source_prepare` entry through
a declaration, retaining the shared status, vector/x86 rows and frame verifier
needed by its own commands. CHECKER and BACKEND both read the code-generation
families; DRIVER retains only its existing shared IR counter and baked BURS
table definitions. CHECK_BUILTINS keeps semantic actions, constant helpers and
comparisons without the source reader or code-generation families. These
boundaries keep command homes, section placement and optimization settings
unchanged.
`BUSTER_COMPLETE_DRIVER`, which `main.c` defines, is DRIVER with the rest of
the compiler as well: the source, checker and code-generation families and the
private preprocessor and executable bodies, the closure `main.c` read before
these boundaries. A `BUSTER_FUZZ_AVAILABLE=1` build selects it, so both the
default callback and a `BUSTER_FUZZ_ENTRY` override keep their existing module
access; ordinary builds do not acquire that additional owner. The self-tests and
9700X benchmarks whose input is `main.c` (`tools/ci/correctness.tests` and
`9700x.yml`) pass `-DBUSTER_COMPLETE_DRIVER=1`, so that they still check, compile
and measure the whole compiler without changing any production object: with
`-march=native`, `main.c` preprocesses to 25.76 MB with it and 12.02 MB without
(25.75 MB before the boundaries). Pass it when running those commands by hand
too. The build regression checks that it keeps a definition from each block
that the ordinary driver leaves out, on both hosts.

The x86 target-form row enums, initializers and per-row policy assertions are
also parsed only by their data owner or a standalone consumer. Other units use
complete array declarations with two explicit bounds. The owner recomputes
those bounds from the canonical rows and asserts equality, so adding or removing
a row requires updating the interface deliberately. Editing row contents rebuilds
FRONTEND and `tier1_model_measure.c`, plus `tier1_select_benchmark.c` on a vector
host; changing a shared bound correctly rebuilds the readers too.

The ownership-only check pins production paths to their exact named unity
consumers, including configured fuzz access. The full build regression also
checks incremental fanout, including standalone consumers, and rejects both
kinds of target row-count drift. A new dependency cannot silently undo these
boundaries.

The [2026-11-10 validation packet](https://github.com/buster14a/buster-performance/tree/5223db00aaf609229db2d7911d70d1404bb1e774/docs/measurements/build-owner-boundaries-2026-11-10)
compares this ownership pass with merged revision `39506e86`. It reduces the
eleven unity units' preprocessed input by 43.7% for scalar and 44.0% for vector
builds. Actual Ninja plans for private preprocessor edits shrink from eleven
compilations to one on scalar, or fourteen to four on vector; private writer
edits shrink from eleven to two or fourteen to five. Shared-interface positive
controls retain their original consumers. All 86 Release objects and both
complete baked compiler executables are byte-identical to the baseline.
The packet includes the exact input manifest, candidate patch, dependency
captures and validation receipts. These are structural-work measurements;
approved Ryzen 7 9700X elapsed-time qualification remains pending.

The earlier parser/target-row [validation packet](https://github.com/buster14a/buster-performance/tree/f29dc2c6616fb0530a2b21b1555507da79f7ba25/docs/measurements/build-production-codegen-2026-11-09)
records the before/after dependencies, the parser definition and object
preservation checks, and the optional parallel-codegen contract and runtime
results below. That packet reduced ordinary unity expansion by about 35 MB
(10.6%) in each host configuration. Its elapsed-time observations are
development diagnostics; approved-host build and runtime measurements are still
required before changing the experimental mode's default.

### Preventing dependency growth

Give new test, inline benchmark and measurement C files the `*_test.c`,
`*_benchmark.c` and `*_measure.c` suffixes; name test headers/fragments
`*_test.h`/`*_test.inc`. Keep their includes and command
branches inside their owning unit's guard. If another family needs a helper,
share the narrow helper span and keep private fixtures and nested includes
guarded. A root that is also preprocessed as a standalone input must keep its
complete source when `BUSTER_UNIT` is undefined.

The build regression's `--ownership-only [COMPILER]` mode reads all active
repository paths in the selected compiler's Ninja graph: each unit's record is
that of the object the configuration's link takes, its object library's
compile or, for a unit `BUSTER_SELF_BUILT` names, the previous stage's
(`Develop/self/NAME.c.o`, [Self-built units](#self-built-units)). Test/benchmark/measure
names, fixture names and explicit nonstandard roots seed a literal quoted-include
closure. Every active descendant is checked regardless of suffix, extension or
directory, including headers, `.inc` files and generated fixture data. The
default is exactly one unity owner. A shared root never exempts a new child or
prefix. Any `tests/` path in those unity dependency records fails even with
one owner: runtime data must not enter the compiler through an include or
embedding. Important nonstandard paths also assert the command's exact owner.
Production implementation boundaries have separate exact path/owner rows even
when their filenames do not identify fixtures. A boundary may name several
consumers; missing, added or substituted owners all fail. Configuration-specific
access must come from the selected build's settings, not from the dependency
record being checked.

Shared exceptions name exact paths, explicit owner sets and a reason; even the
current eleven-unit set is explicit, so adding a unit cannot silently widen it.
Remove obsolete exceptions. Production implementations/data reached through
fixtures have their own exact rows, rather than an allowance for descendants.
The two scalar host headers have separate, exact configuration-scoped rows.
Do not add private fixtures to the exception table merely to pass the check.

Shared fixture/support roots also pin a small lexical fingerprint of their
shared declaration headers, aggregate members, include directives and macro
names with their owner masks. Unit-private islands do not contribute. Unknown
host predicates conservatively include both branches, so scalar CI protects
vector-only shared growth too. New unguarded functions, data declarations,
headers or widened helper guards therefore require review even inside an
already-approved root. Guard private additions for their owner; update the
reported fingerprint only after reviewing a justified shared change. This is
not a C semantic analysis: function bodies, data initializers and macro
replacement bodies still need review for private fixture growth. Macro-computed
include paths need an explicit assertion if literal closure cannot discover
them. Keep includes literal where practical.

When splitting a production implementation, preserve its original definitions,
entry-point linkage and standalone access. Register the private file and its
private descendants in the ownership assertions, check the complete edit plan,
and update `tools/ci/changes.c` so runtime consumers keep their benchmark
selection. Its standalone benchmark traversal follows literal
`#include "buster/..."` paths; use that spelling for new implementation
includes, including nested implementation files. Compile the ordinary scalar
and vector consumers and any configured fuzz DRIVER after changing the guards.

After building the selected configuration, run the check directly with:

```sh
cc -std=c17 -O2 -Wall -Wextra -Werror -o /tmp/buster-build-regression tools/ci/build_regression.c
/tmp/buster-build-regression --ownership-only "$(./build.sh print-output --config Release)"
```

Pass the Debug or Develop output path to check that configuration. The
preprocessing stamp records the shared include graph for a Develop source-piece
unit. The check requires a complete graph and an up-to-date build. Each unity
record must be VALID, have its declared number of dependencies and contain its
own source. Missing, duplicate, stale or wrong-configuration records fail.
It also preprocesses internally guarded roots without a unity selector.
It reads one dependency snapshot and does not
rebuild the compiler. The ordinary correctness inventory runs it against its
own compiler, including on source-only PRs that do not trigger the separate
build-regression workflow. Representative edit-plan checks remain in the full
build regression to verify Ninja's actual invalidation behavior.

`--runtime-fixtures-only [COMPILER]` first runs those ownership checks, then
temporarily edits a runtime source, expected-output file and catalog, and adds
a source/expected pair with its catalog row. After each edit, both Ninja's dry
run and a real invocation must report no work; Ninja's command log and the
compiler's inode, size and modification time must stay unchanged. The positive
control edits the IR parser's C runner and requires a dry-run plan for BACKEND
alone, followed by the link and bake, including configurations that generate
the unit's native code in parts. That positive control builds nothing. The
check restores every original byte and access/modification timestamp and
removes its added files, including on ordinary failures and handled interrupts.
It finally requires a clean graph again.

Run this mutating mode on an **exclusive, already built checkout**:

```sh
/tmp/buster-build-regression --runtime-fixtures-only "$(./build.sh print-output --config Release)"
```

`tools/ci/hosted-product.sh ownership` runs it synchronously after the inventory's
read-only ownership heading, before `pack` or any parallel correctness suites.
Its complete log is retained in the product's ownership record. A failed check
removes any earlier pass, so that product cannot be packed. The ordinary
correctness inventory keeps its ownership heading read-only. The full build
regression runs the fixture dependency probes after its own clean Release build.

The [cleanup inventory](../build-dependency-cleanup.md) records completed packets,
necessary sharing, remaining production boundaries and validation limits.

## Presets and CTest

`CMakePresets.json` has the configure presets `native` and `znver5`, whose
trees are `build.sh`'s `build/cmake/native` and `znver5` (the `x86-64` preset
went with the scalar host, #2924); the build and test presets `debug`,
`release` and `develop` (native), `znver5-debug`,
`znver5-release` and `znver5-develop`; the test presets `debug-build`,
`release-build` and `develop-build`, the `build` label alone; and the workflow
presets `debug`, `release` and `develop`, which configure, build and run those:

```sh
cmake --preset native
cmake --build --preset release
ctest --preset release-build
cmake --workflow --preset debug
```

A direct build doesn't publish `build/compiler`; its executable is
`build/cmake/native/Release/compiler`. Keep `CMakeUserPresets.json`, which git
ignores, for presets of your own.

CTest's tests run the configuration's own executable: `build` (`baked-tables`,
`parallel-runner`) checks what the build made and needs nothing else;
`correctness` runs the whole inventory, `tools/ci/correctness.tests`, through
that executable's parallel runner, which gives each command the executable as
`BUSTER_COMPILER`, and the tree's settings to the commands' own `./build.sh`
calls. The inventory needs CI's tools and frozen inputs ([CI](../ci.md)) and
every core, so it runs alone. `./build.sh test --config Debug -- -L build`
runs the first label in Debug.

## Units in parts

A clean build waits for its longest unit, and an edit for one clang process: a
unit's front end and `-O3` pipeline, serial, whatever the edit (the checker's
unit's took 56.6 s on the 9700X). So Develop, and Release with
`BUSTER_RELEASE_PARTS=1`, compile each `main.c` unit only up to LLVM's
optimizer and optimize it in parts, at once, so that a clean build spreads the
work over the jobs and an edit repeats only the parts it changed (#2559; [A
faster stage 1 build](../stage1-build-design.md) is the design, with the
measurements that sized it). Release otherwise optimizes its units whole and
generates the two longest units' native code in parts ([Parallel native
generation](#parallel-native-generation)).

```text
UNIT.c --clang, no LLVM pass--> UNIT bitcode --presplit--> part0.bc ... partN.bc, the data part
partK.bc --clang -x ir -O3--> partK.o      (a job a part, rerun only when its bitcode changed)
part*.o --join--> native.o --link--> CONFIG/compiler.link --bake--> CONFIG/compiler
```

1. The unit compiles with the configuration's flags and `-Xclang
   -disable-llvm-passes -emit-llvm`, keeping its depfile and its compile
   database record.
2. `tools/codegen/presplit.c` (`Partitioning UNIT's IR before the optimizer`)
   deals its functions into parts (`BUSTER_PARTITIONS` in
   `cmake/BusterCodegen.cmake`: 48 for the checker's unit, 32 for the
   backend's, 16 for the front end's, 8 for each other one) and a part of the
   unit's shared global variables, and writes a part only when its bytes
   changed. It parses the module once and forks a child per part, as many at
   once as the CPUs it may use and the available memory allow.
3. A job a part (`Optimizing and generating UNIT's part K`) runs clang's `-O3`
   pipeline and code generator on it, with the unit's `-march` and the
   configuration's debug information.
4. `cmake/BusterCodegenMerge.cmake` (`Combining UNIT's parts`) joins them in
   order with a relocatable link and makes local again everything the unit
   didn't export, before the ordinary final link. It fails when any of the
   unit's local names (the split's `locals.txt`) is still undefined. The link
   discards what no live code refers to (`codegen-tools/unreferenced`,
   `tools/codegen/unreferenced.c`): a local function another part names keeps
   its alias, and so its body in its own part, even where every part inlined
   it or folded its calls away, which the whole unit's optimizer drops. The
   tool follows the parts' relocations from every allocated section but the
   local functions' and the data the code generator named for one object
   (`.rodata.NAME`, a function's jump tables), and the link discards the
   sections it doesn't reach, with their unwind entries and their debug
   information's addresses (0, as `--gc-sections` leaves): 170 sections,
   115 KB, in the checker's unit (`tier1_select_cover_munch`, 65 KB, whose
   one call folds away after inlining).

Each unit's parts start once its own split is done: with CMake 3.27 and later
these commands take `DEPENDS_EXPLICIT_ONLY`, without which CMake makes a
command the link uses wait for every unit's object. The Debug configuration
compiles every unit whole.

The splitter's rules, each for a measured reason (the file's first comment has
them in full; `--report` prints a plan's parts, files and largest functions):

- **A function's part comes from its file and the names around it**, not from
  a count of what came before. Each file's functions, in source order, are cut
  at the functions whose name's hash is 0 modulo 24, and dealt over a run of
  parts of the file's own by their place in the file, as many parts as the file
  holds of half a part's mean size. An appended function changes one part; an
  edit that moves a file's lines changes that file's parts.
- **A static function that one function alone calls goes with its caller**,
  where the caller can inline it, so that it still can: not into an `optnone`
  caller.
- **A part reads the bodies it may inline**: those small enough that its code
  calls and another part defines, every `always_inline` one, and the C library
  headers' inline ones (`putchar`, `bsearch`, which the optimizer also makes
  calls to), `available_externally` and without their line numbers. Without
  them the compiler was 29% slower.
- **A part reads the constants it refers to**, and the constants those name (a
  table's strings, for `strlen` to fold), and a static variable more than one
  part uses lives once, in the data part. A local function another part calls
  keeps its local name where it is defined, and a hidden alias,
  `NAME.buster_split`, names it for the others.
- **Nothing in a part names the rest of the unit**: string literals and
  numbered statics are named by their contents, inline assembly loses its
  `!srcloc`, and struct types lose their names (`struct.anon.N`).
- **A function whose inline assembly has text stays in part 0**, with the
  module's own assembly, and no other part reads its body: its text can define
  a label another function's names.
- **The same input gives the same parts**, whatever the jobs: a rebuilt
  executable is the one a clean build of the same sources makes.

**Release's parts decide as the whole unit's optimizer does, as far as the
parts can** (step 5 of the design, its gate the 9700X job's whole measure;
[Release in parts](#release-in-parts) below). Its options
(`BUSTER_RELEASE_SPLIT_OPTIONS`) add:

- **The whole module's constant arguments** (`--constant-arguments`): a
  child process runs SROA and interprocedural constant propagation on the
  whole unit, and a static function's argument that every call passes as the
  same constant becomes that constant in the function, before the split. A
  part's own propagation doesn't see every call of a function other parts
  call: without it the parts' `mode_register_is_valid` was 70 to 90 costlier
  to the inliner than the whole unit's and stayed outlined in
  `instruction_is_valid`. Running the whole simplification before the split
  instead, and again in each part, reshaped code the whole unit's pipeline
  shapes once (`benchmark-environments` ran 2.7% slower).
- **The whole unit's argument promotion** (`--promote-arguments`): the same
  child inlines the `always_inline` bodies and runs argument promotion, and
  each static function whose parameters that rewrites gets the same in the
  unit before the split: its `always_inline` callees inlined, SROA, and
  LLVM's argument promotion over the module, which rewrites those functions
  and the calls to them (296 in the checker's unit). A part promotes a
  function only when it sees its every call: the parts kept
  `check_action_operand_value`'s 96-byte operand, which the whole unit
  passes in two vector registers, in memory, where its loads waited on the
  caller's narrower stores (`benchmark-check-units` ran 0.72% slower, the
  checker on musl's source 1.85%). A local copy in each part that calls such
  a function let the parts promote it too, but left 20 copies of that one
  outlined, each its callers' own, and the checker's and the backend's
  sources ran up to 12% more instruction cache misses.
- **A part reads bodies by what SROA leaves of them** (`--simplified-size`):
  up to 200 instructions, and up to 2.5 times that for vector code, as LLVM's
  inliner raises its threshold for it (`asm_word_registers_vector`, 721
  unoptimized instructions, inlines into the register cache).
- **The whole unit's last-call inlining** (`--keep-statics`): a static
  function that is only ever called goes to the parts that read it as a local
  copy, not through its alias (an alias is a use, which stops the inliner
  inlining the last call to a static function); a body that calls a static
  function called once isn't read elsewhere; and a part's copy of a static
  function that the whole module calls more often gets a phantom caller, an
  `available_externally` and `optnone` function the optimizer drops after the
  inliner, so that the part doesn't inline it as the last call where the whole
  unit doesn't (`arena_reserve_small` into `scratch_begin` made that too big to
  inline into the assembler's layout and emission).
- **Copies in two parts or more only where they pay** (`--copy-limit 40`):
  a function the whole module calls once, an `always_inline` one, or one of
  up to 40 instructions as SROA leaves it with the `always_inline` bodies it
  calls; a larger one goes `available_externally`, through its alias. Each
  part's inliner leaves its own copy outlined where it doesn't inline it: the
  checker's unit held `arena_commit` 46 times and `arena_reserve_policy` 33,
  1.2 MB more code than the whole unit, and its sources ran 15% to 27% more
  instruction cache misses than the whole build's. An `always_inline`
  function's copies inline at every call and go: limited, they kept the
  owner's body, through its alias, dead (99 bodies, 342 KB of the checker's
  unit: `tier1_select_candidates` 57 KB, `tier1_allocate_body` 30 KB).
  Weighed without the `always_inline` body it calls, `tier1_allocate_impl`
  measured 7 and stayed outlined, 22 KB, in three parts. The checker's
  unit, 11.35 MB of code whole, was 12.50 MB in parts without the limit,
  12.09 MB with it, and is 11.49 MB with these and the join's discards
  (above).
- **A benchmark's own file reads the bodies it calls**, whatever their size
  (`--benchmark-bodies`): a benchmark measures its kernel inlined into its
  loop, as the whole unit compiles it.

**Debug information.** Develop's units have DWARF 4 line tables, which record
no file's checksum. Release's `-g` is DWARF 5's, which records each file's
MD5 in every part that mentions the file, so that an edit of a file
recompiles every part that has code from it. Without debug information
(`BUSTER_DEBUG_INFO=0`), a unit of Release in parts compiles with line tables
for the plan, and the parts are written without them (`--strip-debug`).

`BUSTER_PARALLEL_CODEGEN` is `auto` by default: the build splits the units
wherever its flags allow and the tools are there, and otherwise says why in the
configure step's `parallel native generation` line and compiles the units
whole (its `units in parts` line says which, and whether Release's are). `1`
requires the parts, failing the configuration without them; `0` never uses
them. Fuzzing, PGO, an explicit host runtime, `BUSTER_BUILD_DEFINES` and lexer
variants keep the single compile; a sanitizer build's Develop compiles every
unit whole, and `BUSTER_RELEASE_PARTS=1` refuses all of these. The tools, beside the
configured Clang or on `PATH`, at its version: `llvm-config` with LLVM's C API
headers and library (the splitters are built in the tree, at
`codegen-tools/presplit` and `codegen-tools/split`, with the flags it gives),
`clang++`, `llvm-nm`, `llvm-objcopy`, `llvm-readobj` and `ld.lld`. LLVM's
libraries link shared where `llvm-config` finds them, else static, as the
official release's archives do in CI, hosted and on the 9700X. A system
library `llvm-config` names by a path the host lacks links by its name
instead: the release names Ubuntu's `/usr/lib/x86_64-linux-gnu/libzstd.a`, and
the 9700X, an Arch host, links `-lzstd`; a host with zstd's runtime library
alone, no development file (`libzstd.so` or `.a`), as a session's container can
be, links the runtime file by its path, `libzstd.so.1` (#2628: without it, CI's
toolchain there turned the parts off). The final link still uses any supported
`BUSTER_LINKER`.

An unrelated edit reuses every part's object. A change to a unit compiles its
bitcode and splits it again, but parts whose bytes didn't change keep their
timestamps, so Ninja repeats only the changed parts' jobs. Failed splitting,
compilation or symbol restoration stops the graph before a replacement
executable can be published. Diagnostics produced only when compiling inline
assembly remain fatal under `-Werror`, but report the inline assembly without
the original C file and line.

`build-regression --parallel-codegen-only` exercises the join's helpers on two
translation units with identically named private functions, data and TLS,
distinct hidden public entries, and shared strong and weak external references
(the fixture splits them after the optimizer, as Release does). It checks
runtime isolation across threads, the source compilation database, unchanged
and source-only edits, one-part private data edits, missing pieces,
deterministic regeneration, late assembly warnings and failed-stage recovery,
and the join's discards on two parts as presplit leaves them. It also checks
the mapping of `llvm-config`'s system libraries (`cmake -P`): hosted runners
have the release's paths, so only the 9700X's build maps one. The full build
regression also builds the compiler with `BUSTER_RELEASE_PARTS=1` once, checks
that Release split the checker's unit into its 48 parts and placed the start's
functions first, and runs its baking checks; Develop's checks are
[below](#develop).

### Release in parts

`BUSTER_RELEASE_PARTS=1` builds Release's `main.c` units in parts with the
options above, in a tree of its own (`build/cmake/VARIANT-parts`), for an edit
loop with Release's optimization: on the 9700X, by the host's clang with eight
jobs, an edit of `c_check_input.c` rebuilt in 33.1 s against 63.6 s with `-g`
and in 18.2 s against 50.6 s without, and a clean build took 68.1 s against
73.7 s (53.4 s against 57.3 s). It isn't the default, and no timing or
benchmark uses it: the 9700X job's whole measure, every benchmark over its
placements, put 11 of its 69 benchmarks outside their floors of the whole
units' on 2026-11-15 ([the
record](https://github.com/buster14a/buster-performance/tree/e9ad4b3e8/docs/measurements/release-in-parts-renewed-2559-2026-11-14)).
Four of them run more instructions (`benchmark-tier1-code-certificate` +1.39%
user cycles, +0.70% instructions; `sqlite-c-tier1`, `ir-source`, `sqlite-c`)
and `ir-lowering` +1.00% runs as many in other code: what the whole unit's
inliner decides only after inlining, a part can't see (a call site that is
cold in the part and not in the whole unit loses the last-call bonus, a
cost of 525 against the whole unit's 520 at a threshold of 525, a caller that
dies only once inlined, a body too large to read that a loop's call site
inlines). The other six are layout and noise. Its outputs were the whole
units' for all 69 commands, and an undone edit rebuilds the clean build's
executable.

## Develop source pieces

Develop divides `main_unit_checker.c` and `main_unit_backend.c` into eight
source pieces each (#2627). `tools/codegen/source_pieces.c` assigns function
bodies to pieces by their definition file. It hashes the file's path relative to
`src/` using FNV-1a (32-bit) and takes the upper byte modulo eight. To add a
file, include it in its existing unity unit. The filename chooses its piece
automatically, and file size and include order leave the assignment stable.

Clang preprocesses the unity input once with its usual macros, include order
and configuration flags. Every piece sees the same declarations, global
initializers and inline definitions. Ordinary function bodies go to their
owning piece. Write functions in the project's usual declarator style with a
named function and a balanced braced body. Definitions with `inline`,
`always_inline` or `no_builtin` are shared. File-scope assembly is kept in
piece zero to preserve the staging of `.text.buster_checker`.

Ninja tracks the preprocessor's include dependencies. When a body edit keeps
the shared declarations and source lines the same, just its owning piece's
front end runs. A declaration change, inline body change or change to shared
source locations can rebuild several pieces. Develop's compile database still
names the original unity input for these units.

Each piece uses the existing LLVM splitter and optimizer. Shared variables and
inline functions keep one address across the unit. The joins restore the
unit's original linkage before the final link. Release, Debug and sanitizer
builds use whole-unit front ends, including Release with `BUSTER_RELEASE_PARTS=1`.
Units named by `BUSTER_SELF_BUILT` use the previous stage in Develop.

## Parallel native generation

A clean build waits for its longest unit: on the 9700X, `main_unit_checker.c`
took 99.6 s of a 100.3 s build at `fa6254e0`, with the other units done long
before. More than half of a unit's compile is native code generation after the
O3 IR pipeline: 57.3 of 112.5 s for the checker and 37.9 of 75.5 s for the
backend (`-ftime-trace`, locally), single-threaded in one Clang process. So the
Release configuration, unless its units are in parts (`BUSTER_RELEASE_PARTS=1`,
above), generates those two units' native code in parallel parts (#2058), and
a sanitizer build's Release does too ([below](#in-sanitizer-builds)):

1. The unit compiles C through the ordinary O3 pipeline to LLVM bitcode
   (`-emit-llvm` in Release alone), keeping its depfile and its compilation
   database record. Clang's bitcode keeps the module's use-list order.
2. `tools/codegen/split.c` (`Partitioning UNIT's optimized IR`) writes eight
   parts of contiguous function ranges in module order, the costliest (by
   instruction count) as cheap as the alignment rule below allows, and a ninth
   with the unit's global variables: one per job of `build.sh`'s default, a
   physical core (fourteen, one per hardware thread of the 9700X, ran in two
   waves there: 74.0 s for a clean build against 73.1 s).
3. A Clang backend job per part (`Generating UNIT's native part N`) compiles
   it with the unit's `-march`, debug information (a sanitizer build's flags
   among them, its `-fPIE`) and O3 code generation, the IR optimizer disabled.
4. The join is the units in parts' (above), without its discards: these parts
   hold what the whole unit's optimizer kept.

The executable's code is the single object's: every function at the same
address with the same instructions, but where the start's order puts the
functions small compiles run first in `.text.buster_checker` ([The start's
code order](#the-starts-code-order)), which moves them and what follows them
in that section, each with the same instructions. The split keeps what the
code generator saw. A function another part refers to stays local where it is defined, so its
jumps relax as before (a near tail call's two-byte `jmp`); a hidden alias,
`NAME.buster_split`, names it for the other parts. A code part reads strong
constants' initializers `available_externally`, so a string's bytes still fold
into immediate stores; every local global such an initializer names is a
hidden external one, since folding a pointer out of a table can name it too. A
local definition another part owns and this one doesn't use is an ordinary
external declaration, which emits no symbol: as a hidden one it would be an
undefined hidden symbol, which lld ignores and GNU ld refuses. The module's inline assembly, which places
`.text.buster_checker`, stays in the first part. A part starts, in each text
section (`.text`, a named section, a cold function's `.text.unlikely.`), at a
function of the greatest alignment it holds there, so that the relocatable
link adds no padding. The bitcode the parts are written as keeps its use-list
order: `split_bitcode.cpp` holds the calls to LLVM's C++ API that its C API
lacks (that writer, and erasing an alias). The merge clears the parts' allocated `SHF_MERGE` flags first: a
relocatable link merges those sections, which the final link at `-O0` copies
whole from the single object (the checker's parts lost 27,904 bytes of
duplicate constants that way). A final link that merges them itself, every
linker but lld at `-O0` (a sanitizer build's dynamic link by wild), merges the
single object's with the other units', so there the parts keep the flags: the
join reads `-DMERGES`, set where `-Wl,-O0` isn't. Read-only data keeps its order and each item's
alignment, but a part's `.rodata` takes its greatest item's alignment (64), so
items after a part boundary can move by less than that: 256 bytes in all for
the two units (768 with fourteen parts), with `.eh_frame` 16 bytes longer. Between a part's last function
and the next part's first, the linker's padding is `int3` where the assembler's
was `nop`; neither is executed.

On the 9700X, against the same tree compiled whole (#2056's merged head
`cd920bf1`), a clean build took 72.8 s against 100.3 s, and editing `main.c`,
`c_check_input.c` or `tier0.c` rebuilt in 69.0, 62.7 and 66.0 s against 96.2,
90.5 and 93.0 s (medians of 3). CPU time rose about 11%: every part reads the
module's declarations again. The produced compilers ran a `-c` of `sqlite3.c`
and a `-fsyntax-only` of the checker's unit within ±0.33% of each other, as
noise. The [record](https://github.com/buster14a/buster-performance/tree/dc6be30185f2c22b8944f24a02c092760b96cf7a/docs/measurements/build-parallel-native-2026-11-10)
has the runs, scripts and the comparison of the two executables' code.

An unrelated edit reuses both units' native objects. A change to a split unit
compiles its bitcode and splits it again, but parts whose bytes didn't change
keep their timestamps, so Ninja repeats only the changed parts' code generation
(a mutable global's initializer changes the data part alone); a comment-only
edit that leaves the optimized IR unchanged generates nothing.

The parts are made after the optimizer, so a unit's `-O3` pipeline is still one
serial job. Release in parts (`BUSTER_RELEASE_PARTS=1`, [above](#release-in-parts))
moves the split in front of the optimizer, as Develop's; by default Release
keeps this one, as the design's step 5 failed its gate on the 9700X twice
([A faster stage 1 build](../stage1-build-design.md#step-5-renewed), #2559).


### In sanitizer builds

A sanitizer build (`BUSTER_SANITIZER=address|undefined|thread|memory`) splits
its Release units the same way, after the optimizer, which instruments them
(#2639): its checker unit's single compile was the whole build's wall time, and
its CI rows build it once per candidate. Splitting before the optimizer would
instrument the parts apart, after inlining across them was lost.

What a sanitizer adds to the module goes with the part that emits it:

- **The module constructors.** `llvm.used` and the constructor and destructor
  arrays keep their entries in the part that emits the function they name, so
  that the constructor keeps its retained section (`.text.msan.module_ctor`,
  `"axR"`) and AddressSanitizer's its comdat with its `.init_array.1` entry.
  The split refuses arrays whose entries a part order would reorder, or whose
  key another part emits.
- **AddressSanitizer's globals.** Each instrumented global is in a comdat of its
  own, with its descriptor in `asan_globals` and a private alias the
  descriptor names: the data part keeps all three, no declaration keeps a
  comdat, and a code part drops the aliases (the split fails for one it still
  refers to).
- **The comdat flags.** `llvm-objcopy`, which the join runs to clear the merge
  flags and to localize names, also clears `GRP_COMDAT` on every group whose
  signature is local, as the module constructor's is. The join's last step,
  `codegen-tools/comdat` (`tools/codegen/comdat.c`), sets it again on the groups
  the parts had as comdats: without it the executable ran each split unit's
  AddressSanitizer constructor beside the first unit's.

`build-regression --parallel-codegen-only` builds and runs the codegen fixture
under AddressSanitizer and MemorySanitizer and checks that the joined objects
keep the comdat constructor (one in the executable) and the retained one. A
sanitizer tree's Develop units still compile whole (below). `BUSTER_DEBUG_INFO`
changes no sanitizer build: its units have line tables either way, in the same
tree.

**Measured** on the 9700X, clean builds at `-O3` with the host's clang 23.1.1,
whole against in parts ([the record](https://github.com/buster14a/buster-performance/tree/b6b0666ca131c5ab26cec4b085878d8fcd7e0b54/docs/measurements/sanitizer-build-parts-2639-2026-11-13)):

| Shape | Build | Whole | In parts |
| --- | --- | ---: | ---: |
| 8 cores, 8 jobs | native MSan | 346.5 s | 188.7 s |
| | native ASan | 282.7 s | 199.6 s |
| | native TSan | 117.4 s | 81.5 s |
| 2 cores of 2 threads, 4 jobs (a hosted runner's, as CI builds there) | x86-64 MSan | 314.8 s | 258.2 s |
| | vector ASan | 365.3 s | 367.1 s |
| the same, 2 jobs (`build.sh`'s default there) | x86-64 MSan | 312.7 s | 324.5 s |
| 4 cores, 4 jobs | x86-64 MSan | 266.9 s | 186.5 s |

The checker's unit took 345.7 s whole under MSan, 318 s of it compiled alone:
the front end 6.8 s, the optimizer 86.5 s (the MSan pass 2.0 s) and code
generation 224.6 s, which the parts divide; its bitcode compile, 130.5 s in the
build, is now the critical path. The parts add 5% to 13% of user time, which a
build bound by its work pays: 2 jobs on 2 cores, and the vector ASan build,
whose benchmark units are 29% of its work. The executables are the whole
builds' function for function, every function at one offset from where it was
(the joined parts' merged constants move `.rodata`'s end by 50 to 66 KB), with
the same instructions but for the padding between parts and, in the
fixed-address ASan executable, the moved data's addresses.


#### The plan of a sanitizer build's parts

A sanitizer build's critical path is its checker unit's chain: the bitcode
compile, the split, the longest part and the join. On the 9700X at
`2ebfe68`, with 8 jobs, MSan's took 101 + 11.4 + 37.3 s, ASan's
130 + 9.5 + 20.0 s and TSan's 52.5 + 3.6 + 8.2 s, while the builds' work
would fit in 105, 83 and 36 s. The split plans a sanitizer build's parts for
the longest one, with two options Release's doesn't take (#2639,
`BusterCodegen.cmake`):

- **`--codegen-costs`** weighs each function by the code generator's measured
  cost, `split_codegen_cost`, in place of its instruction count. An
  instruction's time grows with its function's size: on the 9700X it takes
  0.011 to 0.015 ms in functions of 300 to 1,000 instructions and 0.031 to
  0.036 ms in those over 30,000. Each definition adds about 60 instructions'
  worth, and an optnone function's instructions cost 13% to 22% of the others'.
  The cost is a function's instructions, their square over 50,000 and 60 (a
  quarter of its instructions and 60 under optnone). It was fit to every
  function's code-generation time in the three sanitizers' checker parts
  (`-ftime-trace`, with each part's other time).
- **`--padded-starts`** lets a part start at any function. Release's plan
  starts each part at a function of the greatest alignment it holds, so that
  the relocatable link adds no padding. The IR's fifteen `aligned(64)`
  functions (`ir_check_rows` and the optimizer's hot ones) then forced a
  boundary at the first of them, leaving one part a sixth of the others' work.
  The link now pads such a part's start to its alignment, at most 63 bytes.
  The functions after it move by that much, with the same instructions. A
  function that aligns a block beyond its own alignment can pad it
  differently: with an earlier plan, one in the MSan executable came out 16
  bytes shorter.

The split also deletes the other parts' bodies a block at a time
(`split_delete_blocks`), as `llvm::Function::deleteBody` does, instead of
replacing each instruction's uses. It writes the same parts with 7% less CPU
time: 26.3 to 27.2 s against 28.4 to 29.2 s for the MSan checker's split.

**Measured** on the 9700X, clean builds, `--config Release`, 8 jobs, CI's
toolchain, main `2ebfe68` against the change
([the record](https://github.com/buster14a/buster-performance/tree/bd14eb6d009aa2a173dc97857cd7aab2008fa58a/docs/measurements/sanitizer-parts-plan-2639-2026-11-14)):

| Build | Main | Change | Longest checker part, main | Change |
| --- | ---: | ---: | ---: | ---: |
| native MSan | 151.3, 149.3 s | 143.8, 143.5 s | 37.3, 36.2 s | 30.8, 30.8 s |
| native ASan | 162.9, 161.7 s | 157.0, 157.5 s | 20.0, 19.8 s | 17.5, 17.7 s |
| native TSan | 65.3, 65.3 s | 64.4 s | 8.2, 8.2 s | 7.7 s |

Planned by the measured times themselves, the longest parts would take 28.1,
14.9 and 7.0 s, and the alignment rule costs the change's plans 3.5, 1.5 and
1.0 s. Two of ASan's 5 s are its bitcode compile, 2 s quicker in those two
builds with the same command. Each executable has main's functions in main's
order, with the same sizes. Release's split, with neither option, writes the
same parts, and its executable is the same bytes as main's. User time stays
within 1%: the parts hold the same functions, so a hosted runner's build,
bound by its work on 4 CPUs, gains little.

## Develop

The edit loop's configuration, and `./build.sh`'s default since 2026-11-13 (#2559;
[A faster stage 1 build](../stage1-build-design.md) is its design, with the
measurements that sized it); time and benchmark Release, never Develop. Its
`main.c` units are in parts ([Units in parts](#units-in-parts)), with options
for the shortest edit rather than Release in parts' code:

- **A part reads fewer bodies**: those of at most 100 unoptimized instructions
  (`--import 100`), without Release in parts' constant arguments, argument
  promotion, last-call copies or benchmarks' bodies, for less optimizer work a
  part.
- **The tests' own functions are `optnone` and `noinline`** (`--tests-optnone`),
  as #681's pragma has the checker's: a function whose file's name has `_test_`,
  `_test.`, `_tests.`, `test_` or `fuzz` in it. No source changes, and no
  optimizer time on the tests; their commands run a few percent slower.
- **DWARF 4 line tables** (`-gdwarf-4 -gline-tables-only`, whatever
  `BUSTER_DEBUG_INFO` says), which record no file's checksum, so that an edit
  of a file recompiles only the parts its edit changed.

**The benchmark units are built on demand**: Develop's executable leaves out
the 28 `*_benchmark.c` units that `BUSTER_DEVELOP_ON_DEMAND`
(`cmake/BusterSettings.cmake`) names, whose only entry is a benchmark command's
`run_*` function and that no test runs: the correctness inventory runs none of
them. Their object
libraries have no source in Develop, so Develop's executable doesn't wait for
them, and `cmake/BusterDevelopAbsent.cmake` writes `Develop/develop/absent.o`
from their sources, a stand-in for each `run_*` entry, which says that the
command is Release's and Debug's and fails. `test-preprocessor`'s location
option runs `benchmark-preprocessor` and takes that stand-in's refusal as it
takes a scalar build's: `c_preprocessor_benchmark.c` was Develop's longest
compile (7.4 s of a 27.5 s clean build on the 9700X), and the unit an edit of
the preprocessor waited for (#2624). `floors_benchmark.c` also holds
`test-floors-input`'s tests and stays, as do `tier1_model_measure.c` and the
two test units. A test that comes to run another benchmark command needs its
unit taken off the list, or to accept the stand-in where Release covers it.

**A sanitizer tree leaves them out of every configuration** (#2639), local and
hosted alike: `BUSTER_SANITIZER=address|thread|memory` (and the fuzzing builds,
which are ASan's) leaves out the units `BUSTER_SANITIZER_ON_DEMAND` names, which
are Develop's but `c_lexer_benchmark.c`: every vector item runs `benchmark-lexer`
as its evidence that its CPU runs the vector kernels, in the sanitizer
configurations too. Their stand-ins say that the command is in the builds
without a sanitizer. No correctness command runs the others, and on a hosted
runner's shape (4 jobs) they were 29% of a vector or native sanitizer build's
unit time, 387.4 of 1,324.0 s ([buster-performance#492](https://github.com/buster14a/buster-performance/pull/492)); in a
portable `x86-64` build, whose benchmarks compile to their scalar refusal, 1%.
`test-preprocessor`'s location option takes the sanitizer stand-in's refusal as
it takes Develop's.

**`BUSTER_OMIT_BENCHMARKS=1` leaves the same units out of an uninstrumented
tree** (#4617), in every configuration, a `-nobench` tree of its own. Their
stand-ins say that the command is in the builds without the setting. The hosted
rows set it (`hosted-correctness.yml`'s plain rows, `drawn.yml`'s `bootstrap`
and `sqlite-full`), whose runs call none of those commands: `benchmark-lexer`
stays, and `test-preprocessor` and `test-executable` take the others'
stand-ins as they take a sanitizer build's. Local builds, `build.yml`,
`build-pgo.yml` and the 9700X's benchmark builds keep the default, `0`, and
`BUSTER_PGO=1` refuses it. A clean vector Release build without debug
information (the plain rows' `vector-g0`), on a 4-core cloud container with
CI's clang, CMake and Ninja and nothing else running, took 269.7 s with the
units and 218.6 s without: 22 units compiled instead of 45, and 853 rather than
1,064 s of compile jobs. The build keeps all four cores busy throughout (3.9
jobs at a time on average), so the omitted units' CPU comes off its wall time.

**Measured** on the 9700X, eight jobs, the host's clang 23.1.1 ([the record](https://github.com/buster14a/buster-performance/tree/ba33a36de7aecf915f9ffceb48ea9d5cf666ae8a/docs/measurements/develop-configuration-2559-2026-11-12)):

| Scenario | Develop | Release |
| --- | ---: | ---: |
| Clean build | 33.8 s (265 s of CPU) | 84.3 s (494 s) |
| Nothing changed | 0.04 s | 0.03 s |
| A function appended to `c_check_input.c` (1 part job) | 13.6 s | 73.7 s |
| One before `c_check_input.c`'s first line (7) | 15.4 s | |
| `differential.c` (1) | 7.3 s | |
| `tier0.c`, which two units read (2) | 14.9 s | |
| `c_parser_impl.c` (1) | 4.9 s | |
| `host_isa.h`'s time alone (0) | 11.7 s | |

After a series of eleven edits the rebuilt executable is a clean build's; the
correctness inventory passes on Develop's executable (with CI's toolchain, at
`znver5`); it writes the same objects and preprocessed output as Release's on
`sqlite3.c` and the compiler's own units; the record's 21 test commands take
47.3 s against Release's 43.3 s (+9%); and the compile path runs 1.9% more user
cycles (`-c sqlite3.c`, `-fsyntax-only` of the checker's unit, one placement).
A clean Develop build is bound by its work on eight jobs; an edit by the edited
unit's front end (6.6 s for the checker's unit), its split and its largest
changed part.

**What it costs.** Develop's executable runs the compile path 1% to 2% slower
than Release's (above) and writes the same outputs. The gap is the import
limit (#2624, [the record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/develop-runtime-2624-2026-11-13)):
with CI's toolchain on the 9700X, Develop ran 3.0% more instructions than
Release on `-c sqlite3.c` and 3.2% on the checker's unit; the splitter's
fixes from #2559's step 5 at `--import 300` closed it (cycles within 0.1
points of Release's), but cost 13% on a clean build and 13% to 15% on an
edit, and at `--import 100` they gained nothing. Develop keeps the edit loop's
side of that trade, `--import 100`, until the owner says otherwise (Release in
parts reads bodies by another measure and with more rules, [above](#units-in-parts));
its debug information has functions and lines, not variables, so `perf` and
backtraces work and a debugger's `print` doesn't (Debug is for that).

**When it compiles whole.** Develop's units are split where the units in parts
are allowed and their tools are there (`BUSTER_PARALLEL_CODEGEN`, above: the
configure step's `Develop configuration: TRUE, units in parts: ...` line says
which). Otherwise, and in sanitizer, fuzzing, `BUSTER_BUILD_DEFINES` and
lexer-variant trees, they compile whole with Develop's flags; a `BUSTER_PGO`
tree has Release alone.

**Checks.** `build-regression --develop-only` (and the full regression, in the
Build workflow) builds Develop beside Release, checks that Release's executable
doesn't change and that switching builds nothing, that a benchmark command names
Release (a scalar host's executable refuses every benchmark command first, so
there the stand-in's symbol is checked), and that both executables write the same
objects at both tiers. An appended function optimizes one part, a body-only edit
compiles one source piece, and a timestamp-only header change optimizes none.
Prepending a function also exercises changes to shared source locations. Once
the edits are undone (the sources as they were, at new times), the incremental
build's executable and the first, clean build's match byte for byte. A second
clean build, of the edited sources, showed the same for 200 s of the hosted
runner's 35 minutes. With the sources' times restored, Develop's objects stay
current for the self-built checks.

## Self-built units

`BUSTER_SELF_BUILT` has Develop compile the units it names with the compiler
itself (#2630, [A faster stage 1 build](../stage1-build-design.md)'s lever 6):
a previous stage, a clang-built executable, compiles them at Tier 1 in place
of clang's front end, optimizer and parts. It is for the units whose speed a
compile doesn't depend on:

- **`tests`** names them (`BUSTER_SELF_BUILT_TESTS` in
  `cmake/BusterSettings.cmake`). They are `main.c`'s units of the tests and
  tools (the backend's, the check builtins', the types', the x86's, the
  assembler's, the link's and the executable's), and `floors_benchmark.c`,
  `tier1_model_measure.c` and the two test units.
  - **No compile runs their code.** The driver's, the front end's, the dynamic
    PIEs' (the linker's home) and the checker's units call into them only for
    their own commands (`main_unit_x86` and the others, and the test units'
    entry points), as the Release objects' symbols show.
  - **Their commands** are the tests, the benchmarks Develop keeps, the
    measurements and the tools (`assemble`, `link-foreign`, `interpret-c`,
    `reduce-ir`).
- **Other units** by their file names, separated by spaces or commas, `tests`
  among them: any unit Develop builds, but not the benchmark units it leaves
  out. The compile path's units are allowed too. The design measured the
  checker's unit self-built as the fastest edit loop (1.75 s for the unit),
  for a compile path 3.4 times slower.
- **Where it applies:** Develop alone. Release and Debug compile every unit
  with clang, so the product that the 9700X job builds and measures, a
  `BUSTER_PGO` tree (Release alone) and every timing stay clang's. A
  sanitizer or fuzzing tree, whose Develop is instrumented, refuses the
  setting, as configuring does an unknown name.

**The previous stage** is `BUSTER_SELF_COMPILER`, an absolute path, or by
default the tree's own Release executable,
`build/cmake/VARIANT/Release/compiler`. It is never the Develop executable the
build makes: `build.sh` refuses that, so that a wrong edit can't compile the
next build.

- **Develop's graph reads the file but has no rule for it.** `build.sh` builds
  Release first where it is missing. An edit's units are then compiled by the
  Release built before the edit, and a new Release (`./build.sh --config
  Release`) compiles them again at the next Develop build.
- **A failing test of a self-built unit can be the previous stage's code** and
  not the edit. Run it again on a clang-built executable (Release, or Develop
  with the setting off) before believing it. #3424, a Tier 1 miscompile of a
  struct field, was found this way.

**How they compile** (`CMakeLists.txt`'s `buster_self_unit`): the previous
stage's `--tier1 -c` of each unit into `Develop/self/NAME.c.o`, which
Develop's link takes in place of the unit's clang object or parts.

- **The flags** are the units' less clang's warnings (`-Wall -Werror`, which
  Release and CI keep checking), the start order's `-ffunction-sections` and
  the debug information.
- **Absolute paths**, which its dependency file names for Ninja. So `__FILE__`,
  which `assert` reads, is absolute, where clang's `-fmacro-prefix-map` makes
  it relative: the compiler doesn't follow that option.
- **The headers of the clang that builds the tree:** `BUSTER_CLANG_RESOURCE_DIR`
  is its resource directory, where the compiler would take `/usr/lib/clang`'s
  newest version.
- **That clang's predefined macros** for the units' flags and `-O3`
  (`Develop/self/predefines.h`, passed as `--predefines`). The compiler's own
  differ in clang's patch release (`__clang_patchlevel__`) and in
  `__BUSTER__`, and the integer builtins' tests compare the macros they were
  compiled with to their clang oracle's (#2630's step 1).
- **Each compile waits for its own inputs alone** (CMake 3.27's
  `DEPENDS_EXPLICIT_ONLY`), not for clang's units, and takes the previous
  stage's lanes as its bodies pay for them.

The configure step names the units and the previous stage (`Develop's units by
the previous stage (PATH): ...`), and `build.sh`'s report counts them among
the units compiled. Develop's compile commands (`build/compile_commands.json`)
have no entry for them, as for the benchmark units Develop leaves out.

**Measured** on the 9700X with CI's toolchain, eight jobs, each build its own
hold of the lock, the previous stage built before ([the
record](https://github.com/buster14a/buster-performance/tree/60a1bc493/docs/measurements/self-built-units-2630-2026-11-23),
medians):

| Develop build | Without the setting | `BUSTER_SELF_BUILT=tests` |
| --- | ---: | ---: |
| Clean | 31.9 s | 27.7 s |
| Nothing changed | 0.04 s | 0.03 s |
| A function appended to `differential.c` (the backend's unit alone) | 6.55 s | 2.86 s |
| ... to `x86_64_encoder.c` (12 units) | 14.75 s | 14.17 s |
| ... to `tier0.c` (the checker's and the backend's units) | 14.17 s | 13.84 s |
| ... to `c_check_input.c` (the checker's unit alone, clang's either way) | 15.65 s | 15.33 s |

- **The gain is the edit of a file only those units read**: the previous stage
  compiles the backend's unit in 2.4 s, where clang's build of it took 6.5 s
  (its front end alone 3.4 s, then its split, a part and the link). A clean
  build saves 4.2 s, 13%. An edit that the checker's unit reads waits for its
  clang compile as before, and gains 0.3 to 0.6 s.
- **The compile path doesn't change.** `-c sqlite3.c` ran the same
  instructions within 50 of 1.31 billion, and 0.19% fewer user cycles;
  `-fsyntax-only` of the checker's unit 0.04% fewer (`time-runs`, 11 runs a
  list on one CPU).
- **The units' own commands run 5.8% longer** (16 test commands: 18.0 s against
  19.05 s, two rounds). `test-tier0` takes 4.65 s against 3.74 s,
  `test-branch-sizing` 1.47 s against 1.08 s and `test-x86-encoder` 2.58 s
  against 2.38 s, while `test-ssa` and `test-ir` run faster (2.10 s against
  2.70 s): Develop compiles the tests' own functions `optnone` with clang, and
  Tier 1 optimizes them. The other 12 commands of the list take the same 49.5 s.
- **The correctness inventory passes on the hybrid**: every block in a cloud
  container, and on the 9700X the five blocks that container's tools couldn't
  judge (its GNU as, binutils 2.42, relaxes as the clang-built Release's checks
  don't expect either; no perf; no Tcl) and the ownership check, fixed for the
  previous stage's records.

**Checks.** `build-regression --self-built-only` (and the full regression)
builds Develop with `BUSTER_SELF_BUILT=tests` beside Release, over the plain
Develop build the Develop checks leave (the full regression saves a fresh build
of the checker's parts), and checks that:

- every unit the configuration names is compiled by the previous stage, and
  Develop's other objects stay: with the backend's parts and one checker part
  removed, the build makes that checker part alone;
- Release's executable doesn't change, and both executables write the same
  objects at both tiers;
- `test-link`, `test-types` and `test-emission-metadata` pass on the hybrid,
  and so does the ownership check, by the previous stage's dependency records;
- a build with nothing changed runs nothing, `differential.c`'s time
  recompiles the backend's unit alone, and a new previous stage recompiles
  every unit;
- the Develop executable can't be its own previous stage, and a name Develop
  doesn't build fails configuring.

## A profile-guided build

`BUSTER_PGO=1` builds the Release executable, and `shifts`' executables, with a
profile of the compiler's own compiles (#880), in a tree of its own
(`VARIANT-pgo`) with the Release configuration alone. Under its `pgo/`: the
sources compiled with `-fprofile-instr-generate`, without debug information,
into an executable left unbaked, since its counters are writable memory outside
`buster_baked`, which `bake-tables` refuses; that executable compiles each
source as `-E -P`, `-fsyntax-only` and `-c` (a Ninja step per source, one per
core at a time), a profile per process, with the units' flags but
`-ffunction-sections`, which is the host compiler's alone
([the start's code order](#the-starts-code-order)) and which the compiler
refuses; and the `llvm-profdata` beside `clang`
(or on `PATH`) merges them into `pgo/compiler.profdata`, with which every unit
then compiles (`-fprofile-instr-use`). Each step reruns when its inputs
change: an edited source retrains the profile, and a new profile recompiles
every unit. `print-compile-flags` leaves the profile out, since only a build
trains it. `BUSTER_PGO_TRAIN=SCRIPT` replaces the training with a bash script
of your own, run in `pgo/` with `BUSTER_PGO_COMPILER` naming the instrumented
executable. On the 9700X, the compiler's own sources gave a better profile
than the frozen `sqlite3.c`, musl and c-testsuite of buster-performance#182
("The compiler's own code and a profile", `docs/compile-time.md`).

The tape path's unit (`c_tape.c`, the compiler a plain `-c` of one file
takes since #3820) has a profile of its own, as the direct path's unit it
replaced had (#3582); the measurements below are the direct path's, and the
tape path's under a profile are not measured yet. None of the training's compiles takes
that path: their `-Wall` and `-Werror` keep every unit off it. In the compiler's profile
every count of its code is zero, which made `sqlite3.c`'s `-c` take 4.8% more
user cycles than without a profile. So the unit compiles without a profile,
as in a plain Release build, unless `BUSTER_PGO_CORPUS` names the frozen
corpus (`tools/ci/fetch-corpus.sh DIR`; the 9700X keeps it in
`/var/lib/buster-9700x/corpora/preprocessor-391e729af658`): then the
instrumented executable's plain `-c` of its `sqlite3.c`, with its headers,
trains `pgo/tape.profdata`, which that unit compiles with. The
other units' profile is the same either way. On the 9700X, against the same
source without a profile, every object the same ([buster-performance
`pgo-direct-3582-2026-11-25`](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/pgo-direct-3582-2026-11-25)):

| user cycles | `BUSTER_PGO=1` before #3582 | without the corpus | with it |
| --- | ---: | ---: | ---: |
| `sqlite3.c`'s `-c`, the direct path | +4.8% | -0.1% | -3.2% |
| Lua 5.4.8's 34 units without `-Wall -Wextra`, 29 direct | +0.1% | -3.4% | -5.0% |
| musl's 1,336 units by `-std=gnu99`, 663 direct | -4.9% | -7.6% | -8.8% |
| `sqlite3.c`'s `-c --no-direct` | -3.8% | -3.6% | -3.7% |
| Lua's units with `-Wall -Wextra`, none direct | -8.4% | -8.3% | -8.3% |

The corpus's training adds one compile of about a second.

The mode isn't the default, and no CI job builds with it. Sanitizer builds and
`lexer-variant` refuse it (the lexer variants change
`main.c`'s code, so a profile of the build without them no longer matches it),
as do invalid values of `BUSTER_PGO` and `BUSTER_PGO_TRAIN`; the settings'
checks make each refusal before any tree is configured, and
`.github/workflows/build-pgo.yml` runs them on GitHub's runner with a `clang`
that fails at any compile.

## The start's code order

A compile's code is spread over the executable: on the 9700X, an empty
file's `-fsyntax-only` ran 185 functions in 52 of `.text`'s 64 KB windows, the
stretch the kernel maps at a fault on a file's pages (fault-around), and
`hello.c`'s `-c` 532 in 106 (#1444). Each window it touches is a fault, and
its 16 pages are unmapped again at the exit. So
where lld links the static executable, the functions that compiles run
go first, together, in a section of their own before `.text`
(`.text.buster_start`), and the C library's ones right after it, first in
`.text`. They are what every compile measured runs, exactly (#2873): the
four small commands' functions, then those of musl's units and of
`sqlite3.c`'s `-c`, 1,441 functions of the executable's 13,689, 4.2 MB of
code. The checker's own code stays in its section, `.text.buster_checker`
(one section of each unit, which starts on a page, `main.c`'s pragmas, #502),
which held 18 of the empty file's windows and 60 of `hello.c`'s; the script
puts every unit's together, between `.text.buster_start` and `.text`, and
can't reorder the functions inside one: the units in parts, and a sanitizer
build's parallel split, put the list's functions of that section first in it.

- **The list:** `cmake/BusterStartOrder.txt`, `UNIT NAME` for a local
  function of one of `main.c`'s units and `- NAME` for any other: a global
  one, whose name is the link's alone, or the C library's. The functions go by
  the smallest command that ran each, an empty file's `-fsyntax-only` first,
  then what `-E -P`, `tiny.c`'s `-c` and `hello.c`'s `-c` add, each command's
  in the order the traced build had them: the smallest compile's code is
  together, and each larger one's follows it. Then what musl's 1,336 units'
  `-c` add, a process each, by how many of the units ran each function, most
  first: 415 functions run in every unit, and what few units run comes last.
  Then what `sqlite3.c`'s `-c` adds.
- **Each unit's copy apart:** every unit compiles a copy of the static helpers
  it uses, and a symbol ordering file, which names symbols, moves every copy:
  one built so faulted more (75 times against 69 in `.text`, #1444's opening
  report). So the units are compiled with `-ffunction-sections`, and the link
  script (`cmake/BusterStartOrder.cmake` writes `start-order.ld` into the
  tree at configuration) names each function by its unit's object, the unit's
  own (`*/UNIT.c.o`) or its parallel parts' join (`*/UNIT/native.o`), and its
  section (`.text.NAME`, `.text.unlikely.NAME`, `.text.hot.NAME`). In the
  join of a unit in parts a local function another part calls can have its
  alias's name alone,
  where its own part's optimizer folded the two (`.text.NAME.buster_split`),
  which the script names too: naming the first alone, it left 368 of the
  list's 511 functions in `.text` (the start's section 197 KB, against the
  whole build's 787 KB). `build-regression`'s compiler in parts checks that
  every listed function whose section its unit's join holds is in
  `.text.buster_start`. The
  others go by name in a symbol ordering file (`start-order.symbols`), which
  puts their sections first in `.text`, right after; `start-order` leaves out
  any whose name a unit's static shares, which the name would move too.
- **Inside the checker's section:** in every static build, whatever its
  linker, so that switching `BUSTER_LINKER` relinks alone,
  `BusterStartOrder.cmake` writes at configuration the names of each unit in
  parts and of each split unit (Release's two longest), its own lines' and
  the `- NAME` ones in the list's order, to `start-order/UNIT.txt` in the
  tree. The units in parts are dealt by file, not in the module's order:
  `presplit --first` gives each function they name that the unit defines in
  a named section, `.text.buster_checker`, a section of its own
  (`.text.buster_checker.buster_first.N`, N its line) and part 0's other
  functions of it `.text.buster_checker.buster_rest`, and the join's
  relocatable link puts part 0's section, which `main.c`'s assembly starts on
  a page, those in the list's order, part 0's rest and the other parts' into
  one `.text.buster_checker` again (`sections.txt`,
  `BusterCodegenMerge.cmake`). Every function keeps its part and its
  instructions; a unit whose listed functions are all in `.text` moves none.
  Release's split after the optimizer (`tools/codegen/split.c --first`) puts them
  before that section's first unlisted function, in the list's order, before
  it plans the parts; every other function keeps its order, and a list that
  moves nothing fails the split, as a stale one would. The checker's unit
  puts 2.8 MB of its 5.6 MB there (1.95 MB with the small commands' list). Release's single
  compiles (`BUSTER_BUILD_DEFINES`, `BUSTER_PGO`, so `BUSTER_CHECKER_OFFSET`'s
  builds too) keep the section in source order.
- **Shifts:** a shifted link's padding (`.text.buster_shift_padding`, above)
  goes in `.text.buster_start` right before the shift source's first
  function when it has one there (`main.c` and the checker's and the front
  end's units), so that the shift moves that unit's code there too, and a
  second one (`.text.buster_shift_padding_text`, first in the symbol ordering
  file) goes first in `.text`, so that every unit's code there moves by the
  shift (its multiple of 64 bytes: the C library's string functions, first
  in `.text`, and some of the units' functions are aligned to 64); another
  source's padding stays right before its objects in `.text`. While the checker's sections were in `.text`, each unit's,
  page-aligned and empty where the unit has none of the checker's code,
  started its functions on a page, and `.text` itself started on one after
  the first padding: no shift short of a page moved `.text`'s code (#2728).
  A shifted link's post-link step checks that `main_unit_backend` moved by
  the shift's multiple of 64, give or take whole pages (the start's padding
  can push the page-aligned checker's sections by one).
- **Where:** a static link by lld (`start order: TRUE` in the configure
  step's status line). Every static build compiles with
  `-ffunction-sections`, and its split units' parts take the list, whatever
  its linker, so that switching `BUSTER_LINKER` relinks alone; a static link
  by mold or GNU ld lays the sections out without the script, and keeps the
  checker's section in the list's order. The sanitizers' and fuzzing's
  dynamic links compile without it.
  `-ffunction-sections` alone made `.text` 6 KB longer (0.02%): a jump to
  another function's section can't take the assembler's short form.
- **A stale list:** a function that is gone, renamed or no longer an object's
  matches nothing and stays out; a link whose list matches nothing at all
  fails (the script's `ASSERT`), which a changed object path would make.

On the 9700X, the empty file's `-fsyntax-only` then took 54 faults in the
executable's code (44 in `.text`, 10 in `.text.buster_start`) against 67, and
`hello.c`'s `-c` 90 against 114, with 18% to 33% fewer iTLB misses in the
small compiles. With the same change's `.bss` advice and token columns, they
ran 4.1% to 5.8% faster from a cold start, a file-first `-c` 8.7%, while
`main.c`'s `-fsyntax-only` and `sqlite3.c`'s `-c` stayed within their floors
([the record](https://github.com/buster14a/buster-performance/tree/0880281cac17cceb9749d19b1554873e51028928/docs/measurements/start-order-1444-2026-11-13)).

The checker's section then held 31 of the empty file's 57 code faults and
64 of `hello.c`'s 94. With its functions in the list's order and the list
sampled with a period per process (below), the empty file's `-fsyntax-only`
took 35 code faults (14 in the checker's section), `tiny.c`'s `-c` 50 against
85 and `hello.c`'s 61 against 94, with 8% to 13% fewer iTLB misses. From a
cold start they ran 8.3%, 9.4% and 4.1% faster against floors of 2.5%, 3.2%
and 1.5%; `-E -P`, `main.c`'s `-fsyntax-only` and `sqlite3.c`'s `-c` stayed
within theirs ([the
record](https://github.com/buster14a/buster-performance/tree/256c516de9f30d80da1a750b80a98909c005c138/docs/measurements/checker-start-order-1444-2026-11-14)).

With the list of what real compiles run (#2873), from fresh copies of each
executable, every compile on CPU 2 counted as a whole, main `1c6cc8ab`
against the list alone, the page cache holding 4 KB pages
([the record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/executable-pages-2873-2026-11-16)):
`sqlite3.c`'s `-c` took 45 fewer faults of its 5,899 and 1.5 M fewer kernel
cycles of 86.3 M (17 of 21 rounds lower); musl's units, a process each, 38
fewer faults a unit, 4.6% fewer kernel cycles and 1.1% fewer user cycles;
the four small commands 2.2% to 3.8% fewer kernel cycles. The instruction TLB
missed 5% to 10% less.

Refresh the list when compiles' code has moved, from a Release build of
the tree as the benchmark builds are, on the 9700X under its lock: trace each
command with `start-trace`, which runs it with a breakpoint at the entry of
every function of its executable, each removed as it is reached, and appends
the addresses of the functions it ran to a file, a trace a command. Each
function stops the command once, so `sqlite3.c`'s `-c` takes 0.16 s traced and
all of musl's units 32 s. The commands are an empty file's `-fsyntax-only`
and `-E -P`, `tiny.c`'s `-c` and `hello.c`'s `-c`, each into a file of its
own; the `-c` of each of the frozen corpus's units of musl, a process each,
all into one file; and `sqlite3.c`'s `-c`:

```sh
./build/compiler start-trace syntax.txt ./build/compiler -fsyntax-only empty.c
./build/compiler start-trace musl.txt ./build/compiler OPTIONS... -c UNIT.c -o /dev/shm/unit.o
```

Take the executable's symbols (`readelf -sW`), then write the list with
`start-order` below the header, which names the revision, the host and the
commands, giving the files smallest command first, the order it groups them
by. A file of several traces has its functions by how many of them ran each:

```sh
./build/compiler start-order symbols.txt syntax.txt preprocess.txt tiny.txt hello.txt musl.txt sqlite.txt > body.txt
```

perf's samples (`perf record -b -e instructions:u -c PERIOD`, `perf script
-F ip,brstack`), which made the list before, are still read. They miss a
function that runs briefly: a compile is deterministic, so under one period
every process is sampled at about the same instructions, and even with a
period a process (4999 + 2i for the i-th of 300) the list lacked 86 to 111 of
the functions a trace of each small command finds, and named 35 that no small
command's trace enters, on a tree two days newer.

## The executable in huge pages

A process maps its executable from the page cache as it first runs or reads
it, 16 pages of 4 KB a fault, and its exit unmaps each page again. A unit of
musl's compiled by a process of its own took 186 faults in the executable,
140 of them in its code and read-only data (#2873's census); `-c sqlite3.c`
took 216, 151 of them there. Where the page cache holds
a 2 MB range of the file as one huge page, and the range starts on a 2 MB
boundary in memory too, one fault maps all of it, the exit unmaps it at
once, and the instruction TLB holds it in one entry (#2873).

- **The link:** a static link places every segment as far from its bytes in
  the file as a multiple of 2 MB (`-z max-page-size=0x200000`, any linker),
  and lld's start order script starts `.text.buster_start` on a 2 MB
  boundary (`ALIGN`), so that the code compiles run is in whole 2 MB ranges
  from its first byte: three of them hold it. Before, the text was a page off
  its place in the file, and the kernel could never map it by huge pages. The
  segments' contents are the same; the file is up to 2 MB longer, and the
  addresses between segments skip to the next 2 MB.
- **The data a compile only reads** (#2886): the baked tables
  (`buster_baked`, 6.5 MB) and the compiler's own objects' `.data.rel.ro`
  (12.4 MB, pointers that a static link at a fixed address relocates in the
  file) are never written by a compile, but a static link puts them with
  writable data, which the kernel maps privately: no huge page maps such a
  mapping. The script places the two (`.data.rel.ro.buster`) in a segment of
  their own, from a 2 MB boundary before the code, and the bake makes it
  read-only (`bake_seal`, `baked.c`), so that the look below asks for its
  ranges as for the code's. The C library's `.data.rel.ro` (18 KB), which its
  start writes, stays in the RELRO segment. Every command but a compile's
  makes the tables' pages writable as it starts (`main_baked_writable`,
  `main.c`); a compile that wrote them would fault.
- **The asking:** the kernel makes a huge page of a file's pages for a process
  that lives long enough for `khugepaged` to reach it, which a compile
  doesn't, or when asked (`MADV_COLLAPSE`, Linux 6.1, of a kernel with
  `CONFIG_READ_ONLY_THP_FOR_FS`). So the exit helper asks (`lane_exit_look`,
  `lane.c`), after its command has gone, which no compile waits for. The
  huge pages stay in the page cache, for every later process, until the
  kernel reclaims them or the file is written: an executable's first runs
  ask, and the later ones find them.
- **The probe:** the link script leaves the first 128 KB of the code it
  places empty (`buster_start_probe`), two windows of the kernel's
  fault-around that no fault of a process's own maps. A page of them is
  mapped only where a huge page maps the whole range. A process reads a byte
  of the first window as it exits, between two readings of the time-stamp
  counter (`lane_exit_probe`): a read that takes fewer ticks than any page
  fault (128) found its page mapped, and then the process does nothing more:
  no system call, and the exit helper it would have had. On the 9700X a
  mapped page's read takes 1 tick, the two readings side by side, and a
  faulting one's about 3,000. A slower read faulted, or was interrupted; the
  kernel then says whether a page of the second window, which nothing reads,
  is mapped (`move_pages`, as a query), and where it isn't, the helper looks.
  With the look on and off on one copy of the executable, musl's units, a
  process each, read the same kernel cycles on the 9700X (0.04% apart over
  15 rounds, 6 of them lower with it off), and a process ran 42 instructions
  for its probe; a probe that was the helper's query of the kernel each time
  read 4,900 kernel cycles a process (0.12%, 11 of 15 rounds).
- **The look:** where the probe's page isn't mapped (a new executable, or one
  the kernel reclaimed), the helper first asks the kernel to collapse every
  range of the code the start order places past the probe's (to
  `buster_start_end`), whatever this process ran of it. Then it reads how
  the process mapped each read-only segment of the executable
  (`PAGEMAP_SCAN` of `/proc/self/pagemap`, Linux 6.7) and asks for each
  whole 2 MB range with 64 or more pages mapped by 4 KB pages. A range the
  process touched less stays as it is: a huge page would hold 2 MB of the
  file in memory for a few pages' use. The probe's range is asked for last,
  so that its huge page says the others were made. On the 9700X a new
  executable's first look made one range of six and its second the rest, 7 M
  to 13 M kernel cycles of the helper's over those two runs (about 2 ms).
  One process in 64 looks whatever its probe says, by the pages it mapped,
  for the ranges another kind of command uses and those the kernel reclaimed
  apart from the probe's.
- **A file just written** (a build's, an install's) is collapsed once its
  pages have been written back: until then the kernel refuses, and each run
  asks again (a copy written on the 9700X was in huge pages after its third
  run). A copy by reflink has no page to write.
- **Memory in pieces** (#4388): the kernel takes a collapse's huge page as a
  fault that asked for one does, with direct reclaim and compaction whatever
  `defrag` says, and where memory is in pieces it can do that work and still
  refuse (`ENOMEM`). Each process of a copy not yet in huge pages then paid a
  compaction that made nothing, in a helper on its own CPU (the helper has the
  caller's affinity), beside the next process: 159 refusals in one traced
  capture of 384 runs on the 9700X, 0.38 ms each at the median and 347 ms at
  most under `strace`. So the helper notes such a refusal in a file of the
  user's on `/dev/shm` (`buster-huge-pages-refused.UID`, a boot's alone), and
  a look within 60 seconds of its last change asks for nothing
  (`lane_exit_refusal_recent`); the first look after that asks again. Other
  refusals (a file just written, a page held) are noted nowhere. In the
  #2042 pilot's captures on the 9700X, each starting outside a hold, the
  fix's walls had the tails of `BUSTER_EXIT_HELPER=0` and lower medians: it
  still made almost every huge page base made before its first refusal
  ([the record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/exit-helper-refusals-4388-2026-12-07)).
- **Where not:** a process on a kernel before 6.7, or with huge pages off (a
  virtual machine, `BUSTER_HUGE_PAGES=0`: `arena_executable_huge_pages`),
  neither probes nor looks, nor does one without an exit helper (a
  sanitizer's build, a PID 1 that doesn't reap, a command whose lanes
  started threads), nor one started with `BUSTER_EXECUTABLE_HUGE_PAGES=0`. A
  kernel that makes no huge page of a file's pages refuses the helper's
  first call, which ends its look: each process there pays its probe's
  fault, the query and that call. An executable another linker placed has
  its segments at the right distance, but its code from wherever `.text`
  starts and no probe: one process in 64 of it looks, and no other.
- **Memory:** a process's resident set counts a huge page whole, so
  `-c sqlite3.c`'s peak reads 5.7 MB more (241,656 KB against 235,780) and
  an empty file's `-c` 13,780 KB against 8,004; the pages are the page
  cache's, 12 MB of the executable shared by every process of it, and no
  process's own memory grows.

On the 9700X, main `1c6cc8ab` against this with the start order above, from
fresh copies of each executable after warm-up runs, in ABBA order, every
compile on CPU 2 counted as a whole, its exit's teardown and its helper
included ([the record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/executable-pages-2873-2026-11-16)).
Medians, and the paired difference's median:

| | kernel cycles | | user cycles | | page faults |
| --- | ---: | ---: | ---: | ---: | ---: |
| `-c sqlite3.c`, 21 rounds | 86.18 → 83.99 M | −2.30 M (−2.7%) | 595.9 → 592.9 M | −0.5% | 5,899 → 5,763 |
| musl's 1,336 units, a process each, 5 rounds | 6,239 → 5,439 M | −12.8% | 5,265 → 5,071 M | −3.6% | 906,362 → 752,195 |
| the same units as one command | 995.9 → 995.4 M | −0.05% | 2,826 → 2,794 M | −1.0% | 275,776 → 275,634 |
| an empty file's `-fsyntax-only`, 100 runs a count | 230.1 → 204.6 M | −10.6% | 62.5 → 58.8 M | −6.4% | 33,211 → 28,307 |
| an empty file's `-E -P` | 186.1 → 169.8 M | −8.1% | 48.5 → 46.4 M | −4.8% | 25,315 → 22,714 |
| `tiny.c`'s `-c` | 287.9 → 244.6 M | −14.5% | 86.7 → 80.0 M | −7.7% | 40,211 → 32,700 |
| `hello.c`'s `-c` | 421.4 → 376.7 M | −10.8% | 368.9 → 358.1 M | −3.1% | 62,389 → 53,381 |

The counts hold the harness's own processes, the same on both sides. The
instruction TLB misses 68% to 95% less (48% in `-E -P`). The objects are the
same bytes. What the executable still takes is its data: of `-c sqlite3.c`'s
80 faults in it, 20 are in `.data.rel.ro`, 21 in the baked tables and 22 in
`.bss`, where the text took 121 and the read-only data 29 before.

## Read-only startup tables

The static lld start-order script places the tape path's, frontend's and
checker's relocated read-only data first in `.data.rel.ro.buster` (#2886),
before the other units' tables and test fixtures. Each of those three input
groups starts on a 64 KB boundary, the kernel's file fault-around window:
the preceding group's size cannot shift its tables partway across a window.
The selectors cover both whole-unit objects and the units in parts' `native.o`;
the ordinary compiler-object selectors still collect every remaining input.

This changes placement alone. The baked tables keep their existing order and
2 MB alignment, the C library's writable relocation state stays outside the
sealed section, and `bake_seal` still checks the segment before making it
read-only. The exit helper uses its existing threshold of 64 mapped base pages
per 2 MB range; ordering gathers the compile's tables without lowering that
threshold.

## Compact writable startup state

The small globals a compile reads or writes belong together, away from the
driver's and tests' large arrays (#2886). `BUSTER_START_DATA` (`lane.c`) puts
the driver and checker units' zero-initialized arena policy, reservation and
exit-helper state and small driver controls in `.bss.buster_start`. The static
lld start-order script places that section after `.bss`, on a 4 KB boundary,
and refuses a link whose collected state exceeds one page. It is `NOBITS`:
the executable gains no file-backed zero array. Both sections remain inside
`__bss_start` and `_end`, so `arena_static_base_pages` gives the new page the
same base-page advice as the rest. Each marked object begins on a cache line,
so the mutable atomic objects share no line with another object's controls.

`CheckProgramLanes` also keeps every control field before its large array of
per-lane arenas. The driver page-aligns its static instance, and a compile-time
assertion keeps the controls within its first page. A command that needs no
lane arena can initialize its controls without touching a page beyond the
unused array. The record's size, the arenas' ownership and the reset for a
reused command stay the same.

The marker applies only to the static driver and checker units. Other units'
private test/benchmark state stays in ordinary `.bss`; dynamic and sanitizer
builds use ordinary declarations. A static link by another linker collects
the inputs as ordinary `.bss` subsections, without the one-page guarantee.
`test-lanes` checks the marked objects' placement and base-page advice when
the lld script's bounds are present. `test-baked-tables` still checks the
separate read-only tables and their bake. This layout does not change the
exit helper's huge-page threshold or ask for more huge pages.

## Experiments

`./build.sh lexer-variant NAME=SOURCE...` builds `build/compiler` with other
lexers in it, for `benchmark-lexer` to check and time beside `c_tokenize` in
one process: each SOURCE is a copy of `c_lexer.c` (compiled through
`src/buster/compiler/c_lexer_variant.c` into `c_lexer_variant_NAME`), or that
file's assembly (`.s`), which `./build.sh lexer-variant-assembly NAME SOURCE
OUTPUT.s` writes with debug information, and `label-spills` may label. The
variants have a tree of their own (`VARIANT-lexer`), whose units all take the
list of variants in place of `BUSTER_BUILD_DEFINES`.

`./build.sh shifts DIRECTORY SOURCE SHIFT...` builds the executable, then links
the same objects into `DIRECTORY/compiler-SHIFT` for each SHIFT, with that many
bytes of padding in `.text` before SOURCE's code (`cmake/BusterShiftPadding.cmake`),
a multiple of its `.text`'s alignment, for `time-runs` to compare builds over
their code's placements (#509, "Comparing two versions" in
`docs/profiling.md`): the same code ran up to 2% faster or slower so on the
9700X. The padding is a section of its own, `.text.buster_shift_padding`,
with the source's `.text`'s alignment and `SHF_GNU_RETAIN`, which the linkers
place right before the source's objects; the step fails when the linker dropped
it. Where lld links with the start's code order ([below](#the-starts-code-order)),
a source with start-ordered functions (`main.c`, the 9700X job's) has its
padding before them and again first in `.text`, and the step also fails when
`main_unit_backend` didn't move by the shift's multiple of 64 bytes (and whole
pages). Such a
shift moves code to other pages and 4 KB offsets but not within its 64-byte
lines, where a function's place can change a small benchmark's time by more:
the same main moved `run_c_environment_benchmark` by 16 to 48 bytes and ran
`benchmark-environments` up to 1.5% slower, and `benchmark-unwind` up to 4.8%
(#2728).

With `--checker-placements`, a static lld link instead adds SHIFT bytes at
the page boundary of `main_unit_checker.c`'s input in `.text.buster_checker`.
Use multiples of 16 below 4,096. The zero placement uses the ordinary link
layout, and the post-link check verifies `check_input_run` moves by the
requested amount within its page. The command reuses the same objects for
every placement. `BUSTER_BUILD_DEFINES=-DBUSTER_CHECKER_OFFSET=N` remains
available for source-level placement of every unit's checker section.

## Regressions and timings

`tools/ci/build_regression.c` (the `Build` workflow, on GitHub's runners)
checks a fresh, an unchanged, an edited, a failed, an interrupted, a
terminated and a switched build, an invalid setting, a configuration's clean,
a clean and a `clean --all` during a build,
the settings that change one step, hostile inherited/cached flags, the presets,
the print commands, shifts and a lexer variant (in Debug, whose build of every
unit is the cheapest: Release's at `-g0` took 250 s of the hosted runner's 35
minutes): what runs, what is published and what is left behind, not how
long it takes. Its `clean --all` check removes every tree under `build/cmake`
first.

The workflow runs it as three drawn items (#4618), each `build-regression
--shard K/3`: the full run is a table of steps, each owned by one item, and an
item runs its own in the full run's order, so every check runs once over the
three. Item 1 has the fresh tree, `clean --all`, the incremental,
configuration, failure, preset and experiment checks; item 2 builds Release
and runs the Develop and self-built checks; item 3 the fixtures that build no
compiler and the compiler in parts, in its own tree. In merge-queue run
49324264206 the whole run took 1,624 s on one runner, item 1's checks 765 s,
item 2's 868 s with its Release build and item 3's 361 s. `--shard` refuses an
N other than 3, which `drawn.yml` passes from the take's count, so a table
that named another count of items can't leave checks unrun. With no argument
it runs every step, in order.

`build-regression --flags-only` runs just the fresh-tree flag checks:
independent hostile `CFLAGS` and `LDFLAGS` through `build.sh`, direct CMake and
a preset, plus hostile global and Debug/Release cache flags. It checks compiler
probe logs, the generated compile/link commands and real unit compiles in both
configurations; the full harness also builds the executable with both hostile
environment variables. The focused mode cleans the selected `build.sh` tree.
The build's clean, unchanged and edited timings come from the
9700X under its lock, with their raw records in
[buster-performance](https://github.com/buster14a/buster-performance).

`build-regression --compile-commands-only` checks the database dependencies
with a small CMake project: both configurations, an ordinary source edit,
changed compile arguments, a missing cached database, an edited filter and
export disabled. It builds only the fixture. The full harness also checks
that missing cached or published databases are restored without recompiling
or relinking Buster, and that configuration switches publish the right one.

`build-regression --driver-only` checks the build driver's actual version,
description and publication helpers in a disposable directory, without building the compiler.
It checks version thresholds, publication without a database copy when the
contents match, changed and missing databases, copy fallback, and staging
failures that must preserve both published files. The full harness runs these
checks too. Keep these behavioral checks when changing the wrapper's fixed
overhead; no-op timing thresholds would be sensitive to runner load.

### Versioned build scenarios

The hosted product build runs `build-regression --runtime-fixtures-only`
on its configured tree before packing the compiler. It exercises C and
standalone IR inputs, expectations, catalogs and a data-only case addition.
Each check requires zero Ninja commands and the same compiler SHA-256.
The runner-source control must schedule its owning unit, link and bake.
The correctness inventory also uses the compiler to check runtime fixture
behavior, including added cases, wrong expectations and missing inputs.

`tools/ci/build-scenarios.sh stage NEW_DIRECTORY` stages the exact reviewed
[version 2 harness](https://github.com/buster14a/buster-performance/tree/ae8d331e8a2cbc3e6cd8f512b736d981d08d358b/docs/measurements/build-scenarios-2040).
The hosted policy job qualifies its Ninja observer and all nine scenarios
against a small real CMake/Ninja graph, including stale-output rejection and
failure restoration. These functional checks run on standard hosted runners.
The harness's
`profile author` command lists the trusted author-request cases. The
`profile nightly` command includes those cases plus the shared header
and checker roots, the generated input, the bake option and the link-only
input. Prepare each paired block from exact source commits before
requesting the Benchpress lock. The harness guide gives the commands,
core allocation, cache modes and evidence fields.

The version 2 preparation seal covers the source inventories, modes and link
targets as well as file contents, source/tree identities and the observer.
`bash "$harness/run.sh" verify PREPARED_DIRECTORY` rejects altered input or
an existing build tree before a block starts. Generated-input qualification
reorders existing functions and requires a changed executable, zero compiles,
one relink and one bake. The observer distinguishes the dry run's potentially
partial regenerated plan from executed work and records visible compiler
invocations, including tools compiled and linked in a single command.

After building the [performance readers](../performance/readers.md), use
`build/performance/build-work report MANIFEST.bmf.json` for offline comparison.
It verifies every resource's size/hash and both sides' identities, work counts,
output digests, cache observations, no-op/clean-reference/restoration controls
and budget before reporting absolute values, signed deltas and full rebuilt
object identities. A complete single pair stays `inconclusive`; failed,
interrupted, corrupt or incomplete evidence is `invalid_incomplete`. Its
lock-occupation receipt separately reports harness elapsed time and the
explicitly excluded final envelope refresh and caller release. No compiler
build timing or hardware qualification is inferred from synthetic fixtures.

The existing nightly suite retains its complete inventory. The scenario
profiles can run through the documented Benchpress command. Automatic
requests and continuation depend on [#1432](https://github.com/buster14a/buster/issues/1432)
and [#2036](https://github.com/buster14a/buster/issues/2036). The block
records descriptive observations with an inconclusive verdict until
there is a calibrated build-timing plan.
