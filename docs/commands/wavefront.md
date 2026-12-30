# Wavefront Engine

Run commands and resolve source paths from the repository root. Follow the
[shared agent rules](../../AGENTS.md), including the 9700X lock and `cores`
requirements. [Command index](README.md).

Standalone single-threaded Zen 5 AVX-512 C17 compiler engine (`src/buster/compiler/`), tracked under [#4961](https://github.com/buster14a/buster/issues/4961).

[C semantics as class bytes](../c-semantics-bytes.md) derives a byte representation of types, conversions, constant
evaluation and lowering, and proves which three dependences stay ordered. It is a design; the engine does not use it.

[C types and constant expressions](../c-types-and-constants.md) has two contracts, what a type is and what a constant
expression is, so that each rule gets one implementation, and the slices that build them. Until a slice lands, a fix in its
area goes into the reader or evaluator that the slice keeps. It is a design; only its test matrix is built.

[A correctness architecture](../correctness-architecture.md) classifies every transformation of the compiler and the
linker as checked while compiling (by a certificate) or qualified offline (enumerated tables, differential, generated
and metamorphic tests, self-hosting), with the price of each inline check. It is a design; its refusal of skipped tokens
is built ([the checks guide](wavefront-checks.md#tokens-that-no-reader-consumes-5836)).

[A data-parallel preprocessor](../preprocessor-digest-spine.md) splits directive processing into file digests with no
order and one ordered step per directive event, with the exact rules for macro semantics, locations and diagnostics
and the measurements of what can run concurrently ([#5717](https://github.com/buster14a/buster/issues/5717)). It is a
design with a measured prototype; the engine does not use it.

[C++ and Rust front ends](../cxx-rust-frontends.md) on this engine: work done on request, one reader whose typed tape the
emitters and the constant evaluator read, and a budget that rests mostly on measured rates (X0,
[#6135](https://github.com/buster14a/buster/issues/6135)). Its first step, C++ text, is being built; the engine compiles only C.

[Debug information](../wavefront-debug-info.md) for `-g`: a second copy of the engine, clang's stops with a line-table row
for every sub-expression, variables and unwinding that are right at every instruction, and a budget against its limit of 8%
of a compile ([#6180](https://github.com/buster14a/buster/issues/6180)). It is a design; `buster-cc` ignores `-g`.

[One reader for `-O0` and `buster-opt`](../wavefront-one-front-end.md): the walks over expressions and statements
become one text with two emitters, so the lowering that only finds errors goes; a function sees the names as they were at
its definition; and a refusal never hides an error ([#6089](https://github.com/buster14a/buster/issues/6089)). It is a
design; the engine does not use it.

[The structure](../structure.md), [the hosts](../hosts.md) and [the targets](../targets.md): the engine as modules in
the build that the linker has, on AVX2, Arm, macOS and Windows, and writing code for AArch64 Linux
([#6265](https://github.com/buster14a/buster/issues/6265)). They are designs; the engine runs on Linux x86-64 with AVX-512
and writes code for x86-64 Linux only.

[Whole builds in one process](../one-process-builds.md): Buster in Ninja's place under CMake, with an engine on each of its
threads, and what an engine may keep between units ([#6702](https://github.com/buster14a/buster/issues/6702)). It is a
design; today `buster-cc` compiles a batch on one thread and doesn't link.

## Guides

Read the one for what you change; this file has what every change needs: the tools, the options, the build and the gates.

| Guide | What it covers |
| --- | --- |
| [Timing](wavefront-timing.md) | `wf_bench`, code placements, the counters by stage, the census, `wf_memtrace` |
| [Compile speed](wavefront-throughput.md) | start-up, tiles, unity units, header records, the batch pool |
| [Preprocessor](wavefront-preprocessor.md) | splices, directives, digraphs, predefined macros, headers, tokens in macros |
| [Language](wavefront-language.md) | qualifiers, complex, binary128, attributes, pragmas, size limits |
| [Constraints](wavefront-constraints.md) | what C forbids in an expression, a call or a switch, and which function refuses it |
| [Generated code](wavefront-codegen.md) | `-O0`: unwinding, alignment, `always_inline`, switches, inline assembly, vectors |
| [Optimizer](wavefront-optimizer.md) | `buster-opt`: its code and encoder, the checks on B1 and B2, whole-program differentials |
| [Per-function optimization experiment](wavefront-adaptive.md) | Compile time and generated program speed when selecting bodies for optimization and inlining |
| [Inlining](wavefront-inlining.md) | Self tail calls and which functions `buster-opt` inlines |
| [Wide vectors and masks](wavefront-wide.md) | `buster-opt`: vectors of 32 and 64 bytes and masks, in registers, in arithmetic and in calls |
| [The machine code against clang's](wavefront-equiv.md) | `wf_equiv`: whether our code does what clang's does for every input, and what the gate `equiv` expects |
| [Two versions of a kernel](wavefront-kernels.md) | `wf_equiv pair` and `wf_equiv layer`: the engine's vector code for Zen 5 against that for x86-64-v3 |
| [Checks](wavefront-checks.md) | `wf_objcheck`, `wf_number_test`, `wf_gen`, `wf_calls`, `wf_sema`, `wf_fuzz`, fixture suites, diagnostics |
| Value fixtures: [text](wavefront-fixtures-text.md), [values](wavefront-fixtures-values.md), [code](wavefront-fixtures-code.md) | what each program in `src/samples/compiler/values/` tests |

Each holds at most 60,000 bytes, which `src/buster/tools/ci/guide-size.c` checks. When one is full, split it by subject, or
move what a fixture or a function does into its own comment.

## Drivers and tools

| Tool | Source | Purpose |
| --- | --- | --- |
| `buster-cc` | `src/buster/app/cc.c` | Lean static production `-c` driver (zero test/bench harness, zero `-lm`; dispatches `--wf-opt` to sibling `buster-opt`; refuses undeclared unknown `__builtin_*`, `__sync_*`, `__atomic_*` and `__c11_*` names wherever an expression lowers or infers (#5565)) |
| `buster-opt` | `src/buster/app/opt.c`, `compiler/opt/cli.c`, `compiler/opt/cli_record.c` | Lean static optimizing `-c` driver (`#define BUSTER_WF_OPT 1`, #5520/#5522 Opt-1: persistent `WfOptUnitStore`, types and attributes from the engine's readers (#6202), Clang 23.1.4 predefines, Fallback Compatibility Contract incl. unknown `__builtin_*` refusal (#5567), batch manifests rejected until supported; zero `-O0` cost) |
| `buster-wf` | `src/tests/compiler/driver.c` | Driver with `--test`, `--bench-warm`, `--bench-batch`, `--perf-stages`, `--census`, `--census-json`, `--census-fns`, `--census-skip-tsv`, `--census-skip-expect`, `--record`, `--dump-mops`, `--replay-mops` ([the optimizer guide](wavefront-optimizer.md#the-encoder-corpus-5525)), `--dump-baked-predefs` |
| `buster-cxx`, `wf_cxx_check` | `src/buster/app/cxx.c`, `compiler/cxx/print.c`, `tests/compiler/cxx/check.c` | The C++ driver, which reads text and declarations so far, and its checks against clang (#6135, [guide](cxx.md)) |
| `wf_gates` | `src/tests/compiler/gates.c` | Single-command C gate runner (builds Release/static/opt/ASan+UBSan, runs `--test`, `wf_opt_test` (`--opt1`, `--ir`, `--const`), `wf_opt_b1_test`, `wf_opt_b2_test`, `wf_opt_corpus_test`, `wf_opt_enc_test`, `--wf-opt` contract checks, tile invariance, c-testsuite 220/220 + B1 IR/interp 220/220, B2's checker alone and its seeded faults (#5834), B2's operations and their native code run against the IR (#5833, #6125), SQLite0/14 + B1/B2 verified `sqlite3.c`, Lua 33u x 3 link orders + B1/B2 `lvm.c`, musl 1,336u + run set, RAD 5/5 + 8/8 official tests, C3 skip census against four reviewed corpus lists, `wf_objcheck` on every corpus object, ASan+UBSan+LSan sweep with the label check, value fixtures included, C17 diagnostic pairs ([the checks guide](wavefront-checks.md#c17-diagnostic-pairs-5636)); explicit `--only msan` and `--only tsan` run MSan with origins and TSan on `--wf-pipe`) |
| `wf_opt_test --opt1` | `src/tests/compiler/opt/opt.c` | Unit & negative test suite for the Opt-1 seam (#5522: persistent capture, what the declarations of a function say of its calls and that none of it is left for the next unit (#6202), `#5278` address-taken precision, Clang 23.1.4 predefines, `#pragma STDC`, Fallback Compatibility Contract) |
| `wf_opt_test --const` | `src/tests/compiler/constant.c` | Part of the same program: constant values, their facts and their arithmetic against clang ([the checks guide](wavefront-checks.md#constant-values-wf_opt_test---const-6202)) |
| `wf_opt_test --ir` | `src/tests/compiler/opt/ir.c` | Part of `tests/compiler/opt/opt.c`'s program, so that the engine is compiled once for both suites (#5966; no argument runs both). Unit, negative, linear-complexity & interpreter test suite for M1a Opt-2.1/Opt-3 (#5523/#5524: provisional 16 B + 16 B `WfOptIr`, positional phis & edge ordinals, neutral binary dump with a version and CRC32C & canonical textual roundtrip, 2-tier `#4337` SSA builder, iterative Tarjan SCC acyclic & independent leaf checks, 74 negative verifier tests incl. call-signature checks (#5568) and how calls pass aggregates (#5829), an opcode-row consumer roundtrip/remap and wrong-operand-type control plus checking every opcode's generated traits (operand count, purity, memory reads/writes, may-trap, commutativity) against `wf_opt_interp` with explicit conservative IR contracts, fail-closed unobserved-opcode checks and planted wrong-trait controls (#5679), 4x complexity scaling guards, and `M1a` `wf_opt_interp` with runtime `call.ind` signature traps, a definedness shadow (an undefined branch, address, divisor, libc argument or entry return from `undef` or uninitialized `alloca`/`malloc` bytes, and a shift count not below the width, are refused; #5568), host libc allowlist, virtual `FILE*`, strict refusal & T3 mapped-page semantics) |
| `wf_opt_b1_test` | `src/tests/compiler/opt/b1.c` | M1b Opt-2.2 (#5523) C17-to-SSA-IR builder (`compiler/opt/b1_sink.c`, Arm 2 `compiler/lower.c` reduction sink): runs the op-families (`short_edges` and `tested_joins` check the order, the branches and the joins of conditions (#6075), `many_joins` those that stay between others that go, `float_literals`, `static_local_initializers` and `static_tls_initializers`: what a `float` literal and every form of static-local initializer hold (#5829, #5922); the ten from `block_scope_names` on: the C semantics that `src/samples/compiler/values` found B1 to miss, with clang's output (#5829); `paren_string_arrays` and `paren_string_members`: arrays initialized from string literals, bare and in parentheses (#5940); `record_fields` and `packed_*`: long lists, and those that the lexer packs (#6592, #6593); `i128_helpers_not_leaf`: i128 division/remainder and i128/fp conversions are implicit helper calls, never LEAF, #5787), the `refusals` suite (#5829: constructs that B1 can't lower are refused, and their near relatives built), the binary128 refusal suite (#5600: five functions that use `__float128` are refused as `unsupported_expr` and have no IR body, a plain one builds) & 220/220 c-testsuite zero-fallback verification/interpretation (`00144.c` passes as an expected refusal: it branches on an uninitialized `int`, #5568), verifies 4-corpus IR (`sqlite3.c` incl. `sqlite3VdbeExec`/`yy_reduce`, `lua33` incl. `luaV_execute`, `raddbg_main.c`, `musl`), and emits canonical IR & neutral dumps of the binary IR for downstream B2 (`Opt-2.3`); `--run-b2` also runs the op-families and c-testsuite as B2's machine operations ([the optimizer guide](wavefront-optimizer.md#running-b2s-operations-5833)); `--t1-self-test` and `--t1-report`/`--t1-list` run loop transform T1's report-only recognizer (#4967 T1.1, `compiler/opt/recognize_t1.c`) |
| `wf_opt_b2_test` | `src/tests/compiler/opt/b2.c` | M1b Opt-2.3 (#5523) winning AVX-512 Data-Parallel SoA Sweep 2 & 3 engine (`compiler/opt/b2_soa.c`, `buster-performance@19d1fc8f04`, follow-up #5620): runs `K-LiveDCE`, `K-Match`, and `K-RA` over 64-element-padded columns from dumps of the binary IR, checks each kernel's output with `--verify` ([the optimizer guide](wavefront-optimizer.md#b2s-checker-5834); `record_certs=false` vs `true` bit-identity) and that checker with `--faults`, runs what B2 makes of generated functions with `--exec`, as operations and as native code ([the optimizer guide](wavefront-optimizer.md#running-b2s-operations-5833)), computes `10^min(depth, 4)` loop-weighted quality metrics and the same scaled by each block's fan-out frequency (`fo_w_*`, #5680: a dispatch loop's arms weigh 1/fan-out of a turn), checks K-RA's two-address tie in `--self-test` (a dying first operand reuses its register; a phi-edge or live-in operand keeps it) and K-Match's 14 floating-point conditions against `ucomisd`'s own flags, NaNs included (#5832), exports its physical ops as deterministic `WFMOP1` dumps, and with `--dump-enc` writes them as final code for #5525 (`Opt-10` / B4, [the optimizer guide](wavefront-optimizer.md#the-encoder-corpus-5525)) |
| `wf_opt_corpus_test` | `src/tests/compiler/opt/corpus.c`, `src/tests/compiler/opt/objsem.c` | Whether an encoder is right (#5525 Opt-10.1): compares two objects' code however it is encoded, through `llvm-objdump` and `llvm-readobj`, and assembles and checks the optimized streams ([the optimizer guide](wavefront-optimizer.md#the-encoder-corpus-5525)) |
| `wf_opt_enc_test` | `src/tests/compiler/opt/x86_64/enc.c`, `tests/compiler/opt/x86_64/enc_vec_cases.c` | The optimizing path's sole machine encoder (B4 winner K-Enc, #5829, #6125, #5525, `src/buster/compiler/opt/x86_64/enc.c`): scalar/EVEX/VEX/mask parity against LLVM MC, ISA feature gating against GNU `as`, live AVX-512 silicon execution, partition invariance, guard-page bounds, and coupled `rel8`/`rel32` relaxation with Zen 5 canonical multi-byte NOP alignment capability (tested standalone; automatic `-O2` loop alignment is deferred to #6228) ([the optimizer guide](wavefront-optimizer.md#the-encoder-wf_opt_enc_test-5829)) |
| `wf_opt_diff` | `src/tests/compiler/opt/diff.c` | Csmith's, YARPGen's and other whole programs from both drivers against clang, and a `--bisect-fn` search for the function that a wrong one is wrong in ([the optimizer guide](wavefront-optimizer.md#differential-runs-wf_opt_diff-5524)) |
| `wf_objcheck` | `src/tests/compiler/objcheck.c`, `tests/compiler/objcheck_flow.c`, `tests/compiler/objcheck_faults.c`, `compiler/opt/cli_objrecord.h` | Whether an object is well formed, from its bytes alone (#5837): sections, symbols, relocations, instructions, branch targets, stack, callee-saved registers and `.eh_frame`, and one JSON record for each object ([the checks guide](wavefront-checks.md#the-object-checker-wf_objcheck-5837)) |
| `wf_equiv` | `src/tests/compiler/equiv.c`, `wf_equiv_*.c` | Whether our machine code does what clang `-O0`'s does, for every input of each function (#6249), without running it ([its guide](wavefront-equiv.md)) |
| `wf_number_test` | `src/tests/compiler/number.c` | The integer code for floating constants (#6274, `src/buster/compiler/number.c`) against x87, SSE, libgcc and glibc ([the checks guide](wavefront-checks.md#floating-constants-wf_number_test-6274)); run by `wf_gates`' `number` gate |
| `wf_t3_trips` | `src/buster/tools/dev/t3_trips.c`, `src/buster/tools/dev/t3_trips_rt.c` | T3.1 (#4969) trip counts: rewrites the scans `wf_opt_b1_test --t3-report` found in a preprocessed unit so that a run records the bytes each scan execution examined; `report` prints the histogram |
| `wf_gen` | `src/tests/compiler/gen.c` | Generated expressions and initializers against clang and gcc, each failure shrunk to a small program with a token that replays it ([the checks guide](wavefront-checks.md#generated-expressions-and-initializers-wf_gen-5638)); run by `wf_gates`' `gen` gate |
| `wf_calls` | `src/tests/compiler/calls.c` | Generated signatures, every caller and callee among both drivers, clang and gcc linked and run ([the checks guide](wavefront-checks.md#generated-calls-wf_calls-6284)); run by `wf_gates`' `calls` gate |
| `wf_pptok` | `src/tests/compiler/pptok.c` | Preprocessing tokens in every place a macro can put them, against clang's and gcc's frozen answers ([the preprocessor guide](wavefront-preprocessor.md#preprocessing-tokens-by-macro-place-5895)); run by `wf_gates`' `self` gate |
| `wf_sema` | `src/tests/compiler/sema.c`, `tests/compiler/sema_cells.c` | C's types and constant expressions, each form in each place, against clang's and gcc's frozen answers ([the checks guide](wavefront-checks.md#types-and-constant-expressions-wf_sema-4961)); run by `wf_gates`' `self` gate for both drivers |
| `wf_fuzz` | `src/tests/compiler/fuzz.c` | In-process Wavefront C17 libFuzzer target (one reused engine, ASan+UBSan+fuzzer, label check, no disk I/O; CI's `fw1` item) |
| `wf_tokfuzz` | `src/tests/compiler/tokfuzz.c` | Token-mutation differential fuzzer comparing `buster-cc` and `buster-opt -O2` verdicts, diagnostics and crashes (#6325, [the checks guide](wavefront-checks.md#token-mutation-fuzzer-wf_tokfuzz-6325)); run by `wf_gates`' `tokfuzz` gate |
| `wf_bench` | `src/buster/tools/dev/bench.c` | Measurement-hygiene and paired (`--pair`) fresh-process benchmark harness (CPU pinning, SMT-sibling busy check, `perf stat -j` validation); `--sweep` is the whole 1% gate on the 9700X ([timing](wavefront-timing.md#timing-and-code-placement-wf_bench-wf_padc)) |
| `wf_opt_bench` | `src/buster/tools/dev/opt_bench.c` | Optimizing-path M0 harness (#5521, #5520): builds & checksum-verifies `array_loops`, Track-2 (`T1`–`T5` plain + legality + guard-page probes + AVX-512 ceilings), Lua 5.4.8 (33u x 3 link orders x 5 scripts), and `speedtest1`; runs CPU-pinned paired benchmarks with Wilcoxon signed-rank & bootstrap 95% CI stats and parses `wf_bench --pair --raw` A/A noise controls |
| `wf_layout` | `src/buster/tools/dev/layout.c` | Makes `src/buster/app/cc.layout` and `cc.order`, which order `buster-cc`'s blocks, functions and constants ([code layout](wavefront-timing.md#code-layout-wf_layout)) |
| `wf_memtrace` | `src/buster/tools/dev/memtrace.c` | Data-movement tracer (#5687): builds the stage-marked driver (`src/buster/tools/dev/memtrace_cc.c`) and the Intel Pin tool (`src/buster/tools/dev/memtrace_pin.cpp`), traces one compile and reports bytes loaded and stored per source byte by stage and by named buffer ([the timing guide](wavefront-timing.md#data-movement-by-stage-and-buffer-wf_memtrace-5687)) |

## Command-line options and depfiles (#5301, #5324)

Both drivers read their gcc/clang options through `src/buster/compiler/cli.c` (`wf_cli_take`, `wf_cli_check`,
`wf_cli_apply`). Each option is supported, ignored or rejected; nothing is skipped silently.

| Class | Options | Behaviour |
| --- | --- | --- |
| Supported | `-c`, `-o FILE`/`-oFILE`, `-I`, `-D`, `-U`, `-include`, `-iquote`, `-isystem`, `-idirafter` (joined and separate), `-nostdinc`, `-pthread` (`_REENTRANT`), `-std=` C99, C11 and C17 values (`__STDC_VERSION__` and `__STRICT_ANSI__` as clang 23 sets them), `-ffreestanding`/`-fhosted` (`__STDC_HOSTED__`), `-mcx16`/`-mno-cx16` and `-march=` (`x86-64`, `x86-64-v2/v3/v4`, `znver5`, `native`, for 16-byte `__sync_*` and `__GCC_HAVE_SYNC_COMPARE_AND_SWAP_16`), `-x c`, `-MD`, `-MMD`, `-MF`, `-MT`, `-MQ`, `-MP`, `@manifest`/`--manifest FILE`, `--manifest-report FILE` | As clang; manifest entries and reports in [batch manifest](#batch-manifest-5307) |
| Conversions (#6497) | `-Wno-incompatible-pointer-types`, `-Wno-incompatible-function-pointer-types`, `-Wno-int-conversion`, `-Wno-conversion`, `-Wno-everything`, `-Wno-error=` and `-Werror=` with the names; [`#pragma GCC diagnostic`](wavefront-language.md#diagnostic-pragmas) | Conversions without a cast between pointers to incompatible types, or a pointer and an integer, compile. By default they are errors, as with clang |
| Scoped pedantic | `-pedantic-errors` (#6493) | Currently wired only for `sizeof(void)` and `sizeof` on expressions of `void` type (warn keeping `.o`/`.d` in deterministic per-file order — main file first, then headers by per-unit span, ascending offset within each file — under error removing stale `.o`/`.d` under `-pedantic-errors`, suppressed in system headers and under `__extension__`; buffer/map allocation or capacity refusal fails closed); other GNU extensions are not wired yet |
| Ignored | `-O`, `-O0`..`-O3`, `-Os`, `-Oz`, `-Og`, `-g*`, every other `-W*` (but `-Wp,` and `-Wa,`), `-w`, `-pipe`, `-m64`, `-mtune=`, and the `-f` flags in `wf_cli_ignored_exact`/`wf_cli_ignored_prefix` | The object is byte-identical |
| Rejected | everything else: `-E`, `-S`, `-M`, `-MM`, `-m32`, `-mx32`, `-funsigned-char`, `-fshort-enums`, `-fshort-wchar`, `-fpack-struct*`, `-fPIC`/`-fpic`, `-fcommon`, `-Ofast`, `-ansi`, `-std=c89`/`c23`, ... | Exit 1, a diagnostic naming the option, no object or depfile |

An option that takes an operand (`-imacros`, `-isysroot`, `--sysroot`, `-iprefix`, `-iwithprefix`, `-Xclang`,
`-Xpreprocessor`, `-MJ`, `-target`, `--param`, `-L`, `-l`, ...) consumes it whether it is supported or rejected, so
the operand is never compiled as an input. Limits (64 include directories, 253 `-D`, 64 `-U`, 16 `-include`, 2,048
inputs) are errors, not truncation. A definition's text has no limit of its own (#6575): Linux takes arguments up to 128 KiB. `-fpie`/`-fPIE`/`-fno-pic` are ignored because the engine's relocations (`PC32`,
`PLT32`, `64`, `TPOFF32`, `GOTTPOFF`, `REX_GOTPCRELX`) link into non-PIC and PIE executables, whose linker may be GNU `ld`,
`lld` or `buster-ld` ([addresses from outside](wavefront-codegen.md#addresses-from-outside-the-unit-6106)); `-fpic`/`-fPIC`
are rejected, since `PC32` data references and local-exec TLS cannot go into a shared object.

**An output doesn't take an input's place,** but for one case below. An object or depfile that is there already, under the
name the command line gives or a default one, is compared with the inputs by device and inode before it is written over,
mapped or, after a failed unit, deleted. So another path, a symbolic link and a hard link count too. The unit fails with
`the output file is an input file` or `the depfile is an input file`, and the source stays; `/dev/null` may be both. Where
the kernel doesn't say who an input is, for a directory that may not be searched as an example, the existing file isn't
written over either (`cannot tell whether the output file is an input file`). The answer holds for that moment: a source that
something else replaces during the compile isn't protected. Headers aren't inputs here: `-o a.h` writes over `a.h`, as with
gcc and clang.

It costs 40 instructions a file and no system call (`wf_may_write_over`). The writers know the old file's size and link count
anyway, and every file is opened with `O_NOFOLLOW` first, which says whether its name is a link. Every input is asked who it is
only where that leaves it open: an input is a link, is called `*.o` or `*.d` or didn't open, or an output is a link or has a
second name. In a run over several files that hasn't read them all ahead, as `buster-cc` does with 256 or more, a later input
can also be a symbolic link to the output of a unit before it (#6541). To ask all inputs always takes 0.27 µs each on the
9700X, 2.4% of c-testsuite's 220 files and nothing measurable on Lua's 33
([measured](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/jolt-comparison-2026-12-26/outputs-6532)).
So such a run asks them once, when a file is there that isn't as long as what will be written over it and is no ELF file, which no
source is. It looks into at most 32 files before it asks all the same. A rebuild of the same sources does neither. Once two objects
in a row were there, a run opens those that follow in that directory without `O_CREAT`, which is cheaper, and makes one that is
missing. In a sticky directory it doesn't: there Linux may refuse another user's file to `O_CREAT` alone. A depfile of
another length always asks.
**One case is left,** and #6541 open for it: a source that is exactly as long as the output that replaces it
is lost. The `options` suite runs it as a known failure.
None is opened before its turn to find out, since it may be a pipe whose writer waits for an earlier object. Several files also
hide a source that is bind-mounted, as a single file, over a name of its own.

**An input or header may be a pipe,** whose text ends when its writers close it, not at the first short read (#6517). An input is
read with `pread`, which a pipe refuses, until the file's size (`lseek`) or a call that gives nothing says that it ends: a short one
doesn't, in a file system that answers in pieces. A batch that reads its inputs ahead leaves a pipe open for its
turn, since its writer may wait for an earlier object.

**Trigraphs** (#6535) are replaced under `-std=c99`, `c11` and `c17`, and not in the GNU modes, as in clang and gcc.
`wf_replace_trigraphs_cold` does it once for each file as it is loaded, before anything looks at the text, so recorded headers
hold replaced text. All units of a process have one mode. A `-D` definition gets the same. The C++ driver doesn't
replace any yet, not even where C++14 and older do.

**Include search** is gcc's: `#include "..."` searches the including file's directory, then the `-iquote`
directories; both forms then search every `-I` directory, every `-isystem` directory, the system directories and
the `-idirafter` directories, each kind in command-line order. The driver passes the directories grouped by kind
with `inc_quote_count`, `inc_isystem_count` and `inc_after_count`; `wf_pp_init_sys_dirs_cold` puts the system
directories between `-isystem` and `-idirafter` and sets `inc_sys_start` at the first `-isystem` directory, so
`-isystem` headers are system headers for `-MMD`. The VFS keys include the three counts.
A directory that is given twice is searched once, by device and inode and not by its spelling (#6574): where it comes
first, or in its place among the `-isystem`, system and `-idirafter` directories if it is one of those.

**Depfiles** (`wf_cli_write_depfile`): before a unit's object is published, `-MD`/`-MMD` write one make rule to `-MF`'s file or
to the object's path with `.d` for its suffix. Its targets are the `-MT`/`-MQ` ones or the object (quoted as `-MQ`
quotes); its prerequisites are the main file and each entry of the unit's `hdr_cache`, `-include` files among them,
then the files the unit lists without entering them (`dep_extra`, `wf_dep_note_cold`): each header `__has_include`
found, even in an `#if` operand that is already false, and each header skipped through the batch's VFS because its
guard was already defined, as gcc and clang list both. Each file is listed once. `-MMD` leaves
out system headers: `hdr_cache`'s `dep_sys` marks a header found in a system directory or entered from a system
header (clang's `FileCharacteristic`); a `__has_include` hit counts by its directory alone, as clang's `HasInclude`
callback does; and a path is listed when any of its entries is a user one, as clang lists a file one user inclusion
reaches (a system header re-included from a user file is noted, `wf_dep_note_reinclude_cold`).
A recorded header keeps the files that it adds, for each unit that takes the header from its recording.
Every unit of Lua (33), musl (1,336), sqlite3 and RAD's five programs lists clang's files under `-MD` and `-MMD`,
alone and in a batch (#5301).
`-MP` adds a phony rule per header. Names are escaped as clang escapes them, and the format is clang 23's, byte
for byte (`wf_gates --fixture driver` compares). The rule is written in place without `O_TRUNC` and cut with `ftruncate`
only when an existing regular depfile was longer (#5826), matching clang 23 and `wf_write_elf_file`: an existing symlink
is followed and preserved (its target is updated) and a hard-linked depfile updates the shared inode rather than
replacing the directory entry (manifest preflight still refuses aliases against inputs and other outputs). Unlike
temp-file + `rename`, an interrupted in-place write (`SIGKILL` mid-write/truncate, or a multi-chunk flush) can leave a
partly updated depfile visible to an independent reader, matching clang 23; writing the depfile before `wf_write_elf_file`
protects coordinated readers on non-mapped compiles, whereas direct-mapped single-unit compiles (`wf_elf_map_begin_cold`)
already write through the object mapping while compiling (aborting and removing both files on compile or depfile errors).
A failed compile removes the unit's depfile. In a batch each unit gets its own depfile; `-MF`, `-MT` and `-MQ` are
refused with more than one input.

A depfile needs `hdr_cache` and `dep_extra` to hold every file the unit lists. A replayed variant's guard effects
recreate only the entries its recording created that have a VFS entry, so under `dep_track` each variant also keeps
(`pool->dep_files`, `wf_hdr_rec_keeps_dep_file`) the entries without a VFS entry (an `#include_next`'d header), the
entries the recording re-entered that predate it (glibc's unguarded `bits/wordsize.h`, and an unguarded header
recorded on a later inclusion), and the files it listed unentered; a replay adds them to the unit's `dep_extra`, each
path once (`dep_seen_*`). A compositional variant keeps them per segment and a replay lists only the segments it
replays. A conditional header applied or skipped whole is noted too. Each entry also keeps the part of `dep_sys` it
holds itself and the entry that included it (`dep_local`, `dep_parent`), so a recording keeps flags relative to its
own includer (`wf_hdr_rec_rel_sys`) and a replay adds its includer's (#5368); a compositional replay's continuation
frame names its header in `inc_cont`. With replay on, `-MD` costs 1.12x on Lua's batch and 1.31x on musl's, most of
musl's in the kernel writing 1,337 depfiles (9700X, #5368). Objects are the same with and without a depfile.

### Batch manifest (#5307)

Both drivers accept `@FILE`, `@-` (standard input), `--manifest FILE` or `--manifest=FILE` for one
short-lived batch submission, and `--manifest-report FILE` (`-` for standard output) for a machine-readable report. One
validated option set applies to every entry; a manifest cannot be combined with positional inputs, `-o`, `-MF`, `-MT` or
`-MQ`. Each entry names its own source, object, depfile destination, depfile make target and request ID, so two source
directories with the same basename (`d1/a.c` and `d2/a.c`) write their own objects. A nonempty depfile destination or
target writes that entry's depfile (even without `-MD`); `-MD`/`-MMD` also write a depfile for every entry, using the
object path with `.d` when its destination is empty, and `-MP` applies globally. Targets are quoted as `-MQ` quotes them.
The engine uses the #5301 per-unit dependency logic, for recorded headers too.

The binary manifest is little-endian and length-delimited: an 8-byte magic `WFMAN001`, `u32 job_count`, `u32 reserved`
(zero), then one record per job: `u32 record_len`, then five fields each as `u32 length` followed by that many bytes:
source path, object path, depfile destination, depfile make target, request ID. Paths and IDs are arbitrary bytes except
NUL; an empty depfile destination and target mean "none" unless `-MD`/`-MMD` is given, and an empty target with a
nonempty destination defaults to the object path. The text manifest starts with a first nonblank line
`#buster-wf-manifest-v1`; blank lines are ignored and each job is five lines in order:

```text
job <request ID>
src <source path>
obj <object path>
dep <depfile destination>
target <depfile make target>
```

The rest of each line after its key and one space is literal, so spaces, `$`, `#` and other shell characters need no
escaping; paths containing newlines must use the binary form. Both forms are bounded to 16 MiB, 16,384 jobs, 4,095-byte
paths and 1,024-byte request IDs. Before anything is opened for writing, destination preflight checks entry objects,
depfiles and a non-stdout `--manifest-report` path against duplicate destinations, against each other and against input
paths (the manifest file and entry sources), including lexical aliases (`out/a.o`, `./out/a.o`, `sub/../out/a.o`),
symlinked parent directories and existing file inodes. A path that can't be looked up, for a directory that may not be
searched as an example, refuses the manifest too. No shell or environment evaluation is performed.

GNU Make 4.0 or later can write the text manifest directly, truncating it during Makefile parsing and using the depfiles
to drive header edits. Serialize appends (`make -j1` or `.NOTPARALLEL` for the collector) or write per-rule manifests;
the example uses stamp targets so an edited header re-submits only its dependents and a no-op run never invokes the
compiler. Ninja launches one process per edge and remains the case for #5249's persistent server; MSBuild's `ClCompile`
is the other build-tool precedent for submitting one batch of ready compiles with explicit per-unit outputs. An optional
`#5228` `--archive-out` library writer can compose with these entry destinations separately.

```make
MANIFEST := batch.manifest
JOBS := job/a.stamp job/b.stamp job/c.stamp
$(file >$(MANIFEST),#buster-wf-manifest-v1)
all: .batch
job/%.stamp: src/%.c
	@mkdir -p job
	$(file >>$(MANIFEST),job job/$*.stamp)
	$(file >>$(MANIFEST),src $<)
	$(file >>$(MANIFEST),obj out/$*.o)
	$(file >>$(MANIFEST),dep out/$*.o.d)
	$(file >>$(MANIFEST),target job/$*.stamp)
	@touch $@
.batch: $(JOBS)
	@$(CC) -Isrc -MD @$(MANIFEST) --manifest-report report.bin || { rm -f $(JOBS); exit 1; }
	@touch $@
-include out/a.o.d out/b.o.d out/c.o.d
```

The report starts with the 8-byte magic `WFREP001` and `u32 job_count`, then one record per manifest entry: `u32 body_len`,
`u32 request_id_len`, request ID bytes, `u32 status` (`0` ok, `1` failed, `2` unstarted), `u32 diagnostic_len` and
diagnostic bytes. Entries compile in manifest order in one engine. On a compile, object-write or depfile-write failure,
the failed unit's object and depfile are removed (including stale files from an earlier build), later entries stay
`unstarted`, the report records the status and diagnostic, stderr prints a framed `fail request` line, and the process
exits nonzero. A missing depfile is never treated as success. Callers that do not use a manifest keep the existing
single, multi-input and option behaviour unchanged.

**Tests:** `wf_gates --fixture options BUSTER_WF_CC CLANG BUSTER_WF` and `--fixture driver`, with the same arguments, run by
`wf_gates`' `self` gate ([suites](wavefront-checks.md#fixture-suites-5992)). `options` checks rejected options (separate and joined, with and without `-o`), outputs and depfiles that are the input, ignored options (byte-identical objects), values of
`-pthread`/`-std=`/`-ffreestanding` against clang, include order against clang, operands spelled `--wf-opt`, `--host-tier`, and that `buster-wf --bench-front`
prints a report for a good unit and none, with exit 1, for one its front end refuses (#6135). `driver` checks
depfile file sets against clang's
`-MD` and `-MMD` for single units and a batch whose later units take their headers from recordings, `-MT`/`-MQ`/`-MP` byte for byte
with ` `, `$` and `#` in paths, no depfile after a failed compile, an incremental Ninja build where `ninja` is
installed, objects unchanged by `-MD`, and, where `/dev/shm` is tmpfs, an advanced mtime after a large object is
rewritten in place at the same size, plus binary/text/stdin manifests, report framing, alias rejection, bounds,
failure statuses, depfiles through the manifest and the GNU Make `$(file >>manifest)` replay.

## Build commands (Zen 5 / `benchpress`)

For [local fixture work](build.md#a-quick-wavefront-edit), `./build.sh --target wf-edit`
builds the driver and runner incrementally at `-O0`. Use the optimized commands below for qualification.

```sh
mapfile -d '' -t zen5 < <(BUSTER_HOST_ARCH=znver5 ./build.sh print-host-flags)
clang -g "${zen5[@]}" -O3 -fno-strict-aliasing -fsigned-char -ffp-contract=off -Wall -Wextra -Werror -mllvm -enable-ipra -mllvm -phi-node-folding-threshold=8 -mllvm -two-entry-phi-node-folding-threshold=16 -mllvm -enable-ext-tsp-block-placement -mllvm -inline-threshold=100 -fno-pie -Isrc src/tests/compiler/driver.c -o build/buster-wf -no-pie -lm
clang "${zen5[@]}" -O3 -fno-strict-aliasing -fsigned-char -ffp-contract=off -Wall -Wextra -Werror -mllvm -enable-ipra -mllvm -phi-node-folding-threshold=8 -mllvm -two-entry-phi-node-folding-threshold=16 -mllvm -enable-ext-tsp-block-placement -mllvm -inline-threshold=100 -fno-pie -gline-tables-only -fdebug-info-for-profiling -mllvm -enable-npm-pgo-inline-deferral=false -mllvm -enable-fs-discriminator -mllvm -profile-isfs -mllvm -disable-ra-fsprofile-loader -mllvm -fs-profile-file=src/buster/app/cc.layout -DBUSTER_WF_ORDERED=1 -ffunction-sections -fdata-sections -Isrc src/buster/app/cc.c -o build/buster-cc -static -Wl,--wrap=__register_frame_info -Wl,--wrap=__deregister_frame_info -Wl,-e,wf_cc_start -Wl,--strip-debug -fuse-ld=lld -Wl,--symbol-ordering-file=src/buster/app/cc.order -Wl,--no-warn-symbol-ordering -Wl,-T,src/buster/app/cc.ld -Wl,-z,norelro -Wl,-z,separate-loadable-segments -Wl,-z,max-page-size=65536 -Wl,--image-base=0x400000
clang "${zen5[@]}" -O3 -fno-strict-aliasing -fsigned-char -ffp-contract=off -Wall -Wextra -Werror -fno-pie -Isrc src/buster/app/opt.c -o build/buster-opt -static -Wl,--wrap=__register_frame_info -Wl,--wrap=__deregister_frame_info -Wl,-e,wf_cc_start
clang -O2 -Wall -Wextra -Werror src/tests/compiler/gates.c -o build/wf_gates
clang -O2 -Wall -Wextra -Werror src/buster/tools/dev/bench.c -o build/wf_bench -lm
```

The first three lines' other flags are [`src/buster/app/drivers.flags`](../../src/buster/app/drivers.flags)', one list
for each driver, the C++ one ([guide](cxx.md)) included ([#5964](https://github.com/buster14a/buster/issues/5964), [#5965](https://github.com/buster14a/buster/issues/5965)). `wf_gates`, `wf_bench --sweep`, `same-code`,
`src/buster/tools/ci/build-benchmarks.c` and CI's analyzer job read that file, so change a flag there and copy it here:
the selector's self-test
(`src/buster/tools/ci/changes.c`) fails when the two differ. To compare a flag change by hand, build each tree with its
own list.

`zen5` is the Zen 5 version's flags ([#5827](https://github.com/buster14a/buster/issues/5827)): `-march=x86-64-v4`,
`isa.h`'s other features and `-mtune=znver5`, `cmake/BusterSettings.cmake`'s for `BUSTER_HOST_ARCH=znver5` and
`vector` alike. Never ship a `-march=znver5` build: clang puts SSE4A, AVX-VNNI and MWAITX in it, which the start check
([the speed guide](wavefront-throughput.md#start-up-a-compile-ends-before-glibc-starts-4961)) doesn't ask for, so Zen 4 and Intel's AVX-512 CPUs would
pass the check and then die with SIGILL.

CI's `Clang Static Analyzer` job compiles the first three (`buster-wf`,
`buster-cc` and `wf_gates`) on every pull request and merge-queue candidate,
without `-g`, and fails if any does not build ([CI guide](ci.md#clang-static-analyzer));
it runs none of them (`src/buster/tools/ci/wavefront-build.c`). It compiles `buster-cc` as `wf_gates` does, object then link, and fails if `nm
-u` of the
object names a glibc function outside `src/buster/app/cc_glibc.allow` ([the speed guide](wavefront-throughput.md#start-up-a-compile-ends-before-glibc-starts-4961)),
and its analysis covers `app/cc.c` and `tests/compiler/driver.c` with their lists' compile flags (#5465). The `-O0`
drivers
(`buster-wf`, `buster-cc`, `buster-cxx`) build with `-mllvm -enable-ipra`, and `wf_cc_start_glibc` calls the
naked start trampoline through a volatile pointer so IPRA does not assume the trampoline clobbers nothing (#5746).
Timed per driver on the 9700X (#5965, [record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/wavefront-enable-ipra-5965-2026-12-24)),
`-enable-ipra` speeds up `buster-cc` by 0.43% across seven corpora (0.9939–0.9986, fewer user cycles on all seven),
while on `buster-opt --wf-opt -O2` it gains nothing (1.0009 mean across 12 cells, Lua 1.0029, musl slower at all
three placements, +0.12% to +1.13% user cycles and +0.43% to +0.64% branch misses at `p0`), so `buster-opt` builds
without `-enable-ipra`.
`-fno-pie`: the drivers are linked at a fixed address, and clang compiles for any address by default. With it a table's
address is part of the load that reads it, not an instruction and a register of its own: 1.1 to 1.3% fewer instructions
and 0.4% less time on average over seven corpora (#5820). A dynamically linked driver also needs `-no-pie` at its link.
The four `-mllvm` options after `-enable-ipra` turn more small branches into straight-line code (the two `phi-node`
folding thresholds), order blocks by the ext-TSP model and inline less: 0.3 to 0.6% less time on average over
the seven corpora, with the same objects (#5819). They are hidden LLVM options, so re-time them when the pinned clang
changes: a removed one fails the build, but one whose meaning changes fails nothing.
`buster-opt` keeps its flags without those four or `-enable-ipra` (#5819, #5965).
The same step builds `wf_memtrace`, runs its self-test and checks `src/buster/tools/dev/memtrace_cc.c` with
`-fsyntax-only` ([the timing guide](wavefront-timing.md#data-movement-by-stage-and-buffer-wf_memtrace-5687)). It also builds `wf_bench` and runs its
`--self-test` (#5936), which needs no `perf`, AVX-512 or pinned CPU.
`src/buster/tools/ci/build-benchmarks.c` builds `buster-wf`, `buster-cc`, `wf_gates`
and `wf_bench` alongside the Release compiler and `buster-ld` on
the 9700X, each tree with its own `drivers.flags` and its own `build.sh`'s host flags, so a paired run measures a flag
change (#5964). A tree from before `drivers.flags` gets a fixed copy of the flags the file started with, which may
not be its own recipe's: the report says so, and such a run doesn't qualify a flag change; the hosted Zen 5 bundle (`src/buster/tools/ci/zen5-bundle.c`)
snapshots the same binaries for its campaign consumers (#5469). The 9700X campaign runs `wf_gates`
natively in `benchmark-prepare` and measures `wf_bench` on the pinned corpora in
its `wavefront` block; `/bench wavefront` uses the same corpora in paired
head/base `wf_bench --pair` runs ([CI guide](../ci.md#requested-pr-benchmarks)).

The two `--wrap` flags send crtbegin's start-up registration of `.eh_frame` to no-op functions in `app/cc.c`;
without them libgcc classifies every FDE in each process (about 180 K instructions, 6 to 9 µs, #4961). Objects do
not change. `-Wl,-e,wf_cc_start` enters the driver at its own symbol, before glibc has initialised
([the speed guide](wavefront-throughput.md#start-up-a-compile-ends-before-glibc-starts-4961)); without it the program starts as any other does and
compiles the same objects.

**The compiler's text in one 2 MiB file-backed page is NO-GO (#5723).** The candidate linked the same objects with
one RX segment at a 2 MiB boundary and padding to 2 MiB (`-Wl,-z,noseparate-code -Wl,-z,max-page-size=0x200000` and a
`.rodata.zzpad` section), collapsing the first 2 MiB in the page cache with `MADV_COLLAPSE`. Whole-core cycles per
compile from four fresh copies of each arm on all ten corpora showed the gains are concentrated in the small units
(`int x;` −20.7%, `hello` −6.6%, the other eight −0.4% to −1.5%) and that the uncollapsed padded fallback is slower
than stock (`hello` +0.53%, `lua` +0.43%, `shell.c` +0.12%, `sqlite3.c` +0.12%), failing the gate's fallback
condition; a protection-preserving `separate-code` layout with an RX `.text` tail pad was slower on `hello` (+1.33%)
and `lua` (+0.44%) and kept smaller gains. Collapse is not free: `MADV_COLLAPSE` costs ~1.29 M cycles per file
(+1.28 M in paired install-helper runs), asking again per process when already collapsed costs ~4.6 K cycles a
compile (+1.6% on collapsed `int x;`), and a first self-request compile on a fresh page-cache-warm file costs +1.16 M
cycles (break-even 14–18 fresh compiles on `int x;` and `hello`, 0.8–10.9 on the large corpora). The `#5723` link also
drops `-z separate-code` into one RX segment (ELF headers and `.rodata` executable). The production build and its
segment protections are left unchanged; keep the stock layout
([record](https://github.com/buster14a/buster-performance/tree/3c24e9126901ae245cdc1e55b62113069a684632/docs/measurements/wavefront-5723-text-hugepage-break-even-2026-12-21)).

## M0 instrumentation and verification commands

The [real-project qualification matrix](../wavefront-project-qualification.md) gives the proposed order and
independent acceptance criteria for [#5630](https://github.com/buster14a/buster/issues/5630). The commands below
cover only part of that matrix. The default Lua gate makes six of its twelve link combinations, enough to tell the compiler,
the linker and the order apart.

- **All correctness & sanitizer gates (one command):**
  ```sh
  ./build/wf_gates
  ```
  Optional filters: `--only GATE[,GATE...]` of `build`, `self`, `tile`, `ctest`, `sqlite`, `lua`, `musl`, `rad`,
  `libraries`, `skip`, `tokfuzz`, `objcheck`, `opt`, `san`, `cxx`, `calls` (or `all`), `--except GATE[,GATE...]`, `--inputs DIR`, `--repo`, `--corpus`, `--ctest`, `--lua`, `--lua-scripts`, `--libraries`, `--rad`,
  `--rad-system-headers`, `--clang`, `--arch NAME`, `--host-flags FLAGS`, `--linker`, `--parent-cc PATH` with `--parent-opt PATH`,
  `--require-qemu`, `--tmp`, `--keep-tmp`. An unknown option or gate name fails (#5466).

  A run's directory is `/dev/shm/wf_gates_PID_XXXXXX`, a new one, which is memory. It goes when the run ends, also when a signal or a
  `timeout` ends it. When a gate fails, the logs and the files made since that gate began stay there, and the
  run's last lines name it. `--keep-tmp` keeps everything; a directory given by `--tmp` is removed only after a pass.

  <a id="wf_gates"></a>**On any AVX-512 host** ([#5466](https://github.com/buster14a/buster/issues/5466); CI's `w1` to `w3`,
  `m1` and `t1` items, [CI guide](../ci.md#wavefront-gates-on-hosted-runners)):
  ```sh
  clang -O2 src/buster/tools/ci/fetch-pinned.c -o build/fetch-pinned && build/fetch-pinned wavefront /tmp/wf-inputs
  ./build/wf_gates --arch vector --inputs /tmp/wf-inputs
  ./build/wf_gates --except self,san,calls --arch vector --inputs /tmp/wf-inputs    # CI's w1
  ./build/wf_gates --only build,san --arch vector --inputs /tmp/wf-inputs           # CI's w2
  ./build/wf_gates --only build,self,calls --arch vector --inputs /tmp/wf-inputs    # CI's w3, without calls on a pull request
  ./build/wf_gates --only msan,equiv --arch vector --other-arch v3 --inputs /tmp/wf-inputs
  ./build/wf_gates --only tsan,csmith,number,gen,kernels --arch vector --inputs /tmp/wf-inputs
  ```
  CI splits the same default gates alike on AVX2, and runs them [only in the merge queue](../ci.md#queue-only-checks).
  Run them yourself before you queue a change to `isa.h` or to code that is chosen by the host's CPU. All items use the
  same inputs.
  ```sh
  ./build/wf_gates --except self,san,calls --arch v3 --linker clang --inputs /tmp/wf-inputs  # CI's v3-1
  ./build/wf_gates --only build,san --arch v3 --linker clang --inputs /tmp/wf-inputs         # CI's v3-2
  ./build/wf_gates --only build,self --arch v3 --linker clang --inputs /tmp/wf-inputs        # CI's v3-6
  ./build/wf_gates --only msan,calls --arch v3 --linker clang --inputs /tmp/wf-inputs        # CI's v3-3
  ```
  The default (`all`) runs the sixteen gates; `--only msan`, `--only tsan` (#5467), `--only csmith`
  ([the optimizer guide](wavefront-optimizer.md#differential-runs-wf_opt_diff-5524)), `--only equiv`
  ([its guide](wavefront-equiv.md)), `--only versions` ([w1's comparison](../ci-wavefront-builds.md)), `--only kernels` ([its guide](wavefront-kernels.md)), `--only number`
  ([the checks guide](wavefront-checks.md#floating-constants-wf_number_test-6274)) and `--only gen`
  ([the checks guide](wavefront-checks.md#generated-expressions-and-initializers-wf_gen-5638)) run only when named and build only their own drivers (plus `buster-cc`
  for `tsan`'s single-threaded object oracle):
  - `libraries` ([#5641](https://github.com/buster14a/buster/issues/5641), [#5643](https://github.com/buster14a/buster/issues/5643),
    [#5644](https://github.com/buster14a/buster/issues/5644), `src/tests/compiler/gates_libraries.c`) builds zlib, libpng and
    8-bit PCRE2 without its JIT as static archives with `buster-cc`, `buster-opt -O2` and clang, and links `buster-cc`'s
    objects with both linkers. Ten inputs go through zlib between clang's build and each of the engine's, in both directions.
    Four PngSuite images decode to the frozen pixels, and a wrong one is named with its row, column and channel.
    `pcre2test` prints what upstream says for its test files 1, 4, 5 and 6. zlib's `example` and libpng's `pngtest` run too.
    Each run builds in a new directory, `libraries_XXXXXX`. `--linker clang` links everything externally.
    `src/samples/compiler/libraries/` has the two programs and the frozen results. `--libraries DIR` holds `zlib`, `libpng` and
    `pcre2`, each from `fetch-pinned NAME DIR/NAME`; without `--inputs` it is `~/buster-fast-bench/wf-m1/corpora`.
  - `skip` runs the C3 skip census (`#5715`) of SQLite, Lua, musl and c-testsuite with the trace `buster-wf` under
    the frozen corpus headers and compares every arm's token count with the reviewed list under
    `src/samples/compiler/skip_census/`. A changed count, missing arm or unreviewed arm fails. RAD is not gated here:
    `fetch-pinned` does not pin its system/GUI headers, so its counts are a record observation instead.
  - `objcheck` ([#5837](https://github.com/buster14a/buster/issues/5837)) compiles the corpora with both paths and runs
    `wf_objcheck` on the objects ([the checks guide](wavefront-checks.md#the-object-checker-wf_objcheck-5837)).
  - `opt` ([#5966](https://github.com/buster14a/buster/issues/5966)) runs the optimizing compiler's `wf_opt_*` suites, which
    the `self`, `ctest`, `sqlite`, `lua` and `rad` gates ran before: each suite's own tests, B1 and B2 over c-testsuite,
    `sqlite3.c`, `lvm.c` and `raddbg_main.c`, and the encoders against LLVM. It needs none of the programs the other
    gates run. A check that runs `buster-opt` itself belongs in those gates, not here.
  - A run ends with a table of its compiles (#5966): CPU seconds, start and end from the first gate's start, and how long
    which gate stood still for each. Read it before adding a test program that includes the whole engine, which costs
    a `-O3` and a sanitizer compile of all of it: a suite that builds the engine with `tests/compiler/opt/opt.c`'s
    options can
    be another part of that program, as `tests/compiler/opt/ir.c` is.
  - `cxx` ([#6135](https://github.com/buster14a/buster/issues/6135)) holds the C++ driver's tokens and declarations against
    clang's ([guide](cxx.md#checks)).
  - `calls` ([#6284](https://github.com/buster14a/buster/issues/6284)) runs `wf_calls`' self-test and 2,700 generated signatures between
    both drivers, clang and gcc ([the checks guide](wavefront-checks.md#generated-calls-wf_calls-6284)). It needs `gcc`.
  - `san` runs `wf_gates --fixture batch` with its ASan+UBSan driver, as `msan` does with its own
    ([#5639](https://github.com/buster14a/buster/issues/5639)). It enables LeakSanitizer (`detect_leaks=1`). Because the drivers exit via `SYS_exit_group` past `atexit`,
    `os.h`'s `wf_sys_exit` calls `__lsan_do_leak_check()` under ASan/LSan (respecting `detect_leaks=0`).
  - `msan` builds at `-O1` with `-fsanitize=memory -fsanitize-memory-track-origins=2 -fno-omit-frame-pointer` and
    sweeps `--test`, SQLite, Lua 33u, RAD `raddbg_main.c`, musl 1,336u, c-testsuite 220u, value fixtures and
    `wf_gates --fixture batch`.
  - `tsan` builds at `-O0` with `-fsanitize=thread -fno-omit-frame-pointer`, requires at least 2 CPUs in affinity so
    the pipeline actually spawns its frontend thread, and runs `--test` plus `--wf-pipe` on SQLite (default and 4,096 /
    24,576 / 49,152 tile targets), Lua 33u alone and RAD `raddbg_main.c`, asserting every object is byte-identical to
    `buster-cc`.
  Both honor pre-set `MSAN_OPTIONS`/`TSAN_OPTIONS` (CI's `src/buster/tools/ci/sanitizers.c configure` fatal policy and
  report
  audit).
  `--arch NAME` builds the drivers and `buster-ld` for `BUSTER_HOST_ARCH=NAME ./build.sh print-host-flags` (`vector`,
  CI's explicit target; `native`); `--host-flags FLAGS` gives the flags verbatim; neither builds the Zen 5 version's
  flags, which are `vector`'s too. The `build` gate fails for flags with more features than those, such as
  `--host-flags -march=znver5`, or `--arch native` on a Zen 5 (#5827). `--inputs DIR` reads `fetch-pinned wavefront`'s layout (`src/buster/tools/ci/fetch-pinned.c`): `DIR/corpus` (the frozen
  SQLite and musl archive), `DIR/c-testsuite`, `DIR/lua` (Lua 5.4.8), `DIR/zlib`, `DIR/libpng`, `DIR/pcre2` and `DIR/raddebugger` (the RAD Debugger at
  `5b0d5f6`), each
  fetched through its pin. The Lua scripts default to `src/samples/compiler/lua`. The RAD Debugger's tree is `--rad`'s
  `raddebugger/` (the 9700X's, beside its frozen `headers/`) or `--rad` itself (a checkout); without `headers/gui` the
  gates compile it against this host's headers (`--rad-system-headers`): `-nostdinc` with `pkg-config --cflags
  freetype2`, clang's resource directory, `/usr/include/x86_64-linux-gnu` and `/usr/include`, the same for wavefront and
  clang (Ubuntu: `pkg-config libfreetype-dev libx11-dev libxext-dev libxfixes-dev libxrandr-dev libgl-dev
  libegl-dev`). Every input a selected gate reads is checked before any gate runs: a missing corpus, script, tree or
  c-testsuite `.expected` file fails, never skips. The engine takes clang's builtin headers from `/usr/lib/clang/N/include` (N its
  build's clang major version), so that directory must be the oracle clang's resource directory: on a host whose
  oracle is a staged toolchain without a system clang N, link it there first, as CI's items do, or the driver
  fixtures' depfiles miss clang 23's `endian.h` wrapper (#5466). The `build` gate compiles at once what the selected gates use (all but the MSan and TSan
  drivers when it runs alone) and waits for `buster-wf`, `buster-cc` and `buster-opt` alone: the ASan+UBSan driver runs on until the `san` gate, its only user, and
  `buster-ld` until the first link (the `ctest` gate). The `build` gate also prints the size of B1's hot code, `buster-opt`'s
  section `.text.wf_opt_b1`, and fails if it has more than 24 KiB or a `vzeroupper` (#5601). The `ctest` gate first runs what ships on this CPU:
  `buster-opt --wf-opt -O2` on one unit, then 12 static links of it by `buster-ld --lanes=4` (#5827). The sanitizer driver builds at `-O0` (7.5 s, not `-O1`'s 49 s;
  its detectors miss nothing an optimized build would catch, and its first run at `-O0` caught `--test` handing the lexer
  an unpadded buffer). A step that reaches its time limit is reported as `[time] FAIL: ran out of time after N s`, with its command, before the
  gate's own message, and no child of it runs on: each command has its own process group,
  and a guard process ends those that still run when `wf_gates` itself is ended (#6245).
  That needs Linux 6.9 or later, and `wf_gates` stops at once on an older kernel. The `self` gate runs `--test` and its fixture suites at once, `values` its jobs in
  a process per CPU; the `rad` gate runs the
  five clang -O0 reference compiles at once. `tile`, `ctest`, `sqlite`, `lua`, `musl`, `rad`, `libraries` and `skip` run beside each other,
  each in a process of its own, and are printed in that order; when one fails, the others still say what they found. `san` runs the
  optimizer's sanitized tests beside its sweep. A new gate that uses few CPUs and no file of another gate gets `true` in `wf_gates_main`'s table. The nine gates before `skip` took 46 to 50 s in a 4-CPU container (59.0 s
  before, 108.8 s before that); the `skip` gate adds four trace-census runs of about 0.2 s together.
  **Linking** ([#5398](https://github.com/buster14a/buster/issues/5398)): the wavefront executables link with
  `buster-ld`, which the `build` gate compiles from the same tree beside `buster-wf` (`--linker built`, the default;
  `--linker PATH` takes a prebuilt one, `--linker clang` links everything with `clang -no-pie` as before). It is
  linked statically with `-Wl,-e,buster_ld_entry`, as the Release build is, so its CPU check runs before glibc
  starts. Its
  command line is clang's own: `clang -### -no-pie` prints the GNU ld command once per link shape, and later links
  of that shape (c-testsuite's 220, Lua's orders) substitute their inputs and output, so clang's driver runs once
  for them. The clang -O0 reference executables (SQLite, Lua, musl's run set, RAD) and Lua's first link order still
  link with `clang -no-pie`, so the oracle doesn't depend on `buster-ld` and an external linker keeps taking the
  engine's objects. SQLite's `sys0` objects link both ways. With `--only GATE` after a `build`, the gate reuses the tree's `buster-ld` from `--tmp`.

  **SQLite on disk** ([#5635](https://github.com/buster14a/buster/issues/5635), `src/tests/compiler/gates_sqlite.c`): the
  `sqlite` gate's other scripts run in `:memory:`, which never runs the pager's journal or the write-ahead log. Two
  scenarios run on a database in a file, with `sys0`'s shell from the engine through the external linker and through
  `buster-ld`, and from clang. All have to read the same frozen rows. `commit` writes with a rollback journal, and a
  second process reads. In `wal`, a second process reads while the writer waits after its commit; then the writer
  copies the log into the file, which has to report at least one frame and all of them copied, and a third process
  reads. The readers have `-readonly`, so that a missing database fails.

- **Self-tests (differential oracle + more than 65,536 floating constants, 131,072 addresses and chains of 12,000 `->` + tile-straddling and cache-order `__LINE__` invariance across `4,096 / 24,576 / 49,152` + signed-exponent literals and long double operands, bit-equal to clang -O0):**
  ```sh
  ./build/buster-wf --test
  ```

- **Tile-size invariance (`--tile-target <N>`):**
  Both `buster-wf` and `buster-cc` accept `--tile-target <N>` (default `49152`). Every tile target (`4096`, `24576`, `49152`) must emit bit-identical `.o` objects.
  The default is a measured trade-off between the stage switches each tile causes and the tile's working set. Against
  `24576`, with the same binary and the flag set at run time:
  - cold `sqlite3.c` is 1.2% faster (mean over three code placements), `shell.c` 0.8% and RAD's `raddbg_main.c` 0.5%;
  - Lua's one-process batch is 0.3 to 0.6% slower;
  - musl's and c-testsuite's batches are unchanged, since their units fit in one tile either way.

- **Optional 2-thread tile pipeline (`--wf-pipe`, [#5066](https://github.com/buster14a/buster/issues/5066)):**
  Both `buster-wf` and `buster-cc` accept `--wf-pipe` (off by default). Tile 0 runs on the main thread
  (16,384-token default target under `--wf-pipe`) so single-tile units never spawn a thread. Multi-tile
  units with `>= 2` CPUs run a dedicated frontend thread (`LEX + INTERN + PP`) ahead of the main backend
  thread (`STRUCT + LOWER + ENCODE`) through a 4-slot zero-copy ring (`128`-spin + futex wait), emitting
  bit-identical `.o` objects.
  The front end's engine alone has the tables of names from then on. The lowering needs names of its own, those of
  library functions (`__divti3`) and those in attributes' strings, and gets each through `wf_lower_name_cold`, which
  uses that engine under a lock that the front end holds while it makes a tile. Any other look-up from the lowering
  ends the process, as its own engine has no such table then. What tokens refer to by a number (literals, names) is
  handed over with its count in each slot (`wf_pipe_take_counts`), and none of these tables may move.
