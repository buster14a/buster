# Hosts: AVX2, Arm, macOS and Windows

This is a design. Buster's own programs run only on Linux x86-64, on CPUs with a recent AVX-512 set.
[#6265](https://github.com/buster14a/buster/issues/6265) tracks the work with [the structure](structure.md) and [the
targets](targets.md), and [#5672](https://github.com/buster14a/buster/issues/5672) the AVX2 version, whose first two
steps are merged: the check at the start, and flags that match it.

**Status.** Of [the steps](#the-steps) Host 5 is built ([#6274](https://github.com/buster14a/buster/issues/6274)). Each of
the others gets an issue that a session can start from, and the owner starts the sessions.

**What is measured and what is planned.** Counts of the source are from `main` at `a4b4b48f`. Times are the Ryzen 7
9700X's unless the text says otherwise, and each estimate says that it is one.

## In brief

- **The same programs, the same output.** For one input every host writes the same object, byte for byte, with the
  same messages and exit status.
- **One system layer and one vector layer** hold what differs. The engine's code is the same everywhere.
- **On Linux x86-64 one file holds two complete programs:** the Zen 5 version, which stays as fast as it is, and the
  AVX2 version for other CPUs.
- **AVX2 first,** then Linux on Arm, macOS and Windows. The compiler comes first, then the linker.
- **Zen 5 stays the machine that Buster is tuned for.** The other versions have no speed target.

## Words

- **Build machine, host, target.** Buster is compiled on the build machine, runs on the host, and writes code for the
  target. Each host's programs are built on that host, so the first two are always the same system.
- **Three instruction sets, kept apart:** what Buster's own programs need (their *version*), what a generated program
  may use (`-march`), and what the target's ABI assumes. None follows from another; only `-march=native` asks the CPU.
- **Versions.** The *Zen 5 version* needs the AVX-512 set in `isa.h`, which Zen 4 and Intel's server CPUs from Ice
  Lake on have too. The *AVX2 version*, which the flags call `v3`, needs x86-64-v3 with AES-NI and a system that saves
  the AVX state. It is built with `-march=x86-64-v3 -maes`.
- *Code* and *file* are [the two levels of "the same"](structure.md#the-same-code).

## Decisions

The owner's, of December 21 and 23, 2026:

| Question | Decision |
| --- | --- |
| Hosts | AVX2 on x86-64, Linux on Arm, macOS on Apple chips, Windows on x86-64 and Arm. No Intel Macs, no x86-64 without AVX2 |
| What Buster writes there | Linux x86-64, as today. Other output is the targets' work |
| The AVX2 version | In one file with the Zen 5 version. It ships once its output is byte-identical, whatever its speed |
| Dispatch | Once, at the start, from the CPU's features. Never for a single function |
| Hand-written AVX2 routines | One ranked list, from which the owner picks once |
| Order | The compiler first, then the linker |
| Speed on the other hosts | No target. GitHub's runners measure what they can |
| CI | Every host on every pull request |
| Downloads | Not yet. One command builds the files |

## What each host can do

| Host | Writes x86-64 Linux | Writes AArch64 Linux | `-run` | `buster-ld`, for x86-64 |
| --- | --- | --- | --- | --- |
| Linux x86-64 | Today | [Target 5](targets.md#the-steps) | x86-64 programs ([Run 1](targets.md#running-code)) | Today |
| Linux on Arm | Host 7 | Host 7 and Target 5 | AArch64 programs, after both and Run 1 | Host 13 |
| macOS on Apple chips | Host 8 | Host 8 and Target 5 | Refused | Host 13 |
| Windows on x86-64 | Host 9 | Host 9 and Target 5 | Refused | Host 14 |
| Windows on Arm | Host 10 | Host 10 and Target 5 | Refused | Host 14 |

What isn't offered is refused by name, with exit status 1.

## The system layer

- **`os.h` is the only way to the system,** but for [four named exceptions](#past-osh). The compiler has names of its own
  for 26 of its calls. The base and the linker call 41 functions with names such as `os_open` and `os_read`, because
  every module may include it. What the C library does with the system by itself stays with it: threads, streams such as
  `fopen`'s, `malloc`, `glob`, and what it reads of the process or the machine (`getauxval`, `sysconf`). Host 12 looks at
  these again.
- **Three implementations:** Linux (today's raw calls, inline), macOS (libSystem) and Windows (Win32). Starting
  `buster-opt` from `buster-cc` is part of it. Windows has no `execve`, so there the driver starts a child, waits, and
  returns its status.
- **Slower paths that exist today become the portable ones.** `BUSTER_WF_USE_MMAP 0` reads sources with `read`, and
  object output already falls back to `write` off tmpfs.
- **Nothing that only Linux has is assumed.** A header of our own replaces `<elf.h>` and is checked against glibc's.
  Section names and aliases go behind macros. The page of 4 KiB goes: Macs use 16 KiB, and Linux on Arm up to 64.
- **Names are matched exactly on every host.** macOS and Windows open `types.h` when asked for `Types.h`. There the
  layer compares every component of the path with its real name, parents included, and treats another spelling as
  missing, for `#include`, `__has_include` and the search order alike. A backslash in an `#include` is an ordinary
  character, as on Linux.
- **Other hosts** start through their normal C runtime, take Linux headers only from `--sysroot`, and refuse
  `-march=native`. On Arm the check at the start needs AES and CRC32, which ARMv8.0 leaves optional. Without them the
  program names what is missing and exits with 1, as x86-64 does today.
- **Memory and threads for the linker:** `arena.c`, `lane.c` and `exit_helper.c` are mostly tuning for Linux, behind a small
  interface (`arena_*`, `lane_*`). Host 12 adds a second, plain implementation, and proves it on Linux x86-64
  first. The daemon stays on Linux. Until Host 13 and 14, LLVM's `lld` links on those hosts.

### Results and errors

`os.h` has two forms. The *kernel's form* is an inline system call. The *C library's form* calls glibc's wrapper. It
exists because MSan, TSan and the static analyzer can't see what the kernel writes.

**The `os_*` functions are in `os_calls.c`, not in the header.** A call costs nothing next to the kernel's work. When the
header had them, clang inlined 85 of them into one part of the linker, and each build after an edit of it took 35 ms
longer. The engine's two inline calls stay in `os.h`, and so do the two functions that read the clock without the kernel.

| | The rule |
| --- | --- |
| **Results** | An `os_*` function returns what the kernel returns: a value, or an error from -4,095 to -1. `os_failed()` is the one test for that. `os_mmap` returns a number too, which becomes a pointer only after the test: a refused mapping can be -22, and `MAP_FAILED` is just -1 |
| **`errno`** | It stays as it was, in both forms. The kernel's form never touches it, so it also works before glibc has started, and `wf_gates` fails if `buster-cc` asks for it. The C library's form puts the old value back. So a caller that still reads `errno` goes wrong in every build, and not only in the one that ships |
| **Which form** | The C library's for MSan, TSan, ASan and the static analyzer. ASan's checks of buffers are in glibc's wrappers: with the kernel's form it misses a `read` past the end of a buffer |
| **The engine** | It keeps its raw errors, and its wrappers that return -1, in `os_names.h` in its own directory. The macros that give glibc's names to them, such as `open`, stand there too and stay the engine's own |
| **A refused arena** | `arena_failure.error` says why, and `errno` doesn't |
| **The clock** | `os_now_ns` is the monotonic clock in nanoseconds. It takes the C library's `clock_gettime`, which reads the clock without the kernel |

**The tests of `os`** run both forms in ordinary builds. A sanitizer build tests only the form that `os.h` picks for it,
and checks the choice: under MSan, a byte that the kernel's form has read still counts as uninitialized. **The linker's
tests** use failures of the kernel itself. A timer interrupts writes into a small pipe, a limit on the file's size cuts a
write short, and a file of `/sys` refuses to be mapped. In front of each, `errno` gets an unrelated value.

### Past `os.h`

| Who | Why |
| --- | --- |
| The start check: `host_tier_write` and `host_tier_exit` in `cpu.c` | It writes its message and exits by itself, before the program knows that its CPU can run the rest |
| The helper process: `lane_exit_syscall` and `lane_exit_clone` in `exit_helper.c` | It shares its caller's memory and thread-local data, so a call of the C library there could overwrite the caller's `errno` |
| The daemon | It stays on Linux |
| `buster-ldc` | It has calls of its own and no C library |

**[`modules check`](modules.md#the-check) refuses anything else** in the base and in the linker: a call of one of the C
library's 112 functions that reach the system, which `modules.txt` names in its line `calls`, or a `syscall` instruction.
The first two exceptions are single functions. What `exit_helper.c` does in the caller, such as reading `/proc/1/stat`,
goes through `os.h`.

## The vector layer

- **`isa.h` stays the only way in.** Without AVX-512 it defines the AVX-512 names that the source uses, on clang's
  generic 64-byte vectors. Seven shipped sources include x86's headers themselves today, and switch to it:
  `compiler/engine.h`, `compiler/opt/capture.c`, `compiler/opt/b2_soa.c`, `compiler/opt/x86_64/emit.c`,
  `compiler/opt/x86_64/enc.c`, `compiler/opt/ir.c` and `lane.c`. So does `compiler/opt/interp.c`, which only tests
  use.
- **Size:** 192 operations of `buster-cc` need more than AVX2 has, 220 of `buster-opt`, 196 of `buster-cxx` and
  231 of `buster-ld`, 320 in all. No shipped inline assembly uses AVX-512.
- **Most need one definition for every host.** In a trial the generic compare gave the same code as hand-written AVX2.
  Byte permutes, compress and expand, masked loads and stores, gathers and AES get code of their own for AVX2 and for
  NEON. Byte permutes and byte compress cost most on AVX2: 36, 60 and 108 instructions, against one to three.
- **Each operation does what its instruction does,** by Intel's definition and not by a common rule. Where that is easy
  to get wrong:
  - A masked load touches no page that the AVX-512 load wouldn't. A masked store writes only the selected bytes, since
    in the linker the others can belong to another thread. A mask either merges or zeroes.
  - Past the lane's width a logical shift gives 0, but an arithmetic right shift fills the lane with the sign.
    Rotates take the count modulo the width.
  - Saturating operations keep their sign, byte permutes ignore or use the index's high bits, and many operations stay
    inside 128-bit lanes.
- **Its test** compares each operation with the real instruction on random and edge inputs (counts at, below and past
  the width), between guard pages. Masks of up to 16 bits are tested in full. Wider ones are tested empty, full, with
  each single lane on and off, alternating, with every contiguous run, at each 16-byte boundary, and at random from a
  fixed seed. The test fails if shipped source uses an operation that its table lacks. Arm checks against frozen
  hashes of the results.
- **What it costs others:** a pull request that uses a new vector operation adds its AVX2 and NEON forms.
- **What needs no approval:** an operation that gives exactly its instruction's result, however it is written. A
  routine for one stage, an `#if` on the version in the engine, and a hand-written AVX2 `memcpy` go through Host 4's
  list. The engine never tests a feature while it runs.

## One file with two programs

- **The AVX2 program is a complete static executable,** linked at its own address and stored in a section of the Zen 5
  file that the kernel doesn't load.
- **On a CPU without the AVX-512 set** the start code opens its own file, maps that program and jumps in. That happens
  where today's start code refuses, before either program's C library has started. An ordinary run on Zen 5 never gets
  there. `--host-tier=v3` does, so the 9700X tests the loader too.
- **This replaces the two linked engines of #5672's first design.** The AVX2 program comes in after the Zen 5 program
  is linked, so a change to it moves nothing there and needs no placement check. Each program has its own C library,
  so the fault of the earlier trial can't happen, where a message from one version started the other.
- **What changes in the Zen 5 program:** the check calls the loader where it refuses today, the loader's code stands in
  a section of its own behind the engine's, and the ELF header counts one more section. No function of the engine
  moves. Data can shift a little, so one full comparison goes with this change.
- **It never overwrites anything.** The program is mapped with `MAP_FIXED_NOREPLACE`. If the place is taken, or the
  section is missing, cut short, changed or of another version, it refuses by name.
- **[One-process builds](one-process-builds.md#one-file-several-names) change the start code too:** there one file is
  compiler, linker and Ninja by its name. That is one program with one C library, not a second one stored in the file.

**The loader has to give the AVX2 program what the kernel gives a new one:**

| A new program gets | Here |
| --- | --- |
| Its segments, mapped from the file with their permissions | The loader maps them from the section, whose place in the file has to fit their alignment |
| Zeros in `.bss` | The loader clears the rest of the last page and maps the pages behind it |
| `AT_PHDR`, `AT_PHENT`, `AT_PHNUM`, `AT_ENTRY` | The loader writes the AVX2 program's. By them glibc finds the thread-local storage, and `exit_helper.c` the segments |
| The other start data, such as `AT_BASE` and `AT_EXECFN` | It stays, because it is the same for any static program from this file |
| The stack pointer and the registers at the entry | The loader restores them |
| A program break behind its `.bss` | It stays behind the Zen 5 program's, at a random place up to 1 GiB further on (measured on Linux 6.18). So the AVX2 program is linked above that, and `malloc` has to go on with `mmap` where the break can't grow |
| `/proc/self/exe` | It names the one file, and the other tools are beside that |
| `/proc/self/maps` | It shows both programs, so `perf` looks functions up in the wrong table |

**It isn't proven yet:** no such loader has run. A prototype comes first, with a second Zen 5 build as the stored
program. The right output alone doesn't count:

- **It is compared with the same program in a file of its own,** row by row of the table. A program for which a row
  can't hold is refused.
- **It passes** a compile, a message that makes glibc start late, threads and thread-local variables, `malloc` far past
  what the break can give, a link, and a forced version on Zen 5.
- **It survives** many processes at once, a start through a symbolic link, a file that is replaced or deleted while it
  runs, a hundred starts with random addresses, and `gdb` and `perf`. No two mappings overlap, and it still finds the
  tools beside it.

**If a row can't hold,** the other way is to copy the program into a `memfd` and start it with `execveat`. The kernel
then does everything in the table, and the Zen 5 program's layout doesn't change either. On such CPUs that costs a
copy and a second start, [0.19 ms more than from a file](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/wavefront-5253-5255-5292-link-jit-census-2026-12-17)
for a program of 2.3 MB on the 9700X. `/proc/self/exe` no longer names the file then, and some systems forbid it. The
owner decides, with both measured.

| CPU | Version | How it is tested |
| --- | --- | --- |
| Zen 5 | Zen 5, or AVX2 when forced | The 9700X, both |
| Zen 4, Intel's server CPUs from Ice Lake on | Zen 5 | Hosted runners |
| Skylake-X, Cascade Lake: no VBMI | AVX2 | Frozen CPUID values |
| AVX-512 hidden by the virtual machine | AVX2 | Frozen values, and a hosted runner |
| Zen 3, Haswell and later without AVX-512 | AVX2 | A hosted runner, QEMU's Haswell |
| Zen 1 and 2 | AVX2, with slow `pdep` and `pext` | QEMU |
| x86-64-v3 without AES-NI, x86-64-v2, or no saved AVX state | Refused, exit status 1 | QEMU's Nehalem, frozen values |

**The version never changes the output.** `-march=native` under `--host-tier=v3` still means the CPU that it runs on.

## The same bytes on every host

**An object depends on these inputs alone:**

1. The compiler: its revision, and the target that it was built for with its whole description.
2. The output configuration, as resolved: architecture, ABI, the instruction sets that are on and off, tuning, and the
   predefined macros that follow from them.
3. The command line as written, and the directory that relative paths start from. Its absolute path doesn't reach the
   object today.
4. The tree that the include paths can see: which names exist, and their bytes. A missing name counts too, since
   `__has_include` and the search order ask for it.
5. `SOURCE_DATE_EPOCH`, for a unit that uses `__DATE__` or `__TIME__`. Without it they read the clock, as in GCC and
   clang, and such a unit is outside the promise.

It must not depend on the locale, other environment variables (the compiler reads none today), the order of a
directory, addresses, padding or uninitialized bytes, hash seeds, or the C rules of the host.

- **`-march=native` is outside the promise between machines,** since the optimizer resolves it to the CPU that it runs
  on. On one machine it means the same for both versions. A test holds that: one CPU, one source, one explicit target
  and one revision give the same bytes from the Zen 5 version and from the AVX2 version.
- **The promise covers portable names.** Every host can store them: no control character and none of `\ : * ? " < > |`,
  no space or period at the end, no device name such as `NUL`, and no other name in the same directory that differs only
  in case or in Unicode form. Because names are matched exactly, such a tree means the same everywhere.
- **Outside that subset Buster reports a missing file, never another one.** Names beyond ASCII work, and are compared
  byte for byte, so a file system that rewrites their form makes them missing. Symbolic links are followed as the host
  follows them.
- **The comparison uses** a source root, since no absolute directory exists on all three systems, and from there the
  same relative paths written with `/`, an explicit `-march`, `SOURCE_DATE_EPOCH`, and one sysroot whose recorded hash
  covers names and bytes. It holds no symbolic links, and leaves out the eight pairs of Linux's headers that differ
  only in case, all netfilter's. A check lists every name in the samples and that sysroot that isn't portable, and
  fails. Messages name paths as written, so they must be identical too.
- **Line endings:** nothing stops Git on Windows from rewriting every sample with CRLF today. A `.gitattributes` rule in
  Mod 2 does.

**Constants** can't be folded with the host's own number formats, or other hosts would silently write other objects:

| | Linux x86-64 | Linux on Arm | macOS on Arm | Windows |
| --- | --- | --- | --- | --- |
| `long double` | 80-bit | 128-bit | 64-bit | 64-bit |
| `__float128` | yes | no | no | no |
| `long` | 64-bit | 64-bit | 64-bit | 32-bit |
| plain `char` | signed | unsigned | signed | signed |

- **[The types design](c-types-and-constants.md#what-the-target-and-the-host-decide) has the answer:** `WfReal`, functions
  for all arithmetic in integer code, their rules, and why neither Berkeley SoftFloat nor compiler-rt was taken over. Host 5
  built them, `c_wavefront_number.{h,c}`.
- **One arithmetic for everyone:** the lexer, today's folding, the IR and both its interpreters have it. The constants of
  [#6202](https://github.com/buster14a/buster/issues/6202)'s slice C1, [Target 1](targets.md#the-steps) and later the C++ and
  Rust evaluators go on from there.
- **The interpreters** compute `long double` as x87 does at run time, NaNs included, on every host (`wf_interp_x87`). Their
  `float` and `double` are the host's, whose NaNs can have another sign on Arm. Host 7 has to look at that where it compares
  results. And `printf` of a `long double` needs x87's format, or they refuse it by name.
- **The compiler's modules build with `-fsigned-char -ffp-contract=off`** on every host. The linker keeps
  `-funsigned-char`. On x86-64 the first is the default already, and neither changes a byte of the three programs.

## CI

- **The jobs are in a file of their own,** `hosts.yml`, and each starts with its step. They run in the queue, and the
  required check waits for them there. Pull requests don't run them ([why](ci.md#queue-only-checks)). Their target is 5
  minutes, and later the run's own aim, because the slowest job decides how long the queue takes.
- **Runners:** any `ubuntu-26.04` for the AVX2 version, `ubuntu-26.04-arm`, `macos-26`, `windows-2025` and
  `windows-11-arm`. All of these [labels](https://docs.github.com/en/actions/reference/runners/github-hosted-runners)
  exist and are free for public repositories.
- **The AVX2 job runs `wf_gates --arch v3 --linker clang` at first.** Without that option `wf_gates` builds `buster-ld`
  for the same CPU, and its AVX2 version only comes with Host 2. From then on the job uses the default linker, until the
  runner replaces `wf_gates`.
- **In the queue the AVX2 version passes every gate that the Zen 5 version does:** the fifteen gates (`v3-1`, `v3-2`, `v3-6`, and
  `calls` on `v3-3`), `msan` (`v3-3`), and `tsan`, `csmith`, `number` and `gen` (`v3-4`). `equiv` runs once for both versions, on `m1`, whose
  drivers have to write [the same objects](ci-wavefront-builds.md#why-equiv-runs-once), byte for byte. On a pull request `w1` checks only the
  vector layer and every use of it, which finds an operation without an AVX2 form. `v3-5` is the compiler's fuzzer. The linker's checks and its fuzzer run for Zen 5 only until Host 2.
- **An independent probe works out what a program should do on a machine:** run the Zen 5 version, run the AVX2 version,
  or refuse. `src/buster/tools/ci/vector-probe.c` does that for Zen 5 code today. The answer depends on the program and
  on a forced version: a Haswell must refuse a Zen 5 program and `--host-tier=zen5`, and run the others.

| The program | Then |
| --- | --- |
| Does something else than the probe expects | The job fails. So does a file with both versions that runs the AVX2 one on Zen 5 unasked |
| Does as expected, and that is what the job tests | The tests run |
| Does as expected, but the job tests something else | Another machine is drawn, at most four times as today. Then the job fails as "no suitable machine" |

- **Jobs for the AVX2 version force it** with `--host-tier=v3`, since many machines can also run the Zen 5 version.
  Every result names the version that ran.
- **macOS is the tight spot.** GitHub's Free, Pro and Team plans [run 5 macOS jobs at
  once](https://docs.github.com/en/actions/reference/limits). The busiest hour on December 22 had 52 runs, so each job
  would have 5.8 minutes at full load. The report gets the 95th percentile of the jobs' times and the wait for a macOS
  runner.

## The steps

Host 1 to 4 finish [#5672](https://github.com/buster14a/buster/issues/5672). Every new check first fails on a planted
fault. Issues name [entries of the inventory](structure.md#the-inventory), which keep their names when commands change.

| Step | Needs | Delivers | Done when |
| --- | --- | --- | --- |
| **Host 1** | – | The AVX2 version of `buster-cc`, `buster-opt` and `buster-cxx`: the vector layer, its test, `BUSTER_HOST_ARCH=v3`, a CI job | The gates pass on a CPU without AVX-512, with clang as the linker. Objects and messages match the Zen 5 version's, also when both run on one CPU, and so do `buster-cxx`'s tokens and declarations. The Zen 5 programs are the same *file* |
| **Host 2** | Host 1 | The AVX2 version of `buster-ld`, and of the programs that hold the linker's tests | The linker's whole inventory and TSan pass at `v3`, and so does `wf_gates` with its own linker. Linked files match. Until then the linker's checks run on Zen 5 only |
| **Host 3** | Host 1, Host 2, Mod 5 | One file with both programs, and `./build.sh dist`. **This ships AVX2** | The prototype's checks pass. It compiles and links under QEMU's Haswell and on a runner without AVX-512. Every CPU in [the table](#one-file-with-two-programs) gets its version or its refusal. Two comparisons of the Zen 5 program hold: before and after the loader's code the engine's *code* is the same and none of its functions moves, and with another AVX2 program everything that the kernel loads is byte-identical, but for the header's three fields about sections. One full comparison shows no loss |
| **Host 4** | Host 2 | What AVX2 costs in each stage, the ceiling, and the ranked list | The list is posted, and the owner has picked. Each pick gets its own issue |
| **Host 5** | – | 80- and 128-bit constants computed the same way on every host | They match x87, libgcc and glibc. Forced on x86-64, objects are identical. The Zen 5 version's *code* is the same, but for what replaced the C library's parser, and complex `*` and `/` |
| **Host 6** | Mod 3, this document | The portable half of the system layer | The Zen 5 version's *code* is the same. A build that forces the portable paths passes every gate |
| **Host 7** | Host 1, Host 5, Host 6, Mod 6 | Linux on Arm, and `SOURCE_DATE_EPOCH`. `--sysroot`, unless Target 4 has built it | The same objects, messages and exit statuses as on Linux x86-64. ASan and UBSan are clean. A CPU without AES or CRC32 is refused by name |
| **Host 8** | Host 7 | macOS on Apple chips | The same objects, messages and exit statuses |
| **Host 9** | Host 7 | Windows on x86-64, with the AVX2 code | The same, also with paths that are long or have spaces or characters beyond ASCII |
| **Host 10** | Host 9 | Windows on Arm | The same as Host 9 |
| **Host 11** | Host 7 | Nightly speed on GitHub's runners: `main` against the last nightly's revision, interleaved in one job, with CPU model and spread. It never fails a build | Each host reports MB/s and its change |
| **Host 12** | Host 2, Host 6 | Portable memory and threads for the linker | On Linux x86-64 it passes the linker's tests and links identical files |
| **Host 13** | Host 8, Host 12 | `buster-ld` on Linux on Arm and macOS | Linked files match Linux x86-64's |
| **Host 14** | Host 10, Host 12 | `buster-ld` on Windows, x86-64 and Arm | The same |

- **`--sysroot`** and the target's header search belong to Host 7 or [Target 4](targets.md#the-steps). Whichever starts
  first says so on #6265.
- **Header search, number formats and object layout belong to the target,** not to the host. So other targets come
  without changes to the hosts.

## What to watch for

- **Host 1.** These checks know only the Zen 5 version: `wf_b2_checker_alone` has a fixed list of files that the checker
  may include, so `isa.h` needs a place there. `changes_vector_policy` compares the first `#if` of `isa.h` with
  `vector-probe.c`. `wf_host_isa_linked` allows Zen 5's instructions, and at `v3` it must find any AVX-512.
  `wf_host_start_emulated` expects Haswell to be refused. `wf_wt_test_silicon_exec` runs AVX-512 code. And a program
  with the AVX2 version alone needs a message for `--host-tier=zen5`.
- **Host 3.** The segments' alignment is 4 KiB, and 2 MiB for huge pages. `llvm-strip` may drop the section.
  Today the start code takes `--host-tier=v3` out of the arguments, so it has to be handed on to `buster-opt`, and a Zen
  5 daemon may not serve an AVX2 client. Under `gdb` and `perf` the program runs to its end with the same result.
  Function names aren't required there, since Host 1's program with the AVX2 version alone has them.

## Risks

| Uncertain | Known when | If it goes wrong |
| --- | --- | --- |
| Whether the loader works, and costs Zen 5 nothing | Host 3's prototype, which can start at once | The `memfd` or another design, and that choice is the owner's. Nothing else waits for it |
| The AVX2 version's speed | Host 1 | It ships anyway. Host 4 ranks what to write by hand |
| Whether LLVM 23.1.4 has downloads for Linux on Arm and for macOS. Those for Windows [exist](https://github.com/llvm/llvm-project/releases) for both CPUs | The start of Host 7 and 8 | The images' own clang, without our hidden `-mllvm` flags. The checks compare what Buster writes, not how it was built |
| Whether five hosts keep up on every pull request | Host 8, from the times and the waits | GitHub can raise the limit on request. Moving a host to the queue alone would change a decision, so the owner makes it |

**The AVX2 version's speed, estimated.** The Zen 5 version's `-O0` compile of `sqlite3.c` takes [45.8 M
cycles](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/wavefront-4961-ceiling-2026-12-21):
28.3 M after mispredicted branches, 12.1 M retiring instructions, 5.3 M in back-end stalls. Twice the instructions would
give 1.3 to 1.4 times the cycles, three times 1.5 to 1.8. Host 4 replaces this with measurements.
