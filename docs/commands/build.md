# build

Run commands and resolve source paths from the repository root. Follow the
[shared agent rules](../../AGENTS.md), including the 9700X lock and `cores`
requirements. [Command index](README.md).

## Module overview

The build is CMake's, with the Ninja Multi-Config generator: `CMakeLists.txt`
applies the description in `cmake/BusterSettings.cmake` (the files of
`build/compiler` and the flags each setting selects), `cmake/BusterModules.cmake`
makes the objects, a program's own file in `src/buster/unity/` says what it is
made of, `CMakePresets.json` names the
common trees, and Ninja schedules the work by its dependencies. `./build.sh` is
the convenient front end: it configures a tree when needed, builds, publishes
`build/compiler` and `build/buster-ld`, and keeps the print and experiment
commands. CI and the inventory read the files and the flags from
`./build.sh print-sources` and `print-compile-flags`.

The programs that Ninja runs besides the compiler and the linker are C, in
`src/buster/tools/codegen/`, built into the tree's `codegen-tools/` with the configured
Clang. `build_step` has the build's own steps, a subcommand each: Develop's
reading of a file (`ir`), the `post-link` check, the stand-ins (`absent`), the
`call-graph` check, the `shift-padding`, and the splitters' `split` and `merge`.

Prerequisites: Linux/x86-64, Clang, CMake 3.25 or later (the presets' schema 6
and `find_program(NO_CACHE)`), Ninja 1.10 or later (Ninja Multi-Config; 1.12
and later start the longest compiles first from their log), Bash, `flock` and
the binutils `nm` and `readelf`. CI stages the official Clang 23.1.4, CMake
4.4.3 and Ninja 1.13.2 (`src/buster/tools/ci/setup-build-tools.c`, by SHA-256).

## Commands

```sh
./build.sh [build] [--config Debug|Release|Develop] [--unity[=on|off|auto]] [--target TARGET]... [--jobs N] [--verbose]
./build.sh test [--config Debug|Release|Develop] [--jobs N] [-- CTEST_ARGUMENT...]
./build.sh clean [--config Debug|Release|Develop | --all]
./build.sh configure
./build.sh print-sources | print-compile-flags [--config C] | print-sanitizer-flags | print-host-flags | print-output [--config C]
./build.sh check-call-graph [--config C] [--jobs N]
./build.sh shifts [--config C] [--jobs N] DIRECTORY SOURCE SHIFT...
```

