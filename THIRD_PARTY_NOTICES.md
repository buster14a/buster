# Provenance and third-party notices

Reviewed October 20, 2026 against all 30 tracked files at
[`c7eadb9989c48767f81c51a3b052a136bbb436ec`](https://github.com/buster14a/buster/tree/c7eadb9989c48767f81c51a3b052a136bbb436ec).
The earlier issue pin `d13038574531b064cc87b133bb97665d1728f60a` differs only
in `.github/workflows/9700x.yml`, `AGENTS.md` and `docs/coding-style.md`.
Those changes add the C-language rule, Markdown-only CI exclusion and stable
repository-ID check, with no new imported implementation. The latter is the
only change since the initial inventory at `76cab868a233fb81dac33933861a7b7d8d554649`.
This adoption adds legal texts, documentation
and source comments; it changes no executable statements.

The first-party grant and maintainer's historical-authority confirmation are
in [LICENSING.md](LICENSING.md). The inventory distinguishes provenance from
that confirmation. Existing upstream grants authorize the identified imports;
the maintainer's confirmation does not purport to grant anyone else's rights.

## Path and portion inventory

The assembler's signed division/remainder correction for #4310, together with
its regression fixtures and generated boundary checks, is original project
material under the default terms. Clang 23.1.4 at LLVM revision
`7a941dfb2877a0b8cf30323fefa85ad019e0b0f5` and GNU as run externally as
behavioral oracles. No upstream implementation, fixture or generated table is
imported. (The assembler was deleted in #5383.)

The foreign SHF_EXCLUDE handling (#4306) is original project material under
the default terms. Its runtime fixtures and private harnesses are original too.
Clang 23.1.4 at LLVM revision `7a941dfb2877a0b8cf30323fefa85ad019e0b0f5` runs
externally as the diagnostic, ABI and execution oracle. System ELF tools are
external assembly, archive, inspection and link oracles. No upstream code or
test fixture is imported.

The production implementation-boundary changes keep existing material under
its recorded terms. `linker/write_impl.c` contains definitions moved from
`linker/write.c`. The original definitions and their provenance are retained.
The interface declarations, include guards, build-ownership checks and
documentation are original project material under the default terms. No new
upstream implementation or generated input is introduced by this reorganization.

The canonical foreign-name permutation and its original C/assembly/property
fixtures in `linker/order.c` and `tests/linker/order.c` (#734) use the project
default terms. The radix kernel follows this project's original
`c_bindings_sort` count/place/fill design. System C compilers, the ELF loader
and linkers are external test tools; no external implementation or corpus
fixture is incorporated.

Paths below are relative to the repository root. "Default" means
`Apache-2.0 WITH LLVM-exception` for original material.

| Paths or portions | Origin and disposition |
| --- | --- |
| `src/buster/arena.h`, `src/buster/arena_internal.h`, `src/buster/arena.c`, `src/buster/lane.h`, `src/buster/lane_internal.h`, `src/buster/lane.c`, `src/buster/exit_helper.h`, `src/buster/exit_helper_internal.h`, `src/buster/exit_helper.c` | Adapted RAD Debugger interface/base-layer patterns with a locally implemented barrier, scheduling and allocation; MIT, including local changes. One file, `src/buster/lane.c`, until #6269 split it. |
| `src/buster/compiler/x86_64_encoder_benchmark.c`, `src/buster/compiler/x86_64_disassembler_benchmark.c`, `src/buster/compiler/object_writer_benchmark.c`, `src/buster/tools/dev/lane_benchmark.c` | Original benchmark bodies under Default; shared counter/timing/sort helpers adapted through the lexer benchmark retain MIT. `x86_64_disassembler_benchmark.c` was deleted in #5383. |
| `src/buster/compiler/x86_64_encoder.c`, `src/buster/compiler/x86_64_encoder_test.c` | Original encoder, handwritten form families and tests; Default. Tool-oracle and catalogue distinctions below. Deleted in #5396. |
| `src/buster/compiler/branch_sizing.c`, `src/buster/compiler/branch_sizing_benchmark.c`, [measurement evidence](https://github.com/buster14a/buster-performance/tree/a00d16e47b6f1090b8a0424ab0dd8cb4e6016713/docs/measurements/x86-lengths-2026-10-23/) | Original branch-sizing integration, lengths-only SIMD implementation, scalar reference, tests, timing and scaling harnesses, and generated observations for #305; Default. Existing repository generators supply the inputs. AMD's Zen 5 guide supplies architectural guidance, not copied implementation. Clang, GNU as and Linux perf run externally; no tool implementation or external fixture corpus is imported. The measurement record identifies source revisions, compiler/CPU identities, exact commands, hashes and qualification limits. All deleted in #5383. |
| `src/buster/compiler/x86_semantics.c`, `src/buster/compiler/x86_semantics_test.c`, `src/buster/compiler/x86_semantics_benchmark.c`, `docs/x86-semantics.md` | Original form-effects tables, immediate contracts, form choice, tests, benchmark and documentation; Default. Intel and AMD manuals supply architectural facts, not copied implementation. The existing encoder catalogue and branch-sizing generator are reused; original fixtures execute on the processor, and GNU as runs externally as a byte oracle. The benchmark's measurement helpers are original to the module. No external implementation or fixture corpus is imported. All deleted in #5383. |
| `src/buster/compiler/assembler.c`, `src/buster/compiler/assembler_words.c`, `src/buster/compiler/assembler_test.c`, `src/buster/compiler/assembler_benchmark.c`, `src/buster/compiler/x86_match.c`, `docs/assembler.md` | Original assembly frontend, register classifier, matcher, tests, benchmark and documentation; Default. Encoder form facts and the project's validation and ELF interfaces are reused. GNU as and Clang run externally on original fixtures; their implementation is not imported. uops.info supplies measured instruction costs. The digit pair/quartet multiply-add reduction is implemented from the arithmetic, without copied source. The string scan's escaped-byte mask uses the published odd-backslash-run addition (as described for simdjson), written here from the method, not copied. All deleted in #5383. |
| `src/buster/compiler/assembler_sections.c`, `src/buster/compiler/assembler_cfi.c`, `src/buster/compiler/assembler_lines.c`, `src/buster/compiler/assembler_compat_test.c`, `src/buster/compiler/assembler_corpus_test.c`, `src/buster/compiler/assembler_programs_test.c`, `examples/assembler/compiler-corpus.c`, `examples/assembler/compiler-caller.c`, `examples/assembler/program-floating.c`, `examples/assembler/program-storage.c`, `examples/assembler/program-strings.c`, `examples/assembler/program-switch.c`, `examples/assembler/program-gather.c` | Original GNU assembly section/CFI adapters, differential fixtures and independent executable/unwind corpus, and #1115's original whole-program corpus, whose assembly GCC and Clang generate at test time (GCC 13.3 and Clang 23.1.5 when it was written) and whose objects GNU as's are compared with; Default. GNU as documentation and observed output supply syntax/encoding behavior; ELF and DWARF describe format facts. GCC 16.2.1 and Clang 23.1.1 generate assembly at test time from the original C corpus, and GNU as runs externally as its object oracle. No external implementation or fixture corpus is incorporated. #1115's line table (`assembler_lines.c`: `.file N`, `.loc` and view numbers) follows GNU as's behavior, read from binutils 2.42's and 2.47's `gas/dwarf2dbg.c` and `gas/as.c` (GPL-3.0-or-later, read for behavior only) and checked against GNU as's objects; none of their code or text is incorporated. Its `.debug_frame` (`assembler_cfi.c`, `.cfi_sections`) likewise follows GNU as's behavior, read from binutils 2.42's and 2.47's `gas/dw2gencfi.c` (GPL-3.0-or-later, read for behavior only) and checked against GNU as's objects, with none of its code or text incorporated. The recovered syntax/corpus work is this same repository's original stopped #233 attempt; its source and recovery boundaries are recorded with the qualification evidence. All deleted in #5383. |
| `src/buster/compiler/x86_target.c`, `src/buster/compiler/x86_target_forms.c`, `src/buster/compiler/x86_target_test.c`, `docs/x86-target.md` | Original target policy, form requirement rows, tests, benchmark and documentation; Default. CPUID fields and psABI levels are architectural facts. Macro/profile and builtin-query data were checked against Clang 23.1.3; the live tests rerun Clang as an external oracle. LLVM's target parser, target macro and host-detection sources were consulted for behavior, not copied. The existing encoder's original form-family macros are reused. Sources and reproduction are recorded in `docs/x86-target.md`. All deleted in #5383. |
| `src/buster/compiler/x86_64_disassembler.c`, `src/buster/compiler/x86_64_disassembly.c`, `src/buster/compiler/x86_64_disassembler_cli.c`, `src/buster/compiler/x86_64_disassembler_test.c`, `examples/disassembler/corpus.c`, `docs/x86-64-disassembler.md` | Original decoder, bounded formatter/command, tests, C corpus and documentation; Default. Decoder indices are built from this repository's encoder catalogue, and generated test operands use its existing generator. Independent raw-byte fixtures are handwritten. GNU as/objdump and Clang run externally as oracles for locally authored inputs; no implementation or external test corpus is imported. uops.info and ISA manuals supply design measurements and instruction facts, not copied implementation. All deleted in #5383. |
| `src/buster/app/main.c`, `src/tests/app/main.c`, `src/tests/arena.c`, `src/tests/exit_helper.c`, `src/tests/lane.c`, `src/tests/cores.h`, `src/tests/test.h`, `src/tests/test.c` | Original integration, input handling, the tests of these modules and their framework; Default. The address-space-limit checks are written for this project; no external fixtures or implementation are imported. |
| `src/tests/linker/link_order.c`, `docs/determinism.md` | Original tests and documentation; Default. The property tests reuse this repository's fixtures and generators; no external implementation, fixtures or generated data are imported. |
| `src/buster/tools/dev/call_graph.c`, `src/tests/tools/dev/call_graph.c`, `src/samples/tools/dev/call-graph/*` | Original call graph check, tests and IR-capture fixture; Default. LLVM IR's text format and Tarjan's algorithm are referenced, not copied. The tests' IR is hand-written, or clang 23's output for C snippets written for them and recorded beside it, cut down by hand; clang runs externally and is not vendored. |
| `src/buster/linker/link.c`, `src/buster/linker/link_x86.h`, `src/tests/linker/link_program.c`, `src/tests/linker/link.c`, `src/tests/process.c` | Original representation, synthetic program generators and tests; Default, with the public-domain generator reference noted below. |
| `src/buster/compiler/object_writer.c`, `src/buster/compiler/object_writer_test.c` | Original ELF writer and tests; Default. ELF constants describe the format; no external linker implementation is vendored. Deleted in #5396. |
| `src/buster/compiler/debug.c`, `src/buster/compiler/debug_test.c`, `src/buster/compiler/debug_executable_test.c`, `src/buster/compiler/debug_benchmark.c`, `docs/debug.md` (all deleted in #5361) | Original DWARF 5 emitter, guarded scalar/vector checks, native executable attachment fixtures, benchmark and documentation; Default. DWARF 5 supplies format facts. Linux perf's module-base calculation was consulted to diagnose native unwind compatibility; no implementation was copied. GNU as supplies code/CFI for original fixture sources, and readelf, GNU ld, GDB and perf run externally as consumers. |
| `src/buster/linker/write.c`, `src/buster/linker/write_impl.c`, `src/tests/linker/write.c`, `src/tests/linker/write_symbols.c`, `src/buster/tools/dev/write_benchmark.c`, `docs/executable-symbols.md` | Original writer of static executables (with the C runtime too) and dynamic PIEs, its vector passes and exact twins, optional regular-symbol output, and its tests and benchmarks; Default, with the generator reference below. Shared types, hash helpers and readers remain in `linker/write.c`; private layout, patching and output definitions are in `linker/write_impl.c`. The ELF dynamic sections, symbol tables, RELR, `.gnu.hash` and IRELATIVE relocations are written from their specifications, the general- and local-dynamic TLS accesses' relaxation from the x86-64 TLS ABI's sequences, and the layout, tags, encodings, stubs and linker-defined names from lld's and GNU ld's documented behavior and observed output, not copied. |
| `src/tests/linker/dynamic_image.c` | Original readers of a dynamic executable's or shared library's file for the tests (its headers, sections, `.dynamic` tags, `DT_NEEDED` names, version needs and relocations), taken from the retired direct path's dynamic PIE tests (`dynamic_test.c`, #5001); Default. The ELF structures are read from their specification, not copied code. |
| `src/buster/tools/dev/link_benchmark.c`, `src/buster/tools/dev/floors_benchmark.c` | Original link and floors benchmarks; Default. They take over the harness and the floor programs this project wrote on the 9700X for the design's measurements, which the repository doesn't track. `ld.bfd`, `ld.lld`, `mold` and `wild` are external programs the link benchmark runs, not vendored; their command line is the clang driver's, as the design's appendix records it. The clock, median, spawn and parsing helpers are their own. |
| `src/buster/linker/import.c`, `src/buster/linker/runtime.c`, `src/tests/linker/import.c`, `src/buster/tools/dev/import_benchmark.c` | Original readers of ELF relocatable objects, archives, shared libraries and linker scripts, their vector and exact paths, the C runtime's search and import, and their tests and benchmark; Default. The formats are read from their specifications. The archive header's vector size parse uses the widely published multiply-add method for decimal digits (as in simdjson's and Wojciech Muła's write-ups), written here from the method, not copied. The tests and the benchmark make their inputs themselves, and read the system's C runtime files and the libraries and archives named on the command line at run time without copying them; `readelf` is an external oracle for `--cross-check`, not vendored. The benchmark's clock, counter and median helpers are its own, not the lexer benchmark's MIT ones. |
| `src/tests/linker/stack.c` | Original executable-stack metadata and selected-input refusal tests; Default. The assembly sources and archive/COMDAT selection cases are original. GNU as and ar run externally to create the test objects and archives; no external fixture source or linker implementation is copied. ELF section names and flags describe the format. These tests do not claim an external-linker oracle for the conservative refusal policy. |
| `src/buster/linker/unwind.c`, `src/buster/linker/convert_unwind.c`, `src/tests/linker/unwind.c`, `src/tests/linker/unwind_runtime.c` | Original COMDAT unwind pruning, interval mapping, foreign conversion adapter and tests; Default. ELF/DWARF encodings describe the formats, not copied implementations. The C++ sources and synthetic record/relocation oracles are original fixtures. GCC, GNU ld and lld run externally; system C++/C runtimes are read and linked at test time, not vendored. Fixture helpers are original. |
| `src/buster/linker/gc.c`, `src/buster/linker/gc_link.c`, `src/tests/linker/gc.c`, `src/tests/linker/gc_link.c` | Original stable-map section reachability, foreign FDE/CIE graph and compact-link adapter, independent closure oracles and original ELF/assembly fixtures; Default. No implementation is copied from another linker. ELF/DWARF ownership and encoding rules describe the formats; GNU ld, lld and GNU as are external test oracles, not vendored. Fixture helpers are original. |
| [measurement evidence](https://github.com/buster14a/buster-performance/tree/a00d16e47b6f1090b8a0424ab0dd8cb4e6016713/docs/measurements/parser-c-testsuite-2026-10-23/) | Original qualification adapter, control inputs, reports and hash manifest; Default, except the unmodified Clang-generated `predefines.h` dump retains the LLVM terms in `LICENSES/LLVM.txt`. The record identifies Clang 23.1.1 by executable hash, its GNU17/x86-64 configuration, empty source input and exact generation command. c-testsuite revision `5c7275656d751de0e68b2d340a95b5681858ed07` is a separately pinned runtime input, with its per-test origin and license metadata retained in that checkout; its source contents are not vendored. |
| `build.sh`, `.gitignore`, `.github/workflows/9700x.yml` | Original build/configuration; Default. The referenced GitHub action runs externally and is not vendored. |
| `.github/actions/vector-runtime/`, `src/tests/tools/ci/vector-runtime.cjs`, and the request accounting in `src/buster/tools/ci/vector-draw.c` and `src/tests/tools/ci/vector-draw.c` | Original same-run artifact protocol glue, bounded REST reads, request ledgers and offline fixtures for #2309; Default. The runtime token and Results service contracts were read in actions/runner `8cfa1049f86781d141056082d73802d56cd2b433` and actions/toolkit `0c3a9c332b678ff1e776f93d728a4ad279803abe`, with exact source URLs in the action header. No runner/toolkit implementation, package or generated client is copied or vendored. JavaScript is confined to the Node action runtime that receives GitHub's artifact credentials. |
| `src/buster/tools/dev/performance/dev.c`, `src/buster/tools/dev/performance/function.c` and their profiling guide | Original developer tools, Default. GNU binutils, perf, LLVM tools and the optional [XED-to-XML](https://github.com/andreas-abel/XED-to-XML) Python binding run externally; the C tool calls Python 3 only for `--uops`. The user-supplied [uops.info measurement XML](https://uops.info/xml.html) is external data. |
| `CMakeLists.txt`, `CMakePresets.json`, `cmake/*.cmake`, `src/buster/tools/codegen/build_step.c`, `src/buster/tools/ci/build_regression.c`, `src/buster/tools/ci/setup-build-tools.c`, `.github/workflows/build.yml` | Original CMake build description, presets and print script, the build's own steps, regression checks and tool staging for #1182; Default. They use CMake's and Ninja's documented interfaces; no CMake module or third-party build code is copied. CI downloads the official CMake 4.4.3 and Ninja 1.13.2 releases, verified by SHA-256, as external tools; they are not vendored. |
| `src/buster/tools/codegen/split.c`, `src/buster/tools/codegen/split_bitcode.cpp` | Original order-preserving partition of a unit's optimized module for parallel native generation; Default. They use LLVM's documented C API and, for the bitcode writer's use-list-order argument the C API lacks, its C++ `WriteBitcodeToFile`; the installed LLVM libraries are external build dependencies, not vendored, and no LLVM implementation is copied. |
| `src/buster/tools/dev/memtrace.c`, `src/buster/tools/dev/memtrace_pin.cpp`, `src/buster/tools/dev/memtrace_cc.c`, `src/buster/tools/dev/memtrace.h` | Original data-movement tracer for the wavefront engine (#5687): its harness, report, stage-marked driver and Pin tool; Default. The Pin tool uses Intel Pin's documented instrumentation API, which is C++, and is built by the kit's own makefiles from a makefile the harness generates; the Pin kit (Pin 3.32 from Intel SDE 9.58.0 where the record was made), `gdb`, `nm`, `g++` and `make` are external tools the user supplies, not vendored, and no Pin source or example tool is copied. The cache model is an original LRU model of Zen 5's published cache geometry. |
| `src/samples/compiler/lua/*.lua`, `src/buster/tools/ci/fetch-pinned.c` and the wavefront bundle of `src/buster/tools/ci/hosted-offline.c` | Original Lua validation scripts (written for buster-performance's `tier1-reciprocal-141-2026-11-01` record, which says so), the corpora's fetcher and offline-bundle glue; Default. The wavefront gates' corpora (the frozen SQLite 3.53 and musl 1.2.5 archive by its SHA-256, c-testsuite at `5c7275656d751de0e68b2d340a95b5681858ed07`, Lua 5.4.8 by its SHA-256, the RAD Debugger at `5b0d5f67a46af5fffa52322e95a116dabf393103`, zlib 1.3.1 at `51b7f2abdade71cd9bb0e7a373ef2610ec6f9daf` (zlib license), libpng 1.6.59 at `cd952f49f95bb27154ae77dbb103032d95f6e580` (PNG Reference Library License version 2, with PngSuite's images under their own permission notice) and PCRE2 10.50 at `0553d50c83f3862d5100518110f83ff7f7fe3e49` (BSD, its test data in the public domain), the last three for #5641, #5643 and #5644) are external validation inputs, fetched by their pins and compiled and run at test time, with their own license files retained in those trees; none is vendored (#5466). |
| `src/buster/tools/ci/gcc-torture.c`, `src/buster/tools/ci/gcc_torture_pin.h`, the `gcc-torture` path in `src/buster/tools/ci/fetch-pinned.c`, `.github/workflows/gcc-torture.yml`, `docs/commands/gcc-torture.md` | Original harness, pin, fetcher extension, optional workflow and documentation; Default. GCC 13.2.0's `gcc.c-torture/execute` slice and the three `gcc.dg` sources its tests include are an external validation input from GNU GCC, pinned by release commit `c891d8dc23e1a46ad9f3e757d09e57b500d40044` and archive SHA-256 `e275e76442a6067341a27f04c5c6b83d8613144004c0413528863dc6b5c743da`, under GPL-3.0-or-later; the extraction retains GCC's `COPYING3` and `COPYING.RUNTIME` and is fetched at run time, never vendored. |
| `src/buster/tools/ci/bend-exec.c`, `src/buster/tools/ci/bend-exec.tsv`, `.github/workflows/bend-exec.yml`, `docs/commands/bend-exec.md` | Original execution harness, manifest, optional hosted workflow and documentation for #7183; Default. Bend's runtime C and `.bend` workloads (`https://github.com/bendlang/bend` at commit `6dda2093ab084e21529e1906b3d0e55b8b5ebe50`, Apache-2.0) and its C emitter are external validation inputs verified by pinned SHA-256 digests at run time, never vendored; fetched checkouts retain Bend's `LICENSE`. |
| `src/buster/tools/ci/sanitizers.c`, `src/samples/tools/ci/sanitizers/`, `src/tests/lane_resources.c`, `src/tests/fuzz.c`, `src/tests/fuzz_entry_override.c`, `src/tests/fuzz_entry_probe.c` and the sanitizer/fuzz sections of `docs/ci.md` | Original detector canaries, runtime policy, child-report audit, in-process ELF import callback, entry overrides, crash/replay control and documentation; Default. Clang sanitizer and libFuzzer documentation supplies public flags and API contracts. The system's matching compiler-rt/libFuzzer runtimes and GitHub artifact action run externally and are not vendored. Legacy Buster was inspected for interface and coverage comparison only; no legacy implementation or fixture was copied. |
| `src/buster/linker/literals.c`, `src/tests/linker/literals.c`, `docs/foreign-string-merging.md` | Original merging of string literals, its fixtures and documentation; Default. The project's own debug string kernel, lane, arena and ELF interfaces are reused. The rules for references into sections to merge are ELF's, checked against what GNU ld, LLD, mold and wild write; no implementation or fixtures were copied. |
| `src/buster/linker/driver.c`, `src/tests/linker/driver.c`, `src/tests/linker/driver_symbols.c`, `src/tests/linker/driver_versions.c`, `src/tests/linker/driver_dedup.c`, `src/tests/linker/driver_pipeline.c`, `docs/foreign-driver.md`, `docs/foreign-interpreter.md` | Original raw linker command, ordered-argument and named-symbol selection adapters, guarded and command/runtime fixtures and documentation; Default. Existing project resolver, conversion, transformations, writer and test helpers are reused. GNU ld, lld, GCC and system runtimes are external test inputs/tools; their implementation is not incorporated. |
| `src/tests/linker/copy.c`, `src/tests/linker/bounds.c` | Original copy-relocation, __start_/__stop_ and IFUNC-refusal tests: their C and assembly fixtures and their library are original; Default. GCC, GNU as and lld run externally (lld as the oracle under --cross-check); the policies follow GNU ld's and lld's documented behavior and observed output, not copied code. |
| `src/tests/linker/corpus.c` | Original differential corpus test of link-foreign against lld and mold, its C and C++ fixture programs and its comparison rules; Default. gcc, clang, ar, lld and mold run externally. SQLite (public domain), Lua (MIT) and this repository's sources are external validation inputs, compiled and run at test time from paths the caller gives, not incorporated. |
| `src/buster/linker/convert_lanes.c` | Original foreign conversion on lanes, its views of the link and the lanes' check of the link (`link_check_lanes`, in `link.c`); Default. The project's existing lane, Link and conversion interfaces are reused; no other linker's implementation is incorporated. |
| `.claude/settings.json`, `.claude/hooks/join-tailnet.sh`, `.claude/hooks/test-join-tailnet.c` | Maintainer configuration: settings adapted from his older Buster configuration; locally added tailnet hook and its original fixtures. Default. See the recorded import below. |
| `.githooks/commit-msg`, `.githooks/enable-sign-off.sh`, `.codex/hooks.json` | Original hooks that add the maintainer's sign-off where his opt-in is set, and Codex's configuration that runs one; Default. |
| `AGENTS.md`, `CLAUDE.md`, `docs/coding-style.md` | Original project/contributor guidance; Default. The style adapts conventions, not a grant to import old compiler code. |
| `docs/object-writer-and-linker.md` | Original design/measurement report; Default. Referenced tools, articles and measurements are distinguished from vendored source. |
| [measurement evidence](https://github.com/buster14a/buster-performance/tree/a00d16e47b6f1090b8a0424ab0dd8cb4e6016713/docs/measurements/header-replay-2026-10-23/) | Original isolated header transcript experiment, C batch/equivalence/guarded-tail probes, fixtures, run glue and observations for #111; Default. Its patches apply to the identified Buster revision, and generated inputs use this project's #109 generator with seed 111. musl 1.2.5, Lua 5.4.8, Zig's libc corpus and installed Clang/system headers are external runtime inputs, not imported source or fixtures. The record separates local diagnostic checks from locked 9700X qualification. No external implementation or corpus is vendored. |
| `src/buster/compiler/cxx/`, `src/buster/app/cxx.c`, `src/tests/compiler/cxx/`, `src/samples/compiler/cxx/`, `docs/commands/cxx.md` | Original C++ text mode, index, driver, checker, fixtures and guide for #6135; Default. `compiler/cxx/text_facts.h` is generated data: the macros that clang 23.1.8 predefines in its twelve C++ dialects, with the pinned 23.1.4's version numbers, and its answers to feature queries, all read from clang's output and under LLVM's terms (`LICENSES/LLVM.txt`), which are the default ones. The names asked about are those in LLVM 23.1.8's `clang/Basic/Features.def` and `AttrHasAttributeImpl.inc` and in the `#if` lines of installed library headers (libstdc++ 13 to 15, libc++ 18, LLVM, Boost, Eigen, Abseil, range-v3 and others); no text of those files is incorporated. `src/samples/compiler/cxx/*.decls` are clang's answers for this project's own fixtures. The generators, their inputs and the libraries that the front end was compared on are in the X1 record of [buster-performance](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/cxx-text-x1-6135-2026-12-23). clang runs externally and is not vendored. |
| `README.md`, `LICENSING.md`, `CONTRIBUTING.md`, this file | Original adoption documentation; Default, except quoted upstream notices retain their terms. |
| `LICENSE`, `DCO`, `LICENSES/*` | Retained legal/attribution texts; their own terms. These are not original project prose. |

## Accelerated-Zig-Parser

Source: [davidgmbb/Accelerated-Zig-Parser at
`f4482e2dd53413522d75d8c254b9a824021238ce`](https://github.com/davidgmbb/Accelerated-Zig-Parser/tree/f4482e2dd53413522d75d8c254b9a824021238ce).
The exact root license is retained as
[LICENSES/Accelerated-Zig-Parser.txt](LICENSES/Accelerated-Zig-Parser.txt),
including **Copyright (c) 2023 Niles Salter**, the MIT grant and the Apache-2.0
terms for marked simdjson/simdjzon-derived portions.

The lexer's tests and benchmark, `c_lexer_test.c` and `c_lexer_benchmark.c`
(deleted with the lexer in #5156), came from `c/c_tokenizer_test.c` (local
commits `832eaf8` and `d89d63e`). Local formatting, bounds handling, command
integration, tests and optimizations are modifications; the source headers and
Git history record them.

The upstream C implementation was introduced in `d0c062147011361411d1677eaec9bf69a3881bf8`
after the compacting-tokenizer port in
`178a2d27fe7a50d642cb0a48f193ee9723f49633`. That port identifies Niles Salter's
MIT-licensed compacting-tokenizer work and retains his 2024 notice. Both the
2023 license notice and **Copyright (c) 2024 Niles Salter** are retained here.
The reviewed fork's C changes were made by the maintainer and his agent.

The MIT benchmark helper lineage extends beyond the lexer: the counter-open
and counter-read routines and clock sample in `x86_64_encoder_benchmark.c`
match the imported harness after renaming; the object writer benchmark uses
the same pattern. Their insertion-sort helpers, also used by
`lane_benchmark.c`, follow the local lexer benchmark. These portions and
local changes to them remain MIT; the rest of those benchmark files uses
Default.

## RAD Debugger

The lane interface/base-layer reference is
[RAD Debugger at `62b715a30e5da6b8d7e02372a8e7458feab1df97`](https://github.com/EpicGames/raddebugger/tree/62b715a30e5da6b8d7e02372a8e7458feab1df97),
the upstream revision preceding the October 19 lane implementation.
The reviewed paths are `src/base/base_thread_context.{h,c}`,
`src/base/base_math.c`, `src/base/base_arena.{h,c}`,
`src/radbin/radbin.c` and `src/rdi_from_pdb/rdi_from_pdb.c`.
They carry **Copyright (c) Epic Games Tools** and MIT terms, retained verbatim
in [LICENSES/RAD-Debugger.txt](LICENSES/RAD-Debugger.txt).

Local commit `f72863b` and [PR #72](https://github.com/buster14a/buster/pull/72)
identify that reference. Lane metadata, scratch arenas, modulo task assignment
and equal-range partitioning follow those interfaces/patterns. The local
barrier, one-barrier broadcast, caller-as-lane-zero startup, bounded arena
allocation, cost partitioning and `mwaitx`/futex waiting differ substantially.
Keep the upstream MIT notice and provide every file that comes from the
modified `lane.c` under MIT instead of requiring a disputed line-by-line originality boundary.

The original implementation consulted `master` without retaining a commit
hash. The pin above is the historical source comparison used in this review;
it is not presented as a recovered original checkout identifier. Both the
referenced interface and inspected implementation have the same MIT grant.

## Encoder, tools and other generated material

[PR #14](https://github.com/buster14a/buster/pull/14), introducing the
encoder in `55f05ac`, explicitly records that no code was copied from
`buster14a/bloat-buster`'s historical encoder at
`e9b3dea9429996c7ad492d80a4923e75126ada87`. That implementation was an external
comparison, not a vendored component.

The early encoder document proposed generating a future table from the
original Buster catalogue. The subsequent implementation uses handwritten
X-macro rows/families, checked against GNU as. The reviewed tree contains
neither a XED/uops.info data projection nor that catalogue. Issue
[#17](https://github.com/buster14a/buster/issues/17) uses XED and
uops.info's March 29, 2026 list for coverage research; this does not itself
establish a copied implementation. GNU as 2.47's output bytes/relocations are
test oracles for the locally authored streams; no GNU as implementation is
included. Future generated imports require a fresh input/notice review.

`link_program.c` emits original synthetic support routines and fixtures;
the executable's hash constants are generated from SplitMix64, not imported
test corpora. Recognizable SplitMix64 arithmetic also appears in link/lane/
executable tests and benchmarks. Its finalizer also ends `link.c`'s name
hash. The public-domain reference is
[Sebastiano Vigna's 2015 implementation](https://prng.di.unimi.it/splitmix64.c);
its dedication, permission and disclaimer are retained in
[LICENSES/SplitMix64.txt](LICENSES/SplitMix64.txt). This does not import the
Java implementation referenced by that source. No runtime or system header
package is vendored at this revision.

The concrete older-Buster import is `.claude/settings.json`, recorded by
`02a1ad65e157c9cb1affc0293c7ab4a6fe21fe0b`. Its allowlist matches the maintainer's
configuration at Buster commit `5180a65a57ef19e9a2b5251eb33356e57b7120e1`, with
the repository name changed and local Tailscale permissions added. This is
maintainer configuration under his confirmed contribution authority, not an
import of the older compiler's frameworks or implementation.

## wyhash's constants

`tests/linker/import.c`'s seed mixing uses constants of wyhash's default secret, `_wyp`
in `wyhash.h` (`0xa0761d6478bd642f`, `0xe7037ed1a0b428db` and
`0x8ebc6af09c88c6e3`). They are as in
[wangyi-fudan/wyhash at `e92bc3e9adf862aad364ff74a24ef2cae854b0b1`](https://github.com/wangyi-fudan/wyhash/tree/e92bc3e9adf862aad364ff74a24ef2cae854b0b1),
the last revision that has them (later ones changed the default secret). Only
the constants are used, not wyhash's code. wyhash is released into the public
domain under the Unlicense; its text at that revision is retained in
[LICENSES/wyhash.txt](LICENSES/wyhash.txt).

## Review limits and distribution

The record covers the pinned tree and this adoption's changes. Unmerged PRs,
future imports and external system libraries are not silently covered.
Unrecorded original tool hashes are identified above; the retained compatible
component terms are the disposition for those portions, rather than an
assertion that they are entirely first-party.

Preserve source attribution/modification notices and distribute the applicable
license and notice files as described in [LICENSING.md](LICENSING.md).
Excluding something from the first-party grant would not by itself authorize
redistributing it. Any later discovery of other incorporated material must be
resolved before claiming coverage for it.
