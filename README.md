# Buster

Buster is an experimental C compiler and ELF linker for Linux x86-64. The
compiler itself runs on an AVX-512 host, and its performance work targets AMD
Zen 5. It is under active development. Known gaps include diagnostics for
invalid programs ([#5564](https://github.com/buster14a/buster/issues/5564)),
conversions at call boundaries
([#5557](https://github.com/buster14a/buster/issues/5557),
[#5669](https://github.com/buster14a/buster/issues/5669)), `_Complex` and
some builtins and attributes; see the
[open issues](https://github.com/buster14a/buster/issues) and the
[C compatibility matrix](docs/c-compatibility.md).

On one thread of a Ryzen 7 9700X, the 14 December 2026 measurement compiled
the 9,507,037-byte SQLite amalgamation to an object file in **9.823 ms**
(0.968 GB/s). Each trial started a fresh process, read its input from the page
cache and wrote the object to tmpfs. The figure is the median of the medians at
three code placements, with 25 interleaved pairs at each
([single-threaded throughput](docs/commands/wavefront-throughput.md#single-threaded-throughput)).

A current bug to reproduce in ten minutes:
[how an unsigned byte became 273](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/wavefront-call-boundary-2026-12-21).

## What is here

- **The wavefront C compiler**
  ([#4961](https://github.com/buster14a/buster/issues/4961)):
  `src/buster/compiler/` and `src/tests/compiler/`, built as
  `buster-cc` and `buster-wf` ([guide](docs/commands/wavefront.md)).
- **C++ and Rust front ends** on the same engine
  ([#6135](https://github.com/buster14a/buster/issues/6135)): a
  [design](docs/cxx-rust-frontends.md) with measurements. Its first step, C++
  text, is being built. Nothing here compiles C++ or Rust yet.
- **More hosts and targets**
  ([#6265](https://github.com/buster14a/buster/issues/6265)): designs for
  [the structure](docs/structure.md) that they need, for
  [other hosts](docs/hosts.md) and for [AArch64 Linux](docs/targets.md) as a
  target. Everything here runs on Linux x86-64 with AVX-512 and writes code for
  x86-64 Linux so far.
- **Whole builds in one process**
  ([#6702](https://github.com/buster14a/buster/issues/6702)): a
  [design](docs/one-process-builds.md) in which Buster takes Ninja's place under
  CMake, and compiles, archives and links on its own threads. Nothing of it is
  built yet.
- **The linker**: `build/compiler link-foreign` and the standalone
  `build/buster-ld`, a separate executable, with the link representation, the
  object import, the foreign linker and the executable writer
  ([design](docs/object-writer-and-linker.md), [driver](docs/commands/driver.md)).
  `build/compiler` compiles no C since the earlier C compile path was deleted
  ([#5156](https://github.com/buster14a/buster/issues/5156)). The assembler,
  disassembler, x86-64 encoder and object writer were deleted too
  ([#5383](https://github.com/buster14a/buster/issues/5383),
  [#5396](https://github.com/buster14a/buster/issues/5396)).

Raw benchmark evidence and measurement history live in
[buster14a/buster-performance](https://github.com/buster14a/buster-performance/tree/main/docs/measurements).
New logs, captures, receipts and one-off scripts belong there under
`docs/measurements/`; this repository keeps reusable measurement harnesses
(under `src/buster/tools/dev/`), design summaries and evidence links.

This repository was formerly `buster-fast` (GitHub repository ID `1421805693`).
The maintained previous implementation is
[`buster14a/buster-legacy`](https://github.com/buster14a/buster-legacy)
(ID `1071732997`). Each project retains its own history, issues and pull
requests.

## Build

Build on the intended host. `build.sh` builds with CI's toolchain, the official
Clang, CMake and Ninja releases that `src/buster/tools/ci/hosted-tools.lock` pins, which it
stages once in `~/.cache/buster` (`zstd` and the network needed then;
`BUSTER_TOOLCHAIN=path` uses the Clang 23, CMake 3.25+ and Ninja on `PATH`):

```sh
./build.sh
./build/compiler
```

The build produces one executable, `build/compiler`, using `-march=native`:
`./build.sh` configures CMake's Ninja Multi-Config tree in `build/cmake/`, builds
the Develop configuration, the edit loop's, incrementally (`--config Release` for
the product and for every timing or benchmark, `--config Debug` for a debugger),
and publishes it there; `CMakePresets.json` drives the same tree with CMake and
CTest directly ([the build guide](docs/commands/build.md)).
By default (`BUSTER_LINKER=auto`) its stage 1 link takes an installed lld, then
mold, then clang's default linker for a static-capable build (one without a
sanitizer or fuzzing, the usual one), and Wild, then mold, then clang's default
otherwise ([the build guide's settings](docs/commands/build.md#trees-settings-and-publication)).
Set `BUSTER_LINKER=system|wild|mold|lld|bfd` or an absolute executable path to
choose explicitly. The build installs nothing and propagates linker failures.
See [AGENTS.md](AGENTS.md) for test commands and the shared 9700X host lock, and
[the object writer and linker design](docs/object-writer-and-linker.md).

For the hand-edit loop, `src/buster/tools/dev/performance/dev.c` measures builds and
disassembles a function with Zen 4/5 instruction costs, locally or on
benchpress.
[Commands and worked example](docs/commands/profiling.md#measuring-a-hand-edit).

## License and contributions

Except where component-specific terms apply, original material is licensed
under **Apache-2.0 WITH LLVM-exception**.
[LICENSE](LICENSE) contains the complete text;
[LICENSING.md](LICENSING.md) defines its scope, compiler-output rules and
distribution requirements. Imported and adapted portions retain the terms
listed in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

Commercial use, proprietary products and component reuse are permitted subject
to the applicable licenses. Payment, sponsorship and upstream contributions
are voluntary. Merely compiling independently authored source does not place
that source or its output under the compiler's license. Copying compiler
components or incorporating support code requires checking those components'
terms; the LLVM exception has a specific, limited scope.

Read [CONTRIBUTING.md](CONTRIBUTING.md) before submitting work. Contributors keep
their copyrights and certify their right to contribute using [DCO 1.1](DCO).