- **build** (the default) builds Develop, the edit loop's configuration
  (the owner's default since #2559), unless `--config Release` or `--config
  Debug`: `build/compiler` and `buster-ld`, unless `--target` names CMake
  targets. Then it publishes the
  configuration's executable, `build/cmake/VARIANT/CONFIG/compiler`, as
  `build/compiler`, the linker's, `CONFIG/buster-ld`, as
  `build/buster-ld` (#5465), and the editor's database as
  `build/compile_commands.json`. A build without `buster-ld` (a fuzzing tree's, or
  `--target` without its name) removes a published
  `build/buster-ld`, and `--target buster-ld` in a tree that has never built the
  executable publishes `build/buster-ld` and the database alone,
  removing a published `build/compiler`, so neither is ever another tree's
  beside the other.
  `--unity` chooses the form of the programs that ship ([below](#the-programs-as-one-file)).
  **Every timing, benchmark and `perf` run measures Release**: build it with
  `./build.sh --config Release`. `shifts`, which exists to measure, defaults to
  Release; so do the CI jobs, which name `--config Release` wherever they
  build, print the compile flags or check the call graph.
- **test** builds and publishes as `build` does, then runs the tree's CTest
  tests for the configuration (below) without holding the tree's lock.
- **clean** removes this environment's tree; with `--config`, that
  configuration's objects and outputs in it, not those that all share (the call
  graph's IR of the wavefront programs); with `--all`, every tree and the published files, once no
  build or clean is using a tree. Nothing else under `build/` (fixtures) is touched, and
  no ordinary build deletes anything.
- **configure** configures this environment's tree, publishes the editor's
  database if there is none, and builds nothing.
- **print-sources**, **print-compile-flags** and **print-sanitizer-flags** print
  NUL-delimited argv without configuring a tree (`cmake/BusterPrint.cmake`):
  every file of `build/compiler` and `buster-ld` that an object is made of, in
  both forms of `buster-ld`; a file's compile arguments but `-c`, the source
  and the output (`-g`, the flags with `-Isrc`, `-O3`, `BUSTER_BUILD_DEFINES`;
  Debug's or Develop's with `--config`); and a sanitizer build's optimization, debug
  information, sanitizer flags and link mode, or nothing.
  **print-host-flags**
  prints the host target alone, `-march=$BUSTER_HOST_ARCH` or the explicit
  vector target's flags (below), which the inventory's commands that compile for
  the build's host pass to clang and to the compiler. Consumers read arrays
  rather than shell text. **print-output** prints the configuration's executable's
  path, built or not.
- **check-call-graph** checks the no-recursion rule on LLVM's text of each file,
  which for `build/compiler` is the one that Develop's first step writes
  (`call-graph-ir`), with `BUSTER_COMPILER`,
  which the parallel runner sets, or else the configuration's built executable
  ([call-graph](call-graph.md)).
- **shifts** is the layout experiment below.

`--jobs` caps the compiles that run at once; by default one per core of the
CPUs the process may run on, read from `/sys` (the logical CPU count where it
doesn't say), since two compiles on one core's threads slow each other down
(#270). Under `cores`, that is the grant. From Ninja's log, the build reports
how many files were compiled, in Develop out of how many that were read, the
total build time and the three longest compiles.

For per-step build timings and verbose Clang traces of the files,
see [measuring build latency](profiling.md#build-latency-and-clang-passes).

## Configurations

One tree holds **Release**, **Debug** and **Develop**, in `CONFIG/`
subdirectories of their own; switching between them builds nothing that is up to
date. Release is for the product and every timing, Develop for edits and tests
(and the default), Debug for a debugger.

- **Release** is the production build, with the flags the build has always had:
  `-g` (none with `BUSTER_DEBUG_INFO=0`), the host target (`-march=$BUSTER_HOST_ARCH`), `-Isrc
  -fwrapv -funsigned-char -fno-strict-aliasing -Wall -Werror
  -fno-stack-protector -Wmissing-prototypes`, `-D_GNU_SOURCE` but in a program's
  one file, the host Clang's stack-protector default as a
  definition, the sanitizer and fuzzing flags, `-O3` (or the sanitizers' level), then
  `BUSTER_BUILD_DEFINES`. CMake's own defaults take no part: no `-DNDEBUG`
  (`assert` stays), no other optimization, no PIE, and `CFLAGS` and `LDFLAGS`,
  which CMake would read once and keep, are ignored as before.
  The policy applies before CMake enables C, including its compiler probes,
  for `build.sh`, direct CMake and presets. Cached or `-D` overrides of
  `CMAKE_C_FLAGS*` and `CMAKE_EXE_LINKER_FLAGS*` are also cleared; select the
  flags through the `BUSTER_*` settings below. The programs that ship are one
  file each ([below](#the-programs-as-one-file)), and the tests are compiled
  with `-O0`.
- **Debug** is the same flags with `-O0 -g` in place of the debug information
  and optimization: the same language and aliasing contracts, host ISA,
  sanitizers and definitions, with every variable readable in a debugger.
  It compiles in a fraction of Release's time, and its tests run several times
  slower. The canary check runs on it as on Release.
- **Develop** is Release's flags with `-O1` in place of `-O3` and DWARF 4 line
  tables (`-gdwarf-4 -gline-tables-only`, whatever `BUSTER_DEBUG_INFO` says) in
  place of `-g`, an object for each file, and the
  benchmarks left out ([Develop](#develop), #2559): the edit loop's
  configuration. It writes the same outputs as Release's, and has lines, not
  variables, for a debugger. The canary check runs on it too.

The flags differ from a direct clang command only in the build's mechanics:
the depfile's options, the
include directory and the source as absolute paths, the precompiled header,
`-fmacro-prefix-map=SOURCE_DIR/=`, which keeps `__FILE__` (assert's messages)
relative to the source directory, as it is when clang runs from there, and,
where the debug information is line tables alone (Develop, and a sanitizer
build's Release), [the code generator's variable-location
option](#line-tables-variable-locations). With
`BUSTER_DEBUG_INFO=0` the Release executable is the old `build.sh`'s byte for
byte (the CI configuration, checked at `x86-64`); with `-g`, its allocated
sections are, and only `.debug_str` and `.debug_line_str` (source paths) and
the build ID, a hash over the whole file, differ.

### Line tables' variable locations

A compile whose debug information is line tables alone has no variables to
locate, yet LLVM's default variable-location pass, the instruction-referencing
LiveDebugValues, still analyzes every function's machine values: in a clean
x86-64 MSan build, its "Live DEBUG_VALUE analysis" took 188 s of the units'
and parts' 1,815 s of compiles (`-ftime-trace` on each compile, #2739), 17% of
a part of the checker's unit (deleted in #5156), whose instrumented functions were long. So
Develop and a sanitizer build's Release compile with `-mllvm
-experimental-debug-variable-locations=false` (`BUSTER_LINE_TABLES_CODEGEN` in
`cmake/BusterSettings.cmake`): the older pass,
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
and Ninja that `src/buster/tools/ci/hosted-tools.lock` pins (LLVM 23.1.4, CMake 4.4.3,
Ninja 1.13.2), so that a session's executable is the product CI builds and
measures, and its build is faster: a Release build without debug information
took 54.9 s with the release's clang on the 9700X, and 69.5 s with the host's
23.1.1 ([buster-performance#482](https://github.com/buster14a/buster-performance/pull/482)).

- **Where `PATH`'s clang is the release's** (its `--version` names the
  release's commit), `build.sh` builds with `PATH`'s tools as they are: CI's
  setup steps (`setup-hosted.c`, `setup-benchpress.c`) put them first.
- **Elsewhere `session-toolchain stage`** (compiled from `src/buster/tools/ci/session-toolchain.c`) finds or stages them
  under `${XDG_CACHE_HOME:-~/.cache}/buster`, and `build.sh` puts its directories
  first on `PATH` for its own commands. On the 9700X that is the job's own tree,
  `benchpress-clang/DIGEST` with `build-tools/`, and the host's linkers, as the
  9700X job builds. Elsewhere it is the hosted rows' layout, `toolchain/KEY`
  (`install-hosted-tools.c`: clang and LLVM's tools, CMake, Ninja, mold and
  wild), staged once from the verified inputs (`hosted-release.c prepare`:
  the pinned GHCR mirror, then upstream, each file checked against the lock's
  SHA-256): 1.27 GB to download, 1.9 GB staged, 91 s in a cloud container.
  Staging needs `curl`, `zstd`, `tar`, `sha256sum` and `flock`, and the network
  once; afterwards a staged tree is used by its marker, about 30 ms a command.
  Its C helpers (`hosted-release.c`, `install-hosted-tools.c` and
  `setup-build-tools.c`) compile with the bootstrap compiler `build.sh`
  selected (`cc`, else `clang`), so a GCC-only host stages without a
  preinstalled Clang.
- **`BUSTER_TOOLCHAIN=path`** builds with `PATH`'s tools as found, as
  `build.sh` did before: for a stand-in clang, an offline host with nothing
  staged, or another compiler on purpose.

The configure step names the toolchain it configures with, CI's or `PATH`'s,
and a tree configured with another clang starts afresh, as below: the first
build after the switch rebuilds the tree. The tools a session runs itself
(`clang` oracles, `llvm-*`) are still `PATH`'s; `PATH="$("${XDG_CACHE_HOME:-$HOME/.cache}/buster/ci-tools-2/session-toolchain" stage):$PATH"`
gives a shell CI's (after `build.sh` compiled `src/buster/tools/ci/session-toolchain.c` there), and so
the presets ([Presets and CTest](#presets-and-ctest)), which configure with
`PATH`'s clang: with another first, they and `build.sh` start each other's
tree afresh. `build-regression` puts CI's first on its own `PATH` for that
reason, and checks the selection with a stand-in release in a cache of its own.

## With ftlc

`./build.sh ftlc` builds the programs with [ftlc](https://github.com/rysana-os/ftlc), another C compiler, in some
seconds: 0.6.2 and 0.6.3 are the versions that were tried. `FTLC=PATH` names one that isn't on `PATH`.

**Use it to develop faster, and clang to decide.** Compiling and linking `buster-cc` with ftlc 0.6.3 and with clang 23.1.8, in a shared 4-core container on
January 2, 2027. ftlc used all cores and clang one:

| | ftlc | clang | |
| --- | ---: | ---: | ---: |
| `-fsyntax-only` | 0.24 s | 1.5 s | 6 times |
| `-O0` | 0.41 s | 5.7 s | 14 times |
| `-O3` | 1.0 s | 39.8 s | 38 times |

- **Good for** seeing whether an edit compiles, trying a change on an optimized program, and a first `buster-wf --test`. Name the program that you work on:
  `./build.sh ftlc buster-cc` took 1.6 s there. Without a name it builds all of them, in about 7 s.
  `buster-cc --wf-opt` runs the `buster-opt` beside it, so name both to try that.
- **Not for** gates, sanitizers, fuzzing, timings, or looking at generated code: those are about what ships. Nor does it replace the build with clang in
  front of a push: ftlc takes code that clang refuses (the last item below), and this command leaves out the `-W` options with `-Werror`.

Get the version that CI uses, and check it against the SHA-256 in `.github/workflows/ftlc.yml`:

```sh
mkdir -p ~/.ftlc/bin && curl -fsSL -o ~/.ftlc/bin/ftlc https://github.com/rysana-os/ftlc/releases/download/0.6.3/ftlc-x64-linux && chmod +x ~/.ftlc/bin/ftlc
sha256sum ~/.ftlc/bin/ftlc
```

```sh
BUSTER_HOST_ARCH=znver5 FTLC=~/.ftlc/bin/ftlc ./build.sh ftlc buster-cc
BUSTER_HOST_ARCH=znver5 FTLC=~/.ftlc/bin/ftlc ./build.sh ftlc
BUSTER_HOST_ARCH=v3 FTLC=~/.ftlc/bin/ftlc ./build.sh ftlc
```

The target has to be named, as `znver5`, `vector` or `v3`; `native` is refused. The programs go to `build/ftlc/ARCH/`: `buster-cc`, `buster-opt`, `buster-cxx` and `buster-wf`, and for Zen 5 `buster-ld` and
`compiler`. The linker has no AVX2 version with any compiler yet ([Host 2](../hosts.md)). Nothing that ships is built
this way, and no timing of buster comes from it.

`.github/workflows/ftlc.yml` builds both targets with 0.6.3 for each candidate of the merge queue and runs the AVX2 `buster-wf --test` on
QEMU's Haswell. It isn't a required check, so no merge waits for it. A newer ftlc takes its version and SHA-256 there.

`src/buster/ftlc/` has what ftlc lacks: `compat.h`, which every file gets by `-include`, some system headers, and stand-ins
for the benchmarks, which are left out as in Develop. Few places in the sources ask for `__FTLC__`:

- **Its programs start at `main`.** They have ftlc's own library and start, so glibc's late start (`app/cc_start.c`) and
  `buster-ld`'s own entry are left out.
- **Its function pointers are small numbers, not addresses.** Assembly can't call through one. So `buster-cc` compiles on
  the stack it was started on, and the 12 checks of `test-link` that give generated code the address of a function here
  fail. The other suites pass.
- **Its `__m512i` is a `zmm` register whatever `-march` says,** and it compiles AVX-512's intrinsics for every CPU. In the
  AVX2 version `compat.h` gives that name to another vector of 64 bytes, which is two `ymm` registers. An intrinsic
  that `isa.h` doesn't define for AVX2 stops clang's build and not ftlc's, which then needs AVX-512. Its `-S`
  doesn't list its library's functions. So run that version on a CPU without AVX-512:

```sh
qemu-x86_64 -cpu Haswell build/ftlc/v3/buster-wf --test
```

## Trees, settings and publication

`build.sh` keeps a tree per toolchain and variant, `build/cmake/VARIANT`: the
host ISA, then `-SANITIZER-ON` (the sanitizer and its optimization), `-fuzz`
and `-g0` (`BUSTER_DEBUG_INFO=0`, but in a sanitizer build, whose objects have
line tables either way) where they apply: `native`, `vector-g0`, `native-address-O3`, `native-address-O1-fuzz`. These change every file's flags,
so each has its objects apart and switching between them rebuilds nothing.
`BUSTER_FUZZ_ENTRY` names no tree: the entry is one object more, so switching it
in a fuzzing tree compiles that file and relinks (#4616). `--unity=on` and `off`
add `-unity` and `-modules`, and `BUSTER_RELEASE_PARTS=1` adds `-parts`.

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
changed: `BUSTER_BUILD_DEFINES` recompiles every file, `BUSTER_LINKER` relinks.
A build whose tree lacks the configuration's `compile_commands.json`, which a
clean of the configuration removes, reconfigures too. A tree that a preset
configured is reused when its clang is the one it records
(`buster-toolchain.txt`). CMake alone notices a compiler at another path, but
not another file or version at the same one: after such an upgrade, configure
a preset's tree with `cmake --fresh --preset NAME`, or build it with
`build.sh`. An interrupt or termination of `build.sh` stops the build it runs
(its own process group) at once.

| Variable | Default | Effect |
| --- | --- | --- |
| `BUSTER_HOST_ARCH` | `native` | `-march`, `znver5` (benchmark builds) and `vector` (hosted CI, #2033) for the Zen 5 version (`-march=x86-64-v4`, `isa.h`'s other features and `-mtune=znver5`, never `-march=znver5` whose SSE4A, AVX-VNNI and MWAITX `cpu.h` doesn't ask for, #5827), or `v3` for the x86-64-v3 with AES-NI version (`-march=x86-64-v3 -maes`, #6270). Configuring fails for a target `isa.h` refuses (#2924): `x86-64`, the scalar baseline, is gone |
| `BUSTER_SYSROOT` | none | An absolute, immutable Linux/x86-64 build root for hosted measurement preparation; pins the target to `x86_64-unknown-linux-gnu` and supplies headers and link inputs to target compiles, configuration probes and links |
| `BUSTER_GCC_TOOLCHAIN` | the sysroot's `usr` | GCC prefix inside `BUSTER_SYSROOT`, with `lib/gcc`; requires a sysroot and prevents selecting the preparation host's GCC startfiles and libraries |
| `BUSTER_DEBUG_INFO` | `1` | `0` leaves `-g` out of Release, a fifth of its build time; Develop keeps its line tables |
| `BUSTER_LINKER` | `auto` | `auto` (wild, then mold, then clang's; for a static link lld, then mold, then clang's), `system`, `wild`, `mold`, `lld`, `bfd` or a path; lld links at `-O0` |
| `BUSTER_BUILD_DEFINES` | none | whitespace-separated arguments that every compile adds |
| `BUSTER_SANITIZER` | `none` | `address` (with UBSan and bounds), `undefined`, `thread`, `memory`; `thread`, `memory` and fuzzing builds link a PIE, the others link at a fixed address |
| `BUSTER_SANITIZER_OPTIMIZATION` | `3` | a sanitizer build's Release optimization, `1` to `3` |
| `BUSTER_FUZZ_AVAILABLE` | `0` | `1` adds libFuzzer and `--fuzz`, with AddressSanitizer unless a sanitizer is given |
| `BUSTER_FUZZ_ENTRY` | `fuzz.c` | the fuzzing entry's C file, with `BUSTER_FUZZ_AVAILABLE=1` alone |
| `BUSTER_UNITY` | `auto` | `--unity`'s: `on` or `off` builds the programs that ship as one file in every configuration, or in none ([below](#the-programs-as-one-file)) |
| `BUSTER_OMIT_BENCHMARKS` | `0` | `1` leaves the benchmarks, which a sanitizer tree never has, out of every configuration's executable in an ordinary tree too: a `-nobench` tree, for builds that run none of their commands (the hosted rows'; [below](#develop)). A sanitizer tree is the same either way |
| `BUSTER_TOOLCHAIN` | `ci` | `build.sh`'s alone: `ci` builds with CI's clang, CMake and Ninja ([The toolchain](#the-toolchain)), staged once where `PATH` hasn't them; `path` with `PATH`'s as found |
| `BUSTER_PARALLEL_CODEGEN` | `0` | `1` compiles a one-file program in parallel parts ([The splitters](#the-splitters)), and requires their tools. The tree is the same one |
| `BUSTER_RELEASE_PARTS` | `0` | `1`, with the one above, splits it in front of the optimizer instead of behind it |

An empty value is the default, but for `BUSTER_DEBUG_INFO` and `BUSTER_LINKER`,
which reject it; the incompatible combinations fail as they always have
(fuzzing with ThreadSanitizer). With CMake directly, they are cache variables of the same
names.

For hosted Zen 5 preparation, set `BUSTER_HOST_ARCH=znver5`
and `BUSTER_SYSROOT=/absolute/verified/root`. The root must carry
the selected GCC installation and the Linux headers and static runtime used by
the link. Configuration refuses required startup objects or libraries that are
missing or resolve outside it. The caller verifies the root's complete contents
and keeps them immutable; the build settings alone are not a content signature.
Its flags and root are recorded in the configuration, and a root has a separate
build tree. Ordinary builds without a root retain their existing flags.

Target code, including the splitters' parts and placement links, uses the
private root. The LLVM splitters run on the preparation machine and keep its
ordinary host flags. CMake's root-specific compiler probes compile and archive
without needing a dynamic runtime. The product still needs its first run and
sanity checks on a qualified CPU before it is measured.
`clang -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing src/tests/tools/ci/zen5-sysroot.c -o /tmp/zen5-sysroot-test && /tmp/zen5-sysroot-test` checks the root contract with a tiny
real ELF and the generated build graph, without running a target executable. On the hosted
Debian/Ubuntu producer, add `--packages` to also snapshot its package-owned
headers and archives, check a real static libc/libm/libgcc link for host fallback,
and configure the repository with that snapshot.

`build/compiler` is a hard link to the configuration's executable (a copy where
the file system has none), and `build/buster-ld` to its `buster-ld` the same
way: the same file, so a benchmark through it starts
exactly as through the tree's path, renamed into place only after the build
succeeded, and only when it is another file. Publications wait for each other
(`build/.publish.lock`), as do builds and cleans of one tree
(`build/cmake/VARIANT.lock`); every command on a tree holds
`build/.trees.lock` shared while it holds the tree's, and `clean --all` waits
for it exclusively, so it removes no tree a build is using. Each command takes
these locks in that order, the trees', the tree's, then the publication's, so
none waits for another that waits for it. An interrupted, failed or partial
build publishes nothing, and an unchanged one nothing again. CI runs the configuration's own path (`print-output`, exported
as `BUSTER_COMPILER`) and checks that `build/compiler` is that file. CMake
writes `CONFIG/compile_commands.json` when it configures, and publication copies
it only when it differs from the published one or that is missing. A needed copy is
completed before replacing the published compiler, so a failed build or staging
copy leaves both published files intact.

## Targets and outputs

### A quick Wavefront edit

From the repository root, `./build.sh --target wf-edit` builds the C driver
and fixture runner at `-O0` and runs the conditional preprocessing fixtures.
Ninja tracks each driver's unity includes. A fixture-only edit leaves the
driver built, a driver-only edit leaves the runner built, and a repeat always
runs the fixture. Use this for feedback while editing. Run the normal
[`wf_gates`](wavefront.md#wf_gates) before pushing a PR, and use the prescribed
optimized builds for measurements.

```sh
./build.sh --target wf-edit
dir=$(dirname "$(./build.sh print-output)")
"$dir/wf-edit-gates" --fixture pragma "$dir/wf-edit-cc" clang
./build.sh --target wf-edit-opt
"$dir/wf-edit-gates" --fixture names "$dir/wf-edit-cc" clang "$dir/wf-edit-opt"
```

Use the [same Clang](#the-toolchain) for the fixture oracle. The separate
targets `wf-edit-cc`, `wf-edit-opt`, `wf-edit-wf`, `wf-edit-cxx` and
`wf-edit-gates` build just their named program. They use the selected host
flags and the drivers' own compile and link options from `drivers.flags`,
with the driver's optimization overridden to `-O0`. The runner builds
with plain Clang. These targets are for ordinary trees without sanitizers
or fuzzing, stay out of the default build and compilation database, and
publish no executables. They retain their `wf-edit-` names in every configuration.

### Build products

In `build/cmake/VARIANT/` (a preset's tree is the same):

- `CONFIG/objects/PATH.c.o`: the object of `src/PATH.c`. In Develop a file has
  two, the text of its LLVM IR (`PATH.ll`) and the object made of it
  (`PATH.ll.o`). `CONFIG/system-code.pch` and `system-test.pch` are the
  precompiled `src/buster/system.h`.
- `compiler` (built by default): `CONFIG/compiler`, the post-link step's output
  (`build_step post-link`), a copy of the linked `CONFIG/compiler.link` whose
  canary it checks. The step writes a new file and renames it into place,
  removing the old one first, so that a failed step leaves no executable there.
- `buster-ld`: `CONFIG/buster-ld`, from its one file or its modules' objects.
- `call-graph-ir` and `check-call-graph`: the IR of each file, for
  `build/compiler` Develop's own texts and for the wavefront programs
  `call-graph/`, and the check by `CONFIG/compiler`.
- `shifts`, with `BUSTER_SHIFTS`: `CONFIG/shifts/compiler-SHIFT`.
- `own-linker`: both programs linked by `buster-ld`.
- `CONFIG/objects/absent.o`, the stand-ins for the benchmarks that the build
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
`BUSTER_LINKER=wild` links dynamically. With `BUSTER_LINKER=/path/to/buster-ld`,
buster's own linker links both executables (#5848). `buster-ld`'s link then has
`--startup-applies-irelative`: its entry is `buster_ld_entry`, which jumps to
glibc's `_start`, and the linker accepts no entry but `_start` as one that
applies the IFUNCs' relocations unless the line says so. Give a copy of
`build/buster-ld`, since the build replaces that file. In a static tree built by
any linker, `./build.sh build --config Release --target compiler --target
buster-ld --target own-linker` links both again from the same objects with the
tree's own `buster-ld`, into `CONFIG/own/`, which the correctness inventory
tests on every change. `build/compiler`'s link there has a script
(`cmake/OwnLinker.ld`), so that `buster-ld` is tested on one as well. lld links at `-O0`, which keeps each
object's strings in its order rather than merging the objects' in their hashes'
order: a compile's comparisons of its options against their names then read a
few pages of the pool, which took 7% to 14% off a small compile from a cold
start on the 9700X, for 1.8 MB more of the executable. The configure step's status line
says which (`static: TRUE`), and the code sees it as `BUSTER_HOST_STATIC`. A static executable's `dlsym(RTLD_DEFAULT, ...)`
finds nothing, and a `dlopen`ed library would bring a C library of its own,
whose `tmpfile`'s `FILE` this one's `fclose` can't free (the interpreter's
programs and the tests' libm oracles, which took their host functions from
`test_libm.c`'s table, went with the C compile path in #5156). Nothing can be
preloaded into it either:
the tests that count a command's threads read the count its lanes write at exit
to the file `BUSTER_TEST_THREADS` names (`lane_threads_report`), which a
dynamic executable's preloaded counter of `pthread_create` must match. Its start doesn't register its
`.eh_frame` with libgcc's unwinder, as `crtbeginT.o` would where glibc's
`pthread_exit` links the unwinder in: libgcc 13 and later sort every FDE at
that registration, 1.16 million instructions of an empty file's 1.41 million.
The link wraps `__register_frame_info` and `__deregister_frame_info` into
`main.c`'s functions that do nothing (`--wrap`), libgcc finds the frames
through `_dl_find_object` instead, as in a dynamic executable, and `test-lanes`
checks that `backtrace` walks them. A dynamic link takes libm only as needed.

The post-link step copies the linked executable (it baked the encoder's tables
into the copy, #590, until #5396 deleted the bake with the encoder). The stack-protector policy is pinned (#916): `-fno-stack-protector`,
and the step fails an executable whose objects reference `__stack_chk_fail`,
which the toolchain's configured default would have added back (in the
objects, since a static link's libc.a defines and calls it itself).

`BUSTER_DEBUG_INFO=0` builds without `-g`, which took a fifth of the build's
time; CI builds so, since nothing there reads it (clang's code then differs in
a few functions' stack slots).

### Files and programs

[The structure](../structure.md#build) is the design. In short:

- **Each `.c` file of the base, the linker, their tests and `build/compiler`'s
  tools compiles alone,** and says in its header what others may use. The
  [modules](../modules.md) say who may use whom.
- **In a modules build each file is an object,** `CONFIG/objects/PATH.c.o`, and
  `build/compiler` and `buster-ld` are linked from the same ones. Develop, Debug
  and the sanitizers build so.
- **`buster-ld` as one file** is `src/buster/unity/buster-ld.c`. It includes all
  that the program is made of, inside of an attribute that keeps every name in
  the program, as `static` does. Release builds this one, and one clang command
  does too. It has the machine code that it had as one hand-written unit.
- **Each benchmark of `build/compiler`** is such a file as well,
  `src/buster/unity/benchmark-*.c`, with a copy of the modules that it measures.
  The build has no other form of them.
- **CMake reads the same files** to know which objects a modules build of a
  program needs, so there is one list. `modules check` holds it against
  `modules.txt`.

**Regression programs are runtime data** (#2053, #3629): a suite's ordinary inputs,
expected outputs and case list live under `src/samples/`, which the tests read when
they run, so that editing a case or adding one compiles and links
nothing. A new ordinary regression program goes there, not into a C string:
the foreign linker's link-order cases are under `src/samples/linker/`.
C keeps what isn't data: independent oracles, generated inputs, guarded
memory and the checks themselves. Nothing under `src/samples/` is a build input:
no generated C array, `#include` or `#embed` brings it back.

**A new file:**

| It is | Where it goes |
| --- | --- |
| Code of a module of the base or the linker | Its module's line in `src/buster/tools/ci/modules.txt`, and `src/buster/unity/buster-ld.c` |
| A test or a test's helper | `src/tests/`, with the path of what it tests, and `BUSTER_COMPILER_TESTS` in `cmake/BusterSettings.cmake` |
| A tool of `build/compiler` | `BUSTER_COMPILER_SOURCES` there |
| A test of a base module by itself | A line `test` in `modules.txt` |

**Whose each file is** (`build-regression --ownership-only`): each of these files
has to be in the build once, or in the check's short list of files that another
program compiles, and none may include another's code. A test file that no
program had would be missing without a word. And no command of
`correctness.tests` may compile a program's entry, such as `app/ld.c`, alone:
the rest of the program is in its own file. The check reads the sources, needs
no build and takes 0.3 s. The correctness inventory runs it, also on a pull
request that doesn't start the build workflow.

```sh
cc -std=c17 -O2 -Wall -Wextra -Werror -o /tmp/buster-build-regression src/buster/tools/ci/build_regression.c
/tmp/buster-build-regression --ownership-only
```

`src/buster/tools/ci/hosted-product.c ownership` runs the same heading of the
inventory before `pack` or any parallel correctness suite, and the product's
record holds its pass. A failed check removes any earlier pass, so that product
cannot be packed. A bundle with two revisions runs each one's own check, since
the older one can have another layout.

### The editor

`build/compile_commands.json` has a line for each of those files, with the flags
of a modules build and without the precompiled header. CMake writes it when it
configures, so it is there after `./build.sh configure`, before anything is
built. clangd looks in `build/` by itself, so neovim needs no setup: it finds no
error in any of the files, and jumps from a call to a definition in another
module.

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

CTest's tests run the configuration's own executable: `build`
(`parallel-runner`) checks what the build made and needs nothing else;
`correctness` runs the whole inventory, `src/buster/tools/ci/correctness.tests`, through
that executable's parallel runner, which gives each command the executable as
`BUSTER_COMPILER`, and the tree's settings to the commands' own `./build.sh`
calls. The inventory needs CI's tools ([CI](../ci.md)) and
every core, so it runs alone. `./build.sh test --config Debug -- -L build`
runs the first label in Debug.

## Develop

The edit loop's configuration, and `./build.sh`'s default since 2026-11-13 (#2559).
Time and benchmark Release, never Develop.

Each file is an object, made in two steps:

```text
FILE.c --clang, precompiled system.h, no LLVM pass--> FILE.ll      Reading
FILE.ll --clang -x ir -O1--> FILE.ll.o                             Optimizing, only if the text has changed
```

- **An edit of a header costs the reading alone,** if it changes no code. After
  a new declaration in `base.h` clang reads some 90 files again, optimizes none
  and links nothing.
- **`src/buster/system.h`** lists the system's headers and is precompiled, once
  for the code and once for the tests. A file includes what it uses all the
  same, so that it also compiles alone.
- **The code is the same as from one command.** `build_step ir` writes the text
  anew only if its bytes differ. A new line in a header would change them if the
  debug information had the place of each declaration that a file calls, so
  Develop compiles with `-gno-call-site-info`.
- **The tests aren't optimized** (`-O0`), in any configuration: they take
  longer to compile than to run. What ships is tested at `-O3`, since CI's
  ordinary row builds Release.
- **DWARF 4 line tables** (`-gdwarf-4 -gline-tables-only`, whatever
  `BUSTER_DEBUG_INFO` says): functions and lines, no variables. `perf` and
  backtraces work, and a debugger's `print` doesn't. Debug is for that.

**What it takes:** [the trial's record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/linker-modules-trial-6269-2026-12-28)
has the times on the 9700X, clean and after edits, before the move and after it.

**The benchmarks are left out:** no test runs them, and each takes long to
compile. `build_step absent` writes `Develop/objects/absent.o` from their
sources, a stand-in for each `run_*` entry, which says that the command is
Release's and Debug's, and fails.

**A sanitizer tree leaves them out of every configuration** (#2639), local and
hosted alike, and so does a fuzzing build. `BUSTER_OMIT_BENCHMARKS=1` does the
same in an ordinary tree (#4617), a `-nobench` tree of its own. The hosted rows
set it (`hosted-correctness.yml`), whose runs call none of those commands.
`build.yml` and the 9700X's benchmark builds keep the default, `0`.

**A sanitizer's or a fuzzing tree compiles each file in one step** and without
the precompiled header, so that CI's cache of objects knows the commands.

**Checks.** `build-regression --develop-only` (and the full regression, in the
Build workflow) builds Develop beside Release and checks that

- Release's executable doesn't change, and switching builds nothing;
- no test is optimized and everything else is;
- a benchmark's command names Release;
- both executables link the same shared library from clang's `-O2` and
  `-O0 -g` objects of `src/buster/tools/ci/build_regression.c`;
- a chain of edits optimizes just the files whose code they change: a function
  behind a file's last one and one in front of its first line, one in a test, a
  declaration in `base.h`, in `system.h` and in front of all others in
  `arena.h`, and a constant that one file uses;
- after them, and after they are undone, `build/compiler` and `buster-ld` are
  byte for byte those of a clean build.

## The programs as one file

`./build.sh --unity` builds the programs that ship as one file in every
configuration, and `--unity=off` in none, each in a tree of its own. By default
(`auto`) Release does, but not a sanitizer's or a fuzzing tree. Today that is
`buster-ld`. The C compiler's programs, which are one file each, come into this
build with Mod 5 of [the restructuring](../structure.md).

- **For one file:** 40% less work in all, and clang sees the whole program, so
  no function is there for somebody outside.
- **Against it:** one thread, everything again after each edit, and minutes
  under a sanitizer.

## The splitters

`BUSTER_PARALLEL_CODEGEN=1` splits LLVM's code of a one-file program and
compiles the pieces at once. It is off by default since each file is an object,
which made most of its work unnecessary. Mod 9 of [the
restructuring](../structure.md) times it for the programs that are still one
file, and it is kept or deleted by the result.

- **Behind the optimizer** (`src/buster/tools/codegen/split.c`): eight parts of
  about the same cost, in the order of the functions, and
  one with the variables. The linked code is that of a whole compile, but for
  the padding between the parts.
- **In front of it** with `BUSTER_RELEASE_PARTS=1`
  (`src/buster/tools/codegen/presplit.c`), in a `-parts` tree: an edit then
  repeats only the parts that it changes. The code is another one, and measured
  slower in 11 of 69 benchmarks, so nothing is timed with it ([the
  record](https://github.com/buster14a/buster-performance/tree/e9ad4b3e8/docs/measurements/release-in-parts-renewed-2559-2026-11-14)).
- **`build_step merge`** joins the parts with a relocatable link and makes each
  name local again that the program doesn't offer. A name that a function's
  assembly text spells can't be renamed there, so such a function takes it as an
  operand (`buster_ld_entry` does).
- **The tools** come with the configured clang, at its version: `llvm-config`
  with LLVM's C API headers and library, `clang++`, `llvm-nm`, `llvm-objcopy`,
  `llvm-readobj` and `ld.lld`. Without one of them the configuration fails. A
  system library that `llvm-config` names by a path which the host lacks links
  by its name instead, or by its runtime file's path (#2628).
- **Not with** fuzzing or `BUSTER_BUILD_DEFINES`.

The splitters' first comments have their rules, each with its reason, and
[A faster stage 1 build](../stage1-build-design.md) the design and the
measurements, all of them of units that are gone.

`build-regression --parallel-codegen-only` runs both splitters and the join on a
small project, also under AddressSanitizer and MemorySanitizer. The full
regression builds `buster-ld` in both ways, checks the order of the start's
functions, and links a program that has to run.

## The start's code order

A program's code is spread over its file, and the kernel maps the stretch of 64
KB around each fault (fault-around). So where lld or `buster-ld` links it
statically, the functions that a small link runs go first in `.text`, together,
by a symbol ordering file: `cmake/BusterLdStartOrder.txt` (#1444, #5848). A small
link then faults in 15 fewer 64 KB windows, which took 2% off a hello PIE's link
on the 9700X and nothing off a large one.

- **The list** has a line `- NAME` for each function: those of a hello
  program's links, then the C library's variants that the 9700X's CPU chooses.
- **Every static build compiles with `-ffunction-sections`,** whatever its
  linker, so that switching `BUSTER_LINKER` relinks alone.
- **A function that is gone or renamed** matches nothing and stays out.
- **`build/compiler` has no order.** It had one until its units went (#6269),
  with a link script, which is why `exit_helper.c` still knows that script's
  marks ([below](#the-executable-in-huge-pages)).

Refresh the list when the linker's code has moved, from a Release build on the
9700X under its lock. `start-trace` runs a command with a breakpoint at the
entry of every function of its executable, each removed as it is reached, and
appends the addresses of the functions that it ran to a file, a trace a command
(with `BUSTER_EXIT_HELPER=0`, as the list's header records):

```sh
ld=$(dirname "$(./build.sh print-output --config Release)")/buster-ld
./build/compiler start-trace link.txt "$ld" LINKER_ARGUMENTS...
readelf -sW "$ld" > symbols.txt
./build/compiler start-order symbols.txt link.txt > body.txt
```

The arguments are clang's own for lld, for links on one lane, on the default
lanes and `-static`. Give the files in the commands' order, the smallest first:
the functions stand in the order of the first file that ran each, and those of a
file of several traces by how many of them ran each. The header names the
revision, the host and the commands.

perf's samples (`perf record -b -e instructions:u -c PERIOD`, `perf script
-F ip,brstack`), which made the list before, are still read. They miss
functions that run briefly.

## The executable in huge pages

The measurements below are the C compile path's, which #5156 deleted; the
link and exit mechanics they measured remain.

A process maps its executable from the page cache as it first runs or reads
it, 16 pages of 4 KB a fault, and its exit unmaps each page again. A unit of
musl's compiled by a process of its own took 186 faults in the executable,
140 of them in its code and read-only data (#2873's census); `-c sqlite3.c`
took 216, 151 of them there. Where the page cache holds
a 2 MB range of the file as one huge page, and the range starts on a 2 MB
boundary in memory too, one fault maps all of it, the exit unmaps it at
once, and the instruction TLB holds it in one entry (#2873).

- **The link:** a static link places every segment as far from its bytes in
  the file as a multiple of 2 MB (`-z max-page-size=0x200000`, any linker).
  `build/compiler`'s start order script also began its code on a 2 MB
  boundary, until that script went with the units (#6269). Before, the text was a page off
  its place in the file, and the kernel could never map it by huge pages. The
  segments' contents are the same; the file is up to 2 MB longer, and the
  addresses between segments skip to the next 2 MB.
- **The data a compile only reads** (#2886): the baked tables and the
  compiler's own objects' `.data.rel.ro` had a segment of their own, from a
  2 MB boundary before the code, which the bake made read-only so that the look
  below asked for its ranges as for the code's. #5396 deleted the bake with the
  encoder whose tables it baked, and the script no longer places that data:
  it is in the RELRO segment with the C library's.
- **The asking:** the kernel makes a huge page of a file's pages for a process
  that lives long enough for `khugepaged` to reach it, which a compile
  doesn't, or when asked (`MADV_COLLAPSE`, Linux 6.1, of a kernel with
  `CONFIG_READ_ONLY_THP_FOR_FS`). So the exit helper asks (`lane_exit_look`,
  `exit_helper.c`), after its command has gone, which no compile waits for. The
  huge pages stay in the page cache, for every later process, until the
  kernel reclaims them or the file is written: an executable's first runs
  ask, and the later ones find them.
- **The probe,** which no program has any more since #6269 (`exit_helper.c` asks
  whether a link has its marks): the link script left the first 128 KB of the
  code it placed empty (`buster_start_probe`), two windows of the kernel's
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

## Experiments

`./build.sh shifts DIRECTORY SOURCE SHIFT...` builds the executable, then links
the same objects into `DIRECTORY/compiler-SHIFT` for each SHIFT, with that many
bytes of padding in `.text` before SOURCE's code (`build_step shift-padding`),
a multiple of its `.text`'s alignment, for `time-runs` to compare builds over
their code's placements (#509, "Comparing two versions" in
`docs/profiling.md`): the same code ran up to 2% faster or slower so on the
9700X. The padding is a section of its own, `.text.buster_shift_padding`,
with the source's `.text`'s alignment and `SHF_GNU_RETAIN`, which the linkers
place right before the source's object; the step fails when the linker dropped
it. SOURCE is a file's name or the end of its path: `resolve.c` is the
linker's and `tests/linker/resolve.c` its tests. Such a
shift moves code to other pages and 4 KB offsets but not within its 64-byte
lines, where a function's place can change a small benchmark's time by more:
on main before #5156 such a shift moved a benchmark's loop by 16 to 48 bytes
and ran it up to 1.5% slower, and another up to 4.8% (#2728).

## Regressions and timings

`src/buster/tools/ci/build_regression.c` (the `Build` workflow, on GitHub's runners)
checks a fresh, an unchanged, an edited, a failed, an interrupted, a
terminated and a switched build, an invalid setting, a configuration's clean,
a clean and a `clean --all` during a build,
the settings that change one step, hostile inherited/cached flags, the presets,
the forms of the programs that ship (`--unity`), the print commands and shifts:
what runs, what is published and what is left behind, not how
long it takes. Its `clean --all` check removes every tree under `build/cmake`
first.

The workflow runs it as three drawn items (#4618), each `build-regression
--shard K/3`: the full run is a table of steps, each owned by one item, and an
item runs its own in the full run's order, so every check runs once over the
three. Item 1 has the fresh tree, where each configuration must have a rule for
all that its programs and `check-call-graph` need, `clean --all`, the
incremental, configuration, failure, preset and experiment checks; item 2 builds Release
and runs the Develop checks; item 3 the checks that build no
compiler and `buster-ld` in parts, in its own tree. `--shard` refuses an
N other than 3, which `drawn.yml` passes from the take's count, so a table
that named another count of items can't leave checks unrun. With no argument
it runs every step, in order. In a 4-CPU container the items take 226, 35 and
28 s.

What a source reads, and so what an edit of it has to rebuild, is asked of the
compiler (`-MM`) and compared with Ninja's plan. So a rebuild that the build
forgets is found, whatever the build's own records say.

`build-regression --flags-only` runs just the fresh-tree flag checks:
independent hostile `CFLAGS` and `LDFLAGS` through `build.sh`, direct CMake and
a preset, plus hostile global and Debug/Release cache flags. It checks compiler
probe logs, the generated compile/link commands and real compiles in both
configurations; the full harness also builds the executable with both hostile
environment variables. The focused mode cleans the selected `build.sh` tree.
The build's clean, unchanged and edited timings come from the
9700X under its lock, with their raw records in
[buster-performance](https://github.com/buster14a/buster-performance).

`build-regression --driver-only` checks the build driver's actual version,
description and publication helpers in a disposable directory, without building the compiler.
It checks version thresholds, publication without a database copy when the
contents match, changed and missing databases, copy fallback, a tree with
`buster-ld` but no executable, and staging failures that must preserve both
published files. The full harness runs these
checks too. Keep these behavioral checks when changing the wrapper's fixed
overhead; no-op timing thresholds would be sensitive to runner load.

### Comparing build times

`wf_bench --build-times` (`src/buster/tools/dev/bench_times.c`) says whether a
change makes the build slower than its merge base's, on the 9700X. It is for a
change of the build or of the files' structure, as the steps of
[the restructuring](../structure.md#build-times) are.

```sh
clang -O2 src/buster/tools/dev/bench.c -o build/wf_bench -lm
build/wf_bench --build-times build build/times-6269
build/wf_bench --build-times send build/times-6269 claude-6269 "Build times of the base modules (#6269)" https://github.com/buster14a/buster/issues/6269
build/wf_bench --build-times report build/times-6269   # 0 every build passes, 1 not every one, 3 not finished
```

- **It builds everything that ships,** with the 9700X's clang: clean in Develop
  and in Release, and in Develop after one of five edits. CMake doesn't know the
  C compiler's programs yet, so while a tree has `drivers.flags`, the harness
  builds them beside `build.sh`, with Ninja and the same flags.
- **The edits** are a declaration in the header that compiler and linker share,
  one beside the system's headers, one beside the arena's, a changed function of
  the linker and one of the C compiler. Each is a text that stands once in its
  file and what replaces it, in `times_scenarios`. If the file changes there,
  change the edit: `wf_bench --build-times edits` fails until you do, and CI's
  policy job runs it.
- **The system's headers** are precompiled from `src/buster/system.h`. A tree from
  before Mod 4b of [the restructuring](../structure.md), which has no such file,
  gets this edit in `base.h`. In one that has it, a build has no time unless it
  makes both of the precompiled headers after the edit, `Develop/system-code.pch`
  and `Develop/system-test.pch`. Others don't count.
- **A round is base, head, head, base,** and every other one head, base, base,
  head, so that neither has the better places. Its ratio is the head's two times
  over the base's two.
- **The limit is 1%,** for wall time and CPU time, by the 95% interval of the
  rounds' mean ratio. A build *passes* if the upper end is at most +1%, and is
  *slower* if the lower end is above it. Anything else gets five rounds more, up
  to 15. A build that is *undecided* then doesn't pass either: the pull request
  shows its numbers, and only the owner can accept them.
- **The wall time of a clean build may stay open.** It ends with one long
  compile and scatters by 2% to 3% from round to round, so deciding it would take
  60 to 150 rounds. After 15 its CPU time decides alone, and the report says
  *wall time open*. If it is shown to be slower, the build fails all the same.
  One that is 4% slower is found in at least 96% of the cases, one that is 3%
  slower in 72% (Release) or 93% (Develop), and an unchanged one fails in 1%.
- **The 95% are those of one look,** and a build that is open gets up to two
  more. So one that is exactly 1% slower passes in about 6% of the cases, and
  one that is 1.5% slower in 1.3% at most, if a round's noise is 2% or less.
- **What it can't find:** a build that is 0.5% slower passes, though the table
  shows it. Small losses that add up are found by the two checkpoints of the
  restructuring.
- **Only whole rounds of one toolchain count.** Each hold hashes clang, lld,
  CMake, Ninja and the libraries that they load. When that changes, the
  comparison ends and has to start over. A round with a line or a number that
  the harness doesn't write is timed again.
- **Both trees are what was sent.** Each hold compares them with their archives,
  whose hashes are in the manifest, and exports one that differs anew.
- **A hold that was cut short leaves nothing behind.** `build.sh` runs Ninja in a
  process group of its own, so its build can go on and make objects of an edit
  that has been taken back. So each hold gives what it starts a name in the
  environment, `WF_BENCH_HOLD`. The next hold ends the processes that have it, and
  no others, and exports both trees.
- **`BUSTER_TIMES_ONLY`** names some of the builds for `build`: `release`,
  `develop`, `base`, `system`, `arena`, `import` and `lower`, each once. Any other name ends
  the command. **`BUSTER_TIMES_BASE`** is another base.

### Versioned build scenarios

`src/buster/tools/ci/build-scenarios.c stage NEW_DIRECTORY` stages the exact reviewed
[version 3 harness](https://github.com/buster14a/buster-performance/tree/d4d0573ac678ee0a3f56cd1867aa5d2cc0d4499c/docs/measurements/build-scenarios-2040).
The hosted policy job qualifies its Ninja observer and all nine scenarios
against a small real CMake/Ninja graph, including stale-output rejection and
failure restoration. These functional checks run on standard hosted runners.
The harness's
`profile author` command lists the trusted author-request cases. The
`profile nightly` command includes those cases plus the shared header, a
file two of `main.c`'s units include, the generated input, the debug
information option and the link-only input. Version 3 (#5400) measures trees
from after #5396, which deleted the post-link bake that version 2 counted, and
edits files that still exist where version 2's leaf and checker cases edited
files that #5156 deleted. Its cases are of `main.c`'s units, so they fit trees from before
Mod 4b of [the restructuring](../structure.md). For later ones there is
[`wf_bench --build-times`](#comparing-build-times). Prepare each paired block from exact source commits before
requesting the Benchpress lock. The harness guide gives the commands,
core allocation, cache modes and evidence fields.

The preparation seal covers the source inventories, modes and link
targets as well as file contents, source/tree identities and the observer.
`bash "$harness/run.sh" verify PREPARED_DIRECTORY` rejects altered input or
an existing build tree before a block starts. Generated-input qualification
reorders existing functions and requires a changed executable, zero compiles
and one relink. The observer distinguishes the dry run's potentially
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
profiles can run through the documented Benchpress command; wiring them into
automatic requests and continuation (using the infrastructure from
[#1432](https://github.com/buster14a/buster/issues/1432) and
[#2036](https://github.com/buster14a/buster/issues/2036)) is separate. The block
records descriptive observations with an inconclusive verdict until
there is a calibrated build-timing plan.
