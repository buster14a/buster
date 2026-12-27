# Targets: AArch64 Linux first

This is a design. Buster writes code for x86-64 Linux only.
[#6265](https://github.com/buster14a/buster/issues/6265) tracks the work with [the structure](structure.md) and
[the hosts](hosts.md).

**Status.** Nothing of it is built yet. [Each step](#the-steps) starts only when the owner says so, and so does
[running code](#running-code). What this document fixes already is [the interface of a target's
description](#the-description-of-a-target), so that other work can use it.

**What is measured and what is planned.** What AArch64 does was checked with clang 23.1.8. Times are the Ryzen 7
9700X's. Counts of the source are from `main` at `a4b4b48f`.

## In brief

- **A target is described by constants,** chosen when Buster is built. No path that compiles asks for the target.
- **`-O0` stays x86-64's.** Another target has the optimizing path only: from C to the IR, and from the IR to its own
  code.
- **The reader, the IR and the register allocator are shared.** Operations, selection and encoding are the target's.
- **The first port waits until no function goes through x86-64's lowering any more.** Two pieces of work come before it
  and are worth having without it: binary128 and complex values in the optimizer, and a register allocator without
  fixed register counts.
- **Calls are tested against clang and gcc** in every pairing, because the corpora alone can't prove an ABI.
- **Other targets follow later,** one plan each. The existing linkers link them.

## Words

- **Build machine, host and target** are explained with [the hosts](hosts.md#words).
- **The first lowering** is `-O0`'s pass over each function in the optimizer today, whose code is thrown away. **B1**
  turns C into the IR. **B2** selects instructions and allocates registers, and **K-RA** is its allocator. **K-Emit**
  and the encoder make the code.
- *Code* and *file* are [the two levels of "the same"](structure.md#the-same-code).

## Decisions

The owner's, of December 22 to 24, 2026:

| Question | Decision |
| --- | --- |
| Targets in the long run | AArch64, RISC-V, Wasm and GPUs; freestanding, Windows, macOS, BSD and Android |
| The first one | AArch64 Linux, by this design |
| When a step starts | When the owner says so |
| The IR | Internal for now, perhaps stable later |
| Running code | An evaluator for constants, then a JIT if it is worth it. In the browser, whatever isn't too complex |
| The shared reader ([#6089](https://github.com/buster14a/buster/issues/6089)) | It is built, so the first lowering goes |

## Where a target meets the compiler

1. **At B1's emitter,** which makes the IR. The shared reader decides what the source means and which conversions
   happen. [The typed operations](wavefront-one-front-end.md#typed-operations) are this meeting point for binary operators
   and conversions. The other twelve come with C++'s IR emission, or with this port if it needs one sooner. Until then B1
   builds the IR with the target's sizes, signs and ABI classes. Either way a struct crosses as size, alignment and ABI
   class, and `va_*` get the list's address.
2. **One optimizer for each target.** `buster-cc --target=aarch64-linux-gnu` starts it, as `--wf-opt` starts
   `buster-opt` today, and passes the target's options on. If that optimizer is missing or of another version,
   `buster-cc` says so by name.
3. **`-O0` is x86-64 System V only.** On another target the optimizing path also runs without `-O`. What B1 can't do is
   an error there, since there is no `-O0` code to fall back to.
4. **The program's own errors are still found.** On x86-64 `-O0`'s copy of the reader reads a refused function again and
   words its error. A new target has no such copy, so it gets a third set of hooks for the shared text, which make
   nothing and only check. Their tests plant refusals in return types, parameters and bodies, before and after an error,
   and in functions that are held back until something names them.
5. **Existing linkers link new targets,** because `buster-ld` reads only x86-64 ELF. AArch64 output for it is
   [a step of its own](linker-suite.md#aarch64), which starts when the owner says so. Headers come through `--sysroot`,
   which the driver refuses today, as it does `--target`. Until one of Host 7 and Target 4 has built it, tests pass
   `-nostdinc` and `-isystem`.

| Part | Shared | For each target |
| --- | --- | --- |
| C to IR | The reader, B1, the IR and its verifier | [The description](#the-description-of-a-target) |
| B2 | Liveness, the register allocator and its checker, after Target 3 | Its operations and their tables, selection and its checker |
| Code | | K-Emit, encoder, relocations, unwind tables |
| Tests | The IR's interpreter, corpora, clang | Generated functions run natively, as [#6146](https://github.com/buster14a/buster/pull/6146) does for x86-64. The interpreter of x86 operations and `wf_objcheck`'s flow rules aren't ported |

## The description of a target

- **A target's name** is `x86_64-linux-gnu` or `aarch64-linux-gnu`. clang's longer spellings mean the same, and an
  unknown name is refused.
- **Seven parts,** each a header with constants, so that AArch64 Linux, macOS and Windows can share most of them.
  `target/` in the compiler's directory has a file for each part of each kind, such as `arch_aarch64.h`, `abi_aapcs64.h`
  and `format_elf64.h`, and a file for each target that includes its seven. `BUSTER_WF_TARGET` picks that file when
  Buster is built. A combination that no file describes can't be built.
- **Every property has one name and one owner,** so steps can start in any order. Until its owner builds the part, a
  property that a slice needs earlier goes into `compiler/type_target.h` under the same name, as [the types
  design](c-types-and-constants.md#what-the-target-and-the-host-decide) does.
- **The description has a version,** which [the files that Buster writes for
  itself](#files-that-buster-writes-for-itself) carry.

The names below stand behind `BUSTER_WF_TARGET_`. More can come with a step that needs them.

| Part, owner | Property | x86-64 Linux | AArch64 Linux |
| --- | --- | --- | --- |
| **Architecture,** Target 3 | `GP_COUNT` general registers | 16 | 31 |
| | `GP_FIXED`, never allocated | `rsp`, `rbp` | `sp`, `x16`, `x17`, `x18`, `x29`, `x30` |
| | `VEC_COUNT`, `VEC_BYTES` | 16 of 16, 32 or 64 bytes; 32 with AVX-512 | 32 of 16 bytes |
| | `FEATURES`, a bit for each and the set of each level | `compiler/opt/x86_64/isa.h`, which exists | ARMv8.0, and a bit for each extension that is used |
| | `EDGE_SWAP`, how a cycle of moves on an edge is broken | `xchg` | through `x16` and `x17` |
| | `BRANCH_REACH`, `TEST_REACH`, `CALL_REACH` | 2 GiB, –, 2 GiB | 1 MiB, 32 KiB, 128 MiB |
| **Data layout,** Target 2 | `LONG_BYTES`, `POINTER_BYTES` | 8, 8 | 8, 8 |
| | `LONG_DOUBLE_BYTES`, `INT128_ALIGN`, `MAX_ALIGN` | 16, 16, 16 | the same |
| | `UNNAMED_FIELDS_ALIGN`, whether an unnamed bit-field raises a struct's alignment | 0 | 1 |
| | `BIG_ENDIAN` | 0 | 0 |
| **ABI,** Target 2, saved registers Target 3 | `ARG_GP`, `ARG_VEC` | `rdi rsi rdx rcx r8 r9`, `xmm0` to `xmm7` | `x0` to `x7`, `v0` to `v7` |
| | `RESULT_GP`, `RESULT_VEC` | `rax rdx`, `xmm0 xmm1`, and x87's stack | `x0 x1`, `v0` to `v3` |
| | `STRUCT_VEC_MAX`, vector registers for one struct | 2 | 4 |
| | `STRUCT_LARGE`, a struct over 16 bytes | a copy on the stack | a pointer to a copy |
| | `RESULT_ADDRESS` | the first argument | `x8` |
| | `NARROW_EXTENDED_BY`, who extends a narrow argument | the caller, as in clang and gcc | the callee |
| | `VA_LIST` | an array of one struct of 24 bytes | a struct of 32 bytes |
| | `STACK_ALIGN`, `RED_ZONE` | 16, 128 | 16, 0 |
| | `RETURN_ADDRESS` at a function's start | on the stack | `x30` |
| | `SAVED_GP`, `SAVED_VEC` | `rbx rbp r12` to `r15`, none | `x19` to `x28`, the low halves of `v8` to `v15` |
| **Object format,** Target 2 | `ELF_MACHINE` | 62 | 183 |
| | `RELOC_*`, a number for each kind of reference | `R_X86_64_*` | `R_AARCH64_*` |
| | `EH_FRAME_TYPE` | `SHT_X86_64_UNWIND` | `SHT_PROGBITS` |
| **System,** Target 2 | `TLS_*`, the sequences for each model | initial-exec, local-exec | the same models, with a pair of relocations each |
| | `PAGE_MAX`, once Buster's own linker writes the target | 4 KiB | 64 KiB |
| **Toolchain,** Host 7 or Target 4 | `INCLUDE_DIRS` below the sysroot | `usr/local/include`, `usr/include/x86_64-linux-gnu`, `usr/include` | the same with `aarch64-linux-gnu` |
| | `HELPERS`, [each helper function](#what-aarch64-needs-beyond-the-description) with its signature | today's | binary128's and more |
| **Language,** Target 2 | `PREDEFINED`, a baked table of clang's macros | 413 | 427 |
| | `CHAR_UNSIGNED`, `WCHAR_T`, `LONG_DOUBLE` | 0, `int`, x87's format | 1, `unsigned int`, binary128 |
| | `SIZE_T`, `PTRDIFF_T`, `INTMAX_T`, `UINTMAX_T` | `unsigned long`, `long`, `long`, `unsigned long` | the same |

### Files that Buster writes for itself

They name their target and version: the IR dump (`WFIRBIN1`), the allocator's dump, encoder fixtures, the recorder's
records, and later header images and crate files. A reader refuses another target, or a version that it doesn't know,
before it reads the contents.

- **A change that an old reader would misread raises the version.** The dump has version 3 since
  [#6262](https://github.com/buster14a/buster/pull/6262), which gave each function its features. What a feature's bit
  means depends on the target, so the target goes into the next version.
- **Older versions aren't read.** The gates write their dumps anew, so nothing is lost.
- **The checksum covers the header too.** Today it starts behind the header, so damage to a target or feature field
  would go unnoticed.
- **Samples are stored:** one of the current version, one of an older one that is refused, and one with a planted wrong
  target. Records of measurements name host, version and target.

## The register allocator

K-RA is the last part of `compiler/opt/b2_soa.c`, 3,600 lines. By a rough count before
[#6103](https://github.com/buster14a/buster/pull/6103), when it had 3,100, a quarter never mentioned the register file,
half contained a register count or a set of 16 bits, and a quarter held x86's own rules. Target 3 counts again first.
[#6125](https://github.com/buster14a/buster/issues/6125) adds x86's second vector bank and keeps 16 general registers,
so this is left:

- **Counts and sets:** one vector of 16 lanes for the general registers, and masks of 16 bits for them in the allocator
  and for the saved ones. They become types and counts from the description. Sets of all registers have 64 bits since
  #6262, which also holds AArch64's 31 general and 32 vector registers.
- **Cycles on edges** are broken with `xchg`, which AArch64 doesn't have. There `x16` and `x17` are never allocated and
  carry those moves.
- **x86's own rules** move to `x86_64/` beside it: results that overwrite an operand, `rax` and `rdx` in division, `rax`
  in compare-exchange, and slots addressed from `rbp`.
- **Floating-point values are always spilled across calls.** That is right on AArch64 too if `d8` to `d15`, which a
  function must preserve, are left out. Using them is a later improvement.

## How AArch64 Linux passes values

By [Arm's standard](https://github.com/ARM-software/abi-aa/blob/main/aapcs64/aapcs64.rst):

- **Up to four equal floating-point members, or four equal short vectors,** go in as many vector registers, also when
  the struct has 32 or 64 bytes. The IR's class has room for two today.
- **Other structs up to 16 bytes** go in one or two integer registers, also with a `double` inside, which x86-64 would
  split. **Larger ones** go as a pointer to a copy, and such a result is written to the address in `x8`.
- **When the registers left aren't enough,** the whole struct goes on the stack, and so does every later argument of its
  kind.
- **An `__int128`, or a struct with a member of 16-byte alignment,** starts at an even register when it goes in integer
  registers. An `aligned(16)` on the struct itself doesn't count.
- **Narrow values:** the unused bits are unspecified. The callee extends the arguments that it uses, and the caller
  extends the result.
- **Variable arguments** follow the same rules, after C's promotions.

**A harness checks calls.** It runs every pair of caller and callee among Buster, clang and gcc, over generated
signatures. It covers the rules above and `_Bool`, empty, nested and overaligned structs, complex and binary128 values,
narrow results, promotions, and calls between units. Each failure is one of four: a listed x86-64 defect (some are open, as
[#6098](https://github.com/buster14a/buster/issues/6098)), a new one, an AArch64 one, or a case where clang and gcc differ.
It is [`wf_calls`](commands/wavefront-checks.md#generated-calls-wf_calls-6284), and `wf_gates` runs it for x86-64. For AArch64 it
compares clang and gcc so far, and Buster joins them with `--cc` and `--opt`.

## What AArch64 needs beyond the description

- **`va_list`** isn't an array there, so B1 has to ask for its address.
- **Complex binary128:** `_Complex long double` is a pair of binary128 values in two vector registers. The front end
  refuses that type today. x86-64 can go on refusing the spelling `_Complex __float128`, as gcc does. A test build
  accepts it, as clang does, so that Target 1 can test the type.
- **Atomics:** ARMv8.0 has no single instruction for a read-modify-write. The loop is one operation in K-Emit, so that
  no spill can land inside it.
- **Branches:** K-Emit replaces one that can't reach by its opposite and an unconditional branch, which reaches 128 MiB.
  A function that needs more is refused by name. Linkers extend calls. Oversized functions test each limit from both
  sides, forward and backward.
- **Helper functions:** what has no instruction is a call into libgcc, as on x86-64 today: binary128 arithmetic,
  comparisons and conversions (`__addtf3`), 128-bit division (`__divti3`), complex multiplication and division
  (`__multc3`). [Host 5's arithmetic](hosts.md#the-same-bytes-on-every-host) doesn't replace them, since it runs inside
  Buster. A call to a helper that the description doesn't list fails a test. A name alone proves nothing, so a program
  calls each one, is linked with libgcc and with compiler-rt, and has its results compared with clang's.
- **Refused by name at first:** `-g`, `arm_neon.h`'s builtins, SPMD and wide vectors, some variable length arrays,
  `cleanup`, and compound assignment to some `_Atomic` objects. This list is completed with Target 4.
- **Tests run** under `qemu-user` in a container and on GitHub's arm64 runners. An x86-64 job compiles until Host 7.
  From then on Buster runs there itself.

## The steps

Every new check first fails on a planted fault. Issues name [entries of the inventory](structure.md#the-inventory).

| Step | Needs | Delivers | Done when |
| --- | --- | --- | --- |
| **Target 1** | #6089's pull request A | binary128 and complex values **on x86-64**, through the whole optimizer: the IR, its verifier and interpreter, B1, B2, K-Emit and the helper calls. B1 refuses both today | With `--opt-strict` no function falls back for either, in arithmetic, comparisons, conversions, literals, arguments, results and structs that hold them. Results equal clang's. The tests that demand a refusal today demand support |
| **Target 2** | This document, #6089's pull request B, [#6202](https://github.com/buster14a/buster/issues/6202)'s slice T1 | The description, for x86-64 alone. The hooks that only check. The target's name in the files that Buster writes for itself | x86-64's programs are the same *file*. On x86-64 the hooks find every error that `-O0`'s copy finds, over the whole inventory of invalid programs. A dump for a planted wrong target is refused before its contents are read |
| **Target 3** | This document, #6125's last pull request | The register allocator without fixed counts, **on x86-64**, and the register part of the description | x86-64's programs are the same *file*. A test build with 31 general registers passes the allocator's checker on the IR of SQLite, Lua and RAD, which the gates write anew each time |
| **Target 4** | Target 1, Target 2 | AArch64 Linux, C to IR. The harness for calls. `buster-cc --target`. `--sysroot`, unless Host 7 has built it | Layouts and argument classes equal clang's. In the interpreter 219 of c-testsuite's 220 programs give the right output, and `00144.c` is stopped for its undefined behaviour, as today. The harness runs on x86-64, its known defects listed. The AArch64 optimizer holds no function of x86-64's emitter, ABI rules or encoder |
| **Target 5** | Target 3, Target 4 | AArch64 Linux, IR to code | c-testsuite, SQLite and Lua compile through `buster-cc --target` with `--opt-strict`, without a refusal or a fallback. SQLite, Lua and 219 of c-testsuite's programs give their expected output. `00144.c`, whose behaviour is undefined, only has to compile. Encodings equal LLVM's. The harness passes, and objects unwind. Branches within reach are direct, those past it are expanded, and calls past theirs get the linker's extension. Programs link with libgcc and with compiler-rt |

- **A part of Target 2 or 3 that can't stay identical** takes the 1% gate on the 9700X.
- **Target 1 is worth doing even if no target follows.** AArch64 needs it because its `long double` is binary128, which
  c-testsuite's program `00204.c` passes in structs. RISC-V and Wasm have the same format.
- **Target 3 writes the register part itself,** so it needs no Target 2.

## Running code

The trip from source to a running program is
[measured](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/wavefront-5253-5255-5292-link-jit-census-2026-12-17),
at `-O0` on one core. The smallest program takes 0.63 ms: 0.07 to compile, 0.46 to link, 0.11 to run. On SQLite and Lua
even a linker and loader that cost nothing would make the trip only 1.1 times as fast. An in-process linker
([#5253](https://github.com/buster14a/buster/issues/5253)), a JIT
([#5255](https://github.com/buster14a/buster/issues/5255)) and a `memfd`
([#5288](https://github.com/buster14a/buster/issues/5288)) were closed for that. What is left are many small pieces of
code, where the fixed costs weigh.

| Step | Needs | Delivers | Done when |
| --- | --- | --- | --- |
| **Run 1** | The owner's go. Better after Mod 5 | `-run`: compile, link to a temporary file that can be executed, run it as a child | c-testsuite's 220 programs give the same output and exit status as when linked by hand. Arguments, environment, working directory, streams and signals are passed on. A directory without execution, a full one and an interrupted run are tested. What the host can't run is refused by name |
| **Run 2** | Run 1. Only its macro part also needs R5's interface in [#6135](https://github.com/buster14a/buster/issues/6135) | A worker: a child that stays alive, runs many small pieces and recovers from bad ones. Then build-time code, and what Rust's proc macros need | Its own tests pass, with pieces that crash, exit, hang and start threads. Batches of 1, 10, 100 and 1,000 pieces are timed, split into compile, link, load, messages and run |
| **Run 3** | A measured workload of Run 1 or Run 2, and for its prototypes Run 2's worker | A JIT, inside the worker or inside the compiler, [in three parts](#a-jit) | The tests of Run 1 and Run 2 pass with it, and it keeps its 1.5 times. The compiler survives every bad piece |

**`-run`** is a convenience. It uses the ordinary linker, and writes the program into the first directory that allows
writing and execution: `$TMPDIR` if set, `/dev/shm`, `/tmp`, `/var/tmp`. Docker mounts `/dev/shm` without execution, so
that is checked, not assumed. If none allows it, that is an error by name. The file has a new name, belongs to its user
alone, and is deleted as soon as the program has started. Only a run that is killed in the moment between can leave it
behind. The program gets the arguments, environment, working directory and streams unchanged. `-run` waits as long as
the program runs, returns its exit status, and dies by the same signal. It runs what [the host can
run](hosts.md#what-each-host-can-do); emulators are the test runner's business.

**Where code may run:**

| Way | For | If a piece crashes, exits or hangs |
| --- | --- | --- |
| A child process | Any program, through `-run` | If it crashes or exits, `-run` reports it. A program that keeps running is no fault: `-run` waits, as a shell does, and passes signals on |
| A worker that stays alive | Build-time code, macros, many small pieces | A time limit ends the worker, or it ends by itself. The piece fails, and a new worker starts |
| Inside the compiler | Only pieces that can do none of that, by a contract that is checked before they run | It would take the compiler with it. So such a piece is refused or sent to the worker first |

- **Macros run on the host,** whatever the target is. So the worker keeps two compile contexts apart, and works only
  where Buster writes code for its own host.
- **R5 builds macros as programs that talk through shared memory,** which is what the worker makes. So the worker comes
  first. Then the interface for macros is agreed, and R5 uses it and passes its own tests.
- **`constexpr` and `const`** stay with the evaluator of #6135's step X2.
- **What a worker saves:** the start of a process. It saves the link only if a piece is linked once and called often, as
  a macro crate is, or if the worker loads objects itself. So Run 2 times each part.

### A JIT

The bar is 1.5 times, as for #5255. **Both sides are timed over the whole workload:** compiling, preparing, loading,
messages, running, and clearing up or recovering.

1. **The bound.** What could a JIT save at best? In the worker that is linking, loading and starting a process. Inside
   the compiler it is also the messages and the copies between the two. All of it is taken off the time of a real
   workload, for each place by itself. A place that can't reach 1.5 times isn't built. A "no" holds only for the
   workload that was measured. If Run 1's fall short, the question is asked again when Run 2 has its first real ones. If
   those fall short too, the step closes with that record.
2. **The prototypes,** in the worker and inside the compiler, are measured against the best way there is by then. One of
   them must itself reach 1.5 times. The one inside the compiler also needs a contract that can be checked before a
   piece runs and still lets useful pieces in. If none is found, that one is dropped.
3. **The JIT.** Only now is it built and verified, from the loader in `src/tests/compiler/opt/b2_native.c`.

What it would face is known from the same record. A static compiler can't look up library symbols, code refers to
libc's data directly, thread-local variables use fixed offsets, the C runtime is already running, and a piece that
exits or crashes takes its process with it. The test harness that has the loader forks for each run, and its loader
alone doesn't bring that along. A JIT inside the worker keeps the compiler safe and still saves linking and loading.

## Compile speed

`sqlite3.c` on the 9700X, one thread, user and kernel cycles:

| | M cycles | Over `-O0` |
| --- | ---: | ---: |
| `-O0` ([December 22][stage0]) | 52.4 | 1 |
| `-O2` before #6103 ([December 22][stage0]) | 251.9 | 4.81 |
| `-O2` on `main`, December 24 ([record][reader]) | 222.7 | 4.25 |
| `-O2` without the first lowering, #6089's prototype ([record][reader]) | 191.4 | 3.65 |

- **What it says about AArch64:** this pipeline, x86-64's back end included, will compile at a bit over a quarter of
  `-O0`'s speed. AArch64's own selection, allocation and encoding will differ, and only Target 5 can measure them.
- **There is no "fast tier" without B2.** Without it and without the first lowering, the other stages would still take
  2.3 times `-O0`'s user cycles, estimated from December 22's stages, before anything has chosen an instruction. That is
  the cost of this pipeline without B2, not a lower bound for every fast back end.

## After AArch64

Each of these gets a plan of its own.

| Target | What it needs beyond Target 1 to 5 |
| --- | --- |
| **Wasm**, the next choice | Go straight to 32 bits: 64-bit memory is [10% to over 100% slower](https://spidermonkey.dev/blog/2025/01/15/is-memory64-actually-worth-using.html), and [Safari lacks it](https://bugs.webkit.org/show_bug.cgi?id=300538). 4-byte pointers and `long` in the front end, IR and interpreter; object files for `wasm-ld`; a libc, and a shim for it in Chromium; a stack in memory; structured control flow. No register allocator. It can start after Target 4 |
| **RISC-V** | AArch64's sizes, but the caller extends every narrow argument. The second use of Target 3 |
| **Windows x64** | 4-byte `long`, 2-byte `wchar_t`, its own calls, COFF, unwind tables. `-O0`'s speed only if `-O0`'s calls are ported too. For C++, Microsoft's ABI |
| **Android, BSD** | Mostly headers, thread-local storage and libc, on a finished architecture |
| **macOS** | Mach-O, signing, variable arguments on the stack |
| **Freestanding x86-64** | Mostly flags, any time after Target 2. A kernel also needs general inline assembly. Buster takes a closed set of templates, and [#5383](https://github.com/buster14a/buster/issues/5383) deleted the assembler |
| **GPU** | SPMD's per-lane IR, before K-Gang. It shares host pointers and calls today, so address spaces, kernel entries and structured control flow have to be raised before S3 ([#6127](https://github.com/buster14a/buster/issues/6127)) starts |

**In the browser:** Buster emitting Wasm is the Wasm target. A native Wasm runtime can follow, and its reader would be
the first producer of IR that isn't a C front end. Buster inside a page is one more host: after the system and vector
layers, 128-bit vectors, AES in software and 32-bit pointers are left. A JIT inside a browser engine is left out as too
complex.

**Ideas for the IR:**

| Idea | Verdict | Reopen when |
| --- | --- | --- |
| Acyclic e-graphs | Not now. Cranelift's author [measured](https://cfallin.org/blog/2026/04/09/aegraph/) about 2% faster code for 7 to 8% more compile time, and 0.1% from keeping several forms of a value | Folding after inlining ([#6090](https://github.com/buster14a/buster/issues/6090)) shows a loss that comes from the order of rewrites. Cleanup and folding are worth 26% on `radbin`, and nothing on average elsewhere |
| Regions | Computed in Wasm's emitter, not stored | There is a second user |
| Fixed higher levels | Already approved, as SPMD's per-lane and vector IR | |
| Generated selection rules | AArch64's are written by hand | RISC-V comes, the third register machine |

**A stable IR** is decided after AArch64 and one producer that isn't C.

## Open

The owner decides these when they matter:

- When Target 1 to 5 and Run 1 start, and whether a bit over a quarter of `-O0`'s speed is good enough for a new target.
- Which AArch64 machine to measure on, before Target 5. Without one there are correctness results and no claims about
  speed.
- The target after AArch64, once Target 5 is done.

[stage0]: https://github.com/buster14a/buster-performance/tree/main/docs/measurements/wavefront-opt-stage0-5520-2026-12-22
[reader]: https://github.com/buster14a/buster-performance/tree/main/docs/measurements/wavefront-one-reader-prototype-6089-2026-12-24
