# Buster

This is the current compiler, formerly `buster-fast`, with GitHub repository ID
`1421805693`. The maintained previous implementation is
[`buster14a/buster-legacy`](https://github.com/buster14a/buster-legacy), repository
ID `1071732997`. Each project retains its own history, issues and pull requests.

Raw benchmark evidence and measurement history live in
[buster14a/buster-performance](https://github.com/buster14a/buster-performance/tree/main/docs/measurements).
New logs, captures, receipts and one-off scripts belong there under
`docs/measurements/`; this repository keeps reusable measurement harnesses
(under `tools/`), design summaries and evidence links.

A C compiler under development for Linux/x86-64, with its implementation tuned
for AMD Zen 5. This tree holds both its backend toolkit — the x86-64 encoder,
semantics, target tables and disassembler, a GNU-syntax assembler, the lane
base layer, the ELF object writer, the linkers (`link-foreign` and the
standalone `buster-ld`) and the executable writer — and the wavefront C
compiler engine ([#4961](https://github.com/buster14a/buster/issues/4961),
`src/buster/compiler/c_wavefront*.c`, `tools/wavefront/`, built as
`buster-wf-cc` and `buster-wf`; [guide](docs/commands/wavefront.md)).
`build/compiler` compiles no C since the earlier C compile path was deleted
([#5156](https://github.com/buster14a/buster/issues/5156)).

Build on the intended host. `build.sh` builds with CI's toolchain, the official
Clang, CMake and Ninja releases that `tools/ci/hosted-tools.lock` pins, which it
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
See [AGENTS.md](AGENTS.md) for test commands and the shared 9700X host lock,
[the encoder design](docs/x86-64-encoder.md), and
[the object writer and linker design](docs/object-writer-and-linker.md).

For the hand-edit loop, `tools/performance/dev.sh` measures builds and
disassembles a function with Zen 4/5 instruction costs, locally or on
benchpress.
[Commands and worked example](docs/commands/profiling.md#measuring-a-hand-edit).

The [assembly frontend](docs/assembler.md) assembles its documented Intel/AT&T
subset into ELF objects, using AVX-512 throughout. Try
`./build/compiler assemble -o /tmp/sum.o examples/assembler/sum.s`;
the assembly notes include a runnable caller and validation commands.

The [x86-64 disassembler](docs/x86-64-disassembler.md) decodes its documented
catalogue subset from raw bytes, using AVX-512 throughout. Run
`./build/compiler disassemble input.text` for an Intel-syntax listing.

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
