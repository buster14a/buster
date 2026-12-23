# Wavefront Engine

Run commands and resolve source paths from the repository root. Follow the
[shared agent rules](../../AGENTS.md), including the 9700X lock and `cores`
requirements. [Command index](README.md).

Standalone single-threaded Zen 5 AVX-512 C17 compiler engine (`src/buster/compiler/c_wavefront*.c`), tracked under [#4961](https://github.com/buster14a/buster/issues/4961).

[C semantics as class bytes](../c-semantics-bytes.md) derives a byte representation of types, conversions, constant
evaluation and lowering, and proves which three dependences stay ordered. It is a design; the engine does not use it.

[A correctness architecture](../correctness-architecture.md) classifies every transformation of the compiler and the
linker as checked while compiling (by a certificate) or qualified offline (enumerated tables, differential, generated
and metamorphic tests, self-hosting), with the price of each inline check. It is a design; its refusal of skipped tokens
is built ([below](#tokens-that-no-reader-consumes-5836)).

[A data-parallel preprocessor](../preprocessor-digest-spine.md) splits directive processing into file digests with no
order and one ordered step per directive event, with the exact rules for macro semantics, locations and diagnostics
and the measurements of what can run concurrently ([#5717](https://github.com/buster14a/buster/issues/5717)). It is a
design with a measured prototype; the engine does not use it.

[C++ and Rust front ends](../cxx-rust-frontends.md) on this engine: work done on request, one reader whose typed tape the
emitters and the constant evaluator read, and a budget that rests mostly on measured rates (X0,
[#6135](https://github.com/buster14a/buster/issues/6135)). Its first step, C++ text, is being built; the engine compiles only C.

[Debug information](../wavefront-debug-info.md) for `-g`: a second copy of the engine, clang's stops with a line-table row
for every sub-expression, variables and unwinding that are right at every instruction, and a budget against its limit of 8%
of a compile ([#6180](https://github.com/buster14a/buster/issues/6180)). It is a design; `buster-wf-cc` ignores `-g`.

[One reader for `-O0` and `buster-wf-opt`](../wavefront-one-front-end.md): the walks over expressions and statements
become one text with two emitters, so the lowering that only finds errors goes; a function sees the names as they were at
its definition; and a refusal never hides an error ([#6089](https://github.com/buster14a/buster/issues/6089)). It is a
design; the engine does not use it.

Every ordinary `-c` object with at least one emitted FDE carries an `.eh_frame` section (`SHT_X86_64_UNWIND`) with
clang's x86-64 CIE and one FDE per ordinary function, plus `.rela.eh_frame` `R_X86_64_PC32` relocations against the
`.text` section symbol (#5615). Wavefront frames share one prologue (`push rbp; mov rbp,rsp;` up to five callee-saved
pushes; `sub rsp`) and epilogue (`leave; ret`), so each FDE moves CFA from `rsp+8` to `rbp+16` across `push rbp; mov
rbp,rsp` and records the pushed registers after the push run. The FDE describes **call-site unwinding**: its body CFI
row stays in effect through `leave; ret`, so it is not an asynchronous unwind description for arbitrary instruction
addresses (for example, a sampling profiler in the epilogue). A C++ exception can then unwind through
wavefront-compiled C frames, and `backtrace()` walks them. The value fixture `unwind.c` with `unwind_main.cpp` covers
the issue's middle/deep pair, all five callee-saved pushes, static/alias/variadic/sret frames and `backtrace()` from a
callback (call-site unwinding, not asynchronous).

**Requested alignment** (#5571): `_Alignas` and `aligned` (bare `aligned` asks for 16) raise a member's offset, not
only its struct's alignment, also on a nested struct member and inside the specifiers; `#pragma pack` caps an
explicit member alignment as clang does. An `aligned` typedef keeps its alignment in its binding's upper half
(`wf_bind_typedef_cold`), so members, objects and `_Alignof` of the name honour it (a pointer declarator drops it).
Globals, static and thread-local objects go to `max(16, type alignment, request)` and raise their section's
`sh_addralign` (`wf_obj_offset`). A local's slot is moved to its alignment; a function with a local aligned above 16
realigns its frame when it ends (`wf_realign_frame_cold`): the prologue's 7-byte `sub rsp, imm32` becomes `jmp` to a
stub after `leave; ret` and a 2-byte nop. The stub builds a second frame record at an aligned address below the
callee-saved pushes (saved rbp and a copy of the return address), copies the stack-argument qwords beside it, moves
rbp there and jumps back, using only r10 and r11. The epilogue starts with `mov rbp, [rbp]`. Both jumps are patched
into the text after a flush at the function's end, so a long function whose prologue was already flushed gets the
same bytes and objects stay the same at every tile target. Its FDE adds `DW_CFA_advance_loc 7` and
`DW_CFA_def_cfa_expression` `[rbp] + 16` (`wf_eh_mark_realigned`, a pass of its own run only when the unit has such
a function). A request that is not a power of two or is above 4096 fails, and so does an over-aligned local in a
variadic function or with over 96 bytes of stack arguments, unless a stack parameter is aligned to as much.
`tests/wavefront/values/request_align.c` compares layouts and placements with clang, and `unwind.c`'s
`uw_aligned` throws and walks through a realigned frame.

**Arguments aligned above 16** (#6029): a memory argument goes at a multiple of its type's alignment, in the argument
area and in memory. A call that has one saves `rsp` in a frame slot, takes the area and rounds `rsp` down
(`wf_call_align_stack_cold`), and loads the slot after the call; other calls keep their `sub` and `add`. `va_arg` rounds
the overflow area's pointer to the type's alignment. In the callee the arguments start 16 bytes above rbp, so rbp is 16
below a multiple of the largest parameter alignment, and `wf_local_align_slot_cold` places over-aligned locals from
there. Only a local that needs more than the parameters do realigns the frame, whose record then goes 16 below such a
multiple too, so that the copied arguments keep their alignment.

**Results aligned above 16** (#6043): the caller's temporary for a result in memory is in its frame, at a multiple of 16. For
a type that asks for more it has room to spare, and `wf_call_align_ret_cold` rounds the address in `rdi` up at the call. The
frame isn't realigned for it, which a variadic function and one with over 96 bytes of stack arguments refuse. The value of
such a call is an lvalue through the address that the callee returns in `rax`, as `*p` is, not a frame slot.

## Drivers and tools

| Tool | Source | Purpose |
| --- | --- | --- |
| `buster-wf-cc` | `tools/wavefront/wf_cc.c` | Lean static production `-c` driver (zero test/bench harness, zero `-lm`; dispatches `--wf-opt` to sibling `buster-wf-opt`; refuses undeclared unknown `__builtin_*` names wherever an expression lowers or infers (#5565)) |
| `buster-wf-opt` | `tools/wavefront/wf_opt_cc.c`, `wf_opt_cli.c`, `wf_opt_record.c` | Lean static optimizing `-c` driver (`#define BUSTER_WF_OPT 1`, #5520/#5522 Opt-1: persistent `WfOptUnitStore`, C17 qualifier/type/fn-sig/attribute side tables, Clang 23.1.4 predefines, Fallback Compatibility Contract incl. unknown `__builtin_*` refusal (#5567), batch manifests rejected until supported; zero `-O0` cost) |
| `buster-wf` | `tools/wavefront/wf_driver.c` | Driver with `--test`, `--bench-warm`, `--bench-batch`, `--perf-stages`, `--census`, `--census-json`, `--census-fns`, `--census-skip-tsv`, `--census-skip-expect`, `--record`, `--dump-mops`, `--replay-mops` ([below](#the-encoder-corpus-5525)), `--dump-baked-predefs` |
| `wf_gates` | `tools/wavefront/wf_gates.c` | Single-command C gate runner (builds Release/static/opt/ASan+UBSan, runs `--test`, `wf_opt_test` (`--opt1`, `--ir`), `wf_opt_b1_test`, `wf_opt_b2_test`, `wf_opt_enc_wide_test`, `wf_opt_corpus_test`, `wf_opt_enc_test`, `--wf-opt` contract checks, tile invariance, c-testsuite 220/220 + B1 IR/interp 220/220, B2's checker alone and its seeded faults (#5834), B2's operations and their native code run against the IR (#5833, #6125), SQLite0/14 + B1/B2 verified `sqlite3.c`, Lua 33u x 3 link orders + B1/B2 `lvm.c`, musl 1,336u + run set, RAD 5/5 + 8/8 official tests, C3 skip census against four reviewed corpus lists, `wf_objcheck` on every corpus object, ASan+UBSan+LSan sweep with the label check, value fixtures included, C17 diagnostic pairs (advisory, [below](#c17-diagnostic-pairs-5636)); explicit `--only msan` and `--only tsan` run MSan with origins and TSan on `--wf-pipe`) |
| `wf_opt_test --opt1` | `tools/wavefront/wf_opt_test.c` | Unit & negative test suite for the Opt-1 seam (#5522: persistent capture, C17 qualifiers/`_Atomic`, TBAA, exact array bounds `T[static N]` vs decayed refusal, fn-ptr signatures, attributes, `#5278` address-taken precision, Clang 23.1.4 predefines, `#pragma STDC`, Fallback Compatibility Contract) |
| `wf_opt_test --ir` | `tools/wavefront/wf_opt_ir_test.c` | Part of `wf_opt_test.c`'s program, so that the engine is compiled once for both suites (#5966; no argument runs both). Unit, negative, linear-complexity & interpreter test suite for M1a Opt-2.1/Opt-3 (#5523/#5524: provisional 16 B + 16 B `WfOptIr`, positional phis & edge ordinals, neutral binary dump with a version and CRC32C & canonical textual roundtrip, 2-tier `#4337` SSA builder, iterative Tarjan SCC acyclic & independent leaf checks, 74 negative verifier tests incl. call-signature checks (#5568) and how calls pass aggregates (#5829), an opcode-row consumer roundtrip/remap and wrong-operand-type control (#5679), 4x complexity scaling guards, and `M1a` `wf_opt_interp` with runtime `call.ind` signature traps, a definedness shadow (an undefined branch, address, divisor, libc argument or entry return from `undef` or uninitialized `alloca`/`malloc` bytes, and a shift count not below the width, are refused; #5568), host libc allowlist, virtual `FILE*`, strict refusal & T3 mapped-page semantics) |
| `wf_opt_b1_test` | `tools/wavefront/wf_opt_b1_test.c` | M1b Opt-2.2 (#5523) C17-to-SSA-IR builder (`c_wavefront_opt_b1_sink.c`, Arm 2 `c_wavefront_lower.c` reduction sink): runs 27/27 op-families (`float_literals`, `static_local_initializers` and `static_tls_initializers`: what a `float` literal and every form of static-local initializer hold (#5829, #5922); the ten from `block_scope_names` on: the C semantics that `tests/wavefront/values` found B1 to miss, with clang's output (#5829); `paren_string_arrays` and `paren_string_members`: arrays initialized from string literals, bare and in parentheses, found with `-O0`'s `wf_init_str_pos` and `wf_init_whole_str_cold` (#5940); `i128_helpers_not_leaf`: i128 division/remainder and i128/fp conversions are implicit helper calls, never LEAF, #5787), the `refusals` suite (#5829: 15 constructs that B1 can't lower are refused, and seven near relatives built), the binary128 refusal suite (#5600: five functions that add, compare, convert to and from and load a `q` literal of `__float128` are each refused as `unsupported_expr` and have no IR body, a plain one beside them builds) & 220/220 c-testsuite zero-fallback verification/interpretation (`00144.c` passes as an expected refusal: it branches on an uninitialized `int`, #5568), verifies 4-corpus IR (`sqlite3.c` incl. `sqlite3VdbeExec`/`yy_reduce`, `lua33` incl. `luaV_execute`, `raddbg_main.c`, `musl`), and emits canonical IR & neutral dumps of the binary IR for downstream B2 (`Opt-2.3`); `--run-b2` also runs the op-families and c-testsuite as B2's machine operations ([below](#running-b2s-operations-5833)); `--t1-self-test` and `--t1-report`/`--t1-list` run loop transform T1's report-only recognizer (#4967 T1.1, `c_wavefront_opt_t1.c`) |
| `wf_opt_b2_test` | `tools/wavefront/wf_opt_b2_test.c` | M1b Opt-2.3 (#5523) winning AVX-512 Data-Parallel SoA Sweep 2 & 3 engine (`c_wavefront_opt_b2_soa.c`, `buster-performance@19d1fc8f04`, follow-up #5620): runs `K-LiveDCE`, `K-Match`, and `K-RA` over 64-element-padded columns from dumps of the binary IR, checks each kernel's output with `--verify` ([below](#b2s-checker-5834); `record_certs=false` vs `true` bit-identity) and that checker with `--faults`, runs what B2 makes of generated functions with `--exec`, as operations and as native code ([below](#running-b2s-operations-5833)), computes `10^min(depth, 4)` loop-weighted quality metrics and the same scaled by each block's fan-out frequency (`fo_w_*`, #5680: a dispatch loop's arms weigh 1/fan-out of a turn), checks K-RA's two-address tie in `--self-test` (a dying first operand reuses its register; a phi-edge or live-in operand keeps it) and K-Match's 14 floating-point conditions against `ucomisd`'s own flags, NaNs included (#5832), exports its physical ops as deterministic `WFMOP1` dumps, and with `--dump-enc` writes them as final code for #5525 (`Opt-10` / B4, [below](#the-encoder-corpus-5525)) |
| `wf_opt_enc_wide_test` | `tools/wavefront/wf_opt_enc_wide_test.c` | M1b #5525 wide-EVEX 16B-lane displacement encoder & parity fixture suite (`src/buster/compiler/c_wavefront_opt_enc_wide.c`): 16-wide AVX-512 16B-lane encoder solving #5287's 8B EVEX `disp32` overflow (`+0 B` in `-O0` `buster-wf-cc`), covering `vmovdqu{8,16,32,64}`/`vpxor{d,q}` `zmm16..31`/`ymm16..31`/`xmm16..31` `disp8*N` vs `disp32` boundaries, `{1toN}` broadcasts, all 16 GPRs/`rbp`/`r13`/`rsp`/`r12`/SIB/RIP relocations (including signed 64-bit `INT32_MIN` boundary addends), T1–T5 (`vfmadd231*`, `vpcompress{b,d,q}` `T1S` `N=1/4/8`, `vpcmpeq*`, `vpmovmskb`, `kmov*`, `vpshufb`, `vpermb`, `vpclmulqdq`, `pclmulqdq`), BMI1/BMI2 & SSE2, verified byte-for-byte against Clang/LLVM MC, `llvm-objdump`, `llvm-readobj -r`, 5 failing-control mutations, live AVX-512 silicon execution, guard-page bounds, `WFEVEX1`+CRC32C fixture roundtrip, and `BUSTER_WF_ISA_*` feature-gating / legality refusals |
| `wf_opt_corpus_test` | `tools/wavefront/wf_opt_corpus_test.c`, `tools/wavefront/wf_opt_objsem.c` | Whether an encoder is right (#5525 Opt-10.1): compares two objects' code however it is encoded, through `llvm-objdump` and `llvm-readobj`, and assembles and checks the optimized streams ([below](#the-encoder-corpus-5525)) |
| `wf_opt_enc_test` | `tools/wavefront/wf_opt_enc_test.c`, `wf_opt_enc_vec_cases.c` | The optimizing path's encoder, its vector instructions and branch relaxation (#5829, #6125, `src/buster/compiler/c_wavefront_opt_enc.c`) against LLVM and GNU `as` ([below](#the-encoder-wf_opt_enc_test-5829)) |
| `wf_opt_diff` | `tools/wavefront/wf_opt_diff.c` | Csmith's, YARPGen's and other whole programs from both drivers against clang, and a `--bisect-fn` search for the function that a wrong one is wrong in ([below](#differential-runs-wf_opt_diff-5524)) |
| `wf_objcheck` | `tools/wavefront/wf_objcheck.c`, `wf_objcheck_flow.c`, `wf_objcheck_faults.c`, `wf_objrecord.h` | Whether an object is well formed, from its bytes alone (#5837): sections, symbols, relocations, instructions, branch targets, stack, callee-saved registers and `.eh_frame`, and one JSON record for each object ([below](#the-object-checker-wf_objcheck-5837)) |
| `wf_t3_trips` | `tools/wavefront/wf_t3_trips.c`, `tools/wavefront/wf_t3_trips_rt.c` | T3.1 (#4969) trip counts: rewrites the scans `wf_opt_b1_test --t3-report` found in a preprocessed unit so that a run records the bytes each scan execution examined; `report` prints the histogram |
| `wf_gen` | `tools/wavefront/wf_gen.c` | Generated expressions and initializers against clang and gcc, each failure shrunk to a small program with a token that replays it ([below](#generated-expressions-and-initializers-wf_gen-5638)); run by `wf_gates`' `gen` gate |
| `wf_pptok` | `tools/wavefront/wf_pptok.c` | Preprocessing tokens in every place a macro can put them, against clang's and gcc's frozen answers ([below](#preprocessing-tokens-by-macro-place-5895)); run by `wf_gates`' `self` gate |
| `wf_fuzz` | `tools/wavefront/wf_fuzz.c` | In-process Wavefront C17 libFuzzer target (one reused engine, ASan+UBSan+fuzzer, label check, no disk I/O; CI's `fw1` item) |
| `wf_bench` | `tools/wavefront/wf_bench.c` | Measurement-hygiene and paired (`--pair`) fresh-process benchmark harness (CPU pinning, SMT-sibling busy check, `perf stat -j` validation) |
| `wf_opt_bench` | `tools/wavefront/wf_opt_bench.c` | Optimizing-path M0 harness (#5521, #5520): builds & checksum-verifies `array_loops`, Track-2 (`T1`–`T5` plain + legality + guard-page probes + AVX-512 ceilings), Lua 5.4.8 (33u x 3 link orders x 5 scripts), and `speedtest1`; runs CPU-pinned paired benchmarks with Wilcoxon signed-rank & bootstrap 95% CI stats and parses `wf_bench --pair --raw` A/A noise controls |
| `wf_memtrace` | `tools/wavefront/wf_memtrace.c` | Data-movement tracer (#5687): builds the stage-marked driver (`tools/wavefront/wf_memtrace_cc.c`) and the Intel Pin tool (`tools/wavefront/wf_memtrace.cpp`), traces one compile and reports bytes loaded and stored per source byte by stage and by named buffer ([below](#data-movement-by-stage-and-buffer-wf_memtrace-5687)) |

## Command-line options and depfiles (#5301, #5324)

Both drivers read their gcc/clang options through `tools/wavefront/wf_cli.c` (`wf_cli_take`, `wf_cli_check`,
`wf_cli_apply`). Each option is supported, ignored or rejected; nothing is skipped silently.

| Class | Options | Behaviour |
| --- | --- | --- |
| Supported | `-c`, `-o FILE`/`-oFILE`, `-I`, `-D`, `-U`, `-include`, `-iquote`, `-isystem`, `-idirafter` (joined and separate), `-nostdinc`, `-pthread` (`_REENTRANT`), `-std=` C99, C11 and C17 values (`__STDC_VERSION__` and `__STRICT_ANSI__` as clang 23 sets them), `-ffreestanding`/`-fhosted` (`__STDC_HOSTED__`), `-x c`, `-MD`, `-MMD`, `-MF`, `-MT`, `-MQ`, `-MP`, `@manifest`/`--manifest FILE`, `--manifest-report FILE` | As clang; manifest entries and reports in [batch manifest](#batch-manifest-5307) |
| Ignored | `-O`, `-O0`..`-O3`, `-Os`, `-Oz`, `-Og`, `-g*`, `-W*` (but `-Wp,` and `-Wa,`), `-w`, `-pedantic`, `-pipe`, `-m64`, `-mcx16`, `-march=`, `-mtune=`, and the `-f` flags in `wf_cli_ignored_exact`/`wf_cli_ignored_prefix` | The object is byte-identical |
| Rejected | everything else: `-E`, `-S`, `-M`, `-MM`, `-m32`, `-mx32`, `-funsigned-char`, `-fshort-enums`, `-fshort-wchar`, `-fpack-struct*`, `-fPIC`/`-fpic`, `-fcommon`, `-Ofast`, `-ansi`, `-std=c89`/`c23`, ... | Exit 1, a diagnostic naming the option, no object or depfile |

An option that takes an operand (`-imacros`, `-isysroot`, `--sysroot`, `-iprefix`, `-iwithprefix`, `-Xclang`,
`-Xpreprocessor`, `-MJ`, `-target`, `--param`, `-L`, `-l`, ...) consumes it whether it is supported or rejected, so
the operand is never compiled as an input. Limits (64 include directories, 253 `-D`, 64 `-U`, 16 `-include`, 2,048
inputs) are errors, not truncation. `-fpie`/`-fPIE`/`-fno-pic` are ignored because the engine's relocations (`PC32`,
`PLT32`, `64`, `TPOFF32`, `GOTTPOFF`) link into non-PIC and PIE executables; `-fpic`/`-fPIC` are rejected, since
`PC32` data references and local-exec TLS cannot go into a shared object.

**Include search** is gcc's: `#include "..."` searches the including file's directory, then the `-iquote`
directories; both forms then search every `-I` directory, every `-isystem` directory, the system directories and
the `-idirafter` directories, each kind in command-line order. The driver passes the directories grouped by kind
with `inc_quote_count`, `inc_isystem_count` and `inc_after_count`; `wf_pp_init_sys_dirs_cold` puts the system
directories between `-isystem` and `-idirafter` and sets `inc_sys_start` at the first `-isystem` directory, so
`-isystem` headers are system headers for `-MMD`. The VFS and preamble-pool keys include the three counts.

**Depfiles** (`wf_cli_write_depfile`): after a unit's object, `-MD`/`-MMD` write one make rule to `-MF`'s file or
to the object's path with `.d` for its suffix. Its targets are the `-MT`/`-MQ` ones or the object (quoted as `-MQ`
quotes); its prerequisites are the main file and each entry of the unit's `hdr_cache`, `-include` files among them,
then the files the unit lists without entering them (`dep_extra`, `wf_dep_note_cold`): each header `__has_include`
found, even in an `#if` operand that is already false, and each header skipped through the batch's VFS because its
guard was already defined, as gcc and clang list both. The flat `#if` evaluator skips a dead operand unread unless
`wf_dep_operand_may_probe_cold` finds it can reach `__has_include` (it names it, or a macro whose replacement does,
directly or through other macros); those lines go to `wf_pp_eval_if_cold`. Each file is listed once. `-MMD` leaves
out system headers: `hdr_cache`'s `dep_sys` marks a header found in a system directory or entered from a system
header (clang's `FileCharacteristic`); a `__has_include` hit counts by its directory alone, as clang's `HasInclude`
callback does; and a path is listed when any of its entries is a user one, as clang lists a file one user inclusion
reaches (a system header re-included from a user file is noted, `wf_dep_note_reinclude_cold`).
The preamble pool captures and restores `dep_extra` with the rest of the unit's state.
Every unit of Lua (33), musl (1,336), sqlite3 and RAD's five programs lists clang's files under `-MD` and `-MMD`,
alone and in a batch (#5301).
`-MP` adds a phony rule per header. Names are escaped as clang escapes them, and the format is clang 23's, byte
for byte (`wf_gates --fixture driver` compares). The rule goes to a temporary file renamed over the depfile;
a failed compile removes the unit's depfile. In a batch each unit gets its own depfile; `-MF`, `-MT` and `-MQ` are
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
The engine uses the #5301 per-unit dependency logic, including preamble-pool hits.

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
symlinked parent directories and existing file inodes. No shell or environment evaluation is performed.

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
`wf_gates`' `self` gate ([suites](#fixture-suites-5992)). `options` checks rejected options (separate and joined, with and without `-o`), ignored options (byte-identical objects), values of
`-pthread`/`-std=`/`-ffreestanding` against clang, include order against clang, operands spelled `--wf-opt`, `--host-tier`, and that `buster-wf --bench-front`
prints a report for a good unit and none, with exit 1, for one its front end refuses (#6135). `driver` checks
depfile file sets against clang's
`-MD` and `-MMD` for single units and a batch whose later units restore the preamble, `-MT`/`-MQ`/`-MP` byte for byte
with ` `, `$` and `#` in paths, no depfile after a failed compile, an incremental Ninja build where `ninja` is
installed, objects unchanged by `-MD`, and, where `/dev/shm` is tmpfs, an advanced mtime after a large object is
rewritten in place at the same size, plus binary/text/stdin manifests, report framing, alias rejection, bounds,
failure statuses, depfiles through the manifest and the GNU Make `$(file >>manifest)` replay.

## Build commands (Zen 5 / `benchpress`)

```sh
mapfile -d '' -t zen5 < <(BUSTER_HOST_ARCH=znver5 ./build.sh print-host-flags)
clang -g "${zen5[@]}" -O3 -fno-strict-aliasing -Wall -Wextra -Werror -mllvm -enable-ipra -mllvm -phi-node-folding-threshold=8 -mllvm -two-entry-phi-node-folding-threshold=16 -mllvm -enable-ext-tsp-block-placement -mllvm -inline-threshold=100 -fno-pie -Isrc tools/wavefront/wf_driver.c -o build/buster-wf -no-pie -lm
clang "${zen5[@]}" -O3 -fno-strict-aliasing -Wall -Wextra -Werror -mllvm -enable-ipra -mllvm -phi-node-folding-threshold=8 -mllvm -two-entry-phi-node-folding-threshold=16 -mllvm -enable-ext-tsp-block-placement -mllvm -inline-threshold=100 -fno-pie -Isrc tools/wavefront/wf_cc.c -o build/buster-wf-cc -static -Wl,--wrap=__register_frame_info -Wl,--wrap=__deregister_frame_info -Wl,-e,wf_cc_start
clang -O3 "${zen5[@]}" -fno-strict-aliasing -Wall -Wextra -Werror -mllvm -enable-ipra -fno-pie -static -Wl,--wrap=__register_frame_info -Wl,--wrap=__deregister_frame_info -Wl,-e,wf_cc_start -Isrc tools/wavefront/wf_opt_cc.c -o build/buster-wf-opt
clang -O2 -Wall -Wextra -Werror tools/wavefront/wf_gates.c -o build/wf_gates
clang -O2 -Wall -Wextra -Werror tools/wavefront/wf_bench.c -o build/wf_bench -lm
```

The first two lines' other flags are [`tools/wavefront/drivers.flags`](../../tools/wavefront/drivers.flags)', one list
for each driver ([#5964](https://github.com/buster14a/buster/issues/5964)). `wf_gates`, `tools/ci/build-benchmarks.c` and
CI's analyzer job read that file, so change a flag there and copy it here: the selector's self-test
(`tools/ci/changes.c`) fails when the two differ. To compare a flag change by hand, build each tree with its own list.

`zen5` is the Zen 5 version's flags ([#5827](https://github.com/buster14a/buster/issues/5827)): `-march=x86-64-v4`,
`host_isa.h`'s other features and `-mtune=znver5`, `cmake/BusterSettings.cmake`'s for `BUSTER_HOST_ARCH=znver5` and
`vector` alike. Never ship a `-march=znver5` build: clang puts SSE4A, AVX-VNNI and MWAITX in it, which the start check
([below](#start-up-a-compile-ends-before-glibc-starts-4961)) doesn't ask for, so Zen 4 and Intel's AVX-512 CPUs would
pass the check and then die with SIGILL.

CI's `Clang Static Analyzer` job compiles the first three (`buster-wf`,
`buster-wf-cc` and `wf_gates`) on every pull request and merge-queue candidate,
without `-g`, and fails if any does not build ([CI guide](ci.md#clang-static-analyzer));
it runs none of them (`tools/ci/wavefront-build.c`). It compiles `buster-wf-cc` as `wf_gates` does, object then link, and fails if `nm -u` of the
object names a glibc function outside `tools/wavefront/wf_cc_glibc.allow` ([below](#start-up-a-compile-ends-before-glibc-starts-4961)),
and its analysis covers `wf_cc.c` and `wf_driver.c` with their lists' compile flags (#5465). The engine builds with
`-mllvm -enable-ipra`, and `wf_cc_start_glibc` calls the naked start trampoline through a volatile pointer so IPRA
does not assume the trampoline clobbers nothing (#5746).
`-fno-pie`: the drivers are linked at a fixed address, and clang compiles for any address by default. With it a table's
address is part of the load that reads it, not an instruction and a register of its own: 1.1 to 1.3% fewer instructions
and 0.4% less time on average over seven corpora (#5820). A dynamically linked driver also needs `-no-pie` at its link.
The four `-mllvm` options after `-enable-ipra` turn more small branches into straight-line code (the two `phi-node`
folding thresholds), order blocks by the ext-TSP model and inline less: 0.3 to 0.6% less time on average over
the seven corpora, with the same objects (#5819). They are hidden LLVM options, so re-time them when the pinned clang
changes: a removed one fails the build, but one whose meaning changes fails nothing.
`buster-wf-opt` keeps its flags without them: with `--wf-opt -O2` they gained nothing on `sqlite3.c` and Lua and cost
0.4 to 0.7% on musl.
The same step builds `wf_memtrace`, runs its self-test and checks `tools/wavefront/wf_memtrace_cc.c` with
`-fsyntax-only` ([below](#data-movement-by-stage-and-buffer-wf_memtrace-5687)). It also builds `wf_bench` and runs its
`--self-test` (#5936), which needs no `perf`, AVX-512 or pinned CPU.
`tools/ci/build-benchmarks.c` builds `buster-wf`, `buster-wf-cc`, `wf_gates`
and `wf_bench` alongside the Release compiler and `buster-ld` on
the 9700X, each tree with its own `drivers.flags` and its own `build.sh`'s host flags, so a paired run measures a flag
change (#5964). A tree from before `drivers.flags` gets a fixed copy of the flags the file started with, which may
not be its own recipe's: the report says so, and such a run doesn't qualify a flag change; the hosted Zen 5 bundle (`tools/ci/zen5-bundle.c`) snapshots the same
binaries for its campaign consumers (#5469). The 9700X campaign runs `wf_gates`
natively in `benchmark-prepare` and measures `wf_bench` on the pinned corpora in
its `wavefront` block; `/bench wavefront` uses the same corpora in paired
head/base `wf_bench --pair` runs ([CI guide](../ci.md#requested-pr-benchmarks)).

The two `--wrap` flags send crtbegin's start-up registration of `.eh_frame` to no-op functions in `wf_cc.c`;
without them libgcc classifies every FDE in each process (about 180 K instructions, 6 to 9 µs, #4961). Objects do
not change. `-Wl,-e,wf_cc_start` enters the driver at its own symbol, before glibc has initialised
([below](#start-up-a-compile-ends-before-glibc-starts-4961)); without it the program starts as any other does and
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

## Single-threaded throughput

The normal drivers select the SIMD paths automatically. The lexer packs runs of complete,
comma-terminated hex and decimal byte values and retains the count for unsized arrays.
The decimal decoder checks 60 bytes with four bytes of lookahead, marks the span of each
valid value and compresses the values up to the first uncovered byte. It leaves octal,
suffixes, expressions and values above 255 to the normal token path. Other decimal runs of
one to five digits use the lexer offsets directly. Small flat records use field masks and
shifts to form one output word. For large
single-TU and unity compiles targeting regular `tmpfs` files, the file drivers reserve a
`MAP_SHARED` output window (`MAP_POPULATE` when reusing an existing file `>= 64 KiB`,
chunked `MADV_POPULATE_WRITE` when extending or creating fresh unity objects) so `.text`
and ELF tail tables emit straight into the destination file without an anonymous output
buffer or `write()` copy; batches, dense initializers, non-`tmpfs` filesystems, `/dev/null`,
FIFOs and `-o -` fall back to the slab path (which passes large `.rodata`, `.data` and
`.tdata` sections straight to `writev`). Stores through the mapping leave the file's mtime alone, so when the object keeps its size (no
`ftruncate`) the driver sets its times with `utimensat(fd, NULL, NULL, 0)`; otherwise make, ninja and
`buster-ld --daemon` would take the rewritten object for the old one (#5399). The in-memory driver keeps a
contiguous ELF image.

Header text that lies in 4 KiB pages is mapped ahead of its reads, 64 KiB at a time (`MADV_POPULATE_WRITE`,
`wf_vfs_arena_alloc_cold`); a page that faults inside the kernel's copy costs about four times as much. That is the
text of a unit the driver took to have no include, text past a medium unit's shared huge page (below), and a batch's
text past its ELF scratch. Before that shared page, when every such unit's header text lay in 4 KiB pages, mapping
ahead took 2.7%, 2.3% and 1.8% off Lua's `lstrlib.c`, `lapi.c` and `lvm.c` alone on the 9700X, 1.2% off
c-testsuite's 220 units one process each and 1.1% off Lua's 33-unit batch
([record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/wavefront-4961-lazy-static-2026-12-16)).

For normal C, the lexer uses two byte lookups and a mask test for two-character operators.
The preprocessor slides a padded 64-token window to the next macro and resumes just after
the consumed arguments. During template expansion it extracts the kind of 16 tokens at once,
compresses identifier and keyword positions, and copies unmodified spans in bulk.
The call parser filters separators by both parenthesis and brace depth and compresses the
argument boundaries in one vector for calls with fewer than 64 interior tokens.

The static driver shares the first 2 MiB of header storage with the hot tables for medium
units. A `MEDIUM_UNIT` compile starts its identifier, macro, string-pool,
preprocessing-token, symbol, relocation, branch-patch, struct, struct-field,
function-signature, lazy-prototype and lazy-token tables compact in that already-zeroed
shared huge page (`ident_cap` 2,048, `macro_cap` 1,024, `str_pool_cap` 32 KiB,
`pp_tok_cap` 4,096, `sym_cap` 512, `reloc_cap` 1,024, `patch_cap` 1,024, `struct_cap` 256,
`struct_field_cap` 512, `fn_sig_cap` 256, `lazy_proto_cap` 512 and `lazy_tok_cap` 4,096);
any overflow grows through the existing `wf_grow_*_cold` path in the 4 KiB slab, and those
tables no longer appear in the first-page `process_madvise` list, which drops from 62 ranges
to 33. From 16 KiB of input it also requests a huge page for the token tile. In a batch
the first header page holds the identifier cache, predefined macro snapshot and start of
the ELF buffer. Header allocation skips that buffer, and the mapping grows to preserve
header capacity. These layouts work with ordinary pages when huge pages are unavailable.

On the 9700X, cold paired `wf_bench --pair` after-itself ratios for head against base read
0.986 on `<stdio.h>` + `main`, 0.970 on a 16.5 KiB included unit and 0.964 on a 49.5 KiB
one; the seven full corpora read 0.994 to 1.002. `wf_driver --test`'s
`wf_test_medium_compact_growth` forces every compact cap past its initial value and grows all
twelve tables under the ASan+UBSan gate (#5349; [record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/wavefront-5349-medium-tables-2026-12-21)).
A medium unit enters `--wf-pipe` only after all table promotions (including the 8 MiB string pool) succeed;
a failed promotion keeps the compact pool and falls back to the serial path.

Against `b4465d4dd` on a Ryzen 7 9700X, fresh processes creating new tmpfs objects gained
3.9% throughput on Lua, 4.3% on c-testsuite and 1.1% on musl in one invocation per project.
SQLite and the largest RAD unit stayed within 1% of baseline. Two generated tables of
1,048,576 decimal values reached 2.37× and 1.88× baseline throughput. Those runs had
resident inputs and used 25 interleaved pairs at each of three link pads.

Starting a fresh compiler for each source increased throughput by 6.7% on Lua, 2.4% on
c-testsuite and 2.6% on musl. With one invocation per project and cold private copies of
the compiler and inputs, the gains were 3.0%, 0.7% and 0.6% respectively. The cold-file
check used 13 pairs at one link pad and verified zero resident file pages with `mincore`
before each launch. System headers and filesystem metadata could remain cached.

On the 9700X, against `05b17d7e`, the static driver took 1.884 ms for 10,001,428 bytes
of mixed tables (5.31 GB/s, previously 3.799 ms) and 9.823 ms for 9,507,037 bytes of
`sqlite3.c` (0.968 GB/s, previously 9.955 ms). These are medians of the medians at
three code placements, each with 25 interleaved pairs in fresh processes. Inputs were
in the page cache and objects went to tmpfs. For comparisons use the same source mix.
On SQLite the function bodies alone took 24.8 million user cycles in the warm stage
profile. The entire 5 GB/s budget at 5.3 GHz is about 10.1 million cycles.

## Start-up: a compile ends before glibc starts (#4961)

A process that compiles one small unit spends most of its cycles starting and faulting pages in. On the 9700X, a
static program with no libc that only exits costs 0.029 M cycles and 1 page fault, a static glibc program that only
returns 0.168 M and 26, and `buster-wf-cc` on `int x;` cost 0.385 M and 117; a first-touch page fault there is
about 2,100 cycles.

- **Own entry.** The kernel enters `wf_cc_start` (`tools/wavefront/wf_cc_start.c`), which moves the stack pointer
  256 KiB down and runs the driver. An ordinary compile ends in `exit_group` having run none of glibc.
- **The CPU is asked first** ([#5672](https://github.com/buster14a/buster/issues/5672)). The first C that runs,
  `wf_cc_start_c` (and `main` in a link without `-Wl,-e,wf_cc_start`), is baseline x86-64 on general registers
  (`BUSTER_HOST_BASELINE`, `src/buster/compiler/host_tier.h`). It reads CPUID leaves 1, 7 and 0x80000001 and XCR0
  and selects the engine's version: the Zen 5 version where the CPU and the OS have `host_isa.h`'s features (Zen 4
  and Intel's AVX-512 CPUs from Ice Lake on too, since the version is built with those features and no others), the
  x86-64-v3 version otherwise. A build holds the Zen 5 version
  alone until #5672's later steps, so an x86-64-v3 CPU, or an OS or hypervisor that hides AVX-512's state, gets
  `buster-wf-cc: error: this build has no x86-64-v3 version yet ...` and exit status 1, and anything older a line
  that names what buster needs; neither reaches the engine's code or SIGILL. `--host-tier=zen5` or `--host-tier=v3`
  **as the first argument** forces a version (refused where the CPU doesn't run it or the build doesn't hold it) and
  is dropped before the driver reads its options; anywhere else it is an unsupported option. Static `buster-ld` enters
  at `buster_ld_entry`, which does the same before glibc starts (an amd64v3 libc's startup would itself need
  instructions an older CPU lacks); a link without that entry checks in `main`. `wf_gates`' build gate disassembles
  each static driver's `.text.buster_host_start` and `main`, and the linked `buster-ld`'s entry, `main` and
  `host_tier.h` functions, and fails on a vector or mask register, a
  general-register instruction newer than baseline, or a call of the unit's AVX-512 `memcpy` family. It also assembles
  each linked executable's disassembly again with GNU `as` and `-march=` those features alone, and fails on an
  instruction `as` refuses outside glibc's and libgcc's own functions, which ask the CPU themselves (#5827). Where
  `qemu-x86_64` is installed it then runs the three linked executables under `-cpu Haswell` and `-cpu Nehalem`,
  which have no AVX-512 and where QEMU raises SIGILL at any AVX-512 instruction: each must print its case's refusal
  and exit 1 (without QEMU the gate prints a note that it didn't, unless `--require-qemu` makes the missing emulator
  a failure). The hosted `w1` item passes `--require-qemu`; the 9700X jobs run the Zen 5 version natively and don't
  need QEMU. `buster-wf --test` checks the selection over
  CPUID values frozen from the 9700X and a cloud container with each needed bit cleared in turn, and this CPU's
  against the compiler runtime's CPU model; the `driver` fixtures check the option.
  - **The engine's code doesn't move for it.** The check's code is in its own section after the unit's, `main`
    stays in `.text` at its size, and the engine starts on the entry's own aligned stack, not under the check's
    frame, so every other function of the unit keeps its address. On the 9700X the check is about 100 user
    instructions a process: `int x;` reads 0.998 to 1.007 of main's user cycles at three placements (a second copy
    of main's binary 1.000 to 1.003), with the same page faults (65) and kernel cycles; `#include <stdio.h>` 0.997
    to 1.006 (the copy 0.990 to 1.004); `sqlite3.c` 0.998 to 1.000 in `wf_bench --pair` (the copy 0.998 to 1.003).
    Two earlier forms, with `main` in the start section (which moved `memcpy` and what follows it 32 bytes) or the
    engine called under the check's frame, read up to 1.6% more user cycles on `#include <stdio.h>` at one
    placement and less at another
    ([record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/host-tier-start-check-5672-2026-12-21)).
- **glibc starts late and in place.** The first call of a gated glibc function saves the compile's callee-saved
  registers and stack pointer and jumps to crt1's `_start` with the kernel's stack pointer, as the kernel would
  have. glibc initialises (4.7 KiB of stack with glibc 2.39), calls `main`, and `main` returns into the saved
  compile, which carries on. Diagnostics, `strtod`, the allocator, `__DATE__` and threads work as before.
- **Raw system calls.** `c_wavefront_sys.h` gives the engine and every driver inline `syscall` wrappers under
  glibc's names (function-like macros: `open`, `read`, `mmap`, `madvise`, `fstat`, ...). They return what glibc's
  do (-1 for an error) and do not set `errno`; the engine never read it. Under Clang's static analyzer,
  MemorySanitizer and ThreadSanitizer (`BUSTER_WF_LIBC_SYSCALLS`), which can't see what an inline `syscall` wrote,
  they call glibc's wrappers instead; every other build's code is unchanged (#5465).
- **The gate.** `snprintf`, `fprintf`, `fwrite`, `strtod`, `strtold`, `strtoul`, `time`, `localtime_r`, `clock_gettime`,
  `malloc`, `realloc`, `free`, `pthread_create` and `pthread_join` are macros that call `wf_libc_need()` first.
  **A new glibc function needs a line in `c_wavefront_sys.h`**: before glibc has started there is no thread
  pointer, and glibc's string functions are unrelocated IFUNCs. `wf_gates`' build gate and the `Clang Static
  Analyzer` job fail when `nm -u` of the driver's object names anything outside `tools/wavefront/wf_cc_glibc.allow`.
- **Memory and string functions.** `wf_cc_start.c` defines `memcpy`, `memmove`, `memset`, `memcmp`, `bcmp`,
  `strlen`, `memchr`, `strchr`, `strrchr`, `strcmp`, `strncmp` and `strstr` for the static driver, in AVX-512, since
  the compiler emits calls to the first four by name. `buster-wf` and the sanitizer build keep glibc's.
- **What no longer needs glibc.** Include paths and `-D` lines are joined with `wf_str_put`, not `snprintf`. A
  decimal floating constant whose digits make an integer below 2^53 with a power of ten within 10^22 is one exact
  IEEE operation (`wf_parse_double`, equal to `strtod` on 20 million random constants); the rest go to `strtod`.
  A constant with an `l`/`L` suffix goes to `strtold` for its 80-bit x87 value, stored in the floating literal pool's
  significand and separate sign/exponent word (`f64_ld_hi`), and has type `long double`.
  The overflow array for prototypes of nine parameters or more is a 256 KiB reservation, all a signature's 16-bit
  offset can address, and a unit past it fails instead of reading the wrong types.
- **Fewer pages.** The baked macro tables are copied in when a tile first names a macro
  (`wf_pp_materialize_for_tile_cold`). `WfEngine`'s large inline arrays follow its scalars, which were spread
  between them over 150 KiB. The source is mapped with `MADV_POPULATE_WRITE` before its read and before its copy.
- **Header descriptors.** A process that compiles one unit leaves its header descriptors for the kernel to close at
  exit (`wf_hdr_fd_done`), up to half its descriptor limit and 2,048, unless the limit is under 512: on top of the
  table below, c-testsuite's 220 units and 67 of musl's 0.9% fewer cycles each, a unit with `<stdio.h>` alone 1.7%,
  and RAD's `radbin_main.c`, `lnk.c` and `raddbg_main.c` 0.43 M, 0.34 M and 0.45 M fewer kernel cycles.
- **First pages in one call.** A unit with an include maps the first page of each tile array and of the tables the
  baked macros, the first declaration and the object are written to with one `process_madvise`
  (`wf_map_ranges_cold`; `madvise` a range on kernels before 6.14), with the identifier and macro prefixes of #5059:
  a unit with `<stdio.h>` alone 108 page faults to 59 and 2.6% fewer cycles, c-testsuite's 220 units 1.2%, 67 of
  musl's 1.5%. The same list for a unit without an include (65 faults to 31) saved nothing and is not there.
- **The object file.** It is written over what the file holds and cut with `ftruncate` only if the file was longer
  (one `fstat` asks): `ftruncate` to a file's own size still walks its pages. musl's 1,336-unit batch 2.2% fewer
  cycles (kernel 25.81 M to 23.29 M), Lua's batch 0.9%.

Of c-testsuite's 220 units none starts glibc, of Lua's 34 one (`lmathlib.c`, a 37-digit constant), of musl's 1,336
units 141 (hexadecimal and long decimal constants in `src/math`).

Cold, user plus kernel cycles in millions, mean of three code placements, 15 runs each, 9700X; the two one-line
units at one placement, 500 runs
([record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/wavefront-4961-start-2026-12-16)):

| Input | before | after | |
| --- | --- | --- | --- |
| c-testsuite, 220 units, one process each | 260.28 | 215.95 | -17.0% |
| musl, 67 units, one process each | 113.10 | 101.27 | -10.5% |
| `int x;` (page faults 117 to 65) | 0.385 | 0.213 | -44.7% |
| `#include <stdio.h>` (144 to 108) | 1.521 | 1.324 | -13.0% |
| Lua `lstrlib.c`, `lapi.c`, `lvm.c` alone | 5.586, 5.449, 10.704 | 5.308, 5.146, 10.397 | -5.0%, -5.6%, -2.9% |
| `sqlite3.c` | 46.87 | 46.78 | -0.2% |
| RAD `raddbg_main.c`, `radbin_main.c`, `lnk.c` | 186.60, 55.62, 69.67 | 186.31, 55.44, 69.58 | -0.2%, -0.3%, -0.1% |
| Lua's 33-unit batch, musl's 1,336-unit batch | 51.15, 156.69 | 50.80, 156.10 | -0.7%, -0.4% |

Objects are byte-identical to the previous driver's on 1,657 units, and `wf_gates` passes 9 of 9.

Merged with `main` at `61b855bf` (#5210's shared huge page and vector paths), against that `main`: c-testsuite's
220 units one process each 257.52 to 212.75 (-17.4%), 67 of musl's units 111.36 to 99.18 (-10.9%), Lua's
`lstrlib.c`, `lapi.c` and `lvm.c` alone -6.3%, -6.2% and -3.6%, `sqlite3.c` -0.5%, `shell.c` -1.0%, musl's batch
154.12 to 150.91 (-2.1%), Lua's batch -1.2%; with the unity change below, `radbin_main.c` -6.9% and `lnk.c` -5.2%.

## Unity units: a static function is emitted once something names it (#4961)

A unity unit is one whose text has three `#include "x.c"` lines within its first 64 KiB (`wf_unit_is_unity`,
decided once a unit at its first lowered tile, from the unit's own text alone, so every driver, tile target and batch
decides alike). There a plain `static` function is kept back like a `static inline` one in any unit, and emitted
at the unit's end only if something named it. clang and gcc leave such functions out at `-O0` too; wavefront
compiled them all.

- **What is kept back:** a `static` function that nothing has named when its definition is lowered
  (`wf_flush_queued_fns`). One that earlier code already named is lowered where it stands, and so is one marked
  `used`, `constructor` or `destructor`. `used` on a declaration apart from the definition, and on a `static inline`
  function in any unit, names the function at the unit's end (`keep_fn_ids`).
- **The store (#5487):** in unity units, `wf_inl_store_body_packed_cold` stores each deferred body contiguously
  inside `eng->inl_data` (`BUSTER_WF_INL_DATA_PACKED`) as `[kind bytes][0..3 B align][VPCOMPRESSD payload dwords]`,
  compressing out zero-payload `tile->data` dwords (only token kinds `< 16` or `>= 142` carry a payload, ~30% of
  unity tokens) and leaving `eng->inl_kind` untouched. When a body is lowered (`wf_emit_referenced_inlines_cold`),
  `wf_inl_expand_data_cold` expands it into the tile's L1/L2-hot `own_kind`/`own_data` under the `#pragma pack` of
  its definition. Definitions are walked from the last one down, since a unity unit's callers follow their callees:
  `raddbg_main.c` takes six passes that way and ten upward. The next named body's packed bytes are prefetched one
  body ahead (`wf_inl_prefetch_body`). On the 9700X this shrinks unity deferred-store RSS by 6 MiB on `raddbg_main.c`
  (5 to 2 huge pages) and 4 MiB on `lnk.c` and `radbin_main.c` (3 to 1 huge page).
- **Other units** keep their packed store and the copy into the tile: musl's batch restores those tables with
  each preamble record, and aligned bodies cost it 0.6%.
- **Measured** on the 9700X against `b4465d4d`, cold `buster-wf-cc`, user plus kernel cycles, mean of three code
  placements with 21 runs each ([record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/wavefront-4961-lazy-static-2026-12-16)):

  | RAD unit | functions emitted | `.text` bytes | cycles (millions) | user cycles |
  | --- | --- | --- | --- | --- |
  | `radbin_main.c` | 1,686 to 662 | 2,069,385 to 1,372,247 | 60.40 to 55.60 (-7.9%) | -11.5% |
  | `metagen_main.c` | 944 to 299 | 728,041 to 481,097 | 33.98 to 32.02 (-5.8%) | -9.6% |
  | `lnk.c` | 2,614 to 1,720 | 2,734,517 to 2,038,330 | 74.34 to 70.23 (-5.5%) | -8.4% |
  | `raddbg_server_main.c` | 1,039 to 462 | 846,928 to 603,686 | 39.18 to 37.66 (-3.9%) | -7.5% |
  | `raddbg_main.c` | 3,477 to 2,515 | 6,659,483 to 5,803,140 | 188.08 to 186.89 (-0.6%) | -2.5% |

  Paired wall time (`wf_bench --pair`'s per-round median before #5266, three placements): `radbin_main.c` 0.904 to
  0.907 of the base's, `lnk.c` 0.926 to 0.934, `raddbg_main.c` 0.986 to 0.994. `raddbg_main.c` keeps 1.72 million
  tokens back and lowers 81% of them at its end, so the store's round trip (8.6 MB written, read back from memory,
  and 3.0 million kernel cycles to map it) takes most of what its 962 unlowered functions save; `radbin_main.c`
  lowers 59% of the 0.65 million it keeps.
- **Other corpora compile to the same objects** (1,651 of 1,657 compared objects are byte-identical; the five RAD
  units and the new fixture differ). They retire 0.05% to 0.25% more instructions (the scan of the unit's first
  64 KiB and the queue's test). `sqlite3.c`, `shell.c` and a Lua unit alone measured within 0.2%; Lua's and musl's
  batches read 0.5% and 0.6% slower as the mean of three placements, each build's best placement matching the
  base's, and the same binary without the scan read the same.
- **Fixture:** `tests/wavefront/values/unity.c` (below).

## Calls of `always_inline` functions are expanded where they stand (#5830)

clang and gcc expand these calls at `-O0` too, and headers count on it. The intrinsics are such functions, and a C17
`inline` definition without `extern` (6.7.4p7) has no other body to call: GCC's torture test `stdarg-4` doesn't link
without the expansion. `c_wavefront_always_inline.c` has all of it.

- **The mark:** the attribute sets a bit of the function's binding (`BUSTER_WF_FUNC_ALWAYS_INLINE_BIT`) and of its
  kept-back definition. `wf_eval_direct_call_hot` tests the bit in a comparison it made before, so other calls pay
  nothing. The attribute alone keeps back a `static` function as `inline` does; an external function that has only the
  attribute keeps its external definition.
- **The expansion** (`wf_ai_expand`) is a statement expression whose block is the kept-back body, lowered from a slice
  of the lazy tile. Each argument is converted into a slot of the caller's frame. Then the names that the body uses and
  the caller hides get their file-scope meaning back, and the parameters are bound. The value of the last statement's
  `return` is converted to the function's type. A struct or vector that is in the frame stays there, and one behind an
  address is copied into it, since another operand's call may change the object before the value is used.
- **An argument that is the parameter:** when the body assigns nothing and takes no address, a variable of the
  parameter's type is bound as it is, if nothing in the caller takes its address. A vector's elements can be addressed
  without a mark, so a vector is bound so only for a body that can reach no memory: no pointer parameter, no global and
  no call but builtins and other such functions.
- **What is expanded:** a body of at most one statement and 32 tokens, and any body of a C17 inline definition, which has
  nothing to call. The compiler lowers a body again at each call, which is nearly all that an expansion costs it: with
  statements and 96 tokens, `lnk.c` took 2.6% longer to compile and radbin ran no faster. 88% of the calls that radbin
  executes are to bodies of one `return`.
- **What always stays a call:** a body with a `static` object, a label, `goto`, a `switch`, an `asm` statement, `__func__`,
  `cleanup` or its own `va_start`; a variadic function, one with a size in its parameter list to compute on entry, and one that returns an `__int128` or a `long double`; one that is
  being expanded already; and a call before the definition. A C17 inline definition that can't be expanded is called too,
  as another unit may have its external definition; without one, the linker names it. A function whose address is taken
  has its copy.
- **Limits:** eight levels, 256 body tokens for one outermost call, nested ones included (BLAKE3's portable rounds would hold
  56 copies of one function; 16,384 where nothing can be called), 65,536 for one function, and 512 expansions in a unit of
  bodies that define a type, since each makes a new one. Past a limit the call is a call. All of this depends on the
  function and the definitions before it, so objects are the same at every tile target.
- **Reading a function** happens once a unit, at its first call: first its tokens' kinds, which decide most, then its
  parameters and names. The intrinsics' headers define 4,104 of these functions and radbin calls 64 of them, so a
  definition costs one flag, and the first call lists their names for a look through 16 at a time.
- **Measured:** see the [record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/wavefront-5830-always-inline-2026-12-22).
- **Above `-O0`** ([#6080](https://github.com/buster14a/buster/issues/6080)) the expansion serves the functions that take
  `-O0`'s code there. The bodies come from the optimizer's store, where all of a unit's are by the time the first function is
  lowered, so one behind its caller is expanded too, as clang does. The optimizing path itself has no inliner yet
  ([#6090](https://github.com/buster14a/buster/issues/6090)) and calls these functions. Where that leaves a call with nothing
  to call, of a C17 inline definition whose body can be expanded, the calling function takes `-O0`'s code. The pass that
  checks each function first finds these calls (`wf_ai_note_needed`), those in code that never runs included. It expands
  nothing itself: each called body is checked once, on its own.
- **Fixtures:** `always_inline.c`, `always_inline_needed.c` and `always_inline_c99.c` in `tests/wavefront/values`, below.

## Header declarations are read by the phrase in front of their name (#5928)

Headers mix keyword and named types, pointers, attributes and parentheses in no order a branch predictor knows, and
most of what they declare is never used. But they spell few phrases: musl's 1,336 units have some 400 of them.
`c_wavefront_decl_phrase.c` remembers what a phrase says, and binds a declaration without a branch on its spelling.

- **What it reads:** the first declaration of a name when it is a prototype, a `typedef` of a type name or keywords with
  pointers, an `extern` object or one-dimensional array, or a `static inline` function with parameters, whose body is
  kept back. `wf_lower_tile` reads everything else, from the declaration's first token: definitions, struct bodies, a
  second declaration of a name, lists of declarators, `__asm__` names. It also reads everything under the trace census
  and for the optimizing path, which note each declaration there.
- **The phrase** (`WfPhraseMemo`, `wf_fs_phrase`) is the kinds of the up to eight tokens to the first `(` or the `;`,
  `extern const char * f (`, and what is bound to the first name from there on. That is the type's name, or behind
  keywords the declared name itself, which is then new. The memo's result depends on nothing else, so it holds in
  every unit. A phrase this file does not read is remembered as refused. The table is direct-mapped with 256 entries:
  with 128, musl's units learned the same phrases 6,000 times over.
- **Attribute lists** (`WfAttrMemo`) are known by their tokens' kinds and values. One that does nothing here, or only
  gives a visibility or makes a function inline, is remembered; a list with any other attribute `wf_attr_kind` knows is
  refused, so a new attribute needs no change here. A list with a string holds for its unit, since a string's value is
  a place in the unit's text. Any other holds until a reset gives identifiers new numbers (`attr_memo_gen`).
- **The loop** (`wf_fs_phrase_run`) takes a declaration's end from `top_end_mask`, not from reading it, so the core
  starts the next declaration while it still reads this one. A plain prototype or typedef is 172 instructions, 219 with
  a list behind it, where `wf_lower_tile` takes 340 to 1,720. `wf_fs_listed_decl` gathers the tokens around attribute
  lists into the same phrase: the intrinsics' functions, objects, and results of type `struct tag *`.
- **Measured** on the 9700X against `e54ca6b4`, cold `buster-wf-cc`, `wf_bench --pair --copies 4` at the eight standard
  placements, head over main ([record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/wavefront-5928-header-phrases-2026-12-22)):

  | | `sqlite3.c` | `shell.c` | `radbin` | `lnk` | Lua, 33 units | musl, 1,336 units | `raddbg` | mean |
  | --- | --- | --- | --- | --- | --- | --- | --- | --- |
  | mean of placements | 0.9993 | 0.9983 | 0.9901 | 0.9935 | 0.9658 | 0.9647 | 0.9981 | 0.9871 |
  | slowest placement | 1.0012 | 1.0016 | 0.9923 | 0.9975 | 0.9733 | 0.9699 | 1.0004 | 0.9894 |

  Objects are byte-identical. Branch-free reading without the memo took 432 instructions a declaration and was 0.4%
  slower than main: only one declaration then fits the core's window. The same memo for definitions' parameters
  removed their mispredictions from the reader and none from the compile, and was not kept.
- **Fixtures:** `tests/wavefront/values/decl_phrase.c` compares types, qualifiers and calls with clang, at every tile
  target. `buster-wf --test` has two: `wf_test_decl_phrase_parity` compiles seven texts at four tile targets both ways,
  since the trace census sends every declaration to `wf_lower_tile`, and compares each name's binding, type extras,
  symbol and waiting parameters; `wf_test_attr_memo_renumbered` has a warm reset that gives a remembered list's
  identifiers to other names. A new form of declaration belongs in the first one's text.

## Type extras: qualifiers, `signed char` and `long long` (#5959, #6008)

A type word (24 bits) says neither how a type is qualified nor whether `char` was written `signed char` or `long`
`long long`. `WfTyEx` (`BUSTER_WF_TYEX_*`) does, for `_Generic`, `__typeof__`, `__auto_type` and the few places
that ask whether an object is `const` or `volatile`.

- **Levels:** level 0 is the type itself, level 1 what it points to, and so on, with a bit each for `volatile` and
  `const` (eight levels) and `restrict` (seven), and one bit for `signed char` or `long long`, which the type word tells
  apart. An array is on its elements' level, and a pointer to a function on its return type's. So a declarator's `*` and
  the operator `&` shift the levels up (`wf_tyex_ptr`), `*` and `[]` shift them down (`wf_tyex_deref`), a qualifier's
  token sets level 0's bit (`wf_tyex_qual`), and two types match when their words and extras are equal
  (`wf_generic_types_match_cold`).
- **Where they are:** as a 13-bit code (`WfTyExCode`; `wf_tyex_code` makes it, `wf_tyex_of` and `wf_ident_ex` read it) in
  `ident_ty_extra` for a name, `WfStructField.bf_meta` for a member and the top of a parameter's identifier word
  (`wf_param_pack`), and in full in `last_ty_extra` for the type just parsed. A type of up to three pointers is its own
  code. A deeper qualifier makes the code a number in the engine's `tyex_deep`, whose 1,024 entries stay for the engine's
  life, as preambles and phrases keep codes; one more fails the compile. A new way to declare something has to set the
  extras. A local's belong to its scope: `wf_bind_push` takes them with the binding, and `WfUndo.prev_ex` puts the outer
  name's code back.
- **Functions** ([#6008](https://github.com/buster14a/buster/issues/6008)): a signature keeps a word for each parameter
  (`wf_param_word`, in `WfFnSig.param_words` and `fn_sig_ext_words`), its type word with the extras from level 1 on in the
  type word's array bit, which no adjusted parameter's type has, and the eight bits above it. Those nine bits hold the
  qualifiers of up to three pointers. For a type with more, or one that points to an array or a function
  (`BUSTER_WF_PARAM_WORD_FAR`), they are a number in the engine's `tyex_far`, whose 511 entries stay as `tyex_deep`'s do. A
  parameter's own qualifiers are left out, as they aren't part of the function's type (C17 6.7.6.3p15). Read a
  parameter's type with `wf_fn_sig_param_type` or `wf_param_word_type`, and compare two parameters by their words. The
  result's qualifiers are in the extras of the function's name or pointer, without its own (C17 6.7.6.3p5: `const int
  f(void)` returns `int`; gcc agrees, clang keeps the `const`).
- **Full tables:** `wf_test_qualified_type_tables` (`buster-wf --test`) fills `tyex_deep`, `tyex_far` and the function types'
  table, and goes one past each, which has to fail the compile.
- **Not covered:** redeclarations aren't compared at all ([#5564](https://github.com/buster14a/buster/issues/5564)).
- **Fixture:** `tests/wavefront/values/type_quals.c` names 280 types from every kind of declaration, call and
  expression, functions included, against clang, at every tile target.

## M0 instrumentation and verification commands

The [real-project qualification matrix](../wavefront-project-qualification.md) gives the proposed order and
independent acceptance criteria for [#5630](https://github.com/buster14a/buster/issues/5630). The commands below
cover only part of that matrix. In particular, the default Lua gate makes four of the twelve link combinations.

- **All correctness & sanitizer gates (one command):**
  ```sh
  ./build/wf_gates
  ```
  Optional filters: `--only GATE[,GATE...]` of `build`, `self`, `tile`, `ctest`, `sqlite`, `lua`, `musl`, `rad`,
  `skip`, `objcheck`, `opt`, `san` (or `all`), `--except GATE[,GATE...]`, `--inputs DIR`, `--repo`, `--corpus`, `--ctest`, `--lua`, `--lua-scripts`, `--rad`,
  `--rad-system-headers`, `--clang`, `--arch NAME`, `--host-flags FLAGS`, `--linker`, `--require-qemu`, `--tmp`,
  `--keep-tmp`. An unknown option or gate name fails (#5466).

  <a id="wf_gates"></a>**On any AVX-512 host** ([#5466](https://github.com/buster14a/buster/issues/5466); CI's `w1`, `w2`,
  `m1` and `t1` items, [CI guide](../ci.md#wavefront-gates-on-hosted-runners)):
  ```sh
  clang -O2 tools/ci/fetch-pinned.c -o build/fetch-pinned && build/fetch-pinned wavefront /tmp/wf-inputs
  ./build/wf_gates --arch vector --inputs /tmp/wf-inputs
  ./build/wf_gates --except opt,san --arch vector --inputs /tmp/wf-inputs     # CI's w1
  ./build/wf_gates --only build,opt,san --arch vector --inputs /tmp/wf-inputs # CI's w2
  ./build/wf_gates --only msan --arch vector --inputs /tmp/wf-inputs
  ./build/wf_gates --only tsan,csmith --arch vector --inputs /tmp/wf-inputs
  ```
  The default (`all`) runs the twelve gates; `--only msan`, `--only tsan` (#5467), `--only csmith`
  ([below](#differential-runs-wf_opt_diff-5524)) and `--only gen`
  ([below](#generated-expressions-and-initializers-wf_gen-5638)) run only when named and build only their own drivers (plus `buster-wf-cc`
  for `tsan`'s single-threaded object oracle):
  - `skip` runs the C3 skip census (`#5715`) of SQLite, Lua, musl and c-testsuite with the trace `buster-wf` under
    the frozen corpus headers and compares every arm's token count with the reviewed list under
    `tests/wavefront/skip_census/`. A changed count, missing arm or unreviewed arm fails. RAD is not gated here:
    `fetch-pinned` does not pin its system/GUI headers, so its counts are a record observation instead.
  - `objcheck` ([#5837](https://github.com/buster14a/buster/issues/5837)) compiles the corpora with both paths and runs
    `wf_objcheck` on the objects ([below](#the-object-checker-wf_objcheck-5837)).
  - `opt` ([#5966](https://github.com/buster14a/buster/issues/5966)) runs the optimizing compiler's `wf_opt_*` suites, which
    the `self`, `ctest`, `sqlite`, `lua` and `rad` gates ran before: each suite's own tests, B1 and B2 over c-testsuite,
    `sqlite3.c`, `lvm.c` and `raddbg_main.c`, and the encoders against LLVM. It needs none of the programs the other
    gates run. A check that runs `buster-wf-opt` itself belongs in those gates, not here.
  - A run ends with a table of its compiles (#5966): CPU seconds, start and end from the first gate's start, and how long
    which gate stood still for each. Read it before adding a test program that includes the whole engine, which costs
    a `-O3` and a sanitizer compile of all of it: a suite that builds the engine with `wf_opt_test.c`'s options can
    be another part of that program, as `wf_opt_ir_test.c` is.
  - `san` enables LeakSanitizer (`detect_leaks=1`). Because the drivers exit via `SYS_exit_group` past `atexit`,
    `c_wavefront_sys.h`'s `wf_sys_exit` calls `__lsan_do_leak_check()` under ASan/LSan (respecting `detect_leaks=0`).
  - `msan` builds at `-O1` with `-fsanitize=memory -fsanitize-memory-track-origins=2 -fno-omit-frame-pointer` and
    sweeps `--test`, SQLite, Lua 33u, RAD `raddbg_main.c`, musl 1,336u, c-testsuite 220u, value fixtures and
    `wf_gates --fixture preamble`.
  - `tsan` builds at `-O0` with `-fsanitize=thread -fno-omit-frame-pointer`, requires at least 2 CPUs in affinity so
    the pipeline actually spawns its frontend thread, and runs `--test` plus `--wf-pipe` on SQLite (default and 4,096 /
    24,576 / 49,152 tile targets), Lua 33u alone and RAD `raddbg_main.c`, asserting every object is byte-identical to
    `buster-wf-cc`.
  Both honor pre-set `MSAN_OPTIONS`/`TSAN_OPTIONS` (CI's `tools/ci/sanitizers.c configure` fatal policy and report
  audit).
  `--arch NAME` builds the drivers and `buster-ld` for `BUSTER_HOST_ARCH=NAME ./build.sh print-host-flags` (`vector`,
  CI's explicit target; `native`); `--host-flags FLAGS` gives the flags verbatim; neither builds the Zen 5 version's
  flags, which are `vector`'s too. The `build` gate fails for flags with more features than those, such as
  `--host-flags -march=znver5`, or `--arch native` on a Zen 5 (#5827). `--inputs DIR` reads `fetch-pinned wavefront`'s layout (`tools/ci/fetch-pinned.c`): `DIR/corpus` (the frozen SQLite and
  musl archive), `DIR/c-testsuite`, `DIR/lua` (Lua 5.4.8) and `DIR/raddebugger` (the RAD Debugger at `5b0d5f6`), each
  fetched through its pin. The Lua scripts default to `tests/wavefront/lua`. The RAD Debugger's tree is `--rad`'s
  `raddebugger/` (the 9700X's, beside its frozen `headers/`) or `--rad` itself (a checkout); without `headers/gui` the
  gates compile it against this host's headers (`--rad-system-headers`): `-nostdinc` with `pkg-config --cflags
  freetype2`, clang's resource directory, `/usr/include/x86_64-linux-gnu` and `/usr/include`, the same for wavefront and
  clang (Ubuntu: `pkg-config libfreetype-dev libx11-dev libxext-dev libxfixes-dev libxrandr-dev libgl-dev
  libegl-dev`). Every input a selected gate reads is checked before any gate runs: a missing corpus, script, tree or
  c-testsuite `.expected` file fails, never skips. The engine takes clang's builtin headers from `/usr/lib/clang/N/include` (N its
  build's clang major version), so that directory must be the oracle clang's resource directory: on a host whose
  oracle is a staged toolchain without a system clang N, link it there first, as CI's items do, or the driver
  fixtures' depfiles miss clang 23's `endian.h` wrapper (#5466). The `build` gate compiles at once what the selected gates use (all but the MSan and TSan
  drivers when it runs alone) and waits for `buster-wf`, `buster-wf-cc` and `buster-wf-opt` alone: the ASan+UBSan driver runs on until the `san` gate, its only user, and
  `buster-ld` until the first link (the `ctest` gate). That gate first runs what ships on this CPU:
  `buster-wf-opt --wf-opt -O2` on one unit, then 12 static links of it by `buster-ld --lanes=4` (#5827). The sanitizer driver builds at `-O0` (7.5 s, not `-O1`'s 49 s;
  its detectors miss nothing an optimized build would catch, and its first run at `-O0` caught `--test` handing the lexer
  an unpadded buffer). The `self` gate runs `--test` and its fixture suites at once, `values` its jobs in
  a process per CPU; the `rad` gate runs the
  five clang -O0 reference compiles at once. The nine gates before `skip` took 46 to 50 s in a 4-CPU container (59.0 s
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
  engine's objects. With `--only GATE` after a `build`, the gate reuses the tree's `buster-ld` from `--tmp`.
- **Self-tests (differential oracle + `> 32,768` FP-literal explicit failure + tile-straddling and cache-order `__LINE__` invariance across `4,096 / 24,576 / 49,152` + signed-exponent literals and long double operands, bit-equal to clang -O0):**
  ```sh
  ./build/buster-wf --test
  ```
- **Tile-size invariance (`--tile-target <N>`):**
  Both `buster-wf` and `buster-wf-cc` accept `--tile-target <N>` (default `49152`). Every tile target (`4096`, `24576`, `49152`) must emit bit-identical `.o` objects.
  The default is a measured trade-off between the stage switches each tile causes and the tile's working set. Against
  `24576`, with the same binary and the flag set at run time:
  - cold `sqlite3.c` is 1.2% faster (mean over three code placements), `shell.c` 0.8% and RAD's `raddbg_main.c` 0.5%;
  - Lua's one-process batch is 0.3 to 0.6% slower;
  - musl's and c-testsuite's batches are unchanged, since their units fit in one tile either way.
- **Optional 2-thread tile pipeline (`--wf-pipe`, [#5066](https://github.com/buster14a/buster/issues/5066)):**
  Both `buster-wf` and `buster-wf-cc` accept `--wf-pipe` (off by default). Tile 0 runs on the main thread
  (16,384-token default target under `--wf-pipe`) so single-tile units never spawn a thread. Multi-tile
  units with `>= 2` CPUs run a dedicated frontend thread (`LEX + INTERN + PP`) ahead of the main backend
  thread (`STRUCT + LOWER + ENCODE`) through a 4-slot zero-copy ring (`128`-spin + futex wait), emitting
  bit-identical `.o` objects.
- **Value fixtures (`tests/wavefront/values/`, run by the `self` gate):** each unit is built by `buster-wf-cc`
  and by clang, linked with the same clang-built harness, and must print clang's values.
  - `literals.c`: floating literals the lexer splits into pieces, in plain use, both conditional arms, a macro
    and arithmetic. A signed exponent without a `.` (`1e-3f`, `0x1p-120L`, `12e-3f`) lexes as `1e` `-` `3f`,
    and intern parses the pieces in length buckets, so either piece may be parsed first.
  - `numeric_literals.c` ([#5719](https://github.com/buster14a/buster/issues/5719)): valid C17 numeric constants
    adjacent to the malformed rows (radix, leading zero, suffix, exponent, hexadecimal-significand and size limits)
    and malformed pp-numbers kept only in stringizing, skipped groups and unused macro bodies. The `values` suite refuses
    the malformed constants directly, in `#if`, macro bodies, `sizeof`, `_Static_assert` and `case` with clang's
    ordinary numeric-literal diagnostic and no object; long decimal floats past the 60-byte hot parse prefix keep
    clang's values and types; a malformed spelling is classified cold only when its shape is found irregular, so
    well-formed constants keep the fast paths.
  - `long_double.c` ([#5559](https://github.com/buster14a/buster/issues/5559)): `l`/`L` floating constants have
    type `long double` in `sizeof`, `_Generic`, usual arithmetic conversions and prototyped calls; their 80-bit
    x87 values (including `0.1L`, `1.0L / 3`, `1e4000L`, a denormal, `LDBL_MAX`, `LDBL_MIN` and `LDBL_EPSILON`)
    in global, static, local, struct and conditional initializers; checked at every tile target too.
  - `long_double_conv.c` ([#5575](https://github.com/buster14a/buster/issues/5575)): ordinary scalar long-double
    conversions go directly through x87 (`fild` with the unsigned 64-bit correction, `fistp` with the truncated
    rounding mode and 2^63 correction, and width-matched `fld`/`fstp` for float and double), never through a
    `double` intermediate; `__int128` uses libgcc's x87 helpers. Every integer width/signedness, 2^53+1, 2^63,
    2^64-1 and 128-bit values round trip, fractional truncation, `_Bool` and truth in `!`, `&&`, `||`, `?:` and
    statements, bit-fields (including automatic positional, designated and compound-literal initialization and
    compound assignment), `__int128` compound assignment from floating values, floating-to-integer casts in integer
    constant expressions (enums, array bounds, case labels and `_Static_assert`), assignments, arguments, returns
    and conditional arms; checked at every tile target too and compiled under ASan+UBSan in `san`.
  - `i128_array.c` ([#5575](https://github.com/buster14a/buster/issues/5575)): one-dimensional signed and unsigned
    `__int128` array subscripts have 16-byte width and match `__int128`/`unsigned __int128` in `_Generic` for
    file-scope and local arrays; values with nonzero high 64 bits round-trip through array stores and loads with both
    64-bit halves preserved, without floating-point conversion. This pins `wf_make_array_type_cold`'s element
    encoding independently of the variadic calls below; verified against clang at every tile target from 16 to 80
    and under ASan+UBSan in `san`.
  - `variadic_long_double_callee.c`, `variadic_long_double_caller.c` ([#5575](https://github.com/buster14a/buster/issues/5575)):
    the two sides of variadic calls with `long double` fixed parameters and trailing `long double` arguments.
    The caller passes integers, `float`, `double`, `__int128` and `long double` to fixed `long double` parameters
    and long doubles through `...` (literals, arithmetic, casts, members and `__int128` conversions), including
    a ten-parameter fixed signature, mixed int/double/long-double varargs, `va_copy`, and calls through function
    pointers. The callee reads the converted named parameters and the trailing long doubles through `va_arg`.
    `wf_make_array_type_cold` now encodes a one-dimensional `__int128` array's element type like a pointer to
    `__int128` (`FLOAT` with pointee size class 0), so subscripting yields `__int128` rather than a 64-bit scalar
    and its conversion to `long double` uses the 128-bit helper. Each file is built by wavefront, clang `-O0`/`-O2`
    and gcc `-O0`/`-O2`, and all 25 pairings, linked with clang's `variadic_long_double_main.c`, must print what
    clang `-O0` with clang `-O0` prints; both files are checked at every tile target from 16 to 80 and compiled
    under ASan+UBSan in `san`.
  - `aligned_args_callee.c`, `aligned_args_caller.c` ([#6029](https://github.com/buster14a/buster/issues/6029)):
    the two sides of calls with arguments aligned to 32, 64 and 4,096 bytes, by `_Alignas`, `aligned`, a nested member,
    a union and a 32-byte vector: named and variadic, after arguments that leave a gap, more than 255 eightbytes into the
    area, with calls among the arguments, and in callees whose own locals need more, less or as much. Every callee prints
    its parameters' misalignment. `aligned_args_main.c` calls at eight stack depths 16 bytes apart. The fixture is paired,
    checked at every tile target and compiled in `san` as `variadic_long_double`'s is. Every pairing names
    `-march=x86-64`: a gcc whose default target has AVX passes the vector in a register. No call is in a function with a
    variable length array: clang `-O0` itself doesn't align the area there, though gcc does.
  - `double_vector_callee.c`, `double_vector_caller.c` ([#6048](https://github.com/buster14a/buster/issues/6048)): the two
    sides of calls with a vector of one `double`, which clang and gcc pass in memory, unlike the other vectors of 8 bytes:
    named, variadic, through a pointer, after the integer registers, with an over-aligned typedef (which doesn't move it), and
    as a member of structures, a union and arrays, which also return in memory. It is paired as `variadic_long_double` is, and
    again without gcc under `-DDV_BARE_RETURN`: the vector itself returns in `xmm0` for clang and wavefront and in memory for
    gcc. Checked at every tile target and compiled in `san`.
  - `aligned_results_callee.c`, `aligned_results_caller.c` ([#6043](https://github.com/buster14a/buster/issues/6043)):
    the two sides of calls that return such types in memory: stored, read by member, subscript and address, as arguments,
    in conditionals, statement expressions and initializers, beside live values, and through pointers, in variadic and
    realigned functions and beside 112 bytes of stack arguments. Each callee adds the misalignment of the object it returns
    to a counter that the caller prints last, unless gcc built it: gcc `-O2` itself puts some of these temporaries at a
    multiple of 16 only. Calls that return a 32-byte vector stay in the caller's file: clang uses two registers for it, gcc
    and wavefront memory. The fixture is paired, checked at every tile target and compiled in `san` as `aligned_args` is.
  - `float128.c` ([#5600](https://github.com/buster14a/buster/issues/5600)): IEEE binary128 through libgcc's
    soft-float routines, [below](#ieee-binary128-__float128-_float128-5600): `q`/`Q` literals (`0.1q`, `1e4000Q`, a
    subnormal, a 112-bit hexadecimal constant), `+ - * /` over 15 values including signed zeros, infinities and NaN,
    every comparison and `&&`/`||`, truth in `!`, `if` and loops, conversions to and from every integer width,
    `__int128`, `float`, `double`, `long double` and `_Bool`, mixed operands, compound assignment (also of an `int`
    or `double` by a binary128), `++`/`--`, file-scope, static and local initializers folded in binary128, `_Generic`,
    pointers, ten-argument and stack-passed calls, `va_arg`, `struct { __float128 }` by value, and calls to and from
    the clang-built harness; checked at every tile target too. `float128_gnu.c` is built by wavefront and by gcc and
    must print gcc's values: the spellings clang lacks (`_Float128`, the `f128`/`F128` suffix) and pasted and
    stringized binary128 tokens.
  - `holes.c`: such literals in a unit with no macro use and no `1.5`-style literal, where the joined
    pieces' holes are the only reason to compact the tile.
  - `cond.c`: conditional arms of different types take their usual arithmetic conversions (both arms,
    nested, at spill depth); pointer, struct, `__int128` and long double arms; GNU `a ?: b`.
  - `def_burst.c` ([#5271](https://github.com/buster14a/buster/issues/5271)): consecutive `#define` bursts exercising
    inline 2-way AVX-512 T1M (`9..24 B`) zero-copy/`str_pool` interning + 4-way AVX2 T1S (`1..8 B`) hits in
    `wf_define_intern_fast`, unified SIMD `WfMacro` registration in `wf_register_define`/`wf_register_define_empty`
    (with out-of-line `BUSTER_WF_PRESERVE_COLD_OZ` cold hooks preserving `#5233` Part C's `batch_ident_persist`
    invariant), and 16-wide zero-call burst T1M+T1S prefetching in `wf_prefetch_define_burst_leaf` (triggered in
    `wf_handle_directive` on single-TU and header-recording runs). Covers duplicate-in-burst last-write-wins
    transitions (`INT->INT`, `INT->EMPTY`, `EMPTY->INT`, `__LINE__->INT`, `INT->__LINE__`, `FULL->FULL`,
    `FUNC->FUNC`), mixed `T1S`/`T1M`/`T1L`/`>56 B` tiers, `//` and spliced-`//` comment gaps, name splices,
    multi-line `/* ... */` comments, keyword `#define`/`#undef`, and repeated `#include "def_burst_hdr.h"` header
    bursts. Verified against clang on LF and CRLF, at every tile target from 16 to 80, and under ASan+UBSan in
    `san`.
  - `dense.c` covers comments, inactive directives, decimal and hex initializers, unsized arrays,
    packed bitfields, nested calls and the six-register argument boundary. The 65 tile targets
    from 16 through 80 must each produce the default object's bytes.
  - `packed_bitfield.c` ([#5558](https://github.com/buster14a/buster/issues/5558)): `char`, `short`, `int` and
    `long` bit-fields of packed structs (`#pragma pack(1)` and `__attribute__((packed))`) whose bits cross the end of
    their unit, so that they cover one byte more than the unit. `wf_emit_bitfield_load_split_cold` and
    `wf_emit_bitfield_store_split_cold` access such a field as its first byte and the unit after it, never past its
    last byte, and a `long` field's static initializer writes its ninth byte. The unit uses them as globals with
    static initializers, as locals and through pointers, with compound assignments; its harness puts the pointed-to
    structs right before a `PROT_NONE` page.
  - `bitfield_bounds.c` ([#6006](https://github.com/buster14a/buster/issues/6006)): bit-fields of packed structs whose bits
    lie in one to seven bytes, fewer than their type's unit has. The record may end with them, so the layout marks such a
    field in its type word (`wf_ty_make_packed_bitfield`: an offset and width pair that no other field has) and both
    compilers access its own bytes alone, 3, 5, 6 and 7 of them in two or three parts. Its harness puts the structs right
    before a `PROT_NONE` page too. At every tile target.
  - `array_param.c` ([#5531](https://github.com/buster14a/buster/issues/5531)): C17 §6.7.6.3 array parameter
    qualifiers inside `[]` (`[static N]`, `[const N]`, `[restrict N]`, `[volatile N]`, `[static const restrict N]`,
    `[const static N]`, other qualifier/`static` orders and a `sizeof` constant extent), multi-dimensional and
    pointer-to-array brackets, and `[*]` / `[const *]` VLA prototypes. `wf_parse_param_array_extent_cold` consumes
    leading qualifiers and `*` and advances to the matching `]`, so each array parameter stays one decayed pointer
    and later scalar, SSE and stack-passed parameters keep their SysV AMD64 registers and slots. A bracket left
    unclosed before `,`, `)`, `;`, `{` or `}` is refused with `array parameter has no closing ']'` instead of
    swallowing the next parameter. Verified against clang at every tile target from 16 to 80 and under ASan+UBSan
    in `san`.
  - `addr_const.c` ([#5577](https://github.com/buster14a/buster/issues/5577)): address constants in static
    initializers that are cast, offset, subtracted, compared or tested for truth: `(char*)&s.c + 4` is 4 bytes past
    `s.c`, `(uintptr_t)&a[1] + 8` adds 8 bytes, `&a[7] - &a[2]` is 5, `(char*)&s.m - (char*)&s` and
    `(long)&((struct S*)0)->m` are offsets, `_Bool b = a` and `&a[1] == &a[1]` are 1 and `!a` is 0, in file-scope
    objects, static locals and struct arrays with function pointers. `wf_eval_global_addr_cold` evaluates an
    initializer that names an object or function, takes an address or casts to a pointer whole, by operator precedence
    with explicit 64-entry stacks (no recursion, which `check-call-graph` refuses): a value is an integer, a pointer (whose type scales what is added to it) or an lvalue, each
    with a symbol and a byte offset. Integer arithmetic is `wf_const_binop_typed_cold`'s; an address may be offset,
    cast to a pointer or a 64-bit integer, subtracted from or compared with an address in the same symbol, compared
    with a null pointer and tested for truth. The arm of `?:` and the operand of `&&` or `||` the condition does not
    select are parsed and typed but not evaluated (C17 6.6p3), so what fails there does not fail the initializer.
    Anything else on an address (`| 1`, `* 2`, a cast to `int`, two
    symbols) fails the unit with `initializer element is not a compile-time constant`, as clang does; the `values` suite
    keeps nine such refusals. An integer initializer it folds is stored the same way; one it cannot fold without an
    address (a floating operand) goes to the integer and floating paths, and `f` or `&x` alone skip the descent.
    A string literal is an array lvalue in `.rodata`, so `&"XY"[1]`, `&*"XY"`, `&1["XY"]` and `L"XY" + 1` are
    relocations to it plus the scaled index ([#5860](https://github.com/buster14a/buster/issues/5860)). `"XY"[1]`
    folds to the element's value unless a pending `&` takes its address (`wf_ac_str_elem_addr_cold`); a pointer
    initializer that is one literal alone skips the evaluator.
  - `tls_addr.c` ([#5850](https://github.com/buster14a/buster/issues/5850)): address constants in thread-local
    objects, at file scope and `static` in a function: objects, string literals, functions, compound literals and
    `&&label`, in scalars, arrays and structures, printed beside the `.data` objects at the same offsets, in two
    threads and at every tile target. While such an initializer is evaluated, `wf_tls_init_swap_cold` points
    `data_sec` and `data_relocs` at `.tdata` and its own relocation table (`init_other`), which becomes `.rela.tdata`,
    the last of the standard sections and present only when it has an entry. An object with a relocation stays in
    `.tdata` even if its bytes are all zero. The compound literals it names have static storage duration and go to
    `.data` with their own relocations. A thread-local object named in a static initializer, an array too, is refused
    as not a compile-time constant. The `values` suite also wants the relocations in `.rela.tdata` alone, and
    `wf_opt_b1_test`'s `tls_addr` case checks that the B1 IR gives them to the right objects. `tls_label.c` replaces
    elements of thread-local and shared label tables whose relocations have the same indexes: a fix-up's `is_tls`
    chooses its table. Both fixtures also run as `buster-wf-opt -O2` compiles them.
  - `label_diff.c` ([#5857](https://github.com/buster14a/buster/issues/5857)): GNU label addresses in static
    initializers. `&&a` is an `R_X86_64_64` relocation, as before, now with `+ n` or `- n` too; `&&a - &&b` is a
    constant with no relocation. Both go through `wf_eval_global_addr_cold`, so parentheses, casts and constant
    conditionals work around them. A `WfLabelDataFixup` holds the two labels and the element's width, and
    `wf_label_data_resolve_cold` writes the value when the tile's labels have offsets. What a difference may do
    follows clang: its element has 4 or 8 bytes, a negative one wraps in `unsigned int`, a cast may not widen it or
    take it below 4 bytes, and arithmetic on it (`+ 1` included), a comparison, a truth test or a floating, `_Bool`,
    bit-field or pointer element is refused. Two exceptions, where clang stores a wrong value: the offset in
    `(&&a + 4) - &&b` is kept, and labels cast to pointers to wider types can't be subtracted. A value past a 4-byte
    element, an address in an element narrower than 8 bytes, a label at file scope and a token left over fail with a
    diagnostic. A later initializer that replaces a waiting element drops its fix-up (`wf_label_data_drop_cold`). The
    table holds 1,024 elements a function and an element past it fails the unit; functions of one tile used to share
    it, so 20 functions with 100 labels each failed. The values are compared with clang's, also at every tile target.
    The `values` suite also checks the relocations, a batch's objects against cold ones, and each refusal. B1 refuses a
    static initializer that computes with labels (`wf_opt_b1_test`'s `label_diff_refusal`).
  - `array_typedef_ptr.c` ([#5589](https://github.com/buster14a/buster/issues/5589)): `T*` where `T` is an array
    typedef points to the whole array, as `elem (*)[N]` does: `sizeof *p`, its stride, `*p` decaying, a row pointer
    `r[i][j]`, a `va_list*` helper, `va_start(*p, n)` on a heap `va_list` and `longjmp(*j, v)` through a `jmp_buf*`.
    A pointer to a pointer to an array (`Pair**`, `elem (**)[N]`, one level more) keeps the array id and marker at
    depth two and more (`wf_ty_ptr_slow_cold`; `wf_ty_arr_id` reads it only at depth one, so the pointer steps by 8),
    and a parenthesized declarator's extra `*`s apply in locals, globals, typedefs, members and parameters.
  - `narrow_cast.c` ([#5449](https://github.com/buster14a/buster/issues/5449)): casts to integer types narrower
    than 64 bits in constant expressions, in `long`, `long long`, `unsigned long`, `short` and `int` arrays
    (global and static local), scalars, struct members, enumerators and case labels. The cast converts its operand
    first (C17 6.3.1.3): `long b[] = {(int)0xffffffff}` holds -1, `unsigned long u = (unsigned)-1` holds
    `0xffffffff`, `(_Bool)256` is 1. `wf_eval_const_expr_cold` computes in 64 bits and used to skip a cast;
    `wf_const_cast_push_cold` now pushes the conversion as binary operators with constant left operands at unary
    precedence, `mask & v` for an unsigned type, `0 != v` for `_Bool`, and `mask & v`, `sign ^ v`, `-sign + v` for a
    signed one, so the evaluator's operator loop is unchanged. A floating object converts through such casts too:
    `double d = (unsigned char)300` holds 44 and `float f = (signed char)200` holds -56. `wf_eval_global_scalar_cold`
    drops the casts in front of a value, so the floating path moved into `wf_eval_global_float_cold`, which sends an
    initializer with a cast to an integer type to `wf_float_init_cast_cold`: its terms combine left to right as
    before, each converted through its casts innermost first (a floating operand truncates toward zero). Objects of
    `sqlite3.c`, `shell.c` and Lua's 34 units are byte-identical. Executed instructions change by +1,802 on
    `sqlite3.c`, -249 on `shell.c` and +573 on Lua's units in `wf_eval_const_expr_cold` (1,918 of the 2,126 in the
    helper, for 29 narrowing casts), and by -4,568, -479 and -2,451 in `wf_eval_global_scalar_cold` (+37, +23 and +32
    on `llex.c`, `ltm.c` and `luac.c`, a register move per string literal).
  - `uint_fold.c` ([#5495](https://github.com/buster14a/buster/issues/5495)): integer constant expressions with
    unsigned and 64-bit operands in static initializers, case labels, enumerators and array sizes. Each value of
    `wf_eval_const_expr_cold` has a class, int, unsigned int, long or unsigned long (an `INT64` literal's pool type,
    `sizeof`, `_Alignof` and `offsetof` unsigned long, a cast its type), and is kept as its type holds it: an unsigned
    int zero-extended. An operator on two ints runs as before; any other goes to `wf_const_binop_typed_cold`, which
    applies the usual arithmetic conversions (long holds every unsigned int), wraps an unsigned int to 32 bits, makes
    `/ % >>` and the relations unsigned for an unsigned type and gives a shift its left operand's type: `97u - 98` and
    `~0u` are 4294967295, `0xffffffffu + 1u` is 0, `(1u - 2) > 0` is 1. A cast to an integer type is one typed unary
    conversion, which replaced `wf_const_cast_push_cold`'s three operators (#5449), so `(unsigned long)-1 / 2` is
    unsigned too. `cmp`'s imm32 is sign-extended, so a case value outside `int32_t` (`case 97u - 98:`, `case
    4294967200:`) sets its switch's bit in `switch_wide` and the dispatch of a 64-bit switch loads such values into
    r11 (`wf_emit_switch_wide_cases_cold`); a negated `INT64` element (`-97u`) wraps in its type
    (`wf_const_neg_i64_cold`). Objects of `sqlite3.c`, `shell.c` and Lua's 34 units are byte-identical.
  - `builtins.c` ([#5565](https://github.com/buster14a/buster/issues/5565)): every supported ordinary builtin (`expect`,
    `clz`/`ctz` and 64-bit forms, `popcount` forms, `bswap16`/`32`/`64`, `rotateleft`/`rotateright`, `floor`/`ceil`,
    `inf`/`huge_val`/`inff`/`nanf`, `offsetof`, `va_list` and the `va_*` family, the supported `__atomic_*` and
    `__sync_synchronize`, `trap`/`unreachable`/`assume`/`prefetch`, and `__typeof__`) compiles and matches clang.
    Ordinary `<math.h>` `signbit` (which expands through `__builtin_signbitf`/`__builtin_signbit`/`__builtin_signbitl`)
    and those three direct builtins also accept every valid real floating argument type (including float/double/long
    double conversions), signed zero, subnormals, infinities and NaNs, evaluate the argument once, and fold static
    initializers to clang's exact 0/1 values. The `values` suite also checks that undeclared unknown `__builtin_*` names are
    refused with a diagnostic naming the builtin and leave no object, in calls, initializers, `sizeof` and value uses,
    while dormant macro bodies, skipped groups and declared functions keep compiling.
  - `builtin_args.c` ([#5862](https://github.com/buster14a/buster/issues/5862)): `va_end` evaluates its argument and
    `__builtin_expect` its second one, once each, `volatile` reads included. An argument proven free of side effects
    emits no code (`wf_arg_needs_eval_cold`). An object with static storage, a parameter, a dereference, a
    subscript and a member access are always evaluated, since the engine does not record whether they are `volatile`.
  - `stream_depth.c` ([#5453](https://github.com/buster14a/buster/issues/5453)): file-scope initializers longer than
    a tile, each followed by functions with nested blocks and another braced initializer. Such an initializer is
    lowered across tiles (`wf_try_begin_stream_init_cold`, `wf_stream_init_continue_cold`), and where a tile's part
    stops, two or three braces are still open. The driver scanned the rest of the tile from depth 0, so its brace
    depths wrapped below zero when the initializer closed, and once #5418's check landed, the next `{` failed the
    compile as 255 levels deep (zydis's `FILTERS_OPCODE` in RAD's `raddbg_main.c`). Nothing read those depths while
    the stream was active, so no object changed. The continuation now hands back as many consumed tokens as `{` and `(` are open at its
    stop, read from the tile's own depths, rewritten as those tokens; the next tile starts with them, and its scan
    starts at the true depth. The two functions are cold; no other function's instructions change, and the gate
    corpora's objects are unchanged. Verified against clang at every tile target from 16 to 80 and under ASan+UBSan.
  - `open_array.c` ([#5851](https://github.com/buster14a/buster/issues/5851)): arrays of unknown size and flexible
    array members that name compound literals, at file scope and thread-local. Such an object has no size until its
    initializer ends, and its literals were placed right after what was reserved for it, so its later elements
    overwrote them. The walk now measures itself: when a level of `wf_init_global_run_cold` ends past its reserved
    bytes and placed a literal there, `wf_ginit_restart_cold` takes the sections back to the level's start, reserves
    what it wrote and has it read again. Without such a literal nothing is read twice. An initializer longer than a tile can't be
    read again: from the first tile with a literal on, its object is built in the middle of `.data`'s free bytes
    (`wf_stream_init_part_cold`) and moved back in front of its literals at the end (`wf_stream_init_join_cold`), so
    that object and literals can each have about half of what `.data` has left, or the compile fails with
    `data section capacity exceeded`. Both put the literals at the same offsets: the object is identical at every tile
    target. A second reading changes no type, symbol or constant: `open_array_types.c`, which declares types inside such
    an initializer, gives the same object when its arrays have sizes and are read once. `open_array_gnu.c` has compound
    literals with a flexible array member, compared with gcc's build, since clang refuses them. The block-scope `static`
    objects in it name compound literals, which C17 6.7.9p4 forbids and gcc and clang refuse: that is wavefront's own
    extension, checked against values written in the fixture, and no conformance result.
  - `stream_self.c` ([#6178](https://github.com/buster14a/buster/issues/6178)): initializers longer than a tile that
    name their own object, which `wf_try_begin_stream_init_cold` now binds first, as `wf_lower_global_decl_slow` does
    (`wf_bind_before_init_cold`). Both also complete an earlier `extern T a[];` there: `sizeof a` in the initializer of
    `T a[8]` read 0.
    They name it by its symbol, since where it lies isn't known until it ends. `ss_replaced` replaces elements that
    hold addresses: `wf_add_data_reloc_cold` looks for an earlier relocation up to `data_reloc_max_off`, which since [#6179](https://github.com/buster14a/buster/issues/6179) is
    the current object's own maximum. A compound literal starts with none, and the object that names it gets its own
    back when the literal ends. Before, nearly every address in an array of literals searched the unit's whole table;
    `wf_driver --test` counts what is looked at (`wf_test_literal_relocs`).
  - `tiles.c`: literals of up to five pieces at every column, at every tile target from 16 to 80. A lexing
    round must not end inside a literal, and each object must equal the default target's. Its 64 `int loneN = 7 / 1;`
    lines hung the driver at 17 of those targets before #5312's fix (below).
  - `pp_tmpl.c`: C17 preprocessor bytecode template, redefinition invalidation (`pdep` dedup and `>272`
    overflow fallback), dynamic `__LINE__` pasting, Tag-7 SIMD burst, Tag-8 fast patching, hoisted
    object/function X-list streaming, hideset disjointness, `#exp` spacing, and `__COUNTER__` exactness,
    verified at every tile target from 16 to 80.
  - `two_phase.c`: two-phase tile lowering (`bdepth==0` `FILE_SCOPE` sweep then continuous `FUNC_BODY`
    sweep), C17 ordering flush guards (`#pragma pack`, forward struct completion, K&R prototypes, globals
    and weak functions), lazy `static inline` deferral (unused, direct, transitive, address-taken and
    recursive), minimal-width bitfield global stores, and 2D flat small-struct array initializers,
    verified at every tile target from 16 to 80.
  - `unity.c` includes `unity_a.c`, `unity_b.c` and `unity_c.c`, which makes it a unity unit. Its static
    functions are named directly, through a chain, by a table of function pointers, by address, before their
    definition and by each other; they take records, floating types and a variadic tail, keep a static local,
    exercise `INT64`/`FLOAT`/`STR`/`CHAR` payloads and 61/64-token tail boundaries in the unified packed
    deferred store (#5487), one lays out its own record under `#pragma pack`, and old-style definitions
    convert their promoted `float` parameters (#5882). The functions nothing names
    call a function that has no definition, so the link fails if one is emitted. Two more are marked `used`,
    on the definition and on a separate declaration, and the `values` suite looks for both in the object where `nm` is
    installed. Verified at every tile target from 16 to 80.
  - `lazy_member.c`, `memb_sat.c`, `unity_grow.c` ([#5487](https://github.com/buster14a/buster/issues/5487)): lazy
    per-struct `eng->members` indexing (`BUSTER_WF_STRUCT_MEMBERS_INDEXED`, `BUSTER_WF_MEMB_SMALL_LIMIT = 4`).
    `wf_member_insert` appends to `eng->struct_fields` and pre-warms `member_l1` (`64 KiB`) while deferring
    `512 KiB` `eng->members` hash probing until a `member_l1` miss on a complete struct with more than 4 fields
    (`wf_member_lookup_unindexed_cold`, scanning `<= 4`-field structs inline and setting
    `BUSTER_WF_STRUCT_MEMBERS_INDEXED` only after every field fits within 128 probes; any indexed miss or
    saturation falls back to `eng->struct_fields` via `wf_member_list_lookup_cold`). `lazy_member.c` exercises
    `<= 4` and `> 4` field structs across two waves of 4,992 filler struct fields forcing `member_l1` eviction,
    designated initializers (`wf_member_lookup_l2_fi`), anonymous struct/union flattening, and
    `__attribute__((packed))` with bit-fields (verified against clang at every tile target from 16 to 80);
    `memb_sat.c` saturates the 32,768-slot `eng->members` table with 42,000 struct fields (600 × 70) and checks
    offsets after `member_l1` eviction across pre-, boundary-, and post-saturation structs; `unity_grow.c` grows
    the packed deferred inline store across `wf_grow_inl_cold` (initial batch caps 4,096 dwords / 256 defs) and
    verifies batch == single-TU object parity and sanitizer cleanliness under ASan+UBSan+LSan and MSan.
  - `wide.c` (#5310): constant byte offsets at and past the signed 32-bit limit, from a literal subscript
    (pointer, stack array, global array, a pointer held in a frame slot or a global), pointer `+`/`-` a
    constant, `+=`/`-=`, and a member offset after a subscript. The final displacement is computed at full
    width; one that fits keeps its disp32 or imm32, and one that doesn't is formed with `movabs` and an add.
    A subscript also takes that form when `disp + stride` doesn't fit, so a member offset after it never
    carries the postfix loop's 32-bit `.` add past the limit and the hot loop needs no check.
    Element types stay below 512 MiB (type sizes are #5311). The functions form addresses that the harness
    prints as differences from an unmapped base; three loads and a store each use one page mapped where the
    wide displacement lands. The `san` gate also compiles every value fixture under ASan+UBSan.
  - `unwind.c` ([#5615](https://github.com/buster14a/buster/issues/5615)) with the C++ harness `unwind_main.cpp`:
    ordinary C frames carry `.eh_frame` CIEs/FDEs, so `throw` from a callback unwinds through the issue's
    middle/deep pair, a function saving all five callee-saved registers, a static function, a weak alias, a
    variadic frame and a hidden memory-return aggregate; `backtrace()` from a callback walks at least 8 frames
    through `deep`; this is call-site unwinding from a callback, not asynchronous unwinding. `readelf
    --debug-dump=frames` must parse every wavefront FDE without warnings.
  - `zero_fill.c` (#5315): local stack-slot zero-fill, including a 64 MiB zero-initialized local array (run on a
    72 MiB pthread stack after dirtying the stack), 512-byte `rep stosq` threshold boundaries (`503..520` B),
    partial and designated initializers, string-array and struct-array initializers, and deep expressions
    preserving live `wf_sreg[]` registers across large compound literals and GNU statement-expressions.
    Verified against clang and at every tile target from 16 to 80.
  - `agg_copy.c` (#5287): aggregate copies of 8 to 72 bytes at every copy site (assignment through pointers and
    locals, initializers, array elements, by-value arguments in registers and on the stack, returns, `__int128`,
    `long double`) and zeroing of 8 to 520 bytes (both sides of the 512-byte `rep stosq` crossover), with guard bytes around each destination.
  - `counter_if.c`: `__COUNTER__` read by `#if` and `#elif`
    ([#5317](https://github.com/buster14a/buster/issues/5317)), directly and through object-like and
    function-like macros, with text uses before, between and after; `#elif` after a false `#if`, in skipped
    `#if 0` and `#ifdef` groups and in a chain; two such conditionals in one function body; 300 declarations
    between a text use and the directive. Verified at every tile target from 16 to 80. The lexer evaluates a
    directive before the tile text lexed ahead of it is expanded, so a directive that reads the counter while
    such text waits undoes its read and stops the lex at its `#`, as `#define` does (`wf_pp_eval_if_cold`);
    an `#elif` found while skipping is evaluated when the next lex starts (`wf_lex_resume_elif_cold`).
  - `if_depth.c` ([#5374](https://github.com/buster14a/buster/issues/5374),
    [#5364](https://github.com/buster14a/buster/issues/5364)): `#if` conditions nested 63 to 5,000 deep
    (sums, bare parentheses, unary operators, `?:`, macros, a function-like macro the flat evaluator reads
    through `wf_ifx` before a 3,000-pair nest, a spliced line over 4,096 bytes, `#elif`, a function body), a
    short line and a 600-byte line whose macros expand to 2,047 tokens, and `__COUNTER__` in a line expanded
    twice. `wf_pp_eval_if_cold` evaluates a line of fewer than 512 bytes in its stack buffers, as before, and
    a longer one in buffers mapped a token per byte (`wf_pp_eval_if_long_cold`); its operator and value stacks
    are as long as its token buffers, so nesting never overflows them. An expansion that fills its buffer is
    expanded again, with `__COUNTER__` restored, into buffers as long as the expander's, 524,288 tokens
    (`wf_pp_eval_if_regrown_cold`); a line past that fails the compile with a diagnostic, which the `values` suite
    checks with a 540,000-token line.
  - `splice_skip.c` ([#5293](https://github.com/buster14a/buster/issues/5293)): in a skipped group a `#` is a
    directive only at the start of a logical line. A `#endif`, `#else`, `#elif` or `#if` that begins the
    physical line after a splice continues the line before it (a directive or code line, a `//` comment, a
    quote), unless only whitespace and comments precede it there (spaces, `/* c */`, `/* " */`, a block comment
    across lines). Its two includes of `splice_skip.h` check the same rule in include-guard detection. A CRLF copy
    (`splice_skip_crlf`, written by the `values` suite) runs too, and both at every tile target from 16 to 80. Joining
    splices inside tokens and directive names belong to `splice_token` ([#5312](https://github.com/buster14a/buster/issues/5312)).
    The skipped-group scan and the guard scan take the logical-line check only for a line-start `#` whose newline
    may be escaped (`wf_skip_hash_class` 2: a `\` or CR before it): `wf_skip_hash_after_splice_cold` lexes forward
    from where the group's last check stopped, with comment, quote and splice state, so a group's text is lexed
    about once there. The skipped-group scan makes that call between blocks, not inside its event loop, where a
    call kept the loop's state on the stack: on the 9700X `sqlite3.c`'s LEX stage retired 0.17 M more
    instructions with it inside, 0.03 M (0.18%) with it outside, for about 5,500 candidate `#`s in 2,600 groups.
  - `hide_chain.c` ([#5372](https://github.com/buster14a/buster/issues/5372)): macro chains up to 300 levels deep,
    object-like and function-like, with `##`, through arguments and in `#if`, each ending in the macro at its top or
    entered in its middle, which the hide set must still hold. Hide sets are runs of identifiers in `pp_hs_pool`
    with no size limit (63 before): a run under 255 is named by its start and length, a longer one by a two-word
    descriptor that descriptors grow down to from the pool's top (`wf_pp_hs_name`). A set that adds to a run ending
    at the pool's top extends it in place, so a nested expansion shares the hide set around it and a plain chain
    costs a word a level (`wf_pp_hs_union_add`). A union tests the smaller set against the larger 16 identifiers at
    a time and writes only what is missing (`wf_pp_hs_union_two`), with no 64-entry buffer to drop identifiers. A
    `)` token d levels deep in a macro argument still takes a copy of its d-identifier set, so the pool's 131,072
    words hold about 510 such levels; parentheses fail at 256 before that (#5373). On the 9700X, against
    `a00a9e09`, Lua's `lvm.c` retired 37 K fewer instructions (21.897 M to 21.860 M), Lua's batch 35 K fewer and
    `sqlite3.c` 0.9 K more; the gate corpora's objects are unchanged. Parenthesized chains stay below 256 nested
    parentheses, and `#if` chains use none.
  - `macro_nest.c` ([#5378](https://github.com/buster14a/buster/issues/5378)): function-like invocations nested in each
    other's arguments, 17 to 400 deep, through another macro, with two parameters and `__VA_ARGS__`, with
    self-referential function-like and object-like macros inside the nest, with `__COUNTER__` in the argument and in
    each level's body, and in `#if` lines 16 to 200 deep (true and false), which the same expander expands and which
    gave a wrong condition from 17 levels, silently. The Prosser expander needs a frame per argument being prescanned.
    Before, a 17th was copied unexpanded and its calls painted by the rescan. Now `wf_pp_expand_stream_cold` keeps its
    arguments and `__COUNTER__` in the engine (`pp_stream_args`) and runs the loop on 16 frames of its own stack
    (`wf_pp_expand_stream_local`, base's code but for one store on the path that needs a 17th: frame 0's count becomes
    `UINT32_MAX`); that result runs the expansion again from its start on 4,096 frames mapped on first use
    (`wf_pp_expand_stream_deep_cold`), with `__COUNTER__` given back. Every pending level keeps its argument in the
    expander's scratch, about 2 d² tokens at depth d, so `F(x) x + 1` nested 419 deep fills it (418 compiles): in the
    deep instance a full scratch or token stack fails with `macro expansion capacity exceeded` instead of compiling what
    is left, and the `values` suite checks that for a 600-deep nest that clang compiles. An expansion stream also fails with
    that diagnostic after `32 * pp_work_cap` token steps, so an exponential macro expansion stops before spending the
    fuzzer's timeout reaching the capacity; a main-tile expansion whose output fills its segment is refused with the
    same diagnostic rather than compiled truncated (#5468). Verified at every tile target from 16
    to 80.
  - `brace_depth.c` ([#5418](https://github.com/buster14a/buster/issues/5418)): compound statements nested 253
    deep inside function bodies, with and without a local a level, and unbraced `if`/`while`/`for` bodies at 252.
    `WfTile.brace_depth` is a byte, and the control stack keeps 255 as the target depth of an unbraced body, so a
    `{` at depth 255 read as that body (the program hung) and 256 wrapped to 0 (crashes, wrong code). The
    structure scans fold their `{` bytes into an unsigned maximum (one masked `vpmaxub` a 64-token word) and test it
    once a tile; a `{` holding 255 fails the compile with "braces nested 255 or more levels deep" and empties the
    tile so nothing lowers it. A closing delimiter with no matching opener is detected on that token and fails early
    with "unmatched closing '}'" or "unmatched closing ')'" instead of either nesting-limit diagnostic. If both a
    wrapped opener and an unmatched closer occur in one scan, the first fault in token order selects the diagnostic.
    The `values` suite requires the nesting diagnostic at 254 to 257, 300, 511, 512 and 1000 nested statements, where clang
    compiles and runs the unit, the unmatched-closer diagnostics for a lone `}` and `)`, and the first-fault ordering
    with later openers after an unmatched closer. The executed cost is one instruction a full word plus 1, 5 and 8 a
    scan call (11,054 on `sqlite3.c`, 3,145 on `shell.c`, 9,805 on Lua's 34 units).
  - `expr_depth.c` ([#5437](https://github.com/buster14a/buster/issues/5437)): conditional operators, GNU `?:`,
    nested `&&` and `||`, assignments and unary operators 63 deep, and casts 15 deep. `wf_eval_expr` packs its
    operator stack depth into 6 bits of `d_osp`; the binary push checked it, but the pushes of `?`, `?:`, `&&`, `||`,
    unary operators and casts did not, and a 16th pending cast was dropped. Past 63 the depth carried into the flags
    and the paren depth above it, and a `?:` chain of 968 terms spun forever. The value stack indexes the scratch
    registers (`wf_sreg`), which had 32 entries, so a `?:` or assignment chain of 33 terms already compiled to the
    wrong registers. Each push now fails the compile with `expression stack capacity exceeded` where the binary push
    does (`BUSTER_WF_EXPR_OSP_LIMIT`), as does a 16th cast, and `wf_sreg` has 128 entries, past the highest index
    that limit allows (71). The `values` suite requires that diagnostic, within 10 seconds, one past each limit and for
    968- and 2000-term `?:` chains, all of which clang compiles.
  - `expr_types.c` ([#6003](https://github.com/buster14a/buster/issues/6003)): the type of an expression that is not
    evaluated, for `sizeof`, `_Alignof`, `_Generic`, `__typeof__` and `__auto_type`. `wf_infer_expr_type_cold` keeps
    what is still to apply in an explicit stack of frames (`WfTypeFrame`): postfix and prefix operators, a binary
    operator's right side, `_Generic`'s associations (`wf_generic_pick_cold`, which the lowering and B1 use too), and
    the declarations of a statement expression, which it binds until the last statement's type is known. An expression
    that it cannot type, or one with too many operators for the stack, fails the compile; it is no longer an `int`.
  - `stmt_expr_return.c` and `stmt_expr_live.c` ([#6035](https://github.com/buster14a/buster/issues/6035)): a `return` in a
    statement expression, the second with values live around it.
    A `return` at the end of the text being lowered falls into the epilogue without a jump, which is right only for a
    whole body: `fn_return_jumps` makes it jump in a statement expression and in `main`, whose `return 0` follows.
  - `offsetof_index.c` ([#6109](https://github.com/buster14a/buster/issues/6109)): `__builtin_offsetof` with subscripts that
    vary, which `wf_lower_offsetof_cold` and `wf_sink_offsetof_cold` compute. They were 0, as every name was that the
    evaluator of integer constants couldn't fold. `wf_eval_const_expr_named_cold` returns the name that keeps a value from
    being a constant now, and its callers refuse it, `const` objects included. `wf_eval_array_bound_cold` lets it be in a
    function's arrays and in parameters.
  - `vla_scope.c`, `vla_types.c`, `vla_align.c` and `always_inline_scope.c`
    ([#5560](https://github.com/buster14a/buster/issues/5560)): arrays of variable length and variably modified types.
    - **Types.** An array type whose size is not a constant has its own `WfArrayInfo`, whose `elem_count` names the frame
      slot with the array's bytes (`wf_count_varies`). `sizeof` loads the slot, and a subscript, a step or a difference of
      pointers scales by it. The code that computes the slots is emitted where the program reaches the declarator: a
      declaration, a type name in `sizeof` or a cast, and a function's entry set `vm_eval` while the declarator is read.
      Any other reader gets `BUSTER_WF_VLA_UNKNOWN`, and a use that needs such a size fails the compile.
    - **Storage.** `wf_declare_vla_cold` lowers the stack pointer, aligned, and keeps the array's address in a slot, from
      which a name bound as `WF_SYM_VLA` loads it. The scope is an entry of `cleanups` without a function, so everything
      that ends a cleanup variable's scope gives the stack pointer back. A `return` doesn't: the epilogue needs no stack
      pointer.
    - **Parameters.** C17 6.9.1p10 has a definition's sizes computed on entry, side effects included. The list's tokens stay
      in the lazy token store, whose offset the function's flags carry (`BUSTER_WF_FN_VM_LIST_SHIFT`), and
      `wf_enter_vm_params_cold` reads them again with the parameters bound.
    - **C17** has every form, so `__STDC_NO_VLA__` (6.10.8.3) is not defined; the fixture fails to compile if it is. A
      `goto` or a `switch` that jumps into the scope of a variably modified declaration (6.8.6.1p1, 6.8.4.2p2) is
      diagnosed (`wf_check_jumps_into_cold`).
    - **Refused** are GNU C's and C23's uses: an array of variable length with `cleanup` or an initializer, a computed `goto`
      that may leave its scope and `typeof` of such an expression with a side effect; and more than 512 in scope at once,
      cleanup variables included.
    - `buster-wf-opt` lowers an array with one extent whose address, size and type nothing asks for, where nothing declares it
      again before the function returns, as a loop would, for its stack space goes back only then (`wf_b1_lowers_vla`). Any
      other function with a variably modified type takes `-O0`'s code.
    - An `always_inline` body's scopes are above `cleanup_base`, so that its blocks don't end its caller's: they ran the
      caller's cleanup functions early.
  - `omitted_init.c` ([#6101](https://github.com/buster14a/buster/issues/6101)): GNU C's `c ?: b` in floating and address
    initializers. Their evaluators, `wf_float_init_level_cold` and `wf_ac_expr_cold`, push the condition's value again as
    the middle operand. Both refuse an initializer with more than `BUSTER_WF_FLOAT_STACK` or `BUSTER_WF_AC_STACK` operands
    or operators waiting; an address too deep is not left to the integer evaluator, which reads a name as 0.
  - `edge_borrow.c` ([#6100](https://github.com/buster14a/buster/issues/6100)): loops with sixteen doubles and a vector, an
    `__int128` or a `long double` alive. Moves between spill slots on the back edge borrow a vector register, and
    `wf_b2_borrowed_width` saves all 16 bytes of it, whatever moves. It was saved at the width of the value that moves.
  - `declared_scope.c` ([#5601](https://github.com/buster14a/buster/issues/5601)): variables that only their declaration
    defines, which are one value in every block (`wf_opt_ssa_var_is_value`), but not where a `case` or a `goto` label
    enters their scope behind it. The program reads those only when they have a value, which the compiler can't see.
  - `homes_start.c` ([#5601](https://github.com/buster14a/buster/issues/5601)): loops over more variables than there are
    registers, which one block writes together: pairs from one constant, copies, and addresses of local arrays. The register
    that brings a constant to a home's spill slot must not be one that another home of the same block has just got. Also a
    `switch` on a constant, which finds no register free and has no spill slot either.
  - `pragma_in_body.c` ([#6124](https://github.com/buster14a/buster/issues/6124)): `#pragma STDC` and `#pragma pack` inside
    functions, one of them in a body that the optimizer leaves to `-O0`'s code. See [below](#pragmas-in-a-captured-body).
  - `case_conditional.c` ([#6079](https://github.com/buster14a/buster/issues/6079)): case labels with a `?:` in them. The
    value's reader decides where the label's `:` is, in both compilers: `wf_eval_const_expr_typed_cold` takes a `:` only
    for an open `?`. It also reads GNU C's `c ?: b`, and refuses an expression with more than `BUSTER_WF_CONST_STACK`
    operands or operators waiting.
  - `stmt_expr_goto.c` ([#6051](https://github.com/buster14a/buster/issues/6051)): a `goto` out of a statement expression
    with values live around it. Those are pushed, by the statement expression or by a call or compound literal that it is
    an operand of; `push_bytes` counts them, each statement expression being lowered has its extent and its count in a
    `WfStmtExprScope`, and the jump first pops down to the count at its label (`wf_goto_pop_cold`), a `return` to zero. A
    computed `goto` is refused when its function's labels are under different counts, which `buster-wf-opt` compiles.
    `wf_next_label_cold` finds the labels, for this and for the cleanups that a `goto` runs. A `break` or `continue` out of
    a statement expression to a loop or `switch` around it is refused by both drivers ("not in loop").
  - `stmt_expr_value.c` ([#6020](https://github.com/buster14a/buster/issues/6020)): a statement expression's value when
    its last statement holds a compound literal. `wf_stmt_end_cold` walks the block forward, for the lowering and for
    the typer: a `}` ends a statement only when its `{` opens a compound statement, which after a `)` takes an `if`,
    `while`, `for` or `switch`. It needs no type names, so a typedef declared in the block doesn't matter.
    `wf_stmt_kind_cold` then says, for both, whether the last statement has a value. The fixture asks for the types of
    such expressions as well as their values.
  - `always_inline.c` ([#5830](https://github.com/buster14a/buster/issues/5830)): calls of `always_inline` functions with
    parameters and results of every kind of type, alone, right of a live value and as an argument; names that the caller
    and the body share; arguments that the body changes or takes the address of; bodies that stay calls; and callers that
    are variadic, that realign their frame or that have 20 parameters. The suite also checks that an expanded function
    leaves no copy in the object. `always_inline_needed.c` is the same text with C17 inline definitions that have no external
    one, and `always_inline_c99.c` has more, with loops and early returns: they link only when every call is expanded.
  - `sizeof_operand.c` ([#5989](https://github.com/buster14a/buster/issues/5989)): the operand of `sizeof` and
    `_Alignof` is a whole unary expression, so `sizeof (a)[i]` is an element's size. One scan finds its end for the
    lowering, constant expressions and B1 (`wf_unary_expr_end_cold`): prefix operators, the casts after them, and a
    primary expression or compound literal with its postfix operators. The warm shortcuts for `sizeof (name)` and
    `sizeof (T)` take only operands that end at the `)`.
  - `index_first.c` ([#5982](https://github.com/buster14a/buster/issues/5982)): `E1[E2]` with the pointer in `E2`,
    `(i + 1)[p]`. The index is evaluated first, into the register the pointer path loads its base into, so a computed
    index goes through the addition `i + p` instead (`wf_emit_index_complex`). An index or base that a call left in
    `rax`, and the operands waiting to the left of the subscript, are kept across a call between the brackets. The
    expression typer finds the type of `E2` when `E1` is no pointer.
  - `const_ptr.c` ([#5590](https://github.com/buster14a/buster/issues/5590)): `->`, `[]`, `*` and `&` on constant
    pointers. One that fits a signed 32-bit immediate has no register: `wf_expr_postfix_rare_cold` and
    `wf_emit_index_complex` load it before they add an offset. Reads, writes, compound assignments, nested members,
    member arrays and bit-fields go to pages mapped at a 32-bit address, one with bit 31 set and a 64-bit one, and
    offsets are checked against `offsetof`.
  - `const_ptr_addr.c` (#5590): `&((T*)N)->m` and `&((T*)N)[i]` for constants `N` that point at no object, 0 among them,
    as a hand-written `offsetof` has. **This is a compatibility contract, not defined C**: the address is `N` plus the
    offset, modulo 2^64, as clang and gcc give it. The unit dereferences none.
  - `assign_operand.c` ([#5751](https://github.com/buster14a/buster/issues/5751)): an assignment, compound assignment,
    `++` or `--` as an operand, `1 + (d += 2)`. When the target's address is in the result's register, the value is made
    in `r11`, so code that runs until the store keeps out of `r11`: a conversion from or to `float` or `double`, the 1.0
    of a step and the load of a bit-field write no general register but their destination, and the conversions of an
    `__int128` save what they use. `r11` is no place to wait: a left operand in it moves to its slot's register before
    the right one is evaluated (`BUSTER_WF_PUSH_MOVE_REGS`). `deep_operand.c` has more operands waiting.
  - `compound_wide.c` ([#6060](https://github.com/buster14a/buster/issues/6060)): `a op= b` with `b` wider than `a`. The
    operation has the common type of both (C17 6.5.16.2p3), but its result's low bits are all an integer object keeps, and
    `+`, `-`, `*`, `&`, `|` and `^` take those from the operands' low bits, so they stay at the object's width. `/=` and `%=`
    don't: by an `__int128` they are done in 128 bits (`wf_cassign_needs_i128`). A `_Bool` object keeps whether the whole
    result is nonzero, so its operation is as wide as `b`.
  - `deep_operand.c` ([#5852](https://github.com/buster14a/buster/issues/5852)): the same operands, and shifts, divisions,
    subscripts, structs, vectors and `__int128` values, with 0 to 12 others waiting to their left. The rule: a register that
    holds a live operand, or the address of a pending assignment target, is written only by its owner, and no value waits in
    `r11`. The value stack's slots from 5 on have `rdx`, `rcx` and `rax`, which shifts, divisions and conversions write, so
    there everything waits in the frame: values by `wf_spill_vtop_cold`, the address of an assignment's target or of a
    struct operand as a `BUSTER_WF_VAL_ADDR_WAITS` value, which only cold code reads. An operator down there runs in
    `rsi` and `rdi`, saved around it (`wf_expr_deep_binop_cold`), as it would at slot 3; `wf_eval_expr` has no code for this.
  - `ternary_wide.c` ([#6181](https://github.com/buster14a/buster/issues/6181)): `c ? a : b` with an `__int128` arm and
    another arithmetic arm. Both arms take their common type (C17 6.5.15p5): with a `float` or `double` arm the result
    is a floating value in a register, not an address like other results with a 16-byte arm (`wf_tern_reduce_i128_fp_cold`),
    and with an `unsigned __int128` arm it is unsigned.
  - `str_subscript.c` (#5343): a subscript of a string literal by an integer constant in a constant
    expression, `"7"[0]`, which clang and gcc fold though C17 6.6 does not require it. Narrow, `L`, `u`, `U`
    and `u8` literals, stringized macro arguments, adjacent pieces and the terminating NUL fold to the element's
    value in static initializers, enumerators, case labels and array sizes (`wf_eval_str_subscript_cold`).
    The `values` suite also compiles one-line units that must fail with a diagnostic: an index outside the array and a
    string literal inside the index.
    The element folds however it is written ([#5979](https://github.com/buster14a/buster/issues/5979)): `("ab")[1]`,
    `1["ab"]` and `*"ab"` in all of these. A static initializer also folds `*("ab" + 1)` and a string literal inside
    the index: the address evaluator puts the literal in `.rodata`, reads the element there, and takes the literal
    back if the value is no address in it (`wf_ac_rvalue_cold`, `wf_ac_drop_strings_cold`).
    A floating initializer never stores 0 for an operand it can't evaluate: the value keeps the reason
    (`WfFloatVal.bad`), which fails the unit unless C leaves the operand unevaluated (`1 ? 2.0 : x`). An operand
    that is not evaluated keeps its type, which can be the whole expression's: `1 ? 16777217 : f` is 16777216 when
    `f` is a `float`. An integer initializer must be read whole, and so must an enumerator's value begin with
    something the evaluator reads (`BUSTER_WF_CONST_CLS_NONE`). So `(int){3}`, `__builtin_nanf("")` and the value of
    a `const` object, which clang and gcc fold there, are refused, not 0.
  - `generic_const.c` ([#6052](https://github.com/buster14a/buster/issues/6052)): `_Generic` in constant expressions:
    static assertions, enumerators, array sizes, bit-field widths, case labels, alignments, designators and static
    initializers. `wf_generic_const_pick_cold` finds the association; the integer and address evaluators then read its
    tokens as if they stood in parentheses in the selection's place, up to 16 selections deep (`WfGenericFrame`), and
    the floating one as a group. Unlike an expression that is evaluated at run time, a selection that no association
    matches is refused, and so is one whose result names an object, not 0. B1 takes an array for one of variable
    length only when the association picked isn't constant, whatever the controlling expression names.
  - `long_string.c` ([#5606](https://github.com/buster14a/buster/issues/5606)): character arrays initialized
    from more than 4,096 characters of string literal (one literal, adjacent pieces, escapes, a `\u` sequence
    cut by the array's end, `L`), unsized, larger and shorter, at file scope, as locals and as struct members.
    An unsized array takes its length from `wf_adj_str_len_cold`, which counts the whole literal; a piece
    longer than the room left keeps the bytes that fit; a local array decodes the smaller of its literal and
    itself, and more than 4 KiB of that in the free tail of `.rodata`, cleared again afterwards
    (`wf_emit_local_str_init_cold`). Two 9 MiB automatic arrays, larger than the whole `.rodata` buffer, hold
    a short and a 5,000-character literal, on a 32 MiB thread stack.
  - `paren_str.c` ([#5892](https://github.com/buster14a/buster/issues/5892)): character arrays initialized from a
    string literal in parentheses, `("ab")` or `(("a" "b"))`, which clang and gcc take as the literal though C17
    6.7.9p14 names only the bare one. Every place that sizes, counts or stores such an array finds the literal with
    `wf_init_str_pos`: the first piece when the parentheses hold only the literal and are the whole initializer, else
    the token it was given, so `("ab")[1]` stays an expression. The literal must fit the element type
    (`wf_init_str_fits_cold`): outside braces another type is refused, and in braces the literal is left to the
    element, whose own rules apply. A bare literal's element type is not checked yet. A member takes a literal whole
    only if its elements are characters (`wf_init_str_elem_size`); rows of 1, 2 or 4 bytes each take one by brace
    elision. The `values` suite also requires the same object with and without the parentheses at file scope. Function bodies
    may differ in frame size alone, which follows the body's token count.
  - `string_value.c`: where a string literal does and does not stand for the whole array. An array type of unknown
    size that reaches the declaration whole, from a later declarator of a list or a typedef, takes its count from the
    literal as `b[]` does ([#5938](https://github.com/buster14a/buster/issues/5938)). Inside braces a literal
    initializes a character array only if it is the whole value (`wf_init_whole_str_cold`); `"abc"[2]` is a character,
    which brace elision gives to the first element ([#5939](https://github.com/buster14a/buster/issues/5939)).
  - `ucn.c` ([#5345](https://github.com/buster14a/buster/issues/5345)): string literal escapes and prefixes. A
    `\u`/`\U` escape is its code point's UTF-8 in a narrow or `u8` literal (`wf_unescape_str_cold`); a wide
    literal is decoded from its source straight to code units (`wf_unescape_wide_cold`): a source character or
    UCN gives its code point (a surrogate pair above U+FFFF in `u"..."`), a `\x` or octal escape one whole unit.
    `wf_unescape_adj_str_cold` writes a literal's elements at the widest piece's width (`wf_str_adj_width`), so
    `char16_t`, `char32_t` and `wchar_t` arrays (static, thread-local, local, members, rows, sized and unsized),
    `.rodata` pointers (aligned to the unit, `wf_emit_wide_str_cold`), `sizeof` and folded subscripts all take
    the same units. Adjacent pieces with two encoding prefixes and a `\x` too wide for its unit fail with a
    diagnostic, as clang refuses them; the `values` suite compiles one-line units for both. Character constants are
    decoded by the lexer's `wf_scan_char`, not here ([#5419](https://github.com/buster14a/buster/issues/5419)).
  - `char_const.c` ([#5419](https://github.com/buster14a/buster/issues/5419)): character constants in
    expressions, case labels, static initializers, enumerators, macro bodies and `#if`, LF and CRLF. A `\x` or octal
    escape is one code unit of the prefix's width, `\u`, `\U` and a UTF-8 source character their code point, a plain
    constant of one character a signed `char` and of more its last four bytes; `u'…'` is an `unsigned short`
    (`WF_TOK_INT64`), `U'…'` an `unsigned int` and `L'…'` an `int`. `wf_scan_char` reads one character, a simple
    escape and a short `\x` or octal escape below 0x80 inline; the rest go to `wf_char_const_cold`, which reads the
    prefix back from the source, and a prefixed constant is decoded again where its prefix token is dropped
    (`wf_lex_char_after_ident_cold`, and the preprocessor's prefixed branches). A constant whose prefix ends a tile
    goes to the next tile with it (`wf_lex_tile_end_prefix_cold`, #5452). An `INT` token's value stays below 2^31 (`#if` and 8-byte array
    elements read it zero-extended), so a negative one, `'\377'`, is an `int` `WF_TOK_INT64`. The `values` suite also
    compiles one-line units clang refuses, which must fail with a diagnostic (an escape or character too large for
    its type, a bad universal character name, several characters in a prefixed constant, `u8'\x61'` before C23),
    and unused macro bodies holding them, which compile. An empty constant, `'''` (a quote between quotes), a raw
    newline between quotes, or a constant cut short at a newline or the end fails with a diagnostic in code, macro
    bodies and `#if`, while an unused macro body or skipped group keeps it; the 3-byte path's `wf_char3_mid_lut`
    sends those shapes to the rare path. Verified against clang and at every tile target from 16 to 80. A closed
    constant that clang refuses fails only where it survives macro expansion or stands in a `#if`
    ([below](#preprocessing-tokens-by-macro-place-5895)).
  - `char_residual.c` ([#5451](https://github.com/buster14a/buster/issues/5451)): `u'a'` and `U'a'` in expressions,
    `sizeof`, `_Generic`, case labels, static initializers, enumerators and `#if`. The lexer's 3-byte path
    (`wf_lex_tile_core`) takes one byte between quotes only when the quote follows no word character, so a prefixed
    constant (and `u8'a'`, refused before C23) goes to the rare path, which decodes it with its prefix; and only a
    byte below 0x80 other than a backslash, so a lone byte above 0x7f, which is not UTF-8, is read by `wf_scan_char`
    as a signed char (a raw 0xE9 byte between quotes is -23, an `int` `WF_TOK_INT64`) and is refused in a prefixed
    constant. The `values` suite writes `char_raw.c`, whose constants hold such bytes, and compares its values with clang's;
    it also compiles `u8'a'` and `u`, `U` and `L` constants holding one such byte, which must fail. Verified against
    clang and at every tile target from 16 to 80. `wf_lex_tile_core` retires fewer instructions than before (the
    3-byte path no longer looks for a prefix), and the objects of SQLite and Lua are unchanged. A negative constant in
    a macro body (`#define N '\377'`) stays an `INT` token whose value is a negative int, so the readers that widen an
    `INT` to 64 bits sign-extend it: the 8-byte flat array path (`wf_init_flat_int_array_avx512`, packed and not),
    `wf_ifx_from_pp`, `wf_pp_eval_if_stacks` and the `- INT` and `(INT)` bodies' `HAS_INT` value. The fixture holds
    such bodies of one token and more in `long`, `unsigned long` and `long long` arrays, packed runs among them, and
    in `#if`.
  - `splice_token.c`: backslash-newline splices inside tokens, comment openers and directive names, which C17's
    phase 2 joins (#5312, #5308): #5312's table, chained splices, character constants and literal
    prefixes, pp-numbers, `<<=` `...` `##`, `/\⏎/` and `/\⏎*`, a multi-line `#define`, a function-like macro's
    name cut before `(`, `#if`/`#ifdef`/`#elif`/`#undef` lines, spliced `#endif`/`#else`/`#elif` in skipped
    groups, comments between `#` and a directive name (active and skipped, including one across lines and one
    around a spliced name), splices between tokens and in strings, `__LINE__` on and after each kind, and 64 records
    of each of four kinds whose splices reach every lane of a 64-byte block. The `values` suite also builds
    `splice_token_crlf`, a CRLF copy it writes, with the same harness; both run at every tile target from 16 to 80.
    Its `splice_5308` cases compile with the wavefront driver, clang and gcc and compare exit status and global symbol
    sets (#5308).
  - `splice_comment.c` ([#5968](https://github.com/buster14a/buster/issues/5968),
    [#5969](https://github.com/buster14a/buster/issues/5969), [#5970](https://github.com/buster14a/buster/issues/5970)): splices in
    comment ends and openers, before a `#define`'s name and in pragmas, also as CRLF, both at every tile target from 16 to
    80. The suite's sweep puts each behind 0 to 139 bytes, over the edges of a 64-byte block.
  - `splice_escape.c` ([#5775](https://github.com/buster14a/buster/issues/5775)): a splice inside an escape, behind its
    backslash (`"a\\⏎b"` is `"a\b"`) or between its digits, in plain and prefixed strings, character constants, macro
    bodies, arguments and stringizing, `#if`, `#line`, `#pragma` and skipped groups, with 0 to 70 bytes before it, so
    that it falls on both sides of a 64-byte block edge. The `values` suite runs it as LF and as CRLF, and at every tile target
    from 16 to 80. Its `splice_5308` cases `escape_*` hold the `#define` that dropped the rest of its file with exit 0
    and the strings that must be refused (`"p\\⏎\"q"`).
  - `splice_stringize.c` ([#5893](https://github.com/buster14a/buster/issues/5893)): splices in the operand of `#`:
    inside plain and prefixed strings (0 to 70 bytes before the splice, both sides of a 64-byte block edge), and beside
    punctuators, identifiers, numbers, character constants, comments and stray bytes, with and without white space,
    through nested and variadic macros, and brackets and digraphs of a spliced macro body. The `values` suite runs it as LF and
    as CRLF, and at every tile target from 16 to 80.
  - `counter_args.c` ([#5332](https://github.com/buster14a/buster/issues/5332)): `__COUNTER__` in macro
    arguments, directly and through macros, in nested calls, through `#`, `##` and `__VA_ARGS__`, with more than
    two arguments and with a parameter used twice. Each expansion takes the next value once: a SoA attempt that
    gives up returns the values it took before the call is expanded again (`wf_pp_phase2_slow_stop_cold`), and
    the Prosser expander prescans an argument once however many times its parameter is used
    (`WfPpExpFrame.pre_done`). Verified at every tile target from 16 to 80.
  - `t1l_pp.c` ([#5322](https://github.com/buster14a/buster/issues/5322)): `25–56 B` preprocessor-interned
    identifiers via `##` token pastes (64 distinct identifiers spanning lengths 25–56), `#define`/`#ifdef`/
    `#ifndef`/`#undef`/redefine directives, a 40-byte include guard (`t1l_pp_guard.h`), dynamic `__LINE__`
    macro eviction, within-batch repeat patterns (1-, 4-, 8-, and 12-period), and `>56 B` identifiers.
    Verified at every tile target from 16 to 80; under ASan, `eng->t1_long` carries a poisoned trailing guard
    region so any out-of-bounds `T1L` access fails immediately.
  - `elide.c` ([#5375](https://github.com/buster14a/buster/issues/5375)): values that leave out struct elements'
    braces, in globals, locals and static locals, from separate tokens and from the lexer's packed byte runs, and GNU
    empty structs given their braces, alone and as members; verified at every tile target from 16 to 80.
    `ev_unsized_locals` prints the size and bytes of local unsized arrays of aggregates
    ([#5376](https://github.com/buster14a/buster/issues/5376)): partial final elements, packed runs, nested braces among
    elided values, designators moving the index back and forward, multidimensional arrays, strings for `char` members,
    values of the element's struct type and unions. Such a local is sized before its stores by
    `wf_count_init_elems_cold`, a dry run of the initializer walk's frames that emits nothing (globals and static locals
    are sized from the walk's written bytes); scalar elements keep `wf_count_brace_elems_cold`'s count.
    `ev_designators` prints the size and bytes of globals and sized locals with designators after elided values: a
    designator ends the frames brace elision opened inside the innermost brace (C17 6.7.9p17), and the values after a
    chained designator (`[2].width = 1, 2`) go on inside the member it chose, in `wf_init_local_mem_cold` and
    `wf_init_global_step_cold`.
    `elide_refuse.c` holds nine forms that give a struct with no named member values without its braces (global, local,
    static local, nested, an unnamed bit-field, a designator, an undeclared member type as in compiling the unity
    fragment `assembler.c` alone, and packed runs, global and local); each must be refused within 10 s with clang's
    `initializer for aggregate with no elements requires explicit braces`. Such a struct's frame took no token, and
    the enclosing array opened it again without end; `wf_elided_frame_ok_cold` now refuses it where brace elision opens
    a frame (`wf_init_global_step_cold`, `wf_init_global_raw_bytes_cold` and `wf_init_local_mem_cold`'s two sites). The `san` gate compiles `elide.c` under ASan+UBSan.
  - `cl_elide.c` ([#5421](https://github.com/buster14a/buster/issues/5421)): unsized array compound literals of
    aggregates under brace elision, in functions and at file scope: `sizeof` of the literal and the bytes of the
    literal, with partial final elements, nested braces, designators, 2-D and 3-D scalar arrays and a struct declared
    in the type name. Their element count follows the element type as a declared unsized array's does:
    `wf_expr_compound_lit_cold` (a literal's storage in a function), `wf_eval_global_scalar_cold` (at file scope) and
    `wf_unsized_lit_bytes_cold` (`sizeof`, from `wf_infer_expr_type_cold`) call `wf_count_init_elems_cold` for an array
    or struct element type. Scalar elements keep their top-level count unless the initializer has a `[` at its top
    level; then `wf_count_scalar_lit_elems_cold` counts it as a declared array's (`wf_count_brace_elems_cold`), so
    designators that move the index back and forward size the literal as clang does. Verified at every tile target
    from 16 to 80 and under ASan+UBSan in `san`.
  - `scalar_excess.c` ([#5422](https://github.com/buster14a/buster/issues/5422)): braced scalars holding two and three
    values (`{2, 3}` for an `int`), which C17 6.7.9p2 forbids and clang accepts with `excess elements in scalar
    initializer`: it keeps the first value, discards the rest and goes on with the next subobject. Globals, static
    locals and locals, in 1-D and 2-D arrays, struct members, bit-fields, unsized arrays, among elided braces and
    designators, with nested braces, strings, floating values, expressions and packed runs among the discarded values.
    `wf_init_global_step_cold` and `wf_init_local_mem_cold` used to put the second value in the next scalar and let the
    scalar's `}` end the enclosing object, dropping every later value; `wf_init_scalar_excess_end_cold` now moves the
    walk to the scalar's closing brace. Wavefront prints no warning. Verified at every tile target from 16 to 80 and
    under ASan+UBSan in `san`.
  - `static_linkage.c` ([#5394](https://github.com/buster14a/buster/issues/5394)): ISO C17 §6.2.2 ¶4–5 internal-linkage
    inheritance (`STB_LOCAL`) from prior file-scope `static` and `static inline` function prototypes onto subsequent
    non-`static`, `extern`, `inline`, K&R, `ret_fnptr`, and `used` declarations/definitions, plus unreferenced
    `static inline` deferral, `gnu_inline` external-linkage preservation, file-scope `static`+`extern` object
    initializers, and multi-TU link, warm-engine, header-replay, and preamble-pool isolation (`static_linkage_hdr.h`).
    Verified against clang values and `nm` bindings, at every tile target from 16 to 80, and under ASan+UBSan in `san`.
  - `inline_linkage_a.c`, `inline_linkage_b.c`, `inline_linkage_c.c`, `inline_linkage_d.c` and `inline_linkage_main.c`
    with `inline_linkage.h` ([#5605](https://github.com/buster14a/buster/issues/5605)): ordinary C99 §6.7.4p7
    multi-TU linkage. A pure `inline` definition emits no external definition and its calls, address-taken uses and
    symbols stay undefined global references resolved by another unit; `extern inline`, a plain file-scope
    declaration and an inline definition after either provide the external definition. A `WfBind` bit records that a
    file-scope external declaration was not `inline` without `extern`; pure C99 inline definitions are kept in
    `WfDeferredInline` with `BUSTER_WF_INL_C99_ONLY` and skipped unless that bit is set, while GNU inline keeps its
    mode. The `values` suite compares values and `nm` bindings with clang, cold/batch/reverse-order/no-preamble-pool objects,
    `--wf-opt -O2` cold and batch objects and symbols, cross-linked callers and providers, every tile target from 16
    to 80, and that linking without an external definition fails like clang. Verified under ASan+UBSan in `san`.
  - `always_linkage_a.c`, `always_linkage_b.c` and `always_linkage_main.c` with `always_linkage.h`
    ([#6080](https://github.com/buster14a/buster/issues/6080)): the same for `always_inline` C17 inline definitions, over two
    units whose bodies differ. A direct call has its own unit's body and needs no external definition, an address is the
    external definition's, and a later `extern` declaration makes one. Objects of clang, `buster-wf-cc` and
    `buster-wf-opt -O2` are linked in all nine pairings, their symbols are compared, and every tile target gives the same.
  - `call_conversion.c` ([#5586](https://github.com/buster14a/buster/issues/5586)): ordinary calls through function
    pointers convert every argument to the pointed-to function's parameter types, in variables, struct members,
    array elements, callback parameters, typedefs, dereferences and `&` of a function, including variadic,
    struct-returning, `long double` and more-than-six-parameter calls. Function pointer types carry an `arr_info`
    descriptor (`BUSTER_WF_FN_TYPE_MARK`) with their return type and interned `WfFnSig`; declarator parsers register
    the parameter list, `wf_emit_call_full_cold` reads the signature and return type from the descriptor, and
    `wf_ty_deref_ext` resolves the descriptor's return type. Verified against clang and at every tile target from
    16 to 80.
  - `fn_typedef.c` ([#5598](https://github.com/buster14a/buster/issues/5598)): a function typedef (`typedef int
    F(int);`) names a function type, the direct function pointer word without its pointer level
    (`wf_ty_is_fn_type`: `STRUCT` and `VOID` with no `ptr_depth`), so `wf_ty_ptr` makes `F*` exactly `int (*)(int)`:
    `*p` on it is a function designator, as for a spelled pointer, in tables, members and `**p`. A parameter `F f`
    is adjusted to the pointer (`wf_ty_adjust_param`); the type's size is 1 and its alignment 4, as clang gives them
    (`wf_sizeof_struct_cold`). `F f;` declares a function
    ([#5740](https://github.com/buster14a/buster/issues/5740)). `__typeof__(f)` and the type name `int(int)` give the same
    type ([#6042](https://github.com/buster14a/buster/issues/6042)). Verified against clang and at every tile target from
    16 to 80.
  - `narrow_call_callee.c`, `narrow_call_caller.c` ([#5557](https://github.com/buster14a/buster/issues/5557),
    [#5669](https://github.com/buster14a/buster/issues/5669)): who converts `_Bool`, `char` and `short` values at a
    call, under C17 6.5.2.2p7 and the SysV x86-64 ABI as clang and gcc implement it.
    - **Arguments, the caller.** It converts the argument to the parameter's type and extends it to 32 bits, by sign
      for a signed type and by zero otherwise; a `_Bool` is 0 or 1 in all 32 bits. clang's optimized callees read
      `edi` whole (`mov %edi,%eax` for `int f(unsigned char c) { return c; }`); gcc's extend again. The same holds in a
      stack slot, through a pointer with a prototype, and for the named parameters of a variadic function. An
      argument without a parameter type (after `...`, or with no prototype) takes the default promotions.
    - **Results, the caller.** A result is valid in `al` or `ax` alone, and a `_Bool` is 0 or 1 in `al`; the rest of
      `eax` is whatever the callee left (`lea 0x11(%rdi),%eax` from clang and gcc at `-O2`). The caller extends it by
      the result's type before any use.
    - **The callee** relies on neither: it reads its parameter's low byte or word on entry and converts at `return`
      (#5556), so its objects also work with a caller that leaves the upper bits alone.
    Every call path converts, and only the calls that need it pay ([#5747](https://github.com/buster14a/buster/issues/5747)).
    A function with a `_Bool`, `char` or `short` result, or a `char` or `short` parameter among the first six, carries
    `BUSTER_WF_FUNC_NARROW_BIT` (bit 55, free when bit 32 is clear: with bit 32 it is the variadic `GP_VAR` mark) and
    the parameters in bits 58..63 (`wf_bind_fn_narrow_mask`). `wf_eval_direct_call_hot` tests that bit with bit 32 and
    otherwise has no conversion code: the call body (`wf_direct_call_body`) and `wf_eval_call_1nl_body` are one
    implementation each, instantiated with a constant `narrow` flag, false in the hot path and true in
    `wf_eval_direct_call_narrow_cold` and `wf_eval_call_1nl_narrow_cold`. There `wf_call_arg_load_narrow_cold` loads
    each such argument converted in one mop where it can: a constant as its converted value, an lvalue of the
    parameter's size by a load with the parameter's extension, a register-held local of the parameter's size and
    signedness by a move (every write to such a local narrows it, and the hot assignment paths refuse those targets),
    any other register value by one `movzx`/`movsx`. Any other lvalue is read at its own width and then converted:
    the lvalue does not say whether it is volatile, and `narrow_width.c` checks that no such argument reads a volatile
    or `_Atomic` object narrower than it is. A narrow result is extended from `al` or `ax` into the destination in place
    of the `mov` (`wf_emit_call_ret_narrow_cold`, in `wf_eval_call_reg_warm` and `wf_emit_call_full_cold` too, which
    convert by the signature). `_Bool` parameters and a narrow parameter passed on the stack still mark the function
    for the full paths. Converting on the hot path for every call cost `sqlite3.c` 0.87 instructions per body token;
    sending every narrow-signature call through the full paths cost about 1% of each gated corpus's compile time. The
    definition's prologue, which narrows such parameters already, is unchanged. Each file is built by wavefront, clang `-O0`/`-O2` and gcc `-O0`/`-O2`, and all 25
    pairings of a callee build with a caller build, linked with clang's `narrow_call_main.c`, must print what clang
    `-O0` with clang `-O0` prints (9 pairings without gcc); the callee file calls back into the caller file, so each
    is on both sides. Both are checked at every tile target from 16 to 80 and compiled under ASan+UBSan in `san`.
    A function first declared at block scope keeps its parameter types (`wf_bind_block_proto_cold` parses the list
    where it stands, so the block's typedefs resolve, and binds it as a file-scope prototype is bound), so its calls
    convert as well; before, the list was skipped and the arguments were promoted as for an unprototyped call.
  - `kr_call.c` ([#5614](https://github.com/buster14a/buster/issues/5614)): ordinary calls before old-style (K&R)
    definitions in the same unit apply the default argument promotions and pass double/int/long arguments as their
    declared types. A K&R definition parses its parameter list before flushing queued functions; its parameter ids
    and types now live in `eng->def_param_ids`/`def_param_types`, not the prototype-materialization scratch that a
    flush reuses. Every declared `float` parameter converts its incoming promoted `double` at entry, from an SSE
    register or from the stack past the eighth FP argument. Verified against clang and at every tile target from 16
    to 80. A definition lowered later than it is parsed keeps that conversion
    ([#5882](https://github.com/buster14a/buster/issues/5882)): the optimizing path's captured functions carry
    `kr_float_mask` in `WfOptFnDesc`, a unity unit's deferred `static` functions carry `BUSTER_WF_INL_KR_FLOAT`, and
    the B1 builder types every parameter of an old-style definition at its promoted type (`BUSTER_WF_OPT_FN_OLD_STYLE`:
    `f64` for `float`, `i32` for `char`, `short` and `_Bool`,
    [#5926](https://github.com/buster14a/buster/issues/5926)) and converts it at entry (`wf_opt_b1_test`'s
    `kr_float_params` and `kr_narrow_params`). `wf_gates`'
    `self` gate also builds `kr_call.c`, both `kr_declarator` files and `unity.c` with `buster-wf-opt --wf-opt` at
    `-O0` and `-O2`; every pairing of those objects with clang's must print what clang's objects print.
  - `kr_declarator_callee.c`, `kr_declarator_caller.c` ([#5859](https://github.com/buster14a/buster/issues/5859)):
    old-style definitions whose parameters have full declarators. `wf_parse_kr_params_cold` reads each one with
    `wf_parse_decl_item_cold`, the file-scope declarator reader, asking it for parameter array extents (`[static 2]`,
    `[n]`, `[const 3]`), and adjusts arrays and functions to pointers; before, it read stars and a name alone, so
    `int (*fp)(int)` stayed an `int`. `wf_find_tile_safe_limit_cold` passes over the declarators' parentheses when it
    looks for the definition a `;` belongs to, so a tile never ends inside the declaration list. A malformed declaration in the list fails the compile. Rows: pointers to
    functions (prototyped, unprototyped, variadic) and to arrays, arrays of function pointers, function and array
    parameters and their typedefs, lists of declarators, an order other than the identifier list's, promoted `char`,
    `short` and `float` parameters, and calls past six integer and eight floating arguments, made without a prototype.
    All 25 pairings of a callee build with a caller build (wavefront, clang `-O0`/`-O2`, gcc `-O0`/`-O2`; 9 without
    gcc), linked with clang's `kr_declarator_main.c`, must print what clang `-O0` with clang `-O0` prints. Both files
    are checked at every tile target from 16 to 80 and compiled under ASan+UBSan in `san`. Beside them, six malformed
    lists that clang refuses must fail with their diagnostic and no object, two valid lists must compile, and a list
    of 60 function pointers (about 720 tokens) must give the same object at tile targets from 100 to 900.
  - `proto_declarator_callee.c`, `proto_declarator_caller.c`
    ([#5880](https://github.com/buster14a/buster/issues/5880), [#5881](https://github.com/buster14a/buster/issues/5881)):
    prototyped definitions whose parameters have full declarators. `wf_parse_fn_params_cold`'s fast path reads a type,
    stars and a name; `wf_parse_fn_param_slow_cold` reads every other parameter with `wf_parse_decl_item_cold` in
    `WF_DECL_MODE_PROTOTYPE_PARAM`, which also takes abstract declarators, and adjusts arrays and functions to
    pointers. Before, it read `(*name` and passed over the rest, so `int (*t[])(int)` and `int (*p)` became pointers to
    functions, and `int g(int)` or `int (k)` lost the parser's place and the definition was missing from the object with
    exit 0. A `(` where the name may stand opens a parameter list when `)`, `...` or a type follows it, a typedef name
    included (`int (T)` takes a `T`, C17 6.7.6.3p11). The same reader serves parameter lists of function pointers,
    members and block-scope prototypes.
    A list that can't be read (no known type, a malformed declarator, an array of functions, a function returning an
    array or a function, a trailing comma, `...` before the end) and anything but a body, `,` or `;` after a function
    declarator fail the compile. A prototype nothing names, and a static inline function nothing calls, keep their
    lists unread, so theirs are not diagnosed.
    The fixture is paired, checked at every tile target and compiled in `san` as `kr_declarator`'s is. Beside it, 23
    lists that clang refuses must fail with their diagnostic and no object, and four valid ones must define `f`.
    Extents that are not constant (`int (*p)[n]`) are read too
    ([#5560](https://github.com/buster14a/buster/issues/5560)).
  - `fn_typedef_decl.c` ([#5740](https://github.com/buster14a/buster/issues/5740)): a plain declarator through a
    function typedef (`typedef unsigned char F(int); F f;`, `extern F f;`, `static F g, h;`, `typedef F G; G g;`)
    declares a function with no storage, at file and block scope, with the signature the typedef's function type
    names (#5598's descriptor: return type and parameter types resolved where the typedef was declared, read by
    `wf_fn_typedef_sig_cold`), so a block that shadows a typedef the parameter list names does not change it.
    `wf_lower_tile`'s fast path and the body's statement dispatcher leave `F name` to the slow and cold declaration
    paths, whatever the binding's upper half (#5571's alignment) holds: `wf_lower_fn_typedef_decls_cold` and
    `wf_lower_local_decl_loop_cold` bind each plain declarator through `wf_bind_func_sig_cold`, as a
    spelled-out prototype is bound. `F *p` keeps its paths and objects. Covers narrow, floating, `_Bool`, struct, variadic, unprototyped and `(void)` lists, lists with an `F*`
    object after the functions, attributes, `asm` labels, an aligned function typedef, `(*f)(x)`, a block declaration
    hiding a local object, shadowed parameter typedefs, and a typedef'd struct with an `F*` member (still a struct).
    Verified against clang and gcc and at every tile target from 16 to 80.
  - `fn_declarators.c` ([#6041](https://github.com/buster14a/buster/issues/6041),
    [#6042](https://github.com/buster14a/buster/issues/6042), [#5960](https://github.com/buster14a/buster/issues/5960)): a
    function inside another declarator, `short (*(*p)(int))[5]`, as an object, member, local, parameter, typedef and type
    name, and a function whose result points to one, `long (*(*f(int))(int))(void) { ... }`. The readers of members,
    locals, typedefs and file-scope objects read only a plain `(*name)(...)` or `(*name)[...]` themselves
    (`wf_group_is_plain_cold`). Every other parenthesized declarator, a type name's (`WF_DECL_MODE_TYPE_NAME`) and those of
    a statement expression's block are `wf_parse_decl_item_cold`'s, which reads all of it and then builds the type from
    the outermost level in. A new form belongs there, not in another reader. The fixture also declares pointers,
    functions, aliases and parameters through `__typeof__(f)`, and asks `_Generic` for each type with its pointer levels.
    Verified against clang and at every tile target from 16 to 80.
  - `fold_reloc.c` ([#5292](https://github.com/buster14a/buster/issues/5292)): direct PC-relative `.text` -> `.text`
    relocations (`R_X86_64_PLT32` / `R_X86_64_PC32`) targeting `STB_LOCAL` symbols defined in `.text` are resolved
    directly into `eng->text` and compacted out of `.rela.text` in `wf_build_elf` (`wf_fold_local_text_relocs`),
    while `STB_GLOBAL`, `STB_WEAK`, weak aliases (verified with strong overrides in `fold_reloc_main.c`),
    `SHN_UNDEF`, cross-section (`.rodata`/`.data`/`.bss`), and `.rela.data` (`R_X86_64_64`) relocations are
    preserved. The `values` suite checks `readelf -Wr` on `fold_reloc-wf.o` and on an all-static unit emptied to zero
    `.rela.text` entries, and verifies tile invariance from 16 to 80; the `san` gate compiles `fold_reloc.c` under
    ASan+UBSan.
  - `callee_save.c` ([#5302](https://github.com/buster14a/buster/issues/5302)): trims unused tail callee-saved
    prologue pushes (`WF_MOP_NOP`) and matching epilogue reloads (`wf_epilog_mops`) down to `eng->fn_next_callee`
    on the unflushed path (`eng->flush_gen == fn_gen`, gated on `fn_mops < BUSTER_WF_PROLOG_TRIM_MAX_MOPS` with
    mid-body flushes at `BUSTER_WF_MOP_MID_FLUSH_AT` for `--tile-target` invariance), unconditionally patching
    prologue `sub rsp` to keep the 16-byte-aligned frame floor for odd/even omitted push counts while leaving
    flushed functions unchanged. `callee_save_main.c` checks all five callee-saved register canaries (`rbx`,
    `r12`–`r15`), aligned `movaps` + `snprintf("%f")` calls across `0..5` used registers, small/large frames,
    multi-return, variadic, hidden `sret`, indirect calls, `cmpxchg16b`, `cpuid`, `setjmp`/`longjmp`,
    borderline-mop unflushed functions, and large flushed functions; the `values` suite checks exact prologue push counts
    via `objdump -d` and tile invariance from 16 to 80, and `san` compiles `callee_save.c` under ASan+UBSan.
  - `local_init.c` ([#5275](https://github.com/buster14a/buster/issues/5275)): local aggregate initializers in
    `wf_init_local_mem_cold`: `{0}` / `{}` / `{0L}` / `{0u}` / `{'\0'}` / `{0.0}` / `{NULL}` fast exit on nested
    structs, unions, arrays and compound literals (preserving `-0.0` sign bits and empty-struct brace-elision
    refusals), brace-elision struct-type probing for direct calls, scalar calls, parenthesized calls, trailing
    operators (`f(...) + 1`, `f(...).x`, ternaries including `1 ? a : b`), compound literals, member/subscript/
    address-of/deref postfix chains (`(&p->a)->b`, `arr[idx].f`, `(*p).f`, `*ptr`) and function-pointer calls,
    flat single-level designated struct initializers with overrides, exact side-effect order and mid-initializer
    bailouts, and qword/dword/word/byte-packed local `char[N] = "..."` across lengths `0..65` (exact fit without
    NUL, truncated, padded, embedded NUL overrides, high-bit bytes, braced and 2D arrays). Verified against clang,
    at every tile target from 16 to 80, and under ASan+UBSan in `san`.
  - `fold64.c` ([#5309](https://github.com/buster14a/buster/issues/5309)): 64-bit, `uint32_t`, and sub-32 `IMM op IMM`
    constant folding in `wf_expr_binop_io_cold` / `wf_fold_const_binop_cold` (leaving `.text.wf_hot_be` untouched),
    64-bit and `uint32_t` literal immediate packing (`wf_expr_rare_atom_warm`, `wf_leaf_slow`), constant index
    displacement folding (`wf_expr_postfix_slow_io_cold`, guarded by `#5310`'s wide-address check), and constant
    bitfield stores (`wf_emit_bitfield_store_imm_cold`). Covers `sizeof` arithmetic, `1ULL << 40`, `296L % 7L`,
    `(0xffffffffU + 0L) / 2L`, `0xffffffffUL > 0L`, signed vs unsigned shifts/comparisons/division, `int32_t` overflow
    into `int64_t`, untaken UB guards (`0 ? 1/0 : 7`, `INT64_MIN / -1`, negative/`>= width` shifts), pointer-immediate
    scaling, constant enum/negative/side-effect/wide indexes, and plain/volatile bitfields. The `values` suite also checks
    `objdump -d` on `fold64-wf.o` (no `div`/`idiv` in `f_sizeof_div`/`f_long_mod`, no `imul` in
    `f_idx_enum`/`f_idx_neg`, no `push` in `f_bf_const`) and tile invariance from 16 to 80; `san` compiles `fold64.c`
    under ASan+UBSan.
  - `pointee_addr.c` ([#5278](https://github.com/buster14a/buster/issues/5278)): direct-pointee address-taken
    precision in `wf_scan_addr_taken_cold` (`&p->f`, `&p->a.b`, `&p[i]`, `&(p->f)`, `&((p)[i])`, `&(*p)` keep
    pointer params/locals register-eligible) alongside mandatory soundness cases (`&p` later in same scope,
    `&(p)`, `&((p))`, outer-subscripted `(&p)[0]` / `(&(p))[0]` / `(&((p)))[0]`, inner `&p` inside `&p[...]`,
    `(__typeof__(p)*)&p`, struct `&s.f` / `&(s.f)` / `&((s.f))`, inner-block shadowing, local 1D/2D/typedef
    arrays and GCC vectors, pointer-to-array `&pa[i][j]` including the 5th callee-saved slot, inverted `&i[p]`,
    and the 64-entry `addr_taken_ids` overflow boundary at 63/64/65 real marks). The `values` suite verifies values
    against clang, checks `objdump -d` register vs stack homing, and verifies tile invariance from 16 to 80;
    the `san` gate compiles `pointee_addr.c` under ASan+UBSan.
  - `nested_regs.c` ([#5300](https://github.com/buster14a/buster/issues/5300)): callee-saved register homing for
    nested-block locals and `for`-loop counters in both `wf_stmt_local_decl_warm` and
    `wf_lower_local_decl_loop_cold`, with block-exit register reuse (`WfUndo.prev_next_callee`, suppressed once
    any `goto`, named label, `&&label`, or computed `goto *` sets `fn_pad0` bit 1), high-water
    `eng->fn_peak_callee` for `#5302` prologue/epilogue trimming, top-level `volatile` tracking
    (`BUSTER_WF_TYEX_TOP_VOLATILE`) pinning volatile locals across `setjmp`/`longjmp`, sub-32-bit integer
    narrowing (`wf_emit_narrow_warm`) on register-homed initializers, `({ ... })` reentrancy, and braced scalar
    initializers. `nested_regs_main.c` checks values against clang and all five callee-saved register canaries
    across nested/sibling `for` loops, deep shadowing, forward/backward/computed `goto`, `switch` blocks and
    Duff's-device loops, `> 5` concurrent locals (including pointer `r12` avoidance), `volatile` + `setjmp`,
    `&x` vs `#5278` pointees, sub-32 narrowing, `({ ... })`, and nested floats/doubles; the `values` suite verifies exact
    `objdump -d` push/reload counts and zero-frame-access loop bodies plus tile invariance from 16 to 80, and
    `san` compiles `nested_regs.c` under ASan+UBSan.
  - `compact_encode.c` ([#5239](https://github.com/buster14a/buster/issues/5239)): branch-free AVX-512 compact
    encodings in `wf_encode_flush` and `wf_encode_flush_sib_cold` (`disp0` and `disp8` with mandatory
    `rbp`/`r13` `Mod=01 + disp8=0` and `rsp`/`r12` SIB `0x24`, `imm8` ALU/CMP/IMUL `0x83`/`0x6B` boundaries
    `-129/-128/127/128`, `MOV_RI32` `0` -> `xor r32, r32` vs non-zero `C7` 32/64-bit sign-extension, bare REX
    `0x40` omission preserving `spl`/`bpl`/`sil`/`dil` byte-register accesses and 2-byte `PUSH_R`, RIP-relative
    32/64-bit relocation offset sync, and flushed large-frame prologue `sub rsp` patching). The `values` suite verifies
    values against clang, checks `objdump -d` on `compact_encode-wf.o` (zero `(bad)` decodes, compact `xor`/
    `disp0`/`disp8`/`imm8`/`0x0(%r13)`/`(%rsp)` SIB encodings, zero `%[abcd]h` misencodings), and verifies tile
    invariance from 16 to 80; `san` compiles `compact_encode.c` under ASan+UBSan.
  - `str_char.c` ([#5448](https://github.com/buster14a/buster/issues/5448)): `#` on a character constant gives its
    exact spelling (plain, escaped, `L`/`u`/`U`, multi-character, inside larger operands, in a replacement list,
    through nested expanded operands and through an identity macro argument), not its value. In an argument the
    stringizer reads the constant from the current file right after the punctuator before it
    (`wf_pp_spell_char_src_cold`) and keeps it when its value matches. A nonnegative plain or `L` character constant
    in source or in a macro body is a `WF_TOK_SPELL` token whose data is the source offset of its spelling; a `u` or
    `U` constant or a negative one stays a `WF_TOK_INT64` pool entry for its value and type, with the spelling in
    `eng->i64_src`. `wf_restore_spelled_ints` decodes a `WF_TOK_SPELL` token to `WF_TOK_INT` with its value before
    lowering so it takes the unchanged INT path and uses no i64 pool entry.
  - `str_int.c` ([#5448](https://github.com/buster14a/buster/issues/5448)): `#` on a hex, octal or binary constant
    written in an argument right after a punctuator keeps its spelling: `wf_pp_spell_int_src_cold` reads it from the
    source when its value matches the token's, which holds only the value. A leading-zero, hex, octal, binary or
    incomplete `0x`/`0b` constant in source, a macro body or a directive buffer becomes a `WF_TOK_SPELL` token naming
    its source offset (the source lexer, its fast 2-digit SWAR path, the hex bursts and `wf_pp_parse_num_tok_cold`
    emit it) and is restored to `WF_TOK_INT` before lowering; it stays spelled through macro arguments and nested
    expanded operands. An incomplete `0x`/`0b` pp-number keeps its spelling through `#` and paste, but one that
    survives into code or `#if` is refused with clang's diagnostic instead of becoming zero
    (`wf_pp_spell_lit_value_cold`, reached before `wf_restore_spelled_ints` converts tokens). A token paste spells its
    operands and lexes the result back with the spelling recorded (`wf_pp_paste_pair_cold`; the suffix
    `INT##(u|L|LL|ul)` fast path records `eng->i64_src`), so `XSTR(CAT(0x,10))` and `XSTR(CAT(1,11))` keep `0x10`
    and `1LL`. The fast `#define` classifiers send a multi-byte leading-zero value
    to the lazy body parser (`BUSTER_WF_DEF_KIND_LAZY`) so that spelling stays, and ordinary 32-bit macro-body
    literals never consume the fixed i64 pool; the generated non-stringizing 138,240-literal case checks that. Batch
    macro/template replay refuses `WF_TOK_SPELL` tokens whose offsets name one unit's source, and header recording
    restores them before copying tokens. `wf_pp_spell_lit_value_cold` decodes the common one-character/simple-escape
    constants and 2-digit octal / short `0x` hex spellings before its cold fallback. `wf_restore_spelled_ints_range`
    ([#5704](https://github.com/buster14a/buster/issues/5704)) compresses each 16-token group's spelled offsets and
    token positions into two 64-entry buffers, and `wf_spell_decode_batch` decodes them eight to a zmm register, a
    literal a quadword lane: `0x` and one to eight digits under 2^31, or a plain constant without a backslash (99.6% of
    `raddbg_main.c`'s 107,249 and 96.3% of `sqlite3.c`'s 7,087); other shapes take the cold function. On the 9700X,
    against a call a token, `raddbg_main.c` reads 0.986 of the user cycles, `sqlite3.c` 0.995 and `radbin_main.c`
    0.999 at four placements, with identical objects; prefetching the spellings and a four-wide decode inside the
    scan's groups did not pay
    ([record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/wavefront-5704-spelled-literal-restore-2026-12-21)).
  - `spell_batch.c` ([#5704](https://github.com/buster14a/buster/issues/5704)): 133 spelled literals in one tile, so
    `wf_restore_spelled_ints_range`'s batch passes 64 entries and carries the rest into the next, with cold fallbacks
    (escapes, octal, binary, multi-character, `L` and long hex spellings) on both sides of the flush, and a last batch
    of five fast and cold lanes whose final literal is the last byte of `spell_batch_tail.h` (no newline follows it),
    so the decode reads into the zero padding after the file. The `values` suite compares values with clang and checks every
    tile target from 16 to 80, where the walks' last chunks hold every number of lanes from one to eight.
  - `str_lit.c` ([#5448](https://github.com/buster14a/buster/issues/5448)): `#` on a literal the engine keeps in its
    pools (a suffixed or wide integer, a floating constant, a u, U or negative character constant, and a plain
    integer or character constant from a replacement list) keeps its exact spelling at every macro level, including a
    suffix pasted onto an integer by `CAT(1,u)` or `CAT(1,LL)`. The pool entry records where the literal is spelled
    (`eng->i64_src`, `eng->f64_src`, tagged with the unit that wrote it), and `wf_pp_spell_tok_cold` copies it from
    there.
  - `line.c` ([#5448](https://github.com/buster14a/buster/issues/5448)): direct and macro-expanded `#line` operands
    are parsed as decimal digit sequences from their full expanded spelling, so leading-zero spellings (`0007`,
    `0010`, `0009`, and a 70-zero operand) set lines 7, 10 and 9 rather than octal values or pp-numbers, matching
    clang. `line_sat.c` ([#5527](https://github.com/buster14a/buster/issues/5527)): a huge `#line` operand clamps to
    `INT32_MAX`, and moving across later newlines returns `INT32_MAX` instead of overflowing. The cached logical
    line stays wide and is clamped only when `__LINE__` is returned, so forward saturation followed by a backward
    lookup agrees with a fresh lookup, as `--test` checks together with restoring that wide line from a saved
    include-point anchor.
  - `str_prefix.c` ([#5448](https://github.com/buster14a/buster/issues/5448)): `#` on a string literal keeps its
    `L`, `u`, `U` or `u8` prefix and the operand's spacing, at every macro level, from an argument or a replacement
    list (`#define U8STR u8"y"` then `XSTR(U8STR)`). The lexer drops the prefix token, so `wf_pp_str_prefix_cold`
    reads it back from the bytes before the quote, as lowering's `wf_str_lit_prefix` does; an arena copy keeps the
    `u8` prefix's two bytes before the quote.
  - `call_abi.c` ([#5274](https://github.com/buster14a/buster/issues/5274)): warm direct-call lowering
    (`wf_eval_call_reg_warm` / `wf_expr_call_slow_cold` in `.text.wf_warm_be`, leaving `.text.wf_hot_be`
    untouched) and shared SysV AMD64 `<= 16 B` eightbyte struct classification (`wf_sysv_classify_struct_cold`,
    reused across warm calls, `wf_emit_call_full_cold`, callee prologue, and callee returns). Cross-checks both
    directions (Wavefront caller to clang callee and clang caller to Wavefront callee, plus nested Wavefront
    calls) for `String8` (`{uint8_t*, uint64_t}`), `{u32, u32}`, `{u8, u64}`, `{f32}`, `{f32, f32}`,
    `{f32, f32, f32}`, `{f64, f64}`, `{i64, f64}`, `{f64, i64}`, `{f32, i32}`, `{f32, i32, f32, f32}`,
    `{i64, f32}`, `{f32, f32, i32}`, packed unaligned (`MEMORY`) vs packed naturally-aligned (`INTEGER`),
    bitfields, `aligned(16)` single-eightbyte structs, padding-only first eightbytes, empty `struct {}` with
    side effects, nested calls producing `<= 16 B` structs as arguments, live outer registers, implicit
    conversions and array decay, exact `6`-GP / `8`-XMM / simultaneous `6`-GP+`8`-XMM saturation, and
    cold-fallback boundaries (`> 6` GP, `> 8` XMM, SysV non-splitting overflow, `> 16 B` hidden `sret`,
    `_Bool`, variadic, and indirect calls). Verified against clang, at every tile target from 16 to 80, and
    under ASan+UBSan in `san`.

  ```sh
  ./build/wf_gates --fixture values build/buster-wf-cc clang
  ```
- **Non-multiplexed per-stage hardware counters (`--perf-stages`):**
  ```sh
  taskset -c 2 ./build/buster-wf --perf-stages 5 /path/to/unit.c /dev/shm/out.o [flags...]
  ```
  Runs an uninstrumented 4-event reference pass (`cycles:u`, `instructions:u`, `branches:u`, `branch-misses:u`) followed by three separate non-multiplexed 4-event passes (`<= 4` hardware events per pass; fails if `running_pct < 99.5%` on any stage):
  1. Core HW: `cycles:u`, `instructions:u`, `branches:u`, `branch-misses:u`
  2. L1/TLB caches: `L1D-loads:u`, `L1D-load-misses:u`, `L1I-load-misses:u`, `dTLB-load-misses:u`
  3. Zen 5 raw: `op_cache_hit_miss.op_cache_miss` (`0x20000048f`), `de_no_dispatch_per_slot.no_ops_from_frontend` (`0x1000001a0`), `de_no_dispatch_per_slot.backend_stalls` (`0x100001ea0`), `ex_ret_ops` (`0xc1`)
- **Census and M1 trace recording (`--census`, `--census-json`, `--census-fns`, `--census-skip-tsv`, `--census-skip-expect`, `--record`):**
  ```sh
  ./build/buster-wf --census --census-json /dev/shm/census.json --census-fns /dev/shm/fns.tsv --census-skip-tsv /dev/shm/skip.tsv --record /dev/shm/trace.wfr --no-write -c [flags...] input.c ...
  ```
  Counts all nine M0 categories (statements by kind/length and `<= 64`-token slice coverage, records by operator/form/type class and cold rate, calls by arity and argument forms, member accesses and offsets/bit-fields, macro stops by plan kind, directive lines and skipped groups, file-scope declarations vs used symbols, locals/shadows per function, body tokens, and C17/GNU idioms), category 10 (`#5521` M0.3 CFG acyclicity, structured loops, forward/backward/computed `goto`, Duff's-device / jump-into-loop / Tarjan multi-entry SCC irreducibility, and true explicit+implicit leaf counts, with optional per-function TSV via `--census-fns`), and category 11, the C3 skip census (`#5715`): 34 named lowerer arms that consume tokens without emitting, by arm tokens and hits. `--census-skip-tsv` writes `arm<TAB>tokens<TAB>hits` per arm; `--census-skip-expect` requires a reviewed TSV with all 34 arms exactly once as `arm<TAB>tokens<TAB>decision<TAB>reason` (`inert`, `handled`, `fix` or `refuse`), including zero-count arms, and fails on any unknown, duplicate, missing or changed arm, so a new skip arm or count differs in review. The reviewed corpus lists live under `tests/wavefront/skip_census/`; the `skip` gate checks SQLite, Lua, musl and c-testsuite against them. The run also writes a binary `WFR1` recording with `--record`, which the M1 kernel prototypes read (`wf_kernels.c`, deleted in #5358; [their record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/wavefront-m1-2026-12-12) pins the commits that hold it). A recording is the `WfRec*` structures as they stand, so a reader refuses a `version` it was not written for; `BUSTER_WF_REC_VERSION` changes with them and is 3 since #6008, which made a symbol's type extras 32 bits, every pointer level's. `buster-wf --test` (`wf_test_record_format`) reads one back. All census hooks sit under `#if BUSTER_WF_ENABLE_TRACE`, leaving `buster-wf-cc` bit-identical.
- **Optimizing-path M0 runtime/legality suite (`wf_opt_bench`, `tests/wavefront/opt_bench/`):**
  ```sh
  clang -O2 -Wall -Wextra -Werror tools/wavefront/wf_opt_bench.c -o build/wf_opt_bench -lm
  ./build/wf_opt_bench --self-test
  ./build/wf_opt_bench --check-m0 --repo . --clang clang --wf-cc build/buster-wf-cc --host-arch znver5 \
      --sqlite /var/lib/buster-9700x/corpora/preprocessor-391e729af658/sqlite \
      --speedtest /path/to/speedtest1.c --lua /path/to/lua-5.4.8/src
  ```
  Covers the restored 28-kernel array/numeric loop suite (`tests/wavefront/opt_bench/array_loops.c`, `tests/wavefront/opt_bench/array_loops_harness.c`), Track-2 plain + legality + guard-page + C17 `[static N]` + AVX-512 hand ceilings (`tests/wavefront/opt_bench/track2_plain.c`, `tests/wavefront/opt_bench/track2_legality.c`, `tests/wavefront/opt_bench/track2_c17_static.c`, `tests/wavefront/opt_bench/track2_hand.c`, `tests/wavefront/opt_bench/track2_harness.c`), Lua 5.4.8 (33 units x 3 link orders x 5 scripts), and `speedtest1` (`--verify`).

- **T3.1 early-exit scan census (`--t3-report`, `--t3-expect`, `wf_t3_trips`, #4969):**
  `src/buster/compiler/c_wavefront_opt_t3.c` is a report-only recognizer over B1's `WfOptIr`: an innermost natural
  loop with one entry and one back edge whose header carries affine IVs only (one is the scan's: an index stepping
  one element or a pointer stepping the element size; the others are recomputable from the exit index), that loads
  one element stream (or a table indexed by the element), has no store, call, `volatile`, atomic or trapping
  division, branches only on the element against invariants and the IV against a bound, has an exit that depends
  on the element and leaves nothing but IVs live after it. `--t3-report PATH` appends one TSV row per natural loop
  (unit, function, loop ordinal, header block, blocks, verdict or `outer`, predicate form `eq`/`eq_set`/`range`/
  `table`, element bytes, `idx`/`ptr`, `bounded`/`sentinel`, equality, range and table leaves, secondary IVs) and
  prints the totals; `--t3-expect` checks `tests/wavefront/opt_t3/scans.c`'s `// t3:` lines (the self gate runs it).
  ```sh
  ./build/wf_opt_b1_test --file "$corpus/sqlite/sqlite3.c" --t3-report sqlite.tsv -w -DSQLITE_THREADSAFE=0 -DSQLITE_OMIT_LOAD_EXTENSION
  ./build/wf_opt_b1_test --file tests/wavefront/opt_t3/scans.c --t3-expect
  ```
  Trip counts: preprocess a unit, take the census of the `.i` itself (the rows name it), rewrite it, build and run:
  ```sh
  clang -std=c17 -O2 -Wall -Wextra -Werror tools/wavefront/wf_t3_trips.c -o build/wf_t3_trips
  clang -std=c17 -O2 -Wall -Wextra -Werror -c tools/wavefront/wf_t3_trips_rt.c -o build/wf_t3_trips_rt.o
  clang -E -w $FLAGS unit.c -o unit.i
  ./build/wf_opt_b1_test --file unit.i --t3-report census.tsv --no-verify -w
  next=$(./build/wf_t3_trips instrument unit.i census.tsv "$first_id" unit.t3.c map.tsv)
  clang -O2 -w -c unit.t3.c -o unit.o   # link every unit with build/wf_t3_trips_rt.o
  WF_T3_OUT=counts.tsv ./program ...
  ./build/wf_t3_trips report map.tsv counts.tsv
  ```
  The rewrite maps a function's k-th natural loop to its k-th loop keyword (B1 makes a loop's header at its
  keyword) and skips a function whose keyword count differs (loops made by `goto`). The census and histograms for
  `sqlite3.c`, Lua, musl, RAD, the compiler's `main.c`, speedtest1 and Lua's scripts are in [the T3.1
  record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/wavefront-t3-census-4969-2026-12-21).
- <a id="homes-5601"></a>**Homes: the variables that several blocks use (`src/buster/compiler/c_wavefront_opt_ir.{h,c}`, #5601).** B1
  makes no phis for them. Such a variable has one *home* for its whole life, and each block writes its homes at its end:
  ```text
  fn @sum(i32) -> i32 [leaf, loop_count=1] {
  homes [i32, i32]
  bb0:
    %0:i32 = param 0
    %1:i32 = iconst 0x0000000000000000
    home_write %h0 = %0
    home_write %h1 = %1
    br bb1#0
  bb1:
    %4:i32 = iconst 0x0000000000000000
    %5:i1 = icmp sgt %h0, %4
    cond_br %5, bb2#0, bb3#0
  ```
  - **Numbers.** `%hN` is the value `inst_count + N`. `home_tys` has its type, and each block a range of `home_writes`, pairs
    of a home and the value it gets.
  - **Meaning.** All writes of a block happen together, at its exit: `home_write %h0 = %h1` with `home_write %h1 = %h0`
    exchanges the two. The block's rows, its terminator too, read what the homes held before. A phi of the next block
    reads what they hold after. A home that nothing has written yet is undefined.
  - **Which variables have none** (`wf_opt_ssa_var_is_value`). One that is written once, in the entry block or by its own
    declaration, is that value in every block. It isn't if a `case` or `goto` label stands in its scope behind the
    declaration, since control can then get there without it.
  - **In B2** a home has one register or spill slot. K-Match lets the operation that computes a value write it into the home at
    once, if nothing reads the old value after that and no call follows. The other writes become a batch of `HOME_MOV`s in
    front of the terminator, which K-RA turns into moves as it does an edge's. A terminator that reads a home of which its
    block changes the value gets a copy of the old one.
  - **A call counts only where a value is alive** (`wf_b2_soa_ra_exact_hazards`). K-RA gives a value one interval from its
    first to its last place, and a variable's has stretches in between in which nobody needs it.
  - **Back to SSA.** `wf_opt_homes_to_ssa` makes phis of homes again, which the loop passes T1 and T3 read.
  - **Binary dumps** (`wf_opt_b1_test --dump-bin`) have the format's version in them. `wf_opt_load_bin` reads version 2, the
    first with homes, and refuses any other by its number. A stored structure that changes needs the next version. A static
    assertion has the structures' sizes, and `wf_opt_test --ir` a stored dump, which must stay the same function.
- <a id="b2s-checker-5834"></a>**B2's checker (`wf_opt_b2_test --verify`, `src/buster/compiler/c_wavefront_opt_b2_verify.c`, #5834):**
  ```sh
  clang -std=c17 -O3 -march=native -fno-strict-aliasing -Wall -Wextra -Werror -Wno-unused-function -Isrc \
      -Itools/wavefront tools/wavefront/wf_opt_b2_test.c -o build/wf_opt_b2_test -lm
  ./build/wf_opt_b2_test --dump sqlite3.wfir --verify          # check K-LiveDCE, K-Match and K-RA on every function
  ./build/wf_opt_b2_test --dump sqlite3.wfir --faults          # seed faults in their output; --every-fault: each class
  ```
  K-LiveDCE's block order, live set and live-in sets are checked against the CFG. Each group of K-Match's operations is
  checked against the IR row it names: opcode, condition, width, address, symbol, immediate, branch and jump targets, ABI
  argument registers and operands. Each of K-RA's is checked against the selected operation its certificate
  (`WfOptPhysCert`) names, by simulating which value every register and spill slot holds, across every edge; offsets,
  fixed registers and `callee_saved_mask` are checked too, and a selected operation without an allocated one fails. The
  certificate only names things: the checker takes no value or opcode from it. The checker shares the layout header
  (`c_wavefront_opt_b2_layout.h`) and the IR's reader with the producer and nothing else, and `wf_gates`' `build` gate
  compiles it alone and checks its includes. What an opcode does is not checked there but [by running
  it](#running-b2s-operations-5833), and the file's header lists the moves that K-RA leaves to the code generator. It
  works out for itself where System V puts every argument, parameter and result, which way a floating comparison must go
  to be right for a NaN, and which registers an operation clobbers. `--faults` (`tools/wavefront/wf_opt_b2_faults.c`)
  changes one thing at a time in B2's finished output, 45 classes sampled across the module, and fails if the checker
  accepts one, unless the change did nothing: the location already held the right value, or a borrowed register's value
  was not read again, by the test's own walk over the unchanged stream. `wf_gates` runs it on `sqlite3.wfir`, `lvm.wfir`
  and `tests/wavefront/opt_b2/faults.c`, the last also under ASan+UBSan.
- <a id="b2s-contract-5829"></a>**What B2 tells the code generator (#5829).** `c_wavefront_opt_b2_layout.h` has every
  operation's operands; the parts that a stream of registers and opcodes can't show are:
  - **Calls and returns.** B1 classifies aggregates as `-O0` does (`wf_sysv_struct_class`) and says so in the IR: a
    parameter, a return and a `va_arg` have a class (`enum WfOptAbiClass`), and a call has a size and a class for the
    aggregate it returns and each it passes, a sign for each `char` and `short`, and a bit when the callee may be
    variadic, which sets `%al`. The text form has them as `abi`, `signed` and `variadic`, and the IR verifier checks them:
    a call's sizes are those of the values it passes, and when the module defines the callee, that takes and returns the
    same sizes by the same classes, at each of its return sites. K-Match makes stack arguments first, then the register
    arguments, which are one parallel copy that only the call follows, then the call.
  - **IR without classes,** such as a dump older than them, is valid and can be interpreted, since the IR interpreter
    passes aggregates by value. It can't become code: B2's checker refuses every aggregate parameter, return value,
    argument, call result and `va_arg` without a class (`--self-test` has one of each).
  - **Aggregates** are addresses of copies in the frame. `COPY` and `FILL` are at most 64 bytes, through a scratch
    register; larger ones are `MEMCPY` and `MEMSET`, which clobber what a call does.
  - **`__int128` and `long double`** arithmetic is one `WIDE` operation that names the IR's opcode and types.
  - **Floating comparisons (#5832).** `<` and `<=` compare the operands the other way round, so that a NaN makes them
    false. `==` and `!=` have conditions of their own, `BUSTER_WF_B2_CC_OEQ` and `_UNE`, which are two x86 conditions
    each.
  - **Borrowed registers (#5946).** An operation that needs more registers than are free saves one below the spill slots
    and gives it back after; a switch or a computed `goto`, after which nothing can, reads its operand from the slot
    instead. A constant has none and is put into the second scratch slot for that.
  - **Narrow integers (#5947).** The bits of a register above an 8- or 16-bit value are undefined, and an `i1` is a byte
    that is 0 or 1. So the IR verifier refuses division, variable right shifts and conversions to floating point of fewer
    than 32 bits, a sign extension of an `i1`, arithmetic on one, and an address index of 32 bits. C's promotions never
    make them, and a pass must not either.
- <a id="running-b2s-operations-5833"></a>**Running B2's operations (`src/buster/compiler/c_wavefront_opt_b2_interp.c`,
  `tools/wavefront/wf_opt_b2_exec.c`, #5833):**
  ```sh
  ./build/wf_opt_b2_test --exec                       # generated functions, as operations and as native code (10 s)
  ./build/wf_opt_b2_test --exec --dump sqlite3.wfir   # the functions, and whether they run every shape of operation in it
  ./build/wf_opt_b2_test --exec --only-fn fcmp_olt_f64_jcc   # one function: its IR, operations, native code
  ./build/wf_opt_b1_test --op-families --run-b2
  ./build/wf_opt_b1_test --ctest "$C/c-testsuite/tests/single-exec" --run-b2
  ```
  An interpreter for `WfOptPhysMop` runs what K-Match and K-RA made of a function, and `wf_opt_interp` runs its IR. The
  returned value, the output, the ordered volatile, atomic and external events and all memory must be the same. The machine
  has the 40 registers, the flags and each frame's spill slots, and shares the IR interpreter's memory, libc and
  definedness model. Its semantics come from the instruction set and the ABI, never from K-Match's tables, which the `build`
  gate checks as it does for the checker. An operation without a meaning is refused by name.
  - **What the IR still tells it,** because the operation doesn't say: the types and classes of a call's arguments and of
    the parameters, a conversion's source type, a switch's cases and which accesses are volatile. A fault in those is the
    checker's to find.
  - **`--exec`** generates about 6,700 functions as IR text (`tools/wavefront/wf_opt_b2_exec_cases.c`): each selection
    pattern by type and address form, each instruction of `x86.un` and `x86.bin`, each operation of `vec.un` and
    `vec.bin` with operands that end there and that live on, all 14 floating predicates with NaN and both zeros, 21
    sizes and classes of aggregates and 16-byte vectors passed, returned and read by `va_arg` with registers left and
    without, `__int128` and `long double`, switches with ranges and with enough cases for a jump table, calls through a
    spilled pointer, 200 random functions with more live values than registers, 60 with more live vectors, and 102 loops
    whose back edge borrows a register among doubles and a 16-byte value (#6100). Each runs over up to 1,000 combinations
    of boundary values. Every one must match, and B2's checker must accept it. Eight kinds of fault are then seeded one at
    a time, and some input must show each.
  - **Loops (`tools/wavefront/wf_opt_b2_exec_loops.c`, #5601):** about 1,350 of these functions are loops. Most have one block
    that updates a variable with every operation, type and order of operands, reads its old or its new value again, or
    ends in a branch on what the block changes: a condition, a pointer or index that a load goes through, a switch's index.
    Each runs alone and among 20 other variables, half of which start from one constant in pairs.
  - **Twins with homes (`tools/wavefront/wf_opt_b2_exec_homes.c`, #5601):** each function with phis has a twin, `X_homes`, in
    which [homes](#homes-5601) take their place and one more is written and never read. Every second one keeps about a
    quarter of its phis. `wf_opt_homes_to_ssa` makes another, `X_rebuilt`, of that one. Both must do what the function does,
    about 3,400 of them.
  - **Controls:** a wrong register, an unknown operation and a missing output are planted in every random function, and none
    may match. Nor may two `long double`s that differ in the exponent alone, though both are 0 as a `double`.
  - **Native code (`tools/wavefront/wf_opt_b2_native.c`, #6125):** `--exec` then puts each function through K-Emit and the
    encoder as well, for a processor with BMI and BMI2 and for baseline x86-64, and calls it with the same inputs. It must
    give the IR's result and output, and every bit of the globals that the IR's run defines. It must write nothing beside
    them, and leave each register and mode that a call keeps as it was. A result narrower than 32 bits must come extended,
    as the IR's `ret` says.
    - Code, constants, stack and globals lie in one block of memory, and the interpreters use its addresses, so that a
      pointer is the same number in all three runs.
    - The code runs in a process of its own. If it ends that, the test names the function and its arguments and goes on
      with the next one.
    - `b2n_refusals` counts the functions that K-Emit refuses, by reason. A change of a count fails the test.
    - Four kinds of mistake are planted in the code of eight functions each, and must be found: a wrong operation, a
      register that doesn't come back, a store right behind a global, and one to the unreadable page behind it. So must
      code that returns a `long double` whose exponent alone is wrong.
    - A mistake that a caller and its callee share, such as which registers an aggregate is returned in, doesn't show
      here. `tests/wavefront/opt_exec/abi.c` finds those, with another compiler on the other side.
  - **Programs:** all 27 op-families match, and 219 of c-testsuite's 220; `00144.c` is stopped by the IR interpreter. An
    operation that names a thread-local object reads this thread's, and the interpreter has one thread.
  - `wf_gates`' `opt` gate runs all of these, the `--dump` form on `sqlite3.c`, and `san` runs `--exec --inputs 40` under
    ASan+UBSan. A new K-Match pattern that SQLite uses fails that gate until a generated function runs it.
- **Loop transform T1 recognizer, report-only (`wf_opt_b1_test --t1-*`, `src/buster/compiler/c_wavefront_opt_t1.c`,
  #4967 T1.1):**
  ```sh
  clang -std=c17 -O3 "${zen5[@]}" -fno-strict-aliasing -Wall -Wextra -Werror -Wno-unused-function -Isrc -Itools/wavefront \
      tools/wavefront/wf_opt_b1_test.c -o build/wf_opt_b1_test -lm
  ./build/wf_opt_b1_test --t1-self-test
  ./build/wf_opt_b1_test --file tests/wavefront/opt_bench/track2_plain.c --t1-list
  ./build/wf_opt_b1_test --batch units.list --t1-report [flags...]
  ```
  Finds strict floating sums in innermost loops of B1's IR, a register sum (a floating header phi whose latch value is
  a chain of `fadd`/`fsub`/`fma` links back to it) or a memory sum (a store of such a chain from a load of the same
  loop-invariant address), and gives each the first of #4967's conditions the IR shows it fails: `fast` (reassociation
  allowed), `single` (no enclosing loop), `effect` (a call, inline asm, volatile or atomic access, or another store in
  the inner loop), `bound` (the inner trip count may move with the outer index), `stride` (an operand or the result is
  not affine with unit stride across the outer index, as in matrix times vector) or `unit` (a T1 candidate; overlap
  stays a run-time check). `--t1-list` prints one `t1-sum` line a sum (unit, function, shape, `reg`/`mem`, type).
  It changes no IR and is not linked into `buster-wf-opt`. `wf_gates`' `opt` gate runs `--t1-self-test`'s 15 shape
  fixtures with `--op-families`. The census over the corpora, its clang 23 remark cross-check and the scripts that
  rerun both are in
  [buster-performance's record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/t1-recognizer-census-2026-12-21).

## The encoder corpus (#5525)

Bake-off B4 (`Opt-10.2`) chooses the optimizing path's machine encoder. Its arms read frozen input and are judged on the
objects they write; `Opt-10.1` is that input and that judge.

| Part | File | What it holds | Made by | Proved by |
| --- | --- | --- | --- | --- |
| 1 | `sqlite3.wfo0` | `sqlite3.c`'s -O0 machine ops (`WfMop`, 8 bytes) | `buster-wf --dump-mops` | `buster-wf --replay-mops` |
| 2 | `sqlite3.wfenc`, `lvm.wfenc`, `raddbg.wfenc` | B2's code for `sqlite3.c`, Lua's `lvm.c` and `raddbg_main.c`, one 16-byte record an instruction | `wf_opt_b2_test --dump-enc` | `wf_opt_corpus_test --verify-enc` |
| 3 | `synthetic.wfevex` | #5650's vector, opmask and displacement-boundary instructions | `wf_opt_enc_wide_test --dump-fixture` | its LLVM MC parity, and `--compare` |

`tools/wavefront/wf_opt_corpus.h` defines the first two formats and reads them. A file is complete when an encoder needs
nothing else of the compiler, which is what the last column shows:

- **`--replay-mops`** encodes the recorded mops again with the -O0 encoder and compares `.text` and the relocations with the
  recorded ones, byte for byte. A label is a number within its tile, so the file lists the tiles; it also lists the functions,
  whose addresses the encoder sets, and the raw relocations. A frame size that the lowerer wrote into `.text` after the
  prologue was encoded is put back into its mop. A unit with over-aligned locals, whose prologues are rewritten in `.text`, is
  refused. A file replays with the encoder tables it was recorded for, whose CRC it holds.
- **`--dump-enc`** finishes B2's output (`wf_opt_finalize.c`), as `WFMOP1`, the allocator's own dump, cannot be encoded: it has
  no layout, edges, prologues or parameter types. The stream has blocks in
  their final order, edge moves placed, and one record for each instruction. What B2 leaves undecided (large aggregate copies,
  varargs, `__int128` arithmetic) is a call to a helper: 0.3% of SQLite's instructions and two of `lvm.c`'s. The code has B2's
  instructions, registers and branch distances, but is never run: argument moves are in B2's order, which is no parallel copy.
- **`--verify-enc`** prints a stream as assembly, which clang assembles (`-o` keeps the object, B4's reference), and checks that
  the decoded object has the stream's instructions and that every branch, call, symbol and jump table entry refers to what the
  stream says.

`wf_opt_corpus_test --compare REF CAND` is the judge. It accepts any encoding of the same instruction (`imm8` for
`imm32`, `rel8` for `rel32`, `disp8`, a shift by one, a 32-bit move of a constant to a 64-bit register, `xchg`'s
registers in either order, VEX for EVEX where the name says only how large a masked lane is and nothing is masked, as in
`vpand` for `vpandd`) and padding, and nothing that changes a value or a flag: `xor %eax, %eax` is not `mov $0,
%eax`, and `xchg %eax, %eax` is not a no-op. References compare by where they lead, a function and the ordinal of an
instruction in it or a symbol and an offset, whether they are relocated or resolved, and count the bytes between a
relocated field and the end of its instruction. The other loaded sections compare byte for byte, with their relocations
and the symbols other objects see; `.eh_frame` is left out. `--self-test` has a pair of bodies for each of these rules,
and `--decode` says whether the judge can read an object at all, without a reference.

The gates check these properties of whatever the compiler writes that day (`self`: the self-test, part 3 and a replay across
three raw-relocation drains; `sqlite`, `lua`, `rad`: parts 1 and 2). They pin no hash, since any change of code generation or of
the host's C headers changes the files. What is frozen is one set of files, in buster-performance's record
[wavefront-opt10-encoder-corpus-5525](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/wavefront-opt10-encoder-corpus-5525-2026-12-22),
whose README has their hashes, sources and commands. Make them again only to replace that set. The corpus's own headers make
SQLite's and Lua's the same on every host (B1 predefines `__OPTIMIZE__`, for which glibc's `<stdio.h>` wants a header the
corpus lacks, unless `__NO_INLINE__` is defined):

```sh
flags=(-w -nostdinc -isystem "$C/headers/usr/lib/clang/23/include" -isystem "$C/headers/usr/include" -D__NO_INLINE__
    -I"$C/sqlite" -DSQLITE_THREADSAFE=0 -DSQLITE_OMIT_LOAD_EXTENSION=1)
buster-wf --dump-mops sqlite3.wfo0 "${flags[@]}" -c "$C/sqlite/sqlite3.c" -o sqlite3-O0.o
buster-wf --replay-mops sqlite3.wfo0
wf_opt_b1_test --file "$C/sqlite/sqlite3.c" --dump-bin sqlite3.wfir "${flags[@]}"
wf_opt_b2_test --dump sqlite3.wfir --verify --dump-enc sqlite3.wfenc
wf_opt_corpus_test --verify-enc sqlite3.wfenc -o sqlite3-ref.o
wf_opt_corpus_test --compare sqlite3-ref.o candidate.o
```

## The object checker (`wf_objcheck`, #5837)

`wf_objcheck` reads an x86-64 object and nothing else, whichever path or compiler wrote it, and says whether it is well
formed. It is layer 2 of [the correctness architecture](../correctness-architecture.md). It shares no table and no code
with the compiler: `llvm-objdump` decodes, through `wf_opt_objsem.c`, the same decoder as [the encoder
corpus](#the-encoder-corpus-5525)'s. No compile runs it.

```sh
clang -std=c17 -O2 -march=x86-64-v3 -fno-strict-aliasing -Wall -Wextra -Werror -Wno-unused-function \
    tools/wavefront/wf_objcheck.c -o build/wf_objcheck
./build/wf_objcheck a.o b.o                                         # exit status 1 if one fails
./build/wf_objcheck --jobs 4 --mode O2 --producer build/buster-wf-opt --record out.jsonl @objects.list
./build/wf_objcheck --faults shapes.o                               # the test of the checker
```

The first failure is an object's verdict. In the order they are checked:

| Rule | What it wants |
| --- | --- |
| `file`, `section` | A relocatable x86-64 ELF file; sections inside it that share no byte; whole table entries; one `.text`, executable and not writable; a `.note.GNU-stack` |
| `symbol` | Names, sections and sizes inside what they refer to; local symbols first; one global symbol a name; thread-local ones in thread-local sections |
| `relocation` | A known type, an existing symbol, a field inside its section that no other one shares; a thread-local type for a thread-local symbol |
| `function`, `decode` | Functions that don't overlap and hold whole instructions; every byte of `.text` in an instruction or a jump table; only filler between functions |
| `reloc-field` | A relocation on an operand's field of its width, relative to `%rip` or not as its type says |
| `reloc-target`, `branch-target`, `jump-table` | A jump to an instruction of its function or to the start of one; a call to the start of one; a taken address or a table's entry at an instruction |
| `unwind-cover` | One `.eh_frame` entry for each function, of its length |
| `fall-through` | No path past a function's last instruction, unless that is a call |
| `stack-join`, `stack-return` | One stack depth where paths meet; at a return, the depth at entry |
| `call-alignment` | A stack pointer that is a multiple of 16 at each call |
| `frame-bounds`, `return-address` | No access below the stack pointer (128 bytes below it in a function without calls), and no store over the return address |
| `callee-saved` | `%rbx`, `%rbp` and `%r12` to `%r15` as at entry |
| `unwind-row` | At each call, `.eh_frame`'s row gives the caller's stack pointer, return address and callee-saved registers where the code has them |

- **Relocated fields.** Each one in `.text` gets a number of its own before the decoding. The operand must then show that
  number, so that LLVM and not a table here says where the fields are.
- **The flow.** From `stack-join` on, the rules follow every path of a function with what each general register and each
  saved slot holds, as a distance from the stack pointer at entry (`wf_objcheck_flow.c`). A realigned frame (#5571) is
  followed through its second frame record.
- **What it can't see:** a wrong value, a wrong register in a well-formed instruction, a missing statement. It takes for
  granted that a store through a pointer it doesn't know, or with an index, stays in its object. It doesn't look at the
  symbols' types beyond functions, nor at debug information.
- **Not followed.** A function whose flow it can't follow, such as one that loads another stack pointer, passes every
  other rule and is counted with the reason (`fallbacks`). Functions in other sections than `.text` are too.

**The gate.** `wf_gates --only objcheck` compiles SQLite, Lua, musl, c-testsuite, RAD's `raddbg_main.c` and the value
fixtures with `buster-wf-cc` and with `buster-wf-opt -O2`, and Lua and c-testsuite with clang `-O0`: 1,736 objects and
12,300 functions a path. The inventory is exact (`wf_oc_reconcile`): the pinned corpora's counts, and every C file of
`tests/wavefront/values` but the harnesses and `unity.c`'s three parts, each fixture that the `values` suite lists among them.
The gate also checks that a missing or doubled unit is rejected. What doesn't pass must be `tests/wavefront/objcheck/expected.tsv`'s lines, each with its rule,
function and reason: another failure fails the gate, and so does a line that no longer happens. It took 13 s in a 4-CPU
container, 5 s of them in the checker ([record](https://github.com/buster14a/buster-performance/tree/29d2c0bbff/docs/measurements/wavefront-objcheck-5837-2026-12-22)).

**Faults.** `--faults` seeds 39 faults, at least one for each rule, at up to four places each in the bytes of an object
that passes, and each must be rejected by its rule. `tests/wavefront/objcheck/shapes.c` has a place for every one, and a
fault without a place fails too.

**Other compilers.** clang's objects pass at `-O0` and `-O2` but for these, none of which is a fault of the object:

| Rule | Where |
| --- | --- |
| `unwind-cover` | An object compiled without `-fasynchronous-unwind-tables`, which `-ffreestanding` turns off |
| `reloc-target` | A `switch` whose impossible cases lead to the function's end (musl's `execvp.c` at `-O0`, Lua's `lgc.c` at `-O2`) |
| `unwind-row` | Inline assembly that pushes registers and calls (`callee_save_main.c`, `nested_regs_main.c`) |
| `stack-join`, `call-alignment` | gcc `-O2`: loops that probe the stack 4,096 bytes at a time, and calls of a local function that needs no alignment |

**The record.** `--record F` writes one line of JSON for each object (`wf_objrecord.h`):

| Field | Content |
| --- | --- |
| `format` | `buster-object-check/1` |
| `object_sha256`, `object` | The object's hash, on which records are joined, and its path |
| `producer`, `producer_sha256`, `mode` | `--producer`'s path and hash, and `--mode`'s text: `O0`, `O2`, or `O2-strict` with `--opt-strict`; null when not given |
| `tool`, `tool_sha256`, `rules` | `wf_objcheck`, its hash and the version of its rules |
| `verdict`, `first_failure` | `pass` or `fail`; null, or the rule, the function, the offset (in `.text`, or in the file for a rule about the file) and what is wrong |
| `functions`, `checked`, `fallbacks` | How many functions, how many were followed, and for each reason why not how many and the first |

- **For the project matrix ([#5630](https://github.com/buster14a/buster/issues/5630)):** a record is one more stage of the
  row with that `object_sha256`. A missing record is a missing stage, and a `pass` is never an execution that was verified.
- **For the linkers:** they can take the same hashes, in the order of their inputs. A pass on clang's objects says nothing
  about Wavefront's, and the reverse.
- **`fallbacks` are the tool's own.** An object doesn't say which functions `buster-wf-opt` left to `-O0`'s code, so
  `wf_objcheck`'s record can't either; the compiler's own does:

**The compiler's record (#6014).** `buster-wf-opt --opt-verify=FILE` does what [`--opt-verify`](#optimized-code-buster-wf-opt--o1-and-up-5829)
does and writes the same line for each object it writes, a batch's in order (`wf_opt_record.c`). Join the two on
`object_sha256`:

- `tool` is `buster-wf-opt --opt-verify`, `producer` and both hashes are the running compiler's, and `rules` is
  `BUSTER_WF_OPT_VERIFY_RULES`, for the IR verifier and [B2's checker](#b2s-checker-5834) together. `mode` is the level, with
  `-strict` under `--opt-strict`.
- `functions` counts what the unit's source defines and the object has, `checked` those that both checkers accepted. The others
  have `-O0`'s code: `fallbacks` has `--opt-report`'s reasons, or says that `--bisect-fn` left the function out.
- The hash is of the file, read back after it was written, so an output that isn't a regular file fails the unit.
- The verdict is always `pass`. A rejection fails the unit, which leaves no object to have a record. The file is emptied before
  the first unit is compiled, so it has no older run's records, and a batch that fails has those of the units before.
- An error of the command line changes no file, so an older record stays, as an older object does. `-O0` with a file is one, and
  so is a `FILE` that is also an input, an `-include` file, an object or a depfile of the compile, by whatever name. A header
  that the source includes isn't known yet, and isn't looked for.
- Hashing `sqlite3.c`'s object and the compiler takes about 25 ms; no other compile runs any of this.

`wf_gates --only objcheck` compiles its `-O2` objects so, and reads the two lists of records side by side in the units' order:
each object has its own record in both, with the same hash and count of functions, each of them checked or with a reason.

## The encoder (`wf_opt_enc_test`, #5829)

`src/buster/compiler/c_wavefront_opt_enc.c` turns the optimizing path's machine ops (`WfOptPhysMop`) into x86-64 code:
64 ops at a time through byte tables, every branch short at first, then the branches that don't reach widened until
none is left, then one compress per four ops. `c_wavefront_opt_enc.h` has the operand rules of every op, the job
interface and the memory contract. Give a job several small functions, so that batches are full. An op the encoder
can't express exactly (a pseudo-op, a register of the wrong class, a missing operand, an untied two-address op, a width
without a form) is refused with its index; nothing falls back or is guessed. K-Emit makes its jobs
([below](#optimized-code-buster-wf-opt--o1-and-up-5829)).

**Vector and mask instructions** ([#6125](https://github.com/buster14a/buster/issues/6125)) are the ops from 192 on.
`c_wavefront_opt_vec.h` has their record and the one list of them, 248 so far; no pass makes them yet. A job without one
runs the loop above alone. In a job with one, that loop runs with these ops blank, then a second one writes them and
sets every offset again. An instruction takes the shorter of its VEX and EVEX forms, counting the displacement, and VEX
when both are as long. It is refused when the job's `isa` has the features of neither, or its operands fit neither.

```sh
clang -std=c17 -O3 "${zen5[@]}" -fno-stack-protector -fno-strict-aliasing -Wall -Wextra -Werror -Wno-unused-function -Isrc \
    tools/wavefront/wf_opt_enc_test.c -o build/wf_opt_enc_test
./build/wf_opt_enc_test --self-test
./build/wf_opt_enc_test --dump sqlite3.wfir --check     # B2's stream for a dump of wf_opt_b1_test --dump-bin
./build/wf_opt_enc_test --dump sqlite3.wfir --iters 1000
```

The test prints each op as AT&T assembly from the operand rules, without the encoder's tables, has clang assemble it,
and has the encoder corpus's judge (`wf_opt_objsem.c`, [above](#the-encoder-corpus-5525)) compare the two objects, so
they may differ in length. No instruction may be longer than LLVM's, except `xchg` with `rax` and a shift by one, whose
one-byte-shorter forms the encoder leaves out, and a branch that these put out of `rel8`'s reach. `--self-test` covers
every op over its operands' edges, chains of branches around `rel8`'s limits, the refusals, page ends, and a changed byte
the comparison must notice. `--dump` leaves out the ops of B2's stream that aren't one instruction and says how many.

The names, lengths and operands of the vector instructions are listed again in `wf_opt_enc_vec_cases.c`, from the manual.
From that list the test makes ops that LLVM must agree with, no longer than either of LLVM's forms, and ops that are wrong
in each way an instruction can be, which must be refused. Which features a form needs is GNU `as`'s to say (`--as PATH`),
since LLVM's assembler takes them all: under each of 25 sets of features the encoder takes what `as` takes. The exception
is 31 instructions whose 16- and 32-byte EVEX forms `as` 2.42 to 2.47 takes without AVX512VL, against the manual. Which
instructions read the register that they write is the processor's to say, since LLVM's text and bytes are the same for both
kinds: the test runs each one twice, with other bits in that register alone.
`--vectors --iters N` times a stream of vector instructions alone.

On the 9700X the 189,082 encodable ops of `sqlite3.wfir` take 1.61 M `cycles:u` with relaxation, 8.5 an op, warm; #5520's
budget for the whole stream is 2.80 M.

## Optimized code (`buster-wf-opt -O1` and up, #5829)

`c_wavefront_opt_codegen.c` takes one captured function through B1, B2, K-Emit and the encoder, and appends it to the
engine's object, where the unit's other functions and data are too. A function that the path can't compile takes `-O0`'s
code. The driver says so only when asked:

- **`--opt-strict`** fails the unit at the first function that the path can't compile, with its name and the reason, and
  leaves no object.
- **`--opt-report`** prints the same for each such function, and the unit compiles.
- **`--opt-verify`** (#5524) runs the IR verifier on what B1 builds, and [B2's checker](#b2s-checker-5834) on its live
  rows, its selection and its allocation. A rejection is a fault of this compiler, so it fails the unit, and nothing takes
  `-O0`'s code instead. The code doesn't change, and `sqlite3.c` takes about twice as long. Without the option nothing runs.
  **`--opt-verify=FILE`** also writes [a record](#the-object-checker-wf_objcheck-5837) of each object to `FILE` (#6014).
- **`--opt-list`** prints `wf_opt_fn: INDEX NAME STATE` for each function: the index that `--bisect-fn` takes, and `optimized`,
  `optimized verified`, `O0` or `unused`.
- **`--bisect-fn=FIRST..LAST`** optimizes only the functions with these indexes. [`wf_opt_diff`](#differential-runs-wf_opt_diff-5524)
  searches with it.

Vector code for loops written in SPMD C, and for ISPC programs, has [a contract](../spmd.md). Wide vectors and masks in
registers, which it needs, have [a design](../wavefront-vectors.md). Neither is built yet.

A refused function leaves nothing in the object. Only the last step writes there, and a function that fails in it, at a
full section say, has its constants, data, relocations and symbols taken back (`wf_opt_codegen_append`).

**What falls back:** complex and binary128 values, aggregates passed at an alignment above 64 bytes or returned at one above
16 (vectors are not), with an AVX target a packed structure of a 32- or 64-byte vector as a named argument (its place on the
stack has another alignment than the register's class), inline assembly but for the forms below, atomic updates that need a
compare-exchange loop, variably modified types but for the arrays that `wf_b1_lowers_vla` names, tables of label differences
and thread-local ones of labels, `__builtin_signbit`, and calls of an `always_inline` function that nothing defines but inline
([above](#calls-of-always_inline-functions-are-expanded-where-they-stand-5830)). The report names the assembly's template and
the called function. c-testsuite, `sqlite3.c`, `shell.c`, Lua and RAD have none of these (#5994).
`-g`, `-fPIC` and `-ffast-math` still refuse the unit. B1 reserves room for a function's IR by its tokens, and builds one that
needs more again with eight times as much.

**Checks come first.** `-O0`'s lowering has the constraint checks (#5564), and they are off while it builds the IR. So each
function is lowered by `-O0` first. An error is the unit's, with `buster-wf-cc`'s message. Otherwise the object goes back to
where it was (`wf_opt_codegen_rewind`), and the function is optimized. A static or inline function that only `-O0`'s code
called is checked at the end.

**B1 folds constants** as it emits (`wf_b1_fold`): integer operations and conversions of up to 64 bits on constants, and
operations that a constant leaves without effect. A multiplication by a power of two is a shift, which an address can hold. A
division by zero, one that overflows, and a shift past the width stay as they are, since they may never run.

**K-Emit** (`c_wavefront_opt_emit.c`) turns B2's allocated operations into the encoder's, one instruction each:

- **Frame:** `-O0`'s prologue with `%rbp`, which `.eh_frame` describes, then pushes for `callee_saved_mask`, B2's locals and
  spill slots, and the outgoing arguments at `%rsp`.
- **Layout:** blocks in B2's order, without jumps to the next one. An edge's moves go into its only predecessor or successor,
  on the branch's fall-through path, or into a stub after the function.
- **Calls and parameters** are parallel copies by the System V classes that the IR has for each aggregate. The classes of
  memory say what the argument's place is a multiple of, 8, 16, 32 or 64. A function that passes one aligned to more than 16
  rounds `%rsp` down once, in its prologue and after each `alloca`, since the frame is addressed from `%rbp`. One aligned to
  more than 64 falls back.
- **`switch` (#5828):** `-O0`'s rule. From 48 cases, over a span of at most 10 times the values they cover and 4,096 entries,
  a table of 32-bit offsets follows the `jmp`; smaller and sparser ones are compared case by case.
- **Thread-local objects (#5994):** B2 names one as `[symbol + offset]`, like any other, and a pass over the finished stream
  makes the operand this thread's (`wf_ke_thread_locals`). One that the unit defines is `%fs:symbol@tpoff+offset`
  (local-exec). Another's distance from the thread pointer is read from the global offset table (`@gottpoff`, initial-exec)
  into the register that the operation fills, one that the function doesn't use, or one that is pushed and popped around it.
  Nothing it adds changes a flag. A unit without thread-local objects skips the pass.
- **Instructions that C has no operator for (#5994)** are three IR operations, `x86.un`, `x86.bin` and `x86.sys`, whose
  `enum WfOptX86` says which. The scans, counts and swaps, `bzhi` and the prefetches are one machine operation with registers
  like any other (`WF_MOP2_X86`). `cpuid`, `xgetbv` and `cmpxchg16b`, whose registers are fixed, have their operands and
  results in 16 to 40 bytes of the frame, change what a call may change, and put `%rbx` back (`WF_MOP2_X86_SYS`).
  `__builtin_ctz` is `bsf` with the prefix that makes it `tzcnt` where the processor has that: they differ for 0 alone, which
  is undefined. `popcnt` and `lzcnt` need a `-march` that has them; without it a count is sums over pairs, fours and eights.
- **Vectors (#5994, `c_wavefront_opt_b1_vec.c`):** one of 16 bytes is a value in a vector register, the IR's `v128`. One of any
  other size is an aggregate in memory, passed as `-O0` passes it, and an operator computes it in pieces of 16, 8, 4, 2 or 1
  bytes. The operations are two of the IR's, `vec.un` and `vec.bin`, whose `enum WfOptVec` says which instruction, and one
  machine operation (`WF_MOP2_VEC`). They are all baseline x86-64 (SSE2), whatever `-march` says, and what that lacks B1 makes
  of several, as the [table below](#instructions-outside-baseline-x86-64-5981) has it and for bytes too: products, shifts by
  one count and unsigned comparisons. Division, remainder and a shift by a count for each lane go lane by lane in general
  registers. Signed lanes wrap.
  - A list's lanes are put together in registers, not stored one by one and then loaded as a whole. Constant lanes are one
    constant.
  - A subscript with a constant reads a lane from the register. A variable whose lanes the function assigns to by subscript has
    an object, in parentheses or not, and so has one whose address is taken. A lane that a `_Generic` list with a comma after
    it chooses, `_Generic(0, int: v[0], default: w[0]) = x`, isn't recognized: that function falls back.
  - A cast between a vector and a scalar of its size keeps the bits. `-O0`'s code gets that wrong (#6038).
  - **Builtins:** every one that `-O0`'s lowering knows. One of 16 bytes is an operation of `vec.un` or `vec.bin`, which names an
    instruction outside baseline x86-64 only when the source does (`pshufb128`, `palignr128`, the `sha` ones). One of 32 bytes
    is made of two halves. `sha256rnds2`, whose third operand is `xmm0`, and the ones of 64 bytes are `x86.sys`, on a block
    in memory that has the operands or their addresses. The latter are AVX-512 instructions on `zmm16` to `zmm18` and `k1`,
    which K-RA never gives out. They load an operand 16 bytes at a time, as copies of an aggregate store it: one load of what
    four stores wrote waits for them (15.6 M waits and 138 M cycles against 1.7 M and 87 M in a loop on Zen 5). A masked load
    doesn't touch the bytes that its mask leaves out.
  - `__builtin_shufflevector` makes each piece of 16 bytes by one load, unpack, `pshufd` or `shufps` where one does, and else
    lane by lane. A lane that may be anything is zero there.
  - Nothing is inlined, so each of `<immintrin.h>`'s functions is still a call.
- **Inline assembly:** the empty template, `cpuid` and `xgetbv`, in the operands' forms that `-O0`'s lowering accepts
  (`wf_sink_asm_cold`). An empty template evaluates its operands in order, ties outputs to inputs and emits no instruction.
  `keep` operations say that it has their values and may use memory, so that nothing is moved across it or left out.
- **Alignment above 16 bytes,** asked for by `aligned`, `_Alignas`, a typedef or a type: the frame stays aligned to 16, and
  the object gets as much room more and an address that is rounded up once.
- **Target:** K-Match has the driver's `isa_mask`. For baseline x86-64 a variable shift takes its count in `%cl`, and there is
  no BMI instruction.

**Gates** (`tools/wavefront/wf_gates_opt.c`, in `wf_gates`' `self`, `ctest`, `sqlite`, `lua`, `musl` and `rad`), all with
`--opt-verify`, and at `-O2` where nothing else is said:

- c-testsuite's 220 programs, SQLite with its shell in both configurations and Lua's five scripts, with `--opt-strict`, at
  `-O1`, `-O2` and `-O3`. `-O1` has no strict aliasing and so code of its own. `-O3`'s objects are `-O2`'s today, and objects
  that are another level's byte for byte aren't run again.
- RAD's five programs with `--opt-strict`, so that no function takes `-O0`'s code, on the eight official tests, whose files must
  be those of clang's build.
- musl's 1,336 units, and its run set against clang's build. 606 of their functions take `-O0`'s code, mostly for inline
  assembly, and `BUSTER_WF_OPT_MUSL_FALLBACKS` has the number.
- `tests/wavefront/opt_exec/verified.c`: valid functions that a verifier once rejected.
- `tests/wavefront/opt_exec/builtins.c`: every vector builtin and shuffles of each kind, at `-march=x86-64` and `-v4`. A part whose
  instructions the processor lacks is left out and named on the last line. A masked load ends at a page that can't be read.
- `tests/wavefront/opt_exec/vectors.c`: vectors of 4 to 64 bytes with every type of lane, at `-march=x86-64`, `-v3` and `-v4`:
  each operator on values at the ends of a lane's range, lists, subscripts, casts, choices, calls, and more vectors than there
  are registers. The value fixtures `vector_*.c` have the operators on values in range.
- A function whose IR needs more room than its tokens suggest.
- Every fixture of `tests/wavefront/values` against clang. `wf_opt_fallbacks` lists the fixtures with functions that fall back
  and how many each has, so a change either way is a change of that table.
- `tests/wavefront/opt_exec/late_refusal.c`: functions refused in the last step, before and after functions that aren't,
  give the object that `--bisect-fn` gives when it keeps them from being optimized. Their `always_inline` calls are expanded
  in both.
- `tests/wavefront/opt_exec/inline_late.c` and the value fixtures `always_inline_c99.c`, `always_inline_needed.c` and
  `always_inline_scope.c`: functions that nothing defines but inline
  ([#6080](https://github.com/buster14a/buster/issues/6080)), at each level and, at `-O2`, with `--bisect-fn` ending after each
  function in turn. The first program calls its functions before it defines them.
- `tests/wavefront/opt_exec/abi.c`: 21 aggregates, vectors of 1 to 64 bytes, narrow integers, `__int128`, `long double`, `va_arg` and calls without a
  prototype, between every two of clang `-O0`, clang `-O2`, `buster-wf-cc` and `buster-wf-opt`. Also the address in `rax` of an
  object that is returned in memory (#6145).
- `tests/wavefront/opt_exec/wide_abi.c`: 32- and 64-byte vectors, and aggregates that hold them, between every two of clang,
  gcc, `buster-wf-opt -O0` and `-O2`, for `x86-64-v3` and `x86-64-v4` ([below](#vectors-wider-than-16-bytes-with-an-avx-target-5849)).
- `tests/wavefront/opt_exec/wide_local.c`: the same by value within a unit against clang, at `-O0` and `-O2`.
- `tests/wavefront/opt_exec/thread_local.c`: ten types of thread-local object, loaded, stored, stepped, compared, converted
  and pointed to in this unit, another one and a shared library, and the places where an access has no spare register or lies
  beside a comparison, a jump table, stack arguments or `alloca`. It runs in three threads, linked by `buster-ld` and by
  clang's linker with `-no-pie` and `-pie`.
- One of the value fixtures is for this path alone and not in `wf_vl_units`, since `buster-wf-cc` gets what it tests wrong:
  `x86_builtins.c` (#5996), whose operations run with more values alive than there are registers.
  `__builtin_prefetch`'s four hints and the lock of `cmpxchg16b`, which output can't show or shows by luck, are read back from
  the object.
- The required diagnostics (#5564) from `buster-wf-opt`, as from `buster-wf-cc`.
- No instruction outside baseline x86-64 for the default target: `wf_opt_baseline` has every mnemonic that may appear, and a
  build for x86-64-v3 must fail the same check. A new mnemonic is added there once it is known to be in the baseline.
  Objects with functions that fall back are checked too, and `buster-wf-cc`'s object of every value fixture
  ([below](#instructions-outside-baseline-x86-64-5981)). `wf_opt_fallbacks` has the instructions outside it that a fixture's
  source asks for, by mnemonic and count, and how many of them are in functions that `--opt-report` doesn't name.

## Instructions outside baseline x86-64 (#5981)

`buster-wf-cc` compiles for baseline x86-64, whatever `-march` says, and its macros say so. Its code has an instruction outside
that only where the source asks for one, by inline assembly or a `__builtin_ia32_*` intrinsic. One exception is left: a
16-byte `__atomic_compare_exchange_n` is `cmpxchg16b` without `-mcx16`
([#6000](https://github.com/buster14a/buster/issues/6000)). What the baseline has no instruction for is a sequence of the
ones it has (`c_wavefront_c17_cold.c`):

| Operation | Instead of | Sequence |
| --- | --- | --- |
| 32-bit lane `*` | `pmulld` (SSE4.1) | two `pmuludq`, for even and odd lanes, and their low halves |
| 64-bit lane `==`, `!=` | `pcmpeqq` (SSE4.1) | `pcmpeqd` of both halves |
| 64-bit lane `<`, `<=`, `>`, `>=` | `pcmpgtq` (SSE4.2) | `pcmpgtd` of the high halves, or the borrow of `psubq` where they are equal |
| `__builtin_popcount`, `l`, `ll` | `popcnt` | pairwise sums and a multiplication, with one scratch register |
| `__builtin_floor`, `__builtin_ceil` | `roundsd` (SSE4.1) | truncation through a 64-bit integer below 2^52, corrected by 1, with `x`'s sign; a signaling NaN becomes quiet and raises `FE_INVALID` |

- The population count saves its scratch register: an assignment's or a shift's value can be live in `r11`.
- With `buster-wf-opt` and a `-march` that has them, functions that take `-O0`'s code keep `popcnt` and `roundsd`; the vector
  operations have one sequence for every target.
- The value fixture `baseline_isa.c` compares all of them with clang.

## Casts and wide lanes of GNU C vectors (#6038)

A vector is an object in memory in `-O0`'s code, so a cast between a vector and an integer of its size moves bits between a
register and a frame slot (`wf_emit_vec_cast_cold`); an operand already in memory, `__int128` included, only changes its type.
A cast to or from anything else (another size, a pointer, a floating type, `_Bool`, a structure) is refused, as gcc does; clang
accepts only `_Bool` from a one-byte vector. A static object takes the integer's value in the same way, also where the vector is an array's
element or a member without braces; values that need more than 64 bits wait for
[#6011](https://github.com/buster14a/buster/issues/6011). There `wf_vec_static_check_cold` refuses the same casts, and also
arithmetic on vectors (`-(V)5LL`), which gcc and clang fold and the constant evaluator would carry from lane to lane.

`++` and `--` on a vector add or take one in every lane, as gcc does; clang refuses them in C. Lanes of 16 bytes (`__int128`,
`long double`, `__float128`) have no SSE2 instruction: `+`, `-` and unary `-` run the scalar operation lane by lane
(`wf_emit_vec_wide_cold`), and their other operators but `&`, `|`, `^` and `~` are refused.
`tests/wavefront/values/vector_cast.c` is compared with clang and `extra/vector_incdec.c` with gcc.

## Vectors wider than 16 bytes with an AVX target (#5849)

With an AVX `-march` or `-mavx`, `buster-wf-opt` passes and returns a 32-byte vector in a `ymm` register, and with AVX-512 a
64-byte one in a `zmm`, as the x86-64 psABI says, and so too a struct or union whose value is one such vector
(`WF_SYSV_WIDE`, `wf_opt_wide_class_cold` in `c_wavefront_opt.c`):

- **The class** comes from every eightbyte of every member. The aggregate takes the register if a vector of its whole size is
  at its start and any other member is `float` or `double` in the first eightbyte or a vector at the start. An integer, a
  pointer, a bit-field or a second element that reaches further puts it in memory. An empty member or an array of no elements
  counts for nothing. A vector of `__int128` is in memory.
- **Arguments:** the first eight, together with the other floating-point ones. What is left over goes in memory at the type's
  alignment. A variadic function's unnamed argument is always in memory, and so `va_arg` reads it from there. A function
  without a prototype gets its arguments in registers.
- **A parameter's address:** a parameter that came in a register gets a slot at a multiple of 16, and one at its type's
  alignment if the function takes its address, by `&` or as an array member's value (`wf_align_wide_params_cold`). That
  realigns the frame as an over-aligned local does, with the same two limits.
- **Without AVX,** or for a 64-byte vector without AVX-512, all of these stay in memory, as with gcc.
- **Optimized code** has the value in memory, as every vector but a 16-byte one (#5994), and moves it to and from the register
  at a call, a parameter and a `ret` (the IR's classes `WF_IR_ABI_VEC32` and `WF_IR_ABI_VEC64`, `wf_ke_ymm_zmm`). A packed
  structure of one as a named argument is the exception: a function that passes or takes it falls back.

`buster-wf-cc` ignores `-march` and has none of this code.

clang 23 and gcc 13 disagree with each other in five places. Wavefront does what the psABI says, so a call between its code
and the other compiler's fails there, as one between clang's and gcc's does:

| What | psABI and wavefront | Differs |
| --- | --- | --- |
| a union of a vector and an array of over 16 bytes (`int[8]`) | memory | clang: a register |
| a struct of a vector and an empty member or an array of no elements | a register | clang: memory |
| a variadic function's named vector | a register | clang: memory |
| a 64-byte vector returned without AVX-512, or any wide one without AVX | memory | clang: two or more registers |
| a variadic function's unnamed union of a vector and a shorter member | memory | gcc: a register, and its own `va_arg` crashes gcc |

`opt_exec/wide_abi.c` passes 38 types between every two of clang, gcc and both of `buster-wf-opt`'s paths, and what the first
three rows name between gcc and `buster-wf-opt` alone.

## Differential runs (`wf_opt_diff`, #5524)

`tools/wavefront/wf_opt_diff.c` compares programs from `buster-wf-cc` and from `buster-wf-opt` at `-O1`, `-O2` and `-O3` with
clang's, and names the function that a wrong one is wrong in.

```sh
clang -O2 -Wall -Wextra -Werror tools/wavefront/wf_opt_diff.c -o build/wf_opt_diff
# Csmith's programs for the seeds 1 to 1000 (Ubuntu: apt install csmith libcsmith-dev)
build/wf_opt_diff csmith --seeds 1..1000 --wf-cc build/buster-wf-cc --wf-opt build/buster-wf-opt --objcheck build/wf_objcheck
# YARPGen's, with the generator at the revision below
build/wf_opt_diff yarpgen --seeds 1..1400 --known tests/wavefront/opt_exec/yarpgen_known.tsv --yarpgen BIN --wf-cc build/buster-wf-cc --wf-opt build/buster-wf-opt --objcheck build/wf_objcheck
build/wf_opt_diff units --wf-opt build/buster-wf-opt a.c b.c    # given programs
# A unit of a larger program: COMMAND ends with 0 when the program with the object $OBJECT is right
build/wf_opt_diff bisect --wf-opt build/buster-wf-opt --test './check.sh "$OBJECT"' -- -O2 -c unit.c
build/wf_opt_diff self-test --wf-opt build/buster-wf-opt
```

- **An answer** is a program's exit status and what it prints. clang's at `-O2` and `-O0` must agree and come within a second,
  or the program is left out and counted: about one in seven of Csmith's never ends. YARPGen's always end, and get 5 seconds. A run that compares fewer than half of
  its programs fails.
- **`buster-wf-opt`** has `--opt-strict` and `--opt-verify`, so a function that takes `-O0`'s code or that a verifier rejects is
  a failure too. A level whose object is another level's isn't run again.
- **`--objcheck BIN`** also puts each object through [the object checker](#the-object-checker-wf_objcheck-5837). Together with
  `--opt-verify` that is the optimizing path's certificate (`wf_opt_cert` in #5524): the allocation against the IR, then the
  object's bytes.
- **A wrong program** first goes through clang's sanitizers, and is left out if one stops it.
- **The search** runs the program with the first K functions optimized and the rest from `-O0`'s lowering, and halves the range:
  at most `ceil(log2(functions))` programs, after one with nothing optimized and one with everything. It names the function
  whose optimized code is wrong, or, when the program is right only with everything optimized, whose code from `-O0` is. The
  report says whether that function alone makes the difference.
- **`--known FILE`** lists failures that have an issue: `CASE TAB COMPILER TAB RESULT TAB #ISSUE`, the result being how the
  report's text begins (`wrong: it prints something else`, `malformed: callee-saved: func_1`). A failure that isn't listed
  fails the run. So does a listed one that is right, that fails in another way, or whose program is left out or isn't in the
  run. A fix removes its lines.
- **Csmith's options** go by the seed (`diff_csmith_sets`), so that a range of seeds covers floats, deep expressions, many
  inline functions, builtins and programs without volatile objects.
- **YARPGen** (#6036) is pinned at `1adb290f453505838f3aa33dc571f292b0c1810f` of `intel/yarpgen`, the revision of the
  [earlier campaigns](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/typed-interpreter-176-2026-11-05),
  and gets `--std=c --out-dir=. --check-algo=hash --seed=N`. Ubuntu has no package of it, so `--yarpgen` names a build. It writes
  `init.h`, `func.c` and `driver.c`. `case.c` includes `func.c` and then `driver.c`, so a program is one unit, and the search
  for a wrong function covers both files. The self-test runs the mode with a script in the generator's place. No gate runs it.
  Its seeds are also Csmith's, so its known failures have a list of their own, `opt_exec/yarpgen_known.tsv`, for the seeds 1 to 1400.
  Build it with `cmake -DCMAKE_CXX_COMPILER=g++`: clang 23 has a warning that its `-Werror` stops at. Those seeds took 14 minutes
  on 4 CPUs: 1,123 are compared, of which 1,097 are right at every level, 26 are refused as listed and none is wrong. The other
  277 have more data than clang links in the small code model ([record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/wavefront-opt-yarpgen-6036-2026-12-22)).
- **A generated program is always new.** With `--dir`, a seed's files from an earlier run are removed before it is generated again.
- **`--dir DIR`** keeps the files of a failed program: the source as `case.c`, each compiler's object, output and messages.

`self-test`, in `wf_gates`' `self` gate, plants faults: a wrapper damages one function's code in the object, only if
that function was optimized. The search has to name each one's function in time, for 1 to 100 functions.

**The `csmith` gate** (`wf_gates --only csmith`) runs the seeds 1 to 160 with `tests/wavefront/opt_exec/csmith_known.tsv`, about a
minute on four CPUs. The merge queue has it in `t1`. New seeds find new faults: run other ranges after a change to B1, B2 or
K-Emit.

## Generated expressions and initializers (`wf_gen`, #5638)

`tools/wavefront/wf_gen.c` draws small C programs in the lowerer's own problem areas and compares `buster-wf-cc`, or any other
compiler, with clang and gcc at `-O0`.

```sh
clang -O2 -Wall -Wextra -Werror tools/wavefront/wf_gen.c -o build/wf_gen -lm
build/wf_gen run --mode init --cases 1..2000 --known tests/wavefront/gen/known.tsv    # build/buster-wf-cc unless --wf-cc names another
build/wf_gen run --mode expr --cases 6001..12000                                      # new cases: every failure is shrunk
build/wf_gen run --mode expr --cases 1..2000 --wf-cc build/buster-wf-opt --wf-arg --wf-opt --wf-arg -O2
build/wf_gen replay init:01213007011                                                  # one program, and the verdict
build/wf_gen self-test
```

- **`init`** draws a type (scalars, arrays, nested and anonymous structs and unions, bit-fields, `packed`) and an initializer for
  it (inner braces left out, designators with paths, ranges, overrides, strings, address constants), for an object at file scope, a
  static local or an automatic one, and compares the object's bytes.
- **`expr`** draws an expression: every binary and unary operator, casts, calls, `&&`, `||`, `?:`, comma, assignments, `++` and
  `--` over eleven types and two bit-field types, operands in seven storage forms, up to twelve pending operands, in six contexts.
  It compares the value and that of each variable that was assigned. The generator evaluates each node as it draws it and never
  keeps an undefined one, and clang and gcc must both give its value (`model` is the verdict when they don't).
- **Tape.** A program follows from a list of small choices, 0 being the simplest. A case's number seeds the list, and a token holds
  it. Shrinking edits the list and generates again, up to 200 candidates in a unit, so it takes seconds, and each candidate is a valid
  program. Equal shrunk programs are printed once.
- **Unspecified bytes** aren't compared: the stack holds another value before each case for each compiler, so the padding of an
  automatic object differs between clang and gcc.
- **A failure is judged again alone**, since one wrong case can damage its neighbours. One that is right alone is `beside`: it fails the
  run too, and its report has the unit's `--cases` range and what was wrong there. A program under test that answers every case and
  then doesn't end with 0 fails its last case, or, where that case fails already, the run itself, which no list can allow; a reference
  program that does stops the run.
- **`--known FILE`** has `MODE TAB CASE TAB RESULT TAB #ISSUE`, and `-` for the issue of each case that clang and gcc leave out (`invalid`,
  `disagree`), so with a list a case that stops being compared fails the run. A failure that isn't listed fails it, and so does a listed one that is
  right, fails in another way or isn't in the run. A fix removes its lines; `replay` or a run without `--known` shows a case's
  program. A change to what the generator draws needs a new list.
- **The last lines** count the cases that each compiler completed. Without a list, a run that compares fewer than half of its cases fails.

`self-test` plants a wrong constant, a wrong operator, a crash, refusals, a wrong constant only in units of several cases and a wrong
exit status in clang, and a refusal in gcc. The run must find each and fail. **The `gen` gate** (`wf_gates --only gen`) runs it and then the cases of `known.tsv`: 2,000 initializers and 6,000
expressions. It runs only when named. **The nightly snapshot's run** names it on the 9700X, after the
wavefront block's measurements are kept (`9700x.yml`), so a failure fails that run without losing them; pull requests and the merge
queue don't run it. The list holds for gcc 15 and later. Earlier ones zero the rest of a union, which C leaves unspecified, so with them
the case 1451 is taken for wrong and the gate fails. Not covered: `__int128`, `long double` and
vectors in expressions, variable length arrays, flexible array members, and the ABI harness of #5638.

## Switch dispatch: jump tables (#5744)

`wf_emit_switch_dispatch_cold` (`c_wavefront_lower.c`) emits a `switch` with at least 48 cases whose values span at
most 10 times the values its cases cover (a `case a ... b` range covers its span), and at most 4,096 values, as a bounds
check and a jump through a table of 32-bit entries in `.text` right after the `jmp *%rax`. Every other switch keeps the
linear `cmp`/`je` chain. Each entry is a raw 4-byte mop flagged as a branch, so the tile's label resolution writes it
as the case label minus the entry's own end: no relocation, no `.rodata`. The dispatch is `sub $lo` (`movabs` through
`r11` when a 64-bit `lo` needs it), `cmp $(n-1)`, `ja default`, `lea table+4(%rip),%r11`, `lea (%r11,%rax,4),%r11`,
`movslq -4(%r11),%rax`, `add %r11,%rax`, `jmp *%rax`. A value two cases hold goes to the first, as in the chain. The
value fixture `switch_table.c` covers each edge of the rule and every selector width. The census reads each entry as
an edge to its label, as it read the chain's `je`.

The 48-case floor is measured on the 9700X
([record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/switch-jump-tables-2026-12-21)):
with the issue's floor of 4, speedtest1 gained as much but radbin lost 1.5% of its cycles to 12% more mispredicts, in
the loops after RAD's ~40-value DWARF form switch. The likely reason: a chain's taken `je` tells the branch history
which value matched, the table's one `jmp` only which label, and that switch's values share labels.

## Inline assembly templates (#5574)

`wf_lower_inline_asm_cold` emits the closed set of musl and compiler templates it recognizes (the empty one
(below), `pause`/`hlt`/`mfence`/`syscall`, atomics, bit scans, SSE conversions, x87
`fabs`/`fsqrt`/`frndint`/`fprem`/`fprem1`/`fistpll` and CRTJMP). Any other statement template stops the compile with `'<template>' unsupported inline
assembly`, naming the template, and a file-scope `__asm__` (or GNU `asm`) does the same through
`wf_fail_file_scope_asm_cold`; neither writes an object.

Each template is matched whole (after collapsing whitespace), never by prefix or substring, and only with the
operand count, constraint strings and operand types its bytes were written for (`wf_asm_shape_cold`,
`wf_asm_op_class_cold`): the atomics take 32- or 64-bit integers or pointers of one size, `lock ; incl`/`decl`
32-bit and `incq`/`decq` 64-bit, `bsr` and `mov %%fs:0` 64-bit, the SSE forms floats or doubles as their mnemonic
says. `syscall` takes at most one `"=a"` output and the inputs `"a"`, `"D"`, `"S"`, `"d"`, then `"r"` register
variables bound to `r10`, `r8` and `r9` in that order. `cpuid` takes `"=a"` or `"+a"`, `"=b"` (or `"=r"` in clang's
`<cpuid.h>` template, which swaps `rbx` through it), `"=c"` or `"+c"` and `"=d"`, with the leaf as an `"a"` or `"0"`
input unless eax is in-out and an optional subleaf as `"c"` or `"2"`. A statement of more than 16 operands is
refused, and so are `asm goto` and a statement whose operand lists don't parse. Until this matching, musl's
`a_store` (`mov %1, %0 ; lock ; orl $0,(%%rsp)`) contained `lock ; or` and was compiled as an atomic OR, so every store that clears or overwrites bits kept the old ones: `pthread_spin_unlock`
left the lock held, as did the lock releases in `pthread_barrier_wait`, `pthread_cond_timedwait` and
`pthread_create`'s thread list (ordinary mutex unlock uses `a_swap` and was unaffected); 15 of musl's units changed,
every other object is byte-identical. The musl gate's run set now also runs musl's normal-mutex and spin-lock fast
paths (lock, trylock while held, unlock, reacquire) against clang's objects, which main's lowering fails. `tests/wavefront/values/gnu_asm.c` checks musl's atomics and both
`cpuid` forms against clang, and the `values` suite refuses bswap, `xchgl`, `addl`, both file-scope
spellings and near misses of musl's forms (`xaddl`, other `cmpxchg` operands, a `char` `cmpxchg`, `incl` on a
`long`, a 16-bit `bsf`, a `syscall` `"r"` input that is no register variable, a three-output `cpuid`, `pause` with
an operand).

**The empty template** (#5856) has no instruction, so its statement does what its operands ask for
(`wf_lower_empty_asm_cold`): it evaluates the outputs' objects, then the inputs, each once and in the order written,
and then stores the tied values, so crossed ties read every input first. A `"+"` operand is tied to itself, a memory
operand stays in place with its address evaluated, and clobbers do nothing more at `-O0`. A plain
variable in a register of its own, or a local that isn't `volatile`, and a constant need no code when they aren't
tied, so musl's barriers keep their bytes; a file-scope or static variable in a register operand is read, since its
name doesn't record `volatile` (#5862).

- **Constraints:** `r`, `q`, `Q`, `R`; `a`, `b`, `c`, `d`, `S`, `D`; `x`, `v`; `t`; `m`, `o`; `i`, `n` (inputs);
  `g`, `X`; any mix of them, `&`, and alternatives (`"+r,m"`) on operands that aren't tied. An input is tied by the
  output's number or `[name]`, or by naming the same single register (`"=a"(x) : "a"(y)`).
- **Tied values:** an integer or pointer is truncated or **zero-extended** to its output's width whatever its sign, as
  gcc and clang do at `-O0` (gcc leaves the upper bits of a narrow *rvalue* unspecified; the engine follows clang). A
  `_Bool` output takes the low byte. A floating, `__int128`, struct, union or vector value needs an output of its own
  type (`__int128` also truncates to an integer). A bit-field output keeps its width's low bits.
- **An output with no tied input** has an unspecified value in C: its object is evaluated and keeps its old value.
- **Refused:** the forms where gcc and clang differ or one refuses (a floating value tied to another type, a
  `__int128` output of a narrower input, a signed bit-field or a register variable as a tied input, `"=m"` tied to
  another object, alternatives with a tie), an output that reads a register (`"=a"(x)` alone, `"=r"` of a register
  variable), a value its constraint can't hold, and every other constraint letter. A register variable is known by the
  local's assembler name, which an identifier keeps for the rest of the unit, so a later plain local of that name is
  refused in those forms too.

`tests/wavefront/values/empty_asm.c` is a matrix of constraint, type and storage class with the multi-operand forms,
bit-fields, `volatile` reads counted by page faults, Linux's `OPTIMIZER_HIDE_VAR` and `RELOC_HIDE` and benchmark barriers. It prints the same with clang and
`gcc -O0`; the `values` suite compares it with clang and checks the refusals.

## Aggregate zeroing through xmm15, copies through r11 (#5287)

Zeroing of 16 to 504 bytes (`wf_emit_zero_slot_cold`) is `xorps xmm15, xmm15` and one SSE2 `movups` store per 16
bytes, the last ending at the slot's end; 512 bytes and more keep `rep stosq`. `movups` is baseline x86-64 (no ISA
flag); `xmm15` is caller-saved and the engine's floating-point code uses `xmm0`..`xmm7` only. The store is
`WF_MOP_MOVUPS_STORE` in the encoder's `0F_DS` format (`REX 0F 11 ModRM disp`, with its disp8 and disp0 narrowing and
the SIB fallback). Copies of 9 to 64 bytes (`wf_emit_rep_movsb_cold`) are 8-byte moves through `r11`, a 4-byte
remainder moved alone and any other as an 8-byte move ending at the size; an `[rsp+disp]` operand (stack arguments)
is raw bytes. A copy whose destination starts inside its source on the same base, or with an overlapping remainder
ends inside it, and copies past 64 bytes keep `rep movsb`.

Copies stay out of `xmm15`: the engine writes most aggregates field by field with 8-byte stores, and on Zen 5 a
16-byte load spanning two of them doesn't forward. `radbin --rdi raddbg` (one thread, radbin built by the engine) ran
16.4% slower with `movups` copies of 16 to 64 bytes, with `ls_bad_status2.stli_other` up from 53 M to 137 M; with these
8-byte copies and `movups` zeroing it ran 3.8% to 4.9% faster than before (9700X, buster-performance
`wavefront-5287-zero-copy-2026-12-21`).

## Complex types (#5562)

The `-O0` engine compiles `float`, `double` and `long double _Complex` and leaves C17 6.10.8.3's
`__STDC_NO_COMPLEX__` undefined. With `--wf-opt` a function that has a complex value takes this code (#5956). A complex type is a synthetic struct with no fields (`wf_make_complex_type_cold`):
two elements' size and alignment, `vec_elem_ty` its element type and `is_vector` false, so it keeps the baked
24-byte `WfStructInfo`. Its values live in memory like other aggregates, and every operation
(`wf_emit_cx_binop_cold`, `wf_emit_cx_unary_cold`, `wf_emit_cx_part_cold`, `wf_cx_convert_cold`,
`wf_cx_to_real_cold` in `c_wavefront_c17_cold.c`) reads its operands' parts from memory, computes in
`xmm0`-`xmm3` or on the x87 stack and writes a fresh frame slot, clobbering no general register but R11 (and those a
real operand's conversion or a library call uses, which save and restore them). Semantics follow clang -O0:

- **ABI:** `float _Complex` is one SSE eightbyte (`xmm0` packed), `double _Complex` two (`xmm0:xmm1`), `long double
  _Complex` the class `WF_SYSV_X87_PAIR`: in memory as an argument, in `st(0)` (real) and `st(1)` (imaginary) as a
  return value. A complex member of a struct marks the eightbytes it touches SSE.
- **Arithmetic:** the usual arithmetic conversions give the complex type of the operands' common real type. `+` and
  `-` work by parts, and a real operand contributes no imaginary part (`a - z` negates `z`'s imaginary part, keeping
  signed zeros). `*` and `/` by a real operand work by parts. Two complex operands multiply and divide through
  libgcc's `__mulsc3`/`__muldc3`/`__mulxc3` and `__divsc3`/`__divdc3`/`__divxc3`, as do a real dividend and a complex
  divisor, so Annex G's infinities and NaNs match. `==` and `!=` compare both parts, unary `-` flips both signs, `~`
  (GNU) conjugates, `!` and conditions test either part against zero, and `++`/`--` add or subtract 1 from the
  real part. GNU `__real__`/`__imag__` are in `wf_emit_cx_part_cold`.
- **Parts and operators:** GNU's `__real__` and `__imag__` (also spelled without the final `__`,
  `__real`/`__imag`) are keyword token kinds recognized when interned (`wf_kw_kind_for_eng`), kept in the keyword
  range so the preprocessor keeps treating them as identifiers for stringizing, pasting and macros, and given
  `BUSTER_WF_ROLE_UNARY` so expressions parse them like unary `-`. On a complex value they yield the addressed part
  as an lvalue of the element type (`__real__ z = x`, `&__imag__ z`, `__imag__ p->d`, `__real__ arr[i]`); on an
  arithmetic value `__imag__` yields a +0 of its type and `__real__` the value itself. `wf_emit_cx_part_cold` emits
  those, constant initializers fold them in `wf_float_init_cast_term_cold` and `wf_float_init_group_cold`, integer
  constant expressions in `wf_eval_const_expr_typed_cold`, and their addresses in `wf_eval_global_addr_cold`;
  pointers and other aggregates fail with a diagnostic.
- **Conversions:** to a complex type takes a real value and +0, or the parts converted through one correctly rounded
  x87 store. A complex value converted to a real type gives its real part, to `_Bool` whether either part is nonzero.
  Assignments, initializers, arguments, returns and conditional-operator arms convert this way.
- **Constants:** an imaginary constant (`1.0i`, `2.5iF`, `1.0fi`, `0x1p-3j`, `1e3iL`) is a complex value with a +0
  real part, float with an `f` suffix and long double with `l`. Static initializers fold complex constant
  expressions in `wf_float_init_group_cold` (`WfFloatVal`'s imaginary part); braces around a complex initializer give
  its real and imaginary parts, as clang's extension does. `__builtin_complex(re, im)` (glibc's and musl's `CMPLX`)
  makes a value from two real floating operands of one type.

GNU's `__complex__` and `__complex` alternate spellings of `_Complex` are recognized as the same keyword token in
`wf_kw_kind_for_eng`, so they compile the supported element types and refuse integer ones identically. Integer complex
types (`_Complex int`, GNU, and its `__complex__`/`__complex` spelling), integer imaginary constants (`1i`, including
in unevaluated `sizeof`, `_Alignof`, `_Generic` and `__typeof__` operands) and imaginary constants in a `#if`
expression fail with a diagnostic. Dormant macro bodies, skipped groups and stringized or unused macro arguments
still compile. The `values` suite runs `complex.c` against clang at every tile target and checks the
refusals; musl's 68 `src/complex` units are back in `wf_gates`' 1,336-unit musl gate and in the `musl1336` benchmark
series.

## GNU `__auto_type` (#5576)

`__auto_type` is a built-in typedef name at the fixed identifier id `BUSTER_WF_AUTO_TYPE_KW_ID` (368, after the baked
predef names; `wf_pp_seed_auto_type_cold`, and `--dump-baked-predefs` adds it to tables that lack it), so every
statement and declaration dispatcher already takes it as a declaration's type without a new test on the hot paths. Its
typedef type is a void-array marker the fast type parsers refuse; the general specifier parsers replace it with
`wf_parse_auto_type_cold`'s deduction: the initializer's type after `_Generic`'s lvalue, array and function
conversions. A statement-expression initializer is typed with its block's declarations bound for the moment
(`wf_stmt_expr_declare_cold`, with their qualifier bits, put back afterwards), so the
temporaries of a type-generic `({ __auto_type a_ = (a); ... })` macro and block-local arrays resolve. A
declaration without a name and an initializer, a braced, `void` or bit-field initializer, and a pointer declarator
fail with a diagnostic. `tests/wavefront/values/auto_type.c` checks the deduced sizes, `_Generic` types and values
against clang, at every tile target too, and the `values` suite the refusals.

## IEEE binary128 (`__float128`, `_Float128`, #5600)

`__float128` and `_Float128` are one keyword token (`WF_TOK_KW_FLOAT128`, recognized when an identifier is interned)
and one type: long double's encoding with the `UNSIGNED` bit (`wf_ty_float128`), which no floating type otherwise sets.
Every path that only stores, copies, lays out, addresses or initializes to zero serves it as a 16-byte, 16-aligned
long double (`wf_ty_is_ldouble` is true for both), and a pointer to it keeps the bit as `PUNSIGNED`, so `*p` and `p[i]`
give binary128 back. The paths that compute test `wf_ty_is_float128` first (`wf_ty_is_x87` is the 80-bit format
alone, and `wf_ty_ldouble_same` says two wide types need no conversion):

- **Operations** (`c_wavefront_c17_cold.c`, `wf_emit_f128_*`). A binary128 value lives in memory like a long double.
  An operation loads its binary128 operands into `xmm0`/`xmm1` before it saves the nine caller-saved general
  registers, calls libgcc (`__addtf3`, `__subtf3`, `__multf3`, `__divtf3`; `__eqtf2`, `__netf2`, `__lttf2`,
  `__letf2`, `__gttf2`, `__getf2`, each relation one signed test of the int result, so NaN compares as C requires;
  `__floatsitf`, `__floatunsitf`, `__floatditf`, `__floatunditf`, `__floattitf`, `__floatuntitf`, `__fixtfsi`,
  `__fixunstfsi`, `__fixtfdi`, `__fixunstfdi`, `__fixtfti`, `__fixunstfti`, `__extendsftf2`, `__extenddftf2`,
  `__trunctfsf2`, `__trunctfdf2`, and `__extendxftf2`/`__trunctfxf2` for long double), and leaves the result in a
  fresh 16-byte frame slot, or an integer or `float`/`double` result in a slot read back past the restore. Negation
  flips the sign bit of a copy; truth is `__netf2(x, 0)`. Floating values live in general registers between
  operations, so no XMM register is live across these calls. A binary operator with a binary128 operand converts the
  other one to binary128, long double included, as gcc and clang order the formats.
- **Calls.** `wf_sysv_struct_class` gives binary128 `WF_SYSV_VEC16`, the class of a 16-byte vector, and a struct field
  of it is SSE then SSEUP, so arguments, results, the stack slots past `xmm7`, the callee's parameters and `va_arg`
  use the vector paths: one XMM register each, or a 16-aligned stack slot. The variadic prologue saves each of
  `xmm0`-`xmm7` whole (`movupd`, the same 8 bytes as the `movsd` it replaces), since `va_arg` reads all 16 bytes of
  a binary128 or 16-byte vector slot.
- **Constants.** A `q`, `Q`, `f128` or `F128` suffix gives a `WF_FLOAT_LIT_FLOAT128` literal, read with glibc's
  `strtof128` (gated like `strtod`); its `f64_pool` entry indexes `f128_lit_pool`, which only grows, so every copy of
  the token (macro expansions, preamble snapshots) keeps a valid index. A stringized literal whose spelling was lost is
  spelled as an exact hexadecimal constant. The constant evaluator has a binary128 class (`WF_FVAL_Q`, exact value in
  `qv`) and folds file-scope and static initializers in binary128 with the host's `__float128`, so `1.0q / 3` and
  `0.1q` are gcc's bits. The host arithmetic links libgcc's routines into the drivers; `tools/wavefront/wf_cc_glibc.allow`
  lists them beside `strtof128`, since they use no glibc state.
- **Complex.** There is no complex binary128 type: `_Complex __float128` (which gcc does not accept either), complex
  arithmetic with a `__float128` operand (`wf_cx_real_kind` in a function, `wf_float_reduce_op` in a static
  initializer's fold, `?:` arms included) and a binary128 imaginary constant (including in unevaluated `sizeof`,
  `_Alignof`, `_Generic` and `__typeof__` operands) fail with a diagnostic and no object instead of computing as long
  double; the `values` suite pins each. Conversions between `__float128` and the complex types go through the real part, as
  `float128_gnu.c` checks against gcc.
- **`--wf-opt`.** The side tables give binary128 long double's size, alignment and alias class; the B1 IR has no
  binary128 type and refuses a function with a binary128 operation, conversion, literal or initializer, which the base
  lowering then compiles. `wf_opt_b1_test`'s `float128_refusal` suite checks those refusals directly, since a matching
  program result through the fallback-enabled driver cannot tell B1 support from fallback.

The same work fixed three long double paths binary128 shares: an `int` or `double` compound-assigned a long double
(`d += ld`) read the long double's first bytes as an integer (`wf_emit_assign_wide_cold` now does the operation in the
wide format and converts back), `++`/`--` on a long double loaded it as a 2-byte integer (`wf_emit_ldouble_incdec_cold`),
and the value of `a || b` or `a && b` with a long double or `__int128` last operand tested its first bytes.

## Timing and code placement (`wf_bench`, `wf_pad.c`)

- **`wf_bench --corpora`** (`tools/wavefront/wf_bench_corpora.c`) runs it once for each of the seven pinned corpora, as
  the nightly campaign and `/bench wavefront` do; the file's comment has the environment it reads.
- **`wf_bench`** (`tools/wavefront/wf_bench.c`) pins itself once to `--cpu N` (default 2). It times
  fresh processes with `posix_spawn` and `wait4`, so no launcher sits inside the timer.
  - It reports the SMT sibling's busy share over the timed window and fails above `--sibling-max`
    (default 2%). On the 9700X the sibling of CPU 2 is offline, and it says so.
  - The untimed warm-up run is printed as `first`. `--raw FILE` keeps every sample in run order.
  - `--perf-reps K` reads `perf stat -j` by key and rejects a running share that is not finite, is
    above 100 or under 99.5%, and any zero event runtime. `--self-test` checks the reader (7 cases),
    `--pair`'s split by state (2 cases) and arm limit (2 cases), `--copies` (4 cases) and `--check-placements` (9 cases).
  - `--check-placements BIN1 BIN2... [::: HEAD1 HEAD2...]` reads ELF64 `.symtab` from each linked executable or PIE
    (`ET_EXEC`/`ET_DYN`; rejects relocatable `.o` objects). It fails unless the hot `wf_eval_expr`,
    `wf_lower_function_body_fast`, `wf_lex_tile_core`, `wf_pp_expand_raw_to_tile` and `wf_encode_flush`, and the warm
    `wf_handle_directive` and `wf_warp_inactive_if`, each have pairwise distinct `addr & 0xfff` across an arm's
    binaries. With a second arm after `:::`, the head's binaries at the base's pads in the same order, each symbol
    must also have the same `addr & 0xfff` in both arms at each pad (#5237). It names every collision and mismatch.
  - `--perproc-list FILE` times one command a line; with `--perf-reps` the whole list is counted
    through `--run-list-once`.
  - `--pair -- LABEL cmd... ::: LABEL cmd...` interleaves builds round by round. It takes 1 to 8 arms; more exit 2
    before anything is timed (#5929; earlier builds silently dropped every arm after the eighth). A fresh process runs
    faster after a run of its own binary than after another arm's: in #5212's receipts the base by
    0.8% to 5.5%, the candidate by 0.2% to 3.1% (#5266). So each round runs every arm twice in a row,
    in the order given (`--repeat N`, 1 to 4, default 2; any other value exits 2): an arm's first run
    follows another arm, its second follows itself (`--repeat 1` times the after-other state alone, at
    half the cost, and prints GB/s beside it). After one untimed `first` run of each arm, round 0 is
    warm-up (printed as `warmup`, not counted); `--reps N` counts the rounds after it. Every sample
    line carries the arm that ran before it (`prev=`) and its state (`state=self` or `state=other`).
  - The summary gives each arm's median after itself and after another arm, with quartiles and
    counts, and each arm's ratio to the first arm's median in both states. **A gate uses the
    after-itself ratio**, the state a build is in: it starts the same compiler again and again. The
    after-other ratio is printed beside it. `--pair` before #5266 printed the median of per-round
    ratios; with two arms its rounds alternated between the two states and the median landed on round
    0, so #5212's cells read up to 3 points off its after-itself ratios. `--self-test` checks that
    pattern.

  ```sh
  build/wf_bench --reps 31 --bytes 9507037 --raw pair.raw --pair -- base build/a/buster-wf-cc -c -w -Idir dir/sqlite3.c -o /dev/shm/a.o ::: head build/b/buster-wf-cc -c -w -Idir dir/sqlite3.c -o /dev/shm/b.o
  ```
- **The same bytes in another file time differently (#5789).** On the 9700X, fresh copies of one `buster-wf-cc`
  read `sqlite3.c` up to 1.1% apart in `--pair`'s after-itself medians. Each copy's figure holds from round to round, so
  one file per arm can put a ratio off by as much. `--pair`'s A/A control runs the first arm's file again and does not
  see this. The cause is where the file's page-cache pages sit in physical memory: the measurements are in
  [buster-performance `docs/measurements/wf-bench-copies-5789-2026-12-21`](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/wf-bench-copies-5789-2026-12-21).
  - No copy and no much-run original holds a large folio or THP (`/proc/kpageflags`). `buster-wf-cc`'s text mapping
    is 1.5 MiB, under the aligned 2 MiB that khugepaged needs to fold file text (`CONFIG_READ_ONLY_THP_FOR_FS`).
  - Dropping a copy's pages (`POSIX_FADV_DONTNEED`) and reading it back moves its counts. Folding each copy's first
    2 MiB into one huge folio (`MADV_COLLAPSE`) gives every copy the same frames modulo 2 MiB, and their counts then
    agree (below).
  - perf's `L1-icache-load-misses` is raw event 0x81 on Zen 5: the kernel uses its family-17h table, and Zen 5 does
    not document 0x81. Its count is a fixed property of the frames: within 0.1% from round to round on one file,
    293 K to 483 K across files, and 281 K to 284 K across collapsed copies. Cycles follow it: the 377 K and 483 K files
    read 0.6% and 0.9% slow in two rounds each. The documented L1I miss event
    (`ic_tag_hit_miss.instruction_cache_miss`) moves about 3% between files, and not with the cycles. Don't read
    0x81 as L1I misses on this machine.
  - Physically contiguous, 16 KiB-aligned frames coalesce in the iTLB. A copy in a huge folio takes 1 K L1 iTLB
    misses on `sqlite3.c` where a copy in 4 KiB pages takes 35 K, and a much-run file with 19 such groups 20 K. The
    collapsed copies averaged 0.25% fewer cycles than fresh ones over two rounds of six, within the rounds' 0.3% noise.
- **Fresh copies (`--copies N`, `--copy-dir DIR`).** Before the first run, `--pair --copies N` (1 to 8, at most 32
  copies in all; any other count exits 2) copies each arm's executable to N new files in `--copy-dir` (default
  `$TMPDIR`, or `/tmp`). A name without a slash is looked up in `PATH`. The copies are made by `read` and `write`,
  never a reflink, and every path has the same length, so argv[0] leaves every process's stack at the same offset
  (#445). The copies are removed at the end.
  - Every copy is a unit of its own, in the order `main` copy 0, `head` copy 0, `main` copy 1, `head` copy 1 and so on.
    Each runs `--repeat` times in a row, so a run "after itself" follows its own file.
  - The summary gives one line a copy, as `--pair` gives one an arm. Then a `copies |` line for each arm gives the
    mean of its copies' medians in each state, its ratio to the first arm's mean, each copy's after-itself median
    over the first arm's mean, and its copies' spread (largest after-itself median over the smallest). **A gate reads
    the arm's after-itself ratio of means and the first arm's spread**, which `control |` repeats. A difference inside
    the first arm's spread is not shown to be the code's; take more copies.
  - A copy gets its arm's whole argument list, however long (musl's corpus passes 1,336 sources); `--self-test` sends
    1,500 through a copy of `sh`.
  - Raw lines append `copy=C prev_copy=C` after `rss_kb`, so `tools/ci/bench-run.c`, `wf_opt_bench --wf-bench-aa`
    and the records' scripts read them unchanged. A copy has no sibling files: `--wf-opt`, which execs
    `buster-wf-opt` beside the executable, fails from one.
  - `--copies 1` gives every arm one fresh file at no extra cost. An arm that repeats the first arm's command is then
    the files' A/A control. The 9700X workflow's wavefront step runs `--copies 1`, its `/dev/shm` directory the
    `--copy-dir`, in both its pair and its compare modes, so the compare's `main-again` measures another file of main's
    bytes. That exposes the file-placement noise; it does not average it out. Head and main are still one file each,
    so their ratio can be off by as much as `main-again` reads, and the workflow's numbers alone cannot clear a
    borderline 1% gate. Decide one with `--copies 4` to 8 and the base's spread.
  - #5749's head b724cfc against main 6141fb5 on `sqlite3.c`, 31 rounds. One file an arm read head 1.0071 and 1.0050
    of main at p0, and 1.0027 and 1.0030 at p1040, with `main-again` on main's file at 1.0000 to 1.0025. Four fresh
    copies an arm read 1.0054 and 1.0017 at p0 (main's copies spread 0.15% and 0.13%; one head copy read 1.013 of
    main's mean) and 1.0025 and 0.9998 at p1040 (main's copies spread 0.42% and 1.08%). So a sub-1% difference needs
    4 to 8 copies an arm, and the spread says how far to trust the mean.

  ```sh
  build/wf_bench --reps 31 --bytes 9507037 --copies 4 --copy-dir /dev/shm --raw pair.raw --pair -- main build/a/buster-wf-cc -c -w -Idir dir/sqlite3.c -o /dev/shm/a.o ::: head build/b/buster-wf-cc -c -w -Idir dir/sqlite3.c -o /dev/shm/b.o
  ```
- **Code placement** (`tools/wavefront/wf_pad.c`, `BUSTER_WF_HOT_PAD_BYTES` in
  `src/buster/compiler/c_wavefront_base.h`, #5237).
  - Linking `wf_pad.o` (`-DWF_PAD_BYTES=N`) before the driver shifts ordinary `.text` and
    non-page-aligned warm sections, but does not vary the low 12 address bits (`addr & 0xfff`) of
    `.text.wf_hot_be`, `.text.wf_hot_enc` or `.text.wf_hot_fe`: the hot back-end and encoder heads
    are `aligned(4096)` and `.text.wf_hot_fe` follows `.text.wf_hot_enc`, so `WF_PAD_BYTES` moves
    those sections only in whole 4 KiB pages.
  - To perturb hot sections inside their 4 KiB pages, compile the driver with the opt-in
    `-DBUSTER_WF_HOT_PAD_BYTES=N` knob (`0` or unset keeps the default production binary
    bit-for-bit unchanged with page-aligned heads). For positive plain integer `N`, module-level
    inline assembly in the unity translation unit anchors `.text.wf_hot_be`, `.text.wf_hot_enc` and
    `.text.wf_hot_fe` at 4096 bytes and emits `(N & ~63)` bytes of `0xcc` padding before any hot
    function while dropping head alignment from 4096 to 64. When `(N & 63) != 0`, hot functions
    take `(N & 63)` pre-entry NOP bytes (`patchable_function_entry`) so non-64-byte shifts (`16`,
    `32`, `48`, `1040`, `2096`) vary both L1I cache sets (`addr[11:6]`) and 64-byte fetch/op-cache
    window offsets (`addr[5:0]`) without collapsing 64-byte inter-function spacing or executing
    extra instructions. Warm-section head alignment stays unchanged, isolating hot-section placement;
    link `wf_pad.o` (`-DWF_PAD_BYTES=N`) first as well when you also want to shift `.text` and
    non-page-aligned warm sections.

  The standard sweep has eight pads, `0 528 1056 1584 2112 2640 3168 3696`: steps of 528 bytes visit the four 16-byte
  positions of a 64-byte line twice each and spread over the page. Give both pads the same value, so that the hot
  sections and the ordinary `.text` move together. With `head` a tree at the change and `base` one at its merge base:

  ```sh
  mapfile -d '' -t zen5 < <(BUSTER_HOST_ARCH=znver5 ./build.sh print-host-flags)
  pads="0 528 1056 1584 2112 2640 3168 3696"
  for arm in base head; do
    read -r -a compile < <(sed -n 's/^buster-wf-cc compile //p' $arm/tools/wavefront/drivers.flags)
    read -r -a link < <(sed -n 's/^buster-wf-cc link //p' $arm/tools/wavefront/drivers.flags)
    for n in $pads; do
      clang "${zen5[@]}" "${compile[@]}" -DBUSTER_WF_HOT_PAD_BYTES=$n -I$arm/src -c $arm/tools/wavefront/wf_cc.c -o build/$arm-p$n.o
      clang -DWF_PAD_BYTES=$n -c $arm/tools/wavefront/wf_pad.c -o build/$arm-pad$n.o
      clang build/$arm-pad$n.o build/$arm-p$n.o -o build/$arm-cc-p$n "${link[@]}"
    done
  done
  build/wf_bench --check-placements $(printf 'build/base-cc-p%s ' $pads) ::: $(printf 'build/head-cc-p%s ' $pads)
  ```

  A sweep that sets `BUSTER_WF_HOT_PAD_BYTES` alone, as this guide's did before #5942, now fails the check with
  collisions for `wf_handle_directive` and `wf_warp_inactive_if`: only `wf_pad.o` moves those. Link it at the same pad.

  Run the check before timing. A collision means two pads are one placement. A mismatch means the change moved that
  function, so at that pad head and base also differ in layout: the ratio there can't be read as the code's alone, and
  only the ratios over the whole sweep say anything. `wf_bench --pair` takes 8 arms, so time one pad an invocation (base
  and head, with `--copies`). Pad `0` is the shipping layout. Report the ratio at each pad rather than a single mean,
  and require the sign to hold at every pad; a difference smaller than an arm's own placement spread is decided on
  `--perf-stages` cycles and instructions, with an untouched stage as the control.

## Data movement by stage and buffer (`wf_memtrace`, #5687)

`wf_memtrace` answers how many bytes one `buster-wf-cc` compile loads and stores for each byte of source, which stage
moves them and which buffer they move through. It counts instructions and bytes, not time, so it needs neither the
9700X nor its lock; a cloud container gives the same numbers.

```sh
clang -O2 -Wall -Wextra -Werror tools/wavefront/wf_memtrace.c -o build/wf_memtrace
build/wf_memtrace --pin /path/to/pinkit --lean build/buster-wf-cc --out /dev/shm/trace/sqlite3 -- \
    -c -w -I"$corpus/sqlite" "$corpus/sqlite/sqlite3.c" -o /dev/shm/trace/sqlite3.o > sqlite3.report.tsv
build/wf_memtrace --report /dev/shm/trace/sqlite3 --top 60 --all-rows
build/wf_memtrace --self-test
```

Everything after `--` is the compile's own command line. The first command traces it and prints the report; `--report`
prints the report of an existing trace again (other `--top`, `--all-rows`, `--src-bytes N`). `--work DIR` (default
`build/wf_memtrace_work`) takes the builds, `--clang`, `--gdb` and `--host-flags` (default the Zen 5 version's) select the
toolchain. An unknown option fails. `--self-test` runs the report on a made-up trace and checks its figures and its
refusals; it needs no Pin, and CI's `Clang Static Analyzer` job runs it and compiles the stage-marked driver
(`-fsyntax-only`), so an engine rename the tracer depends on fails there.

**What it needs.** An Intel Pin kit outside the repository (`--pin` or `PIN_ROOT`: the directory that holds `pin` and
`source/tools/Config`), `g++` and `make` for the kit's makefiles, and `gdb` and `nm` for the engine's layout. The
record below used Pin 3.32 from Intel SDE 9.58.0 (`sde-external-9.58.0-2025-06-16-lin.tar.xz`, its `pinkit/`). The kit
is Intel's, under its own license, and is never committed here; `tools/wavefront/wf_memtrace.cpp` is C++ because Pin's
instrumentation API is.

**How it works.**

- *Stage marks.* `tools/wavefront/wf_memtrace_cc.c` is `tools/wavefront/wf_cc.c` compiled with the engine's trace hooks
  (`BUSTER_WF_ENABLE_TRACE 1`, which `wf_cc.c` otherwise defines as 0) and a `WfPerfStages` without counters, so every
  stage switch calls `wf_perf_switch_cold` with the new stage and the Pin tool reads it there. Its objects are the lean
  driver's: `--lean PATH` runs a lean `buster-wf-cc` on the same arguments and fails unless `-o`'s object is
  byte-identical. The marked driver retires about 0.1% more instructions than the lean one and makes one 24-byte
  `read()` of `/dev/zero` a switch, which the report leaves out. The tool reads the new stage from the first argument
  register (clang drops the constant engine argument) and checks every mark against the stage the engine then stored;
  a trace with a misread mark, or with none, fails. `tools/wavefront/wf_memtrace_cc.c` stops compiling when
  `WfStageId` changes; update `wfm_stage_names` with it.
- *The trace.* The Pin tool records every user-mode load and store by 64-byte line and stage (operations, bytes, and
  a mask of the bytes touched), the first touch of each page, every system call, calls, returns, pushes and pops, and
  per-routine totals by address class. Masked and scattered vector operands count their live elements only.
- *Names.* A line belongs to the most specific of: a field of the static `WfEngine` or of a `WfTile` (`gdb`'s
  `ptype /o` of the marked driver), a static symbol of a page or more, the buffer behind an engine pointer (the tool
  reads every data pointer of the engine and the tiles at exit; a buffer runs to the next pointer or its mapping's
  end), a mapping.
- *Caches.* `l1_fills`, `l2_fills` and `l3_fills` come from a modelled Zen 5 hierarchy (L1D 48 KiB 12 ways, L2 1 MiB
  16 ways, L3 32 MiB 16 ways; LRU, no prefetcher, each level seeing the misses of the one above). They place the
  misses; they are not hardware counts. On `sqlite3.c` the model's 1.01 M L1D fills stood against 1.12 M counted on the
  9700X (0.42 M demand, 0.67 M prefetch).

**The report** (tab-separated, on standard output): by stage; by buffer (`--top N` rows by bytes moved); stage by
buffer (entries of at least 0.5% of all bytes moved, or every entry with `--all-rows`); what the kernel moved (pages
given zeroed, `read()` and `write()` copies); first-touch pages by buffer; instructions and stack instructions (calls,
returns, pushes, pops) by stage. `load_B/src` and `store_B/src` divide by the source bytes the system calls show
(`read()` returns and source files mapped privately); `uniq_*` are distinct bytes, `rd_reuse` and `wr_reuse` bytes moved
per distinct byte, and `wr_line_amp` is 64 bytes a dirtied line over the distinct bytes written. `START` is everything
before the first mark. The raw files stay beside the report as `PREFIX.*`: `.lines` (binary, `WfMemtraceLine` in
`tools/wavefront/wf_memtrace.h`), `.pages`, `.stages` (size histograms and line splits), `.rtns` and `.rtnkinds` (by
routine), `.kinds`, `.sys`, `.maps`, `.smaps`, `.slots`, and the layout it was read with (`.engine_layout`,
`.tile_layout`, `.nm`).

**A partial trace is refused.** The Pin tool checks every open, write and close, and writes `PREFIX.manifest` (each
file with its size in bytes, then `end COUNT`) last and only when all succeeded; the harness adds the layout files it
wrote. Every report, `--report` included, first checks each listed file's size and that the manifest lists all it
reads, so a trace cut short by a full disk or copied in part fails instead of understating the traffic.

**Limits.** One process, user mode only; the kernel's work appears as page counts and copy sizes. The ELF stage depends
on the output file: an existing object of 64 KiB or more is reused in place (see
[single-threaded throughput](#single-threaded-throughput)), so trace with the object present or absent as the compile
you describe has it. A trace of `sqlite3.c` takes about 30 s and 2 GB.

**Check.** On the pinned corpus's `sqlite3.c` with musl's headers, at `611c17495`, the tool reads 96.08 M instructions,
18.28 M loads (186.3 MB, 19.38 bytes a source byte) and 10.11 M stores (95.9 MB, 9.98), the object's SHA-256 starting
`a0e85be1`. [The record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/wavefront-5687-data-movement-2026-12-21)
has ten units' traces, the 9700X's counters beside them, each stage's lower bounds and the designs they point to.

## Batch preamble pool (#4961 M2.6c)

In a multi-input run, a unit's leading block of `#include` lines is compiled once and its state is
written back for later units with the same block (`wf_compile_unit_pooled` in `c_wavefront.c`).

- **The key** is the block's canonical form: its `#include` lines in order, with comments and spacing
  ignored, plus the unit's directory when any include is quoted, and the configuration (`-D`, `-U`,
  `-I`, `-std`, `-nostdinc`). A key is seen once, then captured on its second sight: the block alone
  is compiled under the unit's path, its state is stored as records, and that unit and every later
  one with the key restores them and lexes from its own block's end.
- **Records** hold what differs from the state reset leaves: dense table prefixes, engine fields,
  member sets, source-arena bytes, and sparse identifier-indexed entries. Tables are resolved when a
  record is written back. Records and signatures are numbered from 1, so their prefixes include the
  last entry.
  - Reset restores the predefined macros and the predefine snapshot's part of the token, parameter
    and literal pools. Those tables are recorded past the snapshot's part, plus the 8-byte words of
    that part that differ from the snapshot. A predefined macro's entry changes when its plan is
    cached or it is redefined; the pools only grow within a unit, so their words never differ.
  - The `#define` bloom is diffed against the snapshot's. The array dedup table is rebuilt from the
    arrays' slots, since reset leaves only array 1 in it. A conditional header's state is recorded
    only for the rows `cond_ran_mask` sets.
  - A sparse list that would not be smaller than its table is written dense.
  - musl's most used entry fell from 85,968 bytes to 58,400 with these, and `syn_headers_200`'s from
    207,776 to 182,272. On the 9700X musl's batch ran 0.25% to 1.0% faster than with the old records and
    `syn_headers_200` 2.2% to 3.5%. User cycles stayed flat; the kernel zeroed fewer store pages
    ([record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/wavefront-4961-records-2026-12-13)).
- **Refused**, and compiled as before:
  - a block that emits bytes, relocations or aliases;
  - one that leaves function or preprocessor state, or ends inside an item;
  - one that defines a macro using `__LINE__` outright, or expands `__DATE__`, `__TIME__` or
    `__BASE_FILE__`;
  - any block under `-include`.

  The census and the recorder turn the pool off.
- **Flags** for `buster-wf-cc` and the `-c` form of `buster-wf`:
  - `--no-preamble-pool`;
  - `--preamble-stats`, which prints restores, captures, refusals by reason and first sights;
  - `--preamble-trace` (`buster-wf-cc` only), one line a unit.
- **Header replay variants** (`c_wavefront_pp.c`, batches only):
  - A header records at most 4 replay variants.
  - Recordings are compositional. A recording keeps each `#include` in its header's own text as an include point:
    the directive, the line after it and the `#if` levels open there. The child's tokens, definitions and
    dependencies stay out of the variant, and its segments' dependencies are recorded again after each point.
  - A replay applies the first segment, then pushes a continuation frame: an empty range with the header's path
    and directory.
  - When the frame comes back to the top of the include stack, it runs the next `#include` again through the usual
    handler (guard, replay, conditional header or full processing). Then it checks the following segment's
    dependencies against the state the child left, and replays it.
  - When a segment does not hold, the frame becomes the header's own frame again at the line after the include, with
    its `#if` levels restored, and the lexer goes on with the header's text.
  - On musl's 1,336-unit batch this is 20% faster in the given order and 15% shuffled, and Lua's and c-testsuite's
    batches are 3% faster. `--no-hdr-compose` (`buster-wf-cc`) records flat variants as before.
  - Variants live in one process. `--hdr-cache`, which saved them to disk for later processes, is gone: it replayed
    changed headers and was slower on real projects (#5825). #5254 is its replacement.
- **`--bench-restore ROUNDS [--reps N] [flags] -- units...`** (`buster-wf`) checks and times the pool:
  - plain and pooled batches in given, reverse and shuffled order against a plain reference, with
    the plain batches showing what order dependence the engine has without the pool;
  - a diff of the engine struct after a block's compile against reset plus restore;
  - the most used entry's reset plus restore, and its record bytes by table;
  - both batches end to end.
- **Fixtures**: `tests/wavefront/preamble`, run by `wf_gates --fixture preamble BUSTER_WF_CC CLANG BUSTER_WF` in the `self` gate, and in
  `msan` with its driver as both. It
  asserts the pool's counts after the first pooled batch (`--expect 12,5,5`), compares pooled and
  plain batches in three orders, and compares each unit alone with the production driver's pooled
  batch.
  - **Refusals reached:**
    - `__BASE_FILE__` (`b_*`, unit names of different lengths);
    - an item that ends in the unit (`s_*`);
    - emitted bytes (`t_*`);
    - a `__LINE__` macro defined while the block's header is parsed fresh (`r_*`, whose header the
      replay recorder gives up on);
    - a `__LINE__` macro the header expands at file scope (`e_*`).
  - **Restored:**
    - `a_*` and `big_1.c`: laid-out records, signatures, an asm rename, `#pragma pack`, `__COUNTER__`
      and `__FILE__`, and a unit past 64 KB;
    - `l_*`: a `__LINE__` macro the header replay defines lazily, used twice on different lines, with
      a plain unit (`m_mid.c`) defining its own `__LINE__` macro in between;
    - `f_*`: an assert-shaped macro with `__FILE__` and `__LINE__`;
    - `d_*`: a predefined macro redefined in the block, whose changed words the restore must write
      back (dropping them from the record makes `d_2.c` and `d_3.c` differ);
    - `c_*`: a block that ends inside a conditional header's run, so `cond_ran_mask` is set at the
      capture. This only exercises the path: a header's rows read the same in every run of a batch,
      so a missed row changes no object;
    - the `ldstr` check: a header macro written as `1.2500L` keeps that spelling when stringized in a
      fresh, restored or sticky preamble unit, matching the unit compiled alone;
    - `quals` ([#6008](https://github.com/buster14a/buster/issues/6008)): two headers in turn give the same names
      different qualifiers behind more than three pointers, and each unit adds its own, so the numbers that a
      restored preamble and a remembered phrase keep must still name the right extras (clearing `tyex_deep` and
      `tyex_far` between units makes `u5.c` and `u6.c` wrong).
  - **Not reached by a fixture:** relocations and aliases, left function or preprocessor state, and
    a full store. `-include` turns the pool off.

  ```sh
  ./build/wf_gates --fixture preamble build/buster-wf-cc clang build/buster-wf
  ```

## Splices that cut a token (#5312, #5308)

C17 translation phase 2 deletes every backslash-newline before tokenizing, so `in\⏎t`, `12\⏎34`, `p-\⏎>a`,
`'\⏎A'`, `/\⏎/`, `#def\⏎ine` and a skipped `#endi\⏎f` are one token each. The lexer and the directive scanners
read a splice as a blank, which is right between tokens and costs nothing; only paths that already meet a splice
test whether it joins the bytes around it (`wf_splice_joins`):

- the lexer's rare-special handler at a splice between two tokens (`wf_splice_join_tokens_cold`), and
  `wf_lex_tile` when a round stops at a splice at the tile limit, so that the token before it is still in the round;
- an escaped character constant longer than 4 bytes (`wf_splice_char_cold`);
- a directive whose first 64 bytes hold a backslash before the newline (`wf_handle_directive_slow_cold`), and a
  multi-line `#define` whose name ends at a backslash (`wf_pp_define_full_cold` already removes the body's splices);
  `wf_splice_line_cold` finds the line's splices 64 bytes at a time;
- the flat `#if` evaluator (`wf_if_skip_cmt_cold` refuses a joining splice, and `wf_pp_eval_if_cold` already reads
  the line with its splices removed);
- a skipped group's unmatched directive name with a backslash in its first 8 bytes (`wf_splice_skip_name_cold`);
- a string literal with a newline in it (`wf_lex_string_line_cold`, #5775, #5894; below).

Each check is out of line, and #5312 left the lexer's core loop (`wf_lex_tile_core`) unchanged. On the 9700X `sqlite3.c`
(581 splices, none joining) and the gated corpora compile to the same bytes, and LEX reads the same cycles as on `main`
([record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/wavefront-5312-splice-token-2026-12-17)).

A splice that joins gets its logical line rewritten in place (`wf_splice_rewrite_cold`, scalar): each splice inside
a token moves to that token's end, and one between a directive's `#` and the end of its name moves in front of the
`#`. The line keeps its length and every newline, so later lines keep their numbers, a token after the joined one
keeps the physical line clang gives `__LINE__`, and every handler sees an unbroken `#name`. A read-only mapped
source is made writable first (`MAP_PRIVATE`). A file without a joining splice is never written. Digraphs (`%\⏎:`, #5303, #5937)
and #5293's continuation lines in skipped groups are not covered.

**A comment's end (#5969).** A splice that cuts `*/` leaves the slash first on its physical line. A newline and a star differ
in one bit, so the comment scans (the lexer's, `wf_warp_directive_line`'s, its tail's and the include guard's) look for a
slash behind either: one AND more for each vector (`wf_star_or_newline`). A slash behind a newline goes to
`wf_comment_spliced_close_cold`, which moves the splices behind the `*/` in place if a star stands before them. The lexer
takes comments that open and close in one 64-byte block without that scan; there a backslash in the comment sends it to
`wf_comment_block_spliced_cold`. `wf_warp_directive_line` also joins an opener that a splice cuts (`/\⏎*`, `/\⏎/`), since a
directive's comment may go on past its line.

**`#define` names (#5968) and pragmas (#5970).** A splice between `#define` and the name joins nothing, so no rewrite
happens: the slow directive path skips it as `#undef` and `#ifdef` do. A `#pragma` line with a backslash is read from a
copy without its splices, and `_Pragma`'s operand drops them as it is destringized. `splice_comment.c` holds these.

A splice inside a string literal stays where it is, since the literal's readers skip a backslash-newline, unless it
stands inside an escape: `"a\\⏎b"` is `"a\b"`, and `"\1\⏎1"` is `"\11"` (#5775). Every later stage reads the literal's
text from the source and pairs raw backslashes, so the lexer has such a literal rewritten before it emits the token: all
its splices move past its closing quote. `wf_scan_string_src` reports a newline before the closing quote,
`wf_spl_literal` reads that literal through its splices and says whether one cuts an escape, and only then does
`wf_splice_rewrite_cold` run. If the escaped character was a quote (`"p\\⏎\"q"`), the line's last quote opens a string
that never closes, which the lexer refuses when it reaches it (#5894, below). A directive's line isn't rewritten
for this, because its readers copy it without its splices, but `wf_warp_directive_line` has to find its end:
where a string stops at a newline, it reads the string again with `wf_spl_literal`. The
include-guard scan (`wf_pp_detect_guard_cold`) does the same.

`#` spells its operand after phase 2 (#5893), so the stringizers delete the splices themselves; the source isn't
written. `wf_pp_spell_tok_cold` copies a string that has a newline in it with `wf_pp_copy_spliced_cold`.
`wf_pp_space_flag_at` skips the splices after the token before (`wf_spl_skip`) and before the token itself
(`wf_spl_skip_back`) and only then looks for white space: `+\⏎ b` is `"+ b"` and `+\⏎b` is `"+b"`. It knows where a
punctuator, a string, a stray byte and a literal with a recorded spelling stand, so `x'c'` and `'a''b'` get no space;
two tokens without a known place always have one, since they can't touch. A `#define` body with
splices is lexed from a copy without them, so `wf_pp_body_unsplice_offsets_cold` moves its punctuators' offsets back to
the source, where `#` tells `{` from the digraph `<%`.

clang and gcc also take a backslash, blanks and a newline for a splice. `wf_spl_len` does too, so a string continued that
way keeps its text without the blanks: in code the rewrite moves them past its closing quote inside a splice, and a directive's copy
drops them. Outside a string, a directive's line still ends at such a newline.

### String literals left open (#5894)

A string must close on its logical line. To clang an open one is a single invalid token that takes the rest of the line,
a `)` or a comment opener included. It is an error where it survives preprocessing, and harmless in a skipped group, a
comment, a `#pragma`, a macro body that isn't used and an argument that is discarded. Before #5894 the literal ran to the
next quote and the lines between were lost without a message.

- **In-block strings:** `wf_lex_tile_core` looks for the closing quote in the mask of special bytes and newlines, one
  compare on that path alone. A newline found first is never a splice, since a backslash would have stopped it sooner.
- **Other strings:** `wf_consume_special_rare` calls `wf_lex_string_line_cold` for a string with a newline in it, or one
  that ends at the end of the file. It reads the literal through its splices and says whether it is open.
- **An open string** becomes a `WF_TOK_STRAY` token at its quote, as a stray byte does (#5450). The expander may discard
  or stringize it, and the same checks refuse one that survives, with `missing terminating '"' character`.
- **Macro bodies and directives:** the body parser and `wf_pp_lex_buffer_cold` give an open string the same token
  (`wf_pp_string_kind`), so an unused or discarded body compiles, and `#if "abc` fails even in an operand that isn't
  evaluated, as under clang. `#include` and `#line` keep their own messages for an open file name.
- **`#`** spells an open string to the end of its line and keeps its backslashes, as clang and gcc do.
- **Not covered:** a lone carriage return, which clang takes for a line's end and this engine takes for a blank everywhere.
- **Fixtures:** `open_string.c` (LF and CRLF, at every tile target from 16 to 80) holds what must compile, and
  The `values` suite's `open_string` rows compare refusals and acceptances with clang. Its sweep puts the quote and the newline
  on both sides of a 64-byte block edge.

Between a directive's `#` and its name phases 2 and 3 leave horizontal whitespace (space, tab, form feed and vertical
tab), splices and block comments (whose newlines phase 3 replaces with a space). `wf_skip_hash_gap_cold` skips those
out of line, on a skipped group's candidate or a slow active directive that has one of the rare bytes after its `#`.
`wf_splice_rewrite_cold` uses the same gap before moving a name splice in front of the `#` (#5308). An unterminated
block comment in that gap fails with `unterminated comment` instead of reading as an empty directive at end of file.

The lexer round's end also stops a round that gave back every token it lexed (`wf_lex_tile`, as at a directive):
before #5312's fix a round with one slot left that held only `10` of `10\⏎;` or `7` of `7 /` gave it back forever.
`int v = 10\⏎;` repeated hung `buster-wf-cc` at tile targets 19, 24, 29, 34 and 39, and `int v = 7 / 1;` at
18, 25, 32, 39, 46, 53 and 60; `tiles.c` and `splice_token.c` now cover it.

## The _Pragma operator (#5303)

`_Pragma ( string-literal )` (C17 6.10.9) is taken wherever it stands, written or produced by a macro, as clang takes it.

- **Recognition.** `_Pragma` is a dynamic built-in macro (kind 7) in the baked tables, so it costs only the macro
  lookup every identifier already gets. `wf_pp_seed_pragma_op_cold` installs it; `buster-wf --dump-baked-predefs` adds
  it to tables that lack it. Its expansion is one `WF_TOK_PRAGMA_OP` token, and it sets `pp_pragma_pending`, so a
  header that uses it isn't recorded for replay, as with any dynamic macro. `defined(_Pragma)` is 1, as in clang.
- **Taking it out.** A PP step whose expansion set `pp_pragma_pending` ends in `wf_pp_pragma_ops_cold`; the valid path
  pays one byte test per step, in `wf_pp_expand_tile` and `wf_pp_expand_raw_to_tile`. That function removes each
  `WF_TOK_PRAGMA_OP ( string-literal )` from the tile's expanded part wherever it sits, so mid-expression and
  call-argument uses read as if it weren't there. It destringizes the operand (`wf_pp_pragma_operand_cold`: prefix and
  quotes dropped, `\"` and `\\` unescaped) and reads it as a `#pragma` line:
  - A pack leaves a `WF_TOK_PRAGMA_PACK` in its place, coded by `wf_pp_pragma_pack_code_cold`, which is the same code
    `#pragma pack` uses, so lowering applies it in token order. A pack whose `_Pragma` follows anything but `;`, `{`,
    `}` or another pack sits inside a declaration or expression; it fails with a diagnostic.
  - `once`, `push_macro` and `pop_macro` would act after the step's text was expanded; they fail with a diagnostic.
  - Every other pragma is ignored, as `#pragma` ignores it.
  - A `_Pragma` whose operand hasn't been lexed yet stays for a later step. One without `( string-literal )` fails.
- **Fixtures.** `tests/wavefront/values/pragma_op.c`: pack push/pop through `_Pragma`, `DO_PRAGMA(x) _Pragma(#x)`,
  `L`/`u8` operands and nested pushes, diagnostic macros at file scope, in bodies, after `if`/`else`/`for`, in an
  expression and in a call argument, `STR(_Pragma("x"))` and `#ifdef _Pragma`. All match clang at every tile target
  from 16 to 80, and the refused operands fail with a diagnostic.

## Digraphs (#5303)

`<:` `:>` `<%` `%>` `%:` `%:%:` (C17 6.4.6p3) are `[` `]` `{` `}` `#` `##`, everywhere, as in clang.

- **Lexer.** `<:` and `:>` are two more pairs of the vector two-byte merge: `wf_op_first`/`wf_op_second` bits (no other
  pair of those bytes matches) and two `wf_op_merge` slots, for which `&` gave up `BUSTER_WF_CLS_DUP`. `wf_lex_tile_core`
  compiles to the same instructions. `%` is a rare special (`BUSTER_WF_CLS_RARE`), so `wf_lex_percent_cold` takes it:
  - `%:` that starts a directive ([below](#where-a--starts-a-directive-5912)) becomes `# ` in place (a mapped source is made writable first, as a splice rewrite is) and goes to
    `wf_handle_directive` like a `#`, so every directive handler, and a lex that stops at the directive and resumes
    there, sees an ordinary `#`;
  - `%>` is `}`, `%=` and `%` are themselves, and a `%` right after a one-byte `<` token makes it `<%`, `{`;
  - a full tile that ends between `<` and `%` joins them in `wf_lex_tile_end_cold`.
- **What `%` costs.** Each `%` operator and each string literal whose closing quote follows a `%` in the same 64-byte
  block now takes the rare path. Counted with an instrumented copy: `sqlite3.c` 90 operators and 261 strings, `shell.c`
  9 and 182, Lua's 34 units 7 and 38, the 29-system-header batch none.
- **Skipped groups.** `wf_warp_inactive_if` finds `%:` with `#` in each 64-byte block and reads the name after the
  `:`; `wf_lex_resume_elif_cold` takes a `%:elif`. Strings and comments stay inert.
- **Headers.** A `%:` directive makes `wf_pp_detect_guard_cold` and `wf_cond_hdr_build_cold` read the header in full,
  so it is never taken for a guarded or dispatch header. The preamble scan treats a `%:` in a `#define` value as it
  treats `#`, and the unity check counts `%:include`.
- **Macros.** `wf_pp_lex_buffer_cold` and `wf_pp_parse_macro_body_cold` lex the six digraphs with their length. 2 (4
  for `%:%:`) keeps their spelling, which `wf_pp_spell_tok_cold` uses for `#`, as it does a tile token's source bytes:
  `STR(<:)` is `"<:"` and `a %:%: b` pastes.
- **Fixture.** `tests/wavefront/values/digraph.c` matches clang at every tile target from 16 to 80. It covers
  `digraph.h`, a header guarded with `%:` directives and included twice, plus digraph punctuators, `%:define`,
  `%:include`, `%:if`/`%:elif`/`%:else`/`%:endif` in active and skipped groups, stringizing and pasting, and `%`, `%=`
  and digraph text in strings and comments.

## Pragmas that change the object (#5303)

`#pragma` and `_Pragma` either give clang's object or stop the compile with a diagnostic naming the pragma
(`wf_pp_pragma_object_cold`); pragmas that only affect diagnostics stay ignored.

- **`weak NAME`** leaves a `WF_TOK_PRAGMA_PACK` coded `BUSTER_WF_PRAGMA_WEAK_BIT | id` in the token stream, so lowering
  takes it in token order wherever it takes a pack, and its declaration dispatch keeps its code. `wf_apply_pragma_pack`
  sends it to `wf_lower_pragma_weak_cold`. Clang's result for a name it has already seen depends on what it had
  emitted: a declaration not yet used becomes weak, while a definition or a use stays global. So the name must have no
  declaration, symbol or asm label yet, or the compile fails. `wf_build_elf` then binds every global symbol of the name
  `STB_WEAK`, defined or undefined (`wf_apply_pragma_weak_cold`, one test per unit when no pragma was seen); a static
  one fails, as in clang. Lowering takes a function body after the declarations that follow it in its tile, so a
  `#pragma weak` in a body whose name is declared later fails too. `weak NAME = ALIAS` and a `_Pragma("weak ...")`
  inside an expression fail with a diagnostic. A header with `#pragma weak` isn't recorded for replay or pooled.
- <a id="pragmas-in-a-captured-body"></a>**In a body that the optimizer captures (#6124),** each pragma takes effect at the
  capture, where it stands in the file (`wf_opt_capture_pragmas_cold`). A `pack`, `visibility` or `weak` holds for the
  code after the function too, as in clang. `STDC FENV_ACCESS ON` and `STDC FP_CONTRACT OFF`, as directives or by
  `_Pragma`, hold for the whole function and no other. `FENV_ACCESS OFF` and `FP_CONTRACT ON` in a body change nothing, so
  a pragma there only takes a permission away. The body is lowered later and more than once (by B1, by `-O0`'s code where
  B1 refuses, and by the check for errors), so in the copy the pragma's token holds just the packing from there on.
  `tests/wavefront/pragma/body.c` checks the symbols against clang's: the `self` gate runs `--fixture pragma` with
  `buster-wf-opt -O2` too. `-O0` gets it wrong ([#6139](https://github.com/buster14a/buster/issues/6139)).
- **`GCC visibility`** leaves a `WF_TOK_PRAGMA_PACK` coded `BUSTER_WF_PRAGMA_VIS_BIT | op | vis` (op 1 push, 2 pop) in
  the token stream; lowering keeps a 16-deep push stack (`wf_apply_pragma_visibility_cold`) in token order and an
  unmatched `pop` fails. Clang ignores a visibility pragma missing `)`, naming an unknown visibility, or with
  trailing tokens (its ignored-pragmas warnings), leaving the stack unchanged; `wf_pp_pragma_object_cold` validates the
  whole `push(name)` operand and trailing whitespace before emitting a token and likewise ignores the rest. Clang maps
  `push(hidden)` and `push(internal)` to `STV_HIDDEN`, `push(protected)` to
  `STV_PROTECTED` and `push(default)` to `STV_DEFAULT`; `pop` restores the previous visibility. At file scope, the
  first non-default visibility a declaration gives an identifier sticks in bits 13-14 of `ident_ty_extra` (a later
  default declaration does not clear it and a later non-default one does not replace it, as clang keeps the first
  explicit visibility), so a later definition or reference in another scope keeps it (`wf_note_ident_vis`,
  `wf_ident_vis_get`). `WfObjSym.type` keeps
  STT_* in bits 0-3 and the symbol's `STV_*` in bits 4-5; global symbols get their identifier's visibility in
  `wf_add_sym_id` and declaration updates, aliases keep their own declaration's visibility, and `wf_build_elf` writes
  `st_other`. A `_Pragma("GCC visibility ...")` inside a declaration or expression fails; a direct `#pragma` inside a
  function body changes the visibility of the file-scope declarations that follow it, as in clang. Preamble pool
  snapshots carry the visibility stack in `WfPreScalars`.
- **Refused:** `redefine_extname`, `ms_struct` (but `off` and `reset`), `clang section` and `clang attribute` fail.
- **Fixtures:** `wf_gates --fixture pragma BUSTER_WF_CC [CLANG]` ([suites](#fixture-suites-5992)), run by `wf_gates`' `self` gate.
  - `weak.c`: weak definitions, objects and undefined references, through `#pragma` and `_Pragma` (also from a
    macro), give clang's `readelf -s` binding, visibility and section kind, and the program linked with `-no-pie`
    prints clang's value.
  - `visibility.c`: hidden, protected and default objects and functions, nested `push`/`pop` including `push(default)`
    inside hidden, `_Pragma` and macro forms, hidden declarations whose definition or reference comes later, a
    function referenced before a later hidden prototype (the undefined symbol stays `STV_DEFAULT`, as clang's),
    tentative declarations, weak plus hidden, aliases, and a body's unbalanced push, give clang's `readelf -s` binding
    and visibility; linking it with `visibility_main.c` (which defines the hidden externs) prints clang's values.
  - `visibility_negative.c`: missing `)`, extra tokens, unknown visibility, and missing operands, in `#pragma` and
    `_Pragma` forms inside live visibility scopes, are ignored as clang ignores them and leave the symbols unchanged.
  - 12 refused units each fail with a diagnostic and leave no object.

## Attributes that change the object (#5572)

`__attribute__((...))` lists are walked item by item (`wf_skip_attr_cold`, `wf_apply_attr_item_cold`); a name may be
spelled `__name__`. Attributes that only advise (`cold`, `pure`, `nonnull`, `format`, `unused`, `deprecated`,
`warn_unused_result`, ...) stay ignored. Those that change linkage, layout, the calling convention or control flow give
clang's object or stop the compile with a diagnostic naming them:

- **`weak` and `visibility` on any declaration.** A file-scope declarator's attributes reach a hook once its name and
  trailing attributes are known (`wf_note_decl_link`, one predicted test of `decl_link_attrs` for every other
  declaration). `weak` sets bit 15 of `ident_ty_extra` (`BUSTER_WF_IDENT_WEAK_BIT`); `wf_build_elf` then binds every
  global symbol of the name `STB_WEAK`, defined or undefined, as clang does when any declaration is weak
  (`wf_apply_attr_weak_cold`, run only when a unit had one); a weak static fails, as in clang. `visibility("hidden"
  | "internal" | "protected" | "default")` goes through #5303's per-identifier visibility bits, the attribute taking
  precedence over `#pragma GCC visibility` (`wf_decl_vis`), so `visibility("default")` exports a declaration inside
  `push(hidden)`.
- **`constructor` and `destructor`, with or without a priority**, register the function (`init_fns`); `wf_build_elf`
  writes one 8-byte `R_X86_64_64` entry per function to `.init_array`, `.fini_array` or `.init_array.N` /
  `.fini_array.N` (clang's names) with its `.rela` section; 65535 and above is the default priority, as in clang, and
  a negative one fails.
- **`aligned` on functions** (#5861), on the declaration, the definition or both: each declaration that raises a
  function's alignment appends its name and value (`wf_note_fn_align_cold`), and the largest one counts, as in gcc and
  clang. The loops that call `wf_lower_function` test the list's count for each function; for a listed one
  `wf_place_aligned_fn_cold` flushes what is encoded and pads `.text` with `int3` before the prologue, so labels, the
  symbol, the `.eh_frame` record and relocations take the aligned place without being moved. `.text`'s `sh_addralign`
  is the largest alignment of its functions (at least 16), and `__alignof__` of the name gives the recorded value
  (8 without the attribute, as before). An aligned typedef of a function type aligns what it declares. When the object
  is written, a listed function whose address does not meet its request fails the unit: a declaration after the
  definition, which clang ignores with a warning, or an alias of a less aligned function. The bodies of deferred inline
  functions, and all bodies under `--wf-opt`, are lowered at the end of the unit, so an `aligned` that only a block in
  one of them gives comes too late for a file-scope `__alignof__`. The 1,025th entry in a unit fails.
- **`section("name")` on objects** (file-scope and static local, `sec_objs`): `wf_extra_layout_cold` copies each object
  out of `.data`, `.rodata` or `.bss` into its section in declaration order, at its `aligned` attribute's alignment or
  else the largest power of two up to 16 that divides its size (at least its type's alignment, and no padding between
  objects of one type, which `__start_NAME`/`__stop_NAME` walks need). The symbol moves with it (pseudo section
  index `BUSTER_WF_SH_EXTRA | n`) and so do the `.rela.data` entries inside it, to `.relaNAME`; the bytes left in
  `.data` are not referenced. Flags follow clang: `A` for a const object without relocations unless the name is
  `.data*` or `.bss*`, `WA` otherwise; `NOBITS` for a zero object in a `.bss*` section. `section` on a function
  (even a `.text.*` one: functions stay in `.text`, whose calls and `.eh_frame` entries are resolved in place) and on
  a thread-local object fails.
- **`alias("target")` on objects** (#5855; global or static target, scalar, array, struct or thread-local): the name
  is bound with its own declared type and gets a symbol only when something names it, so an alias that nothing uses
  leaves the symbol order as it was. `wf_build_elf` then defines the symbol at its target
  (`wf_object_alias_target_cold`), which may be defined later in the unit or be an alias itself. Refused with a
  message: a target the unit does not define under that assembler name (a target with an `asm` label included, which
  clang accepts by its label), a cycle, a function as the target, a thread-local mismatch, a name that is also defined
  or initialized, and one name with two targets. `extern __typeof(f) g __attribute__((alias("f")))` (musl's
  `weak_alias`) declares a function, as a function typedef does, and the name takes its target's signature
  (`wf_bind_fn_typedef_decl_cold`). On a block-scope
  declaration `alias` is ignored, as in clang.
- **`ifunc("resolver")`** is an alias entry (`WfSymAlias.is_ifunc`) materialized as an `STT_GNU_IFUNC` symbol at the
  resolver's address; the object then says `ELFOSABI_GNU`, as LLVM's does. A resolver not defined in the unit fails.
- **`cleanup(fn)`** on automatic locals: `fn(&var)` runs, innermost variable first, on every way out of the scope
  (`wf_cleanup_*_cold`): the block's closing brace, `return` (after the value is computed; rax, rdx, xmm0 and xmm1, or
  st(0), are kept in a 48-byte frame slot across the calls), `break` and `continue` (the variables in braced blocks
  inside the loop or switch), `goto` (those whose scope the label is outside of, found by scanning the function body
  for the label: a brace depth below the variable's between the goto and the label, or a label before its
  declaration), and falling off the function's end. The variable always gets a frame slot. A function without the
  attribute pays one predicted test of `cleanup_count` at each closing brace and return. `cleanup` on a static or
  extern, in a `for` initializer or a statement expression, more than 512 in scope at once (arrays of variable length, whose
  scopes end the same way, included), a computed `goto` in a
  cleanup scope and a returned vector wider than 16 bytes fail. The optimizing path's IR builder refuses a function
  with one (`wf_sink_decl_has_cleanup`), which then takes the `-O0` lowering.
- **`mode(QI | HI | SI | DI | TI | byte | word | pointer)`** on a typedef of an integer type gives the integer type of
  that size with the same signedness (`TI` is `__int128`); other modes, `mode` on a non-integer type and `mode` on a
  declaration other than a typedef fail.
- **Refused:** `ms_abi`, `vectorcall`, `naked`, `overloadable`, `weakref`, `interrupt`, `ms_struct`, `target_clones`,
  `no_caller_saved_registers`, `preserve_most`, `preserve_all`, `preserve_none`, `ext_vector_type` and
  `address_space` fail with `'NAME' attribute is not supported`. `regparm`, `stdcall`, `fastcall` and `thiscall` do
  nothing on x86-64 and stay ignored, as does `scalar_storage_order`, which clang ignores; `transparent_union`
  (glibc's `__SOCKADDR_ARG` under `_GNU_SOURCE`) stays ignored too, a union of pointers being passed as one pointer
  either way.
- **Fixtures:** `wf_gates --fixture attributes BUSTER_WF_CC [CLANG [BUSTER_LD]]`, run by `wf_gates`' `self` gate:
  `linkage.c`'s weak, visibility and ifunc symbols equal clang's per `readelf -s`, and the program linked `-no-pie`
  with `linkage_main.c` (which overrides the weak definitions and leaves weak references undefined) prints clang's
  values; `sections.c` adds clang's sections (name, type, flags); `alias.c`'s object aliases have clang's symbols and
  print clang's values linked with `alias_main.c` from either compiler, and a batch of units with and without the same
  aliases, pooled and not, gives each unit's own object; `fn_align.c`, linked with GNU ld and buster-ld, puts every
  function at its alignment with clang's `__alignof__` and results, one `.eh_frame` record each, the same object at
  eight tile targets, and batches whose units ask for different alignments; 32 refused units fail naming the attribute
  and leave no object. The value fixtures `attr_cleanup.c` (every way out of a cleanup scope, each return value class)
  and `attr_init.c` (constructor/destructor priorities, `__start_`/`__stop_` walks, local static and aligned sections,
  `mode` typedefs, an ifunc) print clang's values at every tile target.

## Fixture suites (#5992)

`wf_gates --fixture SUITE BUSTER_WF_CC [CLANG [EXTRA]]`, from the repository's root, runs one suite of
`tests/wavefront` alone: `pragma`, `cond`, `attributes` (EXTRA: a `buster-ld`), `diag` (EXTRA: the pairs' report),
`required` (EXTRA: the driver's level), `pptok`, `values`, or `preamble`, `options` or `driver` (EXTRA: a `buster-wf`). They are in C, in `tools/wavefront/wf_gates_fixtures.c` and
`wf_gates_driver.c` ([#5992](https://github.com/buster14a/buster/issues/5992)); the `self` gate starts each as a process of its own. A suite
reads symbols and sections from the ELF files itself, takes a crash or a timeout as a failure, never as a refusal, and goes on
after a failed step, so that one run reports every failure. A one-line unit is an entry in the suite's table there.
`values` is in `wf_gates_values.c`: a new unit is `NAME.c` and `NAME_main.c` in `tests/wavefront/values` and a line of
`wf_vl_units`, which `wf_objcheck`'s inventory reads too, and a refusal is a row of its table.

## C17 fuzzer (`tools/wavefront/wf_fuzz.c`)

`tools/wavefront/wf_fuzz.c` is the Wavefront C17 in-process libFuzzer target. It includes the engine as one
translation unit, initializes one `WfEngine` on `BUSTER_WF_SLAB_BYTES`, sets `pp_nostdinc` with empty include
directories and the synthetic source path `/nonexistent-buster-wf-fuzz/unit.c`, resets the warm state between inputs,
and compiles each input through `wf_load_source_buf_into_slab` and `wf_compile_memory(&eng, false)` into memory. It reads
and writes no files on disk. A malformed input is a normal compile failure; a crash or sanitizer report is a failure.
Its stack soft limit is raised to 32 MiB, as the compiler driver does, so valid 255-level input nesting compiles under
ASan.

Build it for the explicit vector target with the host flags:

```sh
mapfile -d '' -t host_flags < <(./build.sh print-host-flags)
clang -O0 -g "${host_flags[@]}" -fno-strict-aliasing -fsanitize=fuzzer,address,undefined \
    -fno-omit-frame-pointer -DBUSTER_WF_CHECK_LABELS=1 -Wall -Wextra -Werror -Isrc \
    tools/wavefront/wf_fuzz.c -o /tmp/wf_fuzz -lm
mkdir -p /tmp/wf-corpus /tmp/wf-artifacts
for f in $(find tests/wavefront -type f \( -name '*.c' -o -name '*.h' \) | sort); do
    cp "$f" "/tmp/wf-corpus/$(printf '%s' "$f" | sha256sum | cut -d' ' -f1)"
done
/tmp/wf_fuzz -seed=133 -runs=10000 -max_len=8192 -timeout=5 -rss_limit_mb=4096 \
    -artifact_prefix=/tmp/wf-artifacts/ /tmp/wf-corpus
```

Scheduled and manual CI runs use `-runs=100000`. The corpus is every `.c` and `.h` fixture under `tests/wavefront/`.
`BUSTER_WF_CHECK_LABELS=1` makes a branch to an unplaced label fail the compile, so the fuzzer exercises the same
label check as `wf_gates`' sanitizer driver. Setting `BUSTER_WF_FUZZ_PROBE=1` enables the planted abort on the exact
input `BUSTER_FUZZ_ENTRY_PROBE` that the CI proof uses to verify crash-artifact preservation and exact-input replay.

## Label check (`BUSTER_WF_CHECK_LABELS`)

Built with `-DBUSTER_WF_CHECK_LABELS=1`, the engine fails a compile whose code branches to a label that is never placed, naming the function and the branch's offset in it (`wf_flush_and_patch_tile`). Without the check such a branch reads the offset its label number last had in an earlier tile or unit: the unit compiles to different bytes alone and in a batch, and jumps into unrelated code. `wf_gates` builds its ASan+UBSan driver with the check, so the sanitizer sweep also proves every branch of its corpora reaches a placed label; `tools/wavefront/wf_fuzz.c` builds with it for the CI `fw1` libFuzzer item. Production builds compile it out.

Found this way (#4961): a signed exponent without a `.` (`1e-3f`, musl's `0x1p-120f`) is lexed as three tokens that the intern stage merges into one literal; the two it leaves behind ended the expression, so `c ? 2 - 0x1p-120f : 0` lost its `:` arm.

## Intentional RAD Debugger predefines (`__GNUC__ 4`, no `__clang__`)

`c_wavefront_pp.c` (and baked `c_wavefront_predefs_baked.h`) intentionally predefines `__GNUC__=4` and omits `__clang__`:

- Defining `__clang__` causes RAD Debugger's `base_context_cracking.h` to take the Clang intrinsic path and `#include <immintrin.h>`, which selects clang-only paths the wavefront engine does not implement.
- The x86-64 baseline target macros of [#5611](https://github.com/buster14a/buster/issues/5611) (`__SSE__`, `__SSE2__`, `__MMX__`, `__SSE_MATH__`, `__SSE2_MATH__`, `__FXSR__`, `__k8__`/`__k8`, plus the ordinary floating-point, sync/atomic, integer-width and supported common predefines) are seeded and baked, and match gcc's and clang's values. With `__SSE2__` defined, RAD selects its SSE2 vector paths through clang's intrinsic headers, whose vector expressions the engine compiles; the `rad` gate still passes 5/5 unity builds and 8/8 official tests byte-equal to clang's.
- Compiler-capability macros for unimplemented features stay undefined: `__PRAGMA_REDEFINE_EXTNAME` (the pragma remains refused), `__GCC_ASM_FLAG_OUTPUTS__` and `__GCC_HAVE_DWARF2_CFI_ASM` (inline-asm templates are a closed set), `__STDC_EMBED_*` (no `#embed`), and `__SEG_FS`/`__SEG_GS` (segment asm). The `values` suite asserts their absence through the wavefront driver, and `wf_opt_test` checks them too.
- `__PIC__`/`__PIE__`/`__pic__`/`__pie__` are omitted: the objects are not PIC. `__SIZEOF_FLOAT128__` is `16`, as in gcc and clang, since binary128 is supported ([#5600](https://github.com/buster14a/buster/issues/5600), [above](#ieee-binary128-__float128-_float128-5600)); it is seeded after every other predefine and after `__auto_type`'s fixed identifier id, so no fixed id moves. The long-double macros (`__LDBL_*`, `__DECIMAL_DIG__`, including the 80-bit x87 bounds and `LDBL_*` through `<float.h>`) are seeded and baked as [#5559](https://github.com/buster14a/buster/issues/5559) defines them; the `__LDBL_NORM_MAX__`/`__LDBL_DENORM_MIN__` values feed `LDBL_NORM_MAX`/`LDBL_TRUE_MIN`. When a floating predefine has no source spelling (the baked table or a preamble snapshot), stringizing it appends the `L` suffix for its long double type, so `STR(__LDBL_MAX__)` still spells a long double constant.
- In the `--wf-opt` optimizing path, baseline SSE macros stay defined for every x86-64 target, while the `k8` tuning macros `__k8__`/`__k8` are undefined for `-march=x86-64-v2`, `v3`, `v4` and `znver5`, as clang's target predefines do.

## Predefine value fixture

`tests/wavefront/values/predefines.c` ([#5611](https://github.com/buster14a/buster/issues/5611)) checks the ordinary floating-point
`DECIMAL_DIG` and `__FLT16_*` macros through `<float.h>` and direct values, the long-double `__LDBL_*`,
`__DECIMAL_DIG__`, `__SIZEOF_FLOAT128__` and `<float.h>` `LDBL_*` values, types and spellings, the x86-64 baseline
target macros, the sync/atomic lock-free and width macros, and `__CHAR32_TYPE__`; it prints every value for comparison
with clang's. `wf_opt_test`'s predefine matrix checks the long-double integer values and 16-byte literal sizes in
every optimizing target profile.

## Explicit hard-limit failures

Every fixed capacity across `c_wavefront_{base.h,lex.c,intern.c,pp.c,c17_cold.c,lower.c,encode.c}` (floating and integer literal pools, macros, hide-set pool, header cache, pragma-pack stack, string pool, structs/unions, struct fields, arrays, function signatures and `BUSTER_WF_MAX_PARAMS`, undo log, control frames, goto labels, switch cases, label data fixups, symbol aliases, section buffers, `label_off`, `patches`, `relocs`, `syms`, and dynamic `__LINE__` slots) sets `eng->failed = true` and `eng->fail_reason` via `wf_fail_cold` instead of silently dropping or clamping data.

### Type, object, frame and `.bss` size limits (#5311)

Sizes and offsets live in 32-bit records (`WfStructInfo.size`, `WfStructField.byte_off`, `WfArrayInfo.total_bytes`,
`WfObjSym.value` and `.size`), so layout computes them in 64 bits and refuses what the records cannot hold. Below
these limits `sizeof`, `offsetof`, member offsets, symbol sizes and `.bss`/`.tbss` placement match clang; at a limit
the compile stops with exit 1, a `fatal error: wavefront compile failed` message and no object:

| What | Accepted | Message |
| --- | --- | --- |
| A type or object (struct, union, array, member offset) | below 2^31 bytes (largest `char[0x7fffffff]`) | `type or object size reaches 2^31 bytes` |
| An array dimension | below 2^31 | `array dimension reaches 2^31` |
| A function's frame below `%rbp` | below 2^31 - 16 bytes | `local frame reaches 2^31 bytes` |
| `.bss`, `.tbss` | at most 2^32 - 16 bytes each | `.bss or .tbss passes 2^32 - 16 bytes` |

C17 requires 65,535 bytes in an object. Before the checks, structs from 512 MiB and arrays from 2 GiB compiled with
exit 0 to wrong sizes and offsets. The checks are `wf_checked_size`, `wf_array_dim`, `wf_frame_sub` and
`wf_section_end` in `c_wavefront_base.h`; struct layout keeps its running bit offset in 64 bits. `.data`, `.tdata`
and `.rodata` are bounded by their buffers first. Constant-subscript and pointer-arithmetic displacements are #5310.

## A header that can't be found stops the compile (#5316)

An active `#include` or `#include_next` that finds no file is an input that couldn't be read, not a diagnostic: the
engine stops through `wf_fail_named_cold` with `'NAME' file not found`, the drivers print it after the unit's path,
exit 1 and write no object (an existing object at `-o` is removed or left as it was). Before, the directive was
skipped and the unit compiled without the header, so a missing generated `config.h` compiled the `#else` branch and
every configure header probe passed. `__has_include`/`__has_include_next` still answer 0, and an `#include` in a
skipped group is still not resolved. The name lives in the engine's `fail_text`; `wf_fail_adopt_cold` copies it at
the pipe's sync points, since the frontend engine is unmapped before the driver prints it.

An active `#include` or `#include_next` whose operand is not a header name stops the compile the same way, with
clang's message (#5347, `wf_pp_handle_include_impl_cold`): no operand, a bare `foo.h`, a computed include that
expands to nothing (an undefined `CONFIG_HEADER` among them) or to a token that is neither a string literal nor `<`
(`expected "FILENAME" or <FILENAME>`); a line or expansion that ends before its closing `"` or `>` (the same, or
`expected '>'`); and `""` or `<>`, written or expanded (`empty filename`). Before, each skipped the directive and the
unit compiled without the header. A computed include that names a header (a macro to `"x.h"` or `<x.h>`, an angled
name built from macros or a function-like macro, a stringized one) is unchanged.

- **Fixtures**: `tests/wavefront/include`, checked in C by `wf_gates`' `self` gate (`wf_gate_self_include`): missing
  `<...>`, `"..."`, generated header and probe, `#include_next` with no later file, one of them over a stale object;
  and the controls, the generated header present (`-Igen`), `#include_next` reaching `next_b`, `__has_include`,
  skipped groups and resolved includes. The `operand_*` units hold one operand each that is not a header name and
  must fail with its message and no object, under clang too; `operand_skipped.c` keeps them in skipped groups and
  `computed.c` the computed includes that name headers, which must compile under both.

## Conditionals balance per physical file (#5294)

C17 6.10.1's grammar holds in each file on its own, so the engine stops with exit 1, clang's message and no object
when an active `#endif`, `#else` or `#elif` has no open level of its own file (`#endif without #if`), when an `#else`
or `#elif` follows its level's `#else` (`#else after #else`, `#elif after #else`), and when a file ends inside a
conditional it opened (`unterminated conditional directive`). Before, such units compiled silently.

- Each include frame's `if_depth_base` is its entry depth. In `wf_handle_directive` a close at or below it is caught
  inside the branch that already tests `pp_if_depth <= ib + 1` for the guard note, and a close with no level at all
  in the `pp_if_depth > 0` test the pop already makes, so the valid path keeps its instructions
  (`wf_cond_pop_endif_fast`); `wf_handle_directive_slow_cold` uses `wf_cond_close`. `wf_pp_pop_include_cold` refuses a
  file that leaves above its entry depth, before `wf_hdr_rec_finish_cold`, so a malformed header's recording never
  commits. The main file's end is checked where the frontend loops reach it (`wf_cond_check_eof`).
- `pp_if_stack` holds 2 for an arm entered by `#else` (taken in `wf_warp_inactive_if`), 1 otherwise. An active `#else`
  or `#elif` pops its level and calls the skip with its third byte as `mode` (`'s'` or `'i'`; 1 is the skip of a false
  `#if` or `#elif`); the skip reads the byte the pop left behind, so an `#else` or `#elif` after an arm entered by
  `#else` fails there, at any depth.
- `wf_warp_inactive_if` keeps a seen-`#else` bit per nesting level in `pp_skip_else` (levels 0 to 63) and
  `pp_skip_deep` (deeper levels, mapped on first use, `wf_skip_else_deep_cold`; 2^23 levels is an explicit limit), and
  checks every `#else` and `#elif` it passes, nested groups included, as clang does; a skip that reaches the file's end
  is unterminated. The bits live in the engine, not in a register; the new calls are `preserve_most`.
- **How the skip finds its directives** ([#5264](https://github.com/buster14a/buster/issues/5264)). It looks for `#`
  and `%:` alone, 64 bytes at a time. A hit is dropped unless a conditional's name can follow it, and only then does
  the text before it matter: a `#` at the start of an unspliced line is a directive unless a comment is open there,
  and none is without a `*` beside a slash since the last accepted directive, nor when the last such `*` closes a
  comment. `wf_skip_hash_name_cold` settles the rest: the nearest comment delimiter where it can, else
  `wf_skip_lex_to_cold`, an exact lexer of phases 2 and 3 that resumes where it stopped. A `#` found inside a comment
  settles the text up to the comment's end (`WfSkipLex`'s `settled`), and no look back passes a settled place, so a
  skip stays linear however many directives a commented-out stretch holds. So a comment, a form feed or a vertical tab
  before the `#` leaves it a directive, and a splice inside a comment delimiter is seen. The former scan kept comment,
  quote and line state for every byte it passed. `sqlite3.c`'s 57,388 skipped blocks hold 9,675 `#`, of which 5,231
  name a conditional.
- A guarded, `#pragma once`, replayed or conditional-dispatch header is skipped or replayed only after a full first
  entry, which runs these checks; a header whose guard is predefined is read by the skip, which checks it too.

- **Fixtures**: `wf_gates --fixture cond BUSTER_WF_CC [CLANG]`, run by `wf_gates`' `self` gate: 26 malformed
  units (each kind above, active, skipped and nested; the repeated `#else` 63, 64, 69 and 99 levels into a skip, at
  and past the 64-bit word; per header: only `#endif`, `#else` or `#elif`, a header left open with an active or a
  skipped group, a guarded header with an extra `#endif`, a guarded header left open and included twice, also in a
  batch, and `#else` after `#else` in a guarded header, also with its guard predefined) must fail under clang and
  under `buster-wf-cc`, naming the error with no object; a batch stops at its malformed unit;
  `good.c`'s valid chains, nested skipped groups and guarded, dispatch and balanced headers give clang's symbols alone
  and in a batch that replays its headers, and `good_deep.c`'s 100 levels in a skip and 60 live levels give clang's, as
  do `good_skip.c`'s 832 skipped groups, with LF and with CR LF line ends: comments that hold directives, `"/*"`,
  `// /*`, `it's /*` and `'"' /*`, directives behind comments, `/*/` and `*/*`, spliced comment delimiters, literals,
  `//` lines and `#define`s, and a digraph, each behind 0 to 63 bytes of text. `good_long.c`'s 600,000 directives in
  one comment and 300,000 lines `#/**/define` must compile within 10 s. The suite writes the deep units, `good_skip.c`
  and `good_long.c` (`gen/`) at run time.

## Required diagnostics (#5564)

C17 5.1.1.3 requires a diagnostic for every violated syntax rule or constraint. The lowerer used to step over what it
did not recognise and treat a lookup that missed as a usable value, so most invalid units compiled to an arbitrary
object. These now stop the compile with exit 1, a message and no object:

- **Static assertions** (`wf_static_assert_cold`, C17 6.7.10): `_Static_assert` and `<assert.h>`'s `static_assert`
  at file scope, in a struct or union body and in a block. The condition goes through `wf_eval_const_expr_cold`; a
  zero condition fails with `static assertion failed: MESSAGE` (the message's pieces joined as spelled, no quotes),
  and so does a non-constant name, which evaluates to zero. A condition the evaluator does not consume up to the `,`
  fails as not an integer constant expression; a false condition with a floating operand fails as unsupported. The
  message may be left out, as clang allows. A failing assertion in a `static inline` function that is never emitted
  is not seen, since its body is not lowered.
- **Undeclared names** (`wf_fail_undeclared_cold`): an identifier or a called function with no binding and no symbol
  (`use of undeclared identifier 'y'`, `call of undeclared function 'foo'`), at every lookup that already fell back to
  `wf_func_name_bind_cold`. The GNU builtin families (`__builtin_`, `__sync_`, `__atomic_`, `__c11_`) are left to
  their own lowering (#5565). In a static initializer the object being declared may name itself
  (`T nil = { &nil };`, `wf_init_ident_bind_cold` finds the name among the declaration's tokens).
- **Members**: a member a complete struct or union does not have, in an expression, a designator or `offsetof`
  (`wf_fail_no_member_cold`, on the member table's miss paths).
- **Statements**: `break` outside a loop or switch and `continue` outside a loop (`wf_fail_break_cont_cold`); a
  `goto` or `&&` naming a label the function never places, checked once per function that names labels
  (`fn_pad0 & 2`, `wf_check_goto_labels_cold`), and a label placed twice (`BUSTER_WF_GOTO_LABEL_PLACED`); two case
  labels with the same value after conversion, or overlapping GNU ranges (`wf_switch_dup_check_cold` when the
  switch closes: one pass confirms cases listed rising, as most switches list them; values within 16,384 of each
  other set a bit each; the rest are compared eight lanes at a time); `return` with a non-void value in a void
  function, or without one in a function that returns a value (`return f();` of a void `f` stays accepted, as in
  clang).
- **Structure**: a unit whose last tile ends inside a `(` or `{` (`wf_fail_unclosed_cold`, from the tile's carried
  depths), and a file-scope declaration that starts `name name` or `name *` where the first name is no type
  (`unknown type name`).
- **Directives**: an active directive whose name C17 does not define (`invalid preprocessing directive '#bogus'`,
  `wf_pp_unknown_directive_cold`, after a splice in the name is rewritten). `#warning`, `#ident`, `#sccs`, `#assert`
  and `#unassert` stay ignored; skipped groups are not looked at.

The B1 IR sink re-walks bodies the `-O0` pass has already checked, with its locals bound in the sink, so none of these
fire there (`wf_checks_on`). Two miscompiles the checks exposed are fixed: a parenthesized object declarator
(`static const char *(azHelp[]) = {...}` in SQLite's `shell.c`) was skipped to its `;` and never laid out, and a member
named like a typedef after `int`, `signed` or `unsigned` (`typedef int s; struct A { int a; int s; };`) was dropped
from its struct (`wf_int_spec_before_cold`, asked only once a typedef name follows other specifiers). Objects are
otherwise unchanged on SQLite, Lua, musl, the RAD Debugger and c-testsuite (1,781 units). On the 9700X the checks cost
0.22% of `sqlite3.c`'s user instructions and 0.18% to 0.35% of five Lua units'; wall time at four `.text`
placements read 0.999 to 1.003 on SQLite and 0.999 to 1.005 on `lvm.c`.

- **Operands and conversions** (step 4): a struct or union value as a binary operator's operand, and a floating
  operand of `%`, a shift or a bitwise operator (`wf_binop_operands_invalid_cold`, on the path that already takes
  float and struct operands); unary `*` of a local variable whose type is no pointer, and a call through a name bound
  to a non-pointer (both trust only a variable's own type: an element of an array of function pointers is not typed
  as a pointer); unary `&` of a bit-field; a conversion to a scalar type from a struct or union value, from a void
  expression, or between a floating value and a pointer (`wf_cast_invalid_cold` in `wf_emit_cast_cold`).
- **Argument counts** (`wf_call_count_check_cold`): a direct call whose argument count its prototype refuses. A
  compact signature (GP-register parameters, never variadic) carries its count in the binding and is checked on the
  inlined direct-call path and the multi-argument path; a full signature (floating, struct or variadic parameters)
  on the signature call path. `f()` and `f(void)` declarations carry no count and are not checked, nor are old-style
  definitions or a variadic call's missing fixed arguments on its own path.
- **Statements and types**: an expression statement or a local initializer whose expression ends before its `;`
  (`wf_fail_expected_semi_cold`); a block-scope object of a struct or union type with no body; `sizeof` or
  `_Alignof` of one (`wf_sizeof_struct_cold`); a function definition at block scope, prototype or old-style
  (`wf_local_fn_def_check_cold`, #5858): GNU C's nested functions aren't supported.

The `;` check exposed #5794: a cast to a pointer to a function returning a function pointer (SQLite's `unixDlSym`)
was not parsed, and the assignment stored an uninitialized register (`main`'s compiler segfaulted at `.load`).
`wf_gates`' SQLite gate now builds its `cli14` shell with loadable extensions on, loads a clang-built extension that
registers `wf_answer()` and calls it, comparing the output with clang's build. `wf_parse_abstract_declarator_cold` takes
nested declarators, which `wf_parse_decl_item_cold` reads level by level, without recursion (#6041).

Not yet diagnosed: duplicate locals and conflicting file-scope redeclarations, negative array sizes, assignment to a
`const` object or to an rvalue, `sizeof(void)` and `sizeof` of a bit-field, arithmetic and assignment on void values
outside initializers, and argument counts of `f()`/`f(void)` declarations.

- **Fixtures**: `wf_gates --fixture required BUSTER_WF_CC [CLANG [LEVEL]]`, which the diagnostic pairs' suite runs
  after the pairs (`wf_gates`' `self` gate; also with `buster-wf-opt` and `-O2`): each unit with a message
  (one per rule above) must be refused by clang and by `buster-wf-cc` with that message and no object; each unit without,
  a valid neighbour (true assertions with `offsetof` and `sizeof`, a self-referencing initializer, `__func__`, a member
  named like a typedef, a parenthesized declarator, `continue` in a switch in a loop, labels, distinct promoted case
  values, `#bogus` in a skipped group and `#warning`, `return g();` of a void `g`), must compile under both.

## Tokens that no reader consumes (#5836)

The lowerer has many readers, and one that met a token it did not expect used to step over it: `return 0 1;`,
`int a[2] = { 1 2 };`, `int float x;` and `if (a;)` compiled, and so did valid code that a reader could not read, with a
part missing. Counting the arms that step (the C3 census) can't finish, because each new reader can add one. Three checks
hold whichever reader it is. Each fails the compile with a message such as `line 3: unexpected '1' after '0'`: the line
is the unit's own, and is left out where the token comes from a header or a macro's body.

- **Pairs** (`c_wavefront_token_pairs.c`). `wf_structure_tile` reads every token of the unit, 64 at a time, before any
  reader does. There it refuses two neighbours that no C program holds (a constant after a constant, a `;` after a `*`,
  `float` after `int`), and `name name` after a token that starts no declaration (`int a b`). A token has one of 32
  classes as the left neighbour and one of 27 as the right; `BUSTER_WF_PAIR_LEFTS` lists, by left class, the right ones
  that never follow, and one `vpermi2b` looks the two up together. So the body of a function that is never emitted is
  held to them too. The table must accept every valid program, GNU extensions included. A pair that is valid anywhere
  is not in it, except for an attribute's list, whose empty items `wf_pair_loose_cold` lets pass.
- **Ends.** Each reader's end is checked by the one that called it: an expression slice is read to its end, an operand
  exists, a statement ends at its `;`, an item of a declarator, member or enumerator list starts after a `,`
  (`wf_expect_item`), an initializer's element after a `,`, a `{` or its designator (`wf_expect_init_item`), and a
  file-scope declaration after the last one's `;` or `}`. C3's 16 `refuse` arms now fail.
- **Bodies.** A function's body is read to its `}`, every block closes at its own `}` (`wf_expect_block_end`), and after
  the readers outside the body's loop the next statement must be able to start (`wf_stmt_can_start`). The trace build asks
  that before every statement. `buster-wf --test` plants a silent `p += 1` there, before each statement and `}` of a unit
  in turn, and each of the 45 compiles must fail (`wf_test_seed_skip`).

Refusing what a reader could not read showed valid programs that had been compiled wrongly. They now compile:
parenthesized declarators of members, locals and typedefs ([#5835](https://github.com/buster14a/buster/issues/5835):
musl's `typedef ssize_t (cookie_read_function_t)(void *, char *, size_t);` made `size_t` signed), a typedef of an array of
function pointers, and `sizeof (int){ 1 }`. `_Float16` and `__bf16`, whose vectors clang's `<emmintrin.h>` names, are
bound to an unsigned integer of their size by the header's typedefs; the type itself isn't supported
([#6028](https://github.com/buster14a/buster/issues/6028)).

What is never read is held to the pairs alone: the body of a struct that nothing lays out, the parameter list of a
`static inline` function that nothing calls, and the expression of an association that `_Generic` doesn't select.
Items past the end of a braced initializer are stepped over, as clang discards them, and an attribute's own arguments
are read only for the attributes that change the object.

- **Fixtures:** `tests/wavefront/diag/tokens-bad.txt` has 288 invalid one-line units, each refused by clang and gcc, and
  `tokens-ok.txt` 108 valid neighbours. `wf_gates --fixture diag` runs both. `paren_declarators.c` compares the declarators'
  values with clang's.
- **Cost** on the 9700X against `47ced26bf`: 0.49% more user instructions on `sqlite3.c`, 0.39% on `shell.c`, 0.53% on
  Lua, 0.61% on musl and 0.09% on a hello. Mispredicts are level, but for 0.7% more on Lua. Wall time by `wf_bench
  --pair --copies 4` over the standard eight pads averages 1.003 on `sqlite3.c` and `shell.c` and 1.004 on Lua and
  musl; at the shipping layout it is 1.007, 1.003, 1.003 and 1.002. One cell of the 32 is over 1%, musl's at pad 1056:
  1.011, and 1.014 to 1.015 with three times the rounds. Base is 0.65% faster there than its own mean, and head is at
  its own
  ([record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/wavefront-5836-skipped-tokens-2026-12-22)).
- **Kept out of the hot functions.** `wf_eval_expr` has no refusal of its own: a call there, which valid code never
  makes, costs 0.08-0.25% in register allocation, so a token that starts no operand goes to the rare atom's reader.
  Asking before every statement in the production build would cost another 0.28% of `sqlite3.c`'s instructions.

## Where a `#` starts a directive (#5912)

A `#` or `%:` starts a directive only as the first token of its logical line, with splices and comments before it as
white space (C17 5.1.1.2, 6.10p2). `T((mov r0, #1))` has none, and `int t = 2; #define Q 7` is an error.

- **The test** is `wf_hash_starts_line`, asked wherever the lexer reaches a `#`: in `wf_lex_hash_warm`, which the vector
  loop and the rare path call, and for a `%:`. It is there and not in the vector loop so that `wf_lex_tile_core` and the
  hot functions behind it keep their size and places. Nearly every directive follows an unescaped newline, which two
  byte compares settle. The directive
  after a directive (`wf_handle_directive`'s own loop) and the one after a comment's newline are at a line's start by
  construction. A skipped group asks its own scan (#5293), which shares `wf_lex_to_hash_cold`.
- **`wf_hash_starts_line_cold`** takes the rest. White space back to an unescaped newline is a line start, and a token's
  last byte is not. Only the end of a comment or a splice leaves it open: then the text is lexed forward from the last
  token of this round or from the last `#` settled this way, whichever is later, so many such lines stay linear.
- **Any other `#`** is a `WF_TOK_STRAY`, as a `@` is (#5450): `##` is two, and `%:` is a `%` with the `:` behind it. An
  argument spells or drops them, and one that survives is refused (`stray '#' in program`).
- **In an object-like macro's body** a `#` stays `WF_TOK_PP_STR`, so that `#` spells it and `# ## #` joins it (the
  example of C17 6.10.3.3p4). A body that has one sets `saw_stray`, and the scan before lowering refuses a
  `WF_TOK_PP_STR` or a `WF_TOK_PP_PASTE` that reached the code.
- **Fixtures:** `tests/wavefront/values/hash_line.c` (LF and CRLF, every tile target from 16 to 80) with two headers it
  includes again, for the recorded place across files, the stray refusal rows and batches of the `values` suite, and
  `wf_pptok`'s `#`, `##` and `%:` rows.

## Preprocessing tokens by macro place (#5895)

A constant has to be valid only if it survives macro expansion or stands in a `#if` (C17 5.1.1.2 phases 4 and 7).
Until then it is a spelling, which `#` copies, an unused parameter drops and a skipped group ignores. So **no code
that runs before expansion may refuse a token for its value**: it keeps the token with its source text, and one place
after expansion refuses it.

- **Character constants:** `wf_char_const_cold` takes `keep` from every caller that makes a token. It then gives a
  constant that clang refuses as `BUSTER_WF_CHAR_BAD`, and the token is a `WF_TOK_SPELL` naming its text. The
  readers of a `WF_TOK_SPELL`'s value (`wf_restore_spelled_ints` before lowering, the `#if` evaluators) reach
  `wf_pp_spell_lit_value_cold`, which decodes it again without `keep` and fails with clang's reason. A constant cut
  short by the end of its line still fails at once, since the rest of the line is no token.
- **Stray bytes** (#5450): always a `WF_TOK_STRAY`, which `wf_reject_stray_tile_cold` refuses after expansion and
  `wf_pp_reject_stray_tokens_cold` in a `#if`. The lexer doesn't ask whether it is inside a macro call: in `C(D)(@)`,
  with `C(x)` giving `x`, the call only exists after an expansion.
- **Numbers:** a malformed one is a `WF_TOK_PP_NUMBER` or a `WF_TOK_SPELL`, refused by the same readers (#5719).

`wf_pptok` checks the rule as a matrix, 100 spellings in 30 places, so that a class of tokens or a kind of place is
tested whole. Each cell is a unit of its own, and its answer is the refusal or the value of its `s`.

- **Run:** `wf_gates --fixture pptok BUSTER_WF_CC [CLANG]`, by `wf_gates`' `self` gate. It takes about a second
  on four CPUs: 3,000 compiles by `buster-wf-cc` and none by clang or gcc, whose answers are in `expected.tsv`.
- **`known.tsv`** lists the cells that are known to be wrong, by issue, with the driver's wrong answer. An unlisted
  wrong cell fails. So does a listed one that is right, since a fix removes its lines, and one that is wrong in another
  way. A crash, a hang, a refusal without a message or an object left behind fails even when listed.
- **Where clang and gcc differ**, `expected.tsv` has both answers (`CLANG || GCC`). Either is right, and a third fails.
- **To add a spelling or a place**, edit the tables in `wf_pptok.c` and write the answers again with
  `wf_pptok --refresh clang gcc tests/wavefront/pptok/expected.tsv`. Without that the check fails on the cells that
  have no answer. When a bug is about one spelling, add the spellings like it, not only the one reported. Leave out
  units whose behaviour is undefined, such as one that stringizes a lone `\`.

## C17 diagnostic pairs (#5636)

C17 5.1.1.3 requires a diagnostic for every syntax-rule or constraint violation. `tests/wavefront/diag/` checks
that requirement in reviewed shards of pairs: each id has a `-bad` unit with one violation and a minimally changed
`-ok` control. The first shard, `c17-diag-01`, covers six ids. All six break constraints:

| Id | Clause | `-bad` | `-ok` |
| --- | --- | --- | --- |
| `assert-file` | 6.7.10p2, p3 | file-scope `_Static_assert(sizeof(char) == 2, ...)` | `== 1`, same message |
| `assert-block` | 6.7.10p2, p3 | block-scope `_Static_assert(-7 / 2 == -4, ...)` | `== -3`, same message |
| `call-count` | 6.5.2.2p2 | `add(1)` against `int add(int a, int b)` | `add(1, 2)` |
| `break-context` | 6.8.6.3p1 | `break` in an `if` body | the `if` made a `while` |
| `continue-context` | 6.8.6.2p1 | `continue` in an `if` body | the `if` made a `while` |
| `case-value` | 6.8.4.2p3 | `case 0xffffffffu:` and `case -1:` in a `switch` on `unsigned int` (the same value after conversion) | `case -2:` |

`manifest.tsv` freezes each unit's SHA-256, the clause and diagnostic class, the violation's line, a token and
what each driver promises. A token is the assertion's message (6.7.10p3 requires its text in the diagnostic),
`argument`, `break`, `continue` or `case`. Clang promises `refuse-object`, a nonzero exit and no object (it writes
the depfile anyway). `buster-wf-cc` promises `refuse-all`, which also allows no depfile. Both promise `compile` for a
control: exit 0 with a fresh object and depfile.

- **Run:** `wf_gates --fixture diag BUSTER_WF_CC [CLANG [REPORT]]`, run by `wf_gates`' `self` gate (report
  `self-diag.tsv` in its temporary directory, kept by `--keep-tmp`). It builds `check_pairs.c` and compiles each unit alone, compile-only,
  with `CLANG -std=c17 -pedantic-errors` and with `BUSTER_WF_CC -std=c17`, both with `-MD -MF`. The object and the
  depfile are pre-seeded with a stale marker, so leftovers and outputs that were not rewritten show. Nothing is
  linked or run. REPORT is a TSV with one row per run: argv, exit, verdicts, outputs, location, severity, message
  and the whole of standard error.
- **Judgement:** The checker answers separate questions:
  - **Diagnostic:** does a diagnostic (a line with `error:` or `warning:`) name the token in its message? The
    message is what follows the first label. Its path words (any word holding a `/`) and the unit's file name are
    blanked first, so a token in a file or directory name does not count. The answer is `pass`, `missing`, `wrong` (diagnostics, none naming it: a wrong-stage failure) or `crash`.
  - **Promise:** did the driver keep its promise?
  - **Location and wording:** the reported line against the manifest's, and the severity and message. These are
    recorded, not judged.

  A pair passes when its `-bad` half passes diagnostic and promise and its control passes promise without
  reporting the token. Rejecting both halves fails the pair. The summary reports the six diagnostics and the six
  controls separately: `c17-diag-01 buster-wf-cc: diagnostics D/6, refusals R/6, controls C/6, pairs P/6, location
  parity L/6`.
- **Required:** the digests, Clang passing all six pairs at the manifest's lines and the checker's self-test. The
  self-test judges a missing diagnostic, a rejected control, a control that reports the token, a wrong diagnostic, a
  token that appears only in a file or directory name or before the label, a stale object and a leftover depfile
  after a refusal, a warning without a refusal and a crash, and each must fail. It also checks pairs that reject both halves. Then `true` runs as the
  candidate, and it must miss all six diagnostics and fail all six controls.
- **Advisory:** `buster-wf-cc`'s results print after the gate's PASS line and do not fail it while any pair fails.
  At `e5323c4` it compiled all twelve units with exit 0 and no output: diagnostics 0/6, refusals 0/6, controls 6/6.
  The engine fixes belong to [#5564](https://github.com/buster14a/buster/issues/5564). Once all six pairs pass, the
  candidate's pairs become required.
- **Scope:** the shards grow in reviewed clause groups toward 200 distinct required diagnostics with controls.
  GNU-profile checks, optional warnings and invalid programs without a diagnostic obligation stay outside that count.
  The subset cannot certify C17 conformance.
