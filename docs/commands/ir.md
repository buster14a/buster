# ir

Run commands and resolve source paths from the repository root. Follow the
[shared agent rules](../../AGENTS.md), including the 9700X lock and `cores`
requirements. [Command index](README.md).

## Module overview

- `src/buster/compiler/ir.c` supplies Tier 1's per-function arena-backed instruction
  columns, 16-wide verifier, compact CFG/use arrays and stable printer
  (#131), with labels (`br_indirect`), by-value aggregates' ABI records (the
  producer's locations, which the IR's types can't give), a variadic
  definition's frame and anchors, and frame slots' lifetime markers (`lifetime`,
  #177, from `Tier0Function.lifetime_entries`). `ir_lower.c` lowers the `Tier0Function` stream
  into the all-in-memory form for SSA promotion: frame objects as address-taken
  slots of their size and alignment, `COPY` as integer load/store pieces, the
  dynamic stack's operations, indirect calls, labels and `JUMP_INDIRECT` (every
  jump through the function's one dispatch block, as clang's indirect gotos go,
  which keeps an interpreter's CFG linear), aggregates by value, variadic frames,
  long double and `__int128`; it refuses vectors, `X86` rows, the frame
  address (`FRAME_ADDRESS`) and tail calls (`TAIL_CALL`). These capability
  refusals use `IR_ERROR_UNSUPPORTED`: ordinary `--tier1` may fall back to
  Tier 0, while `--tier1-strict` rejects them without an internal error.
  `test-ir` checks
  independent fixtures, guarded columns, malformed inputs and allocation
  rollback; `test-ir-lowering` also executes generated IR (values, objects,
  indirect calls, records by value, the dynamic stack) against the typed-stream
  interpreter and Tier 0's native code, and Tier 0's long double and `__int128`
  programs through the shared IR's interpreter against their stack machines.
  `test-ir-source` lowers, compares and promotes every function `-c` compiles of
  real C files (`ir_source_test.c`), and `benchmark-ir-source` reports their IR's
  bytes per source token and the largest functions' shares, and times lowering,
  verification and promotion on them (`ir_source_benchmark.c`). `benchmark-ir`
  measures verification and derived-array rebuilding on synthetic functions.
  `benchmark-ir-lowering` measures the typed-stream producer through output
  verification on generated programs. [The IR guide](../../docs/ir.md) records the
  producer/consumer contract and the corpora's results.
## IR tests and benchmarks

`./build/compiler test-ir-metamorphic [--seed N] [--first N] [--count N]`
checks bounded scalar IR programs against an independent arithmetic/memory
model after ID renaming, pure-value reordering/insertion, CFG edge splitting,
unreachable-block insertion and commutative operand exchange. The complete
verifier, the text parser and every admitted scalar/vector optimizer must
preserve checked execution. The default six-case seed is in shared correctness
CI; longer runs accept explicit time/step budgets and failure-artifact/replay
options. `docs/ir-tools.md` records the precise subset, categories and source
revision requirement. This command performs correctness work, not a timing claim.

`./build/compiler test-ir [--seed N] [--count N]` checks the arena-backed
representation, the verifier, compact CFG/use arrays and stable printer.
Independent fixtures cover operand roles, conversions, phi edges and dominance;
guard pages cover instruction columns and vector tails. Malformed metadata,
u32 limits, allocation rollback and adversarial switch cases are rejected or
handled. Generated multi-block functions with phis must give the first use
error, or none, that an independent dominance oracle gives (four per count,
#786). The default random count is 64; `--count 1024` expands the seeded
mutation cases. A default run folds every verdict and every use list into two
digests, which must equal the frozen ones (#2924). Outside the digests (#3449),
a 97-row function with each rule the 16-row batch leaves
(parameters past 64, casts, stack pointers, lifetimes, fences, atomic and
segment accesses, calls with 20 arguments and with ABI records, hinted and
indirect branches) must verify, and 104 broken variants must each give the exact
check's error at the broken row: among them an integer passed in memory at
each of the call with records' first 17 arguments, whose records' sizes are
read 16 at a time (#4317), with and without the records' locations and as a
call's last argument. Those rows are decided after each chunk of 32
batches (`ir_check_deferred`; the parameters among a function's first 16 rows
beside its first batch): a 1,100-row function of three chunks and three
blocks has a group of them in each chunk, across both chunk boundaries and in
the last, short batch (a lifetime marker, a float's and bits' casts, a fence,
and a direct, an indirect and a 17-argument variadic call whose values are rows
of the first 128, of the call's window and of neither), and a 1,542-row function
of calls fills a chunk's list of calls. Both must verify, and 273 and 23 broken
variants must each give the exact check's error at its row: each rule in each
group, a second error or a terminator out of place before and after it in the
same chunk, an error in each of two chunks, and breaks that stand alone in
their chunk, where no other row sends the chunk to the exact check. The operand
types' and `ir_gather32`'s gathers are checked at indices on both sides of 2^31
over sparse 4 GiB and 16 GiB mappings. A seven-block function with a phi, calls
and an unreachable block must verify with a dominator tree at interval scales 1
and 65,536 (packed and unpacked intervals), and five planted cross-block uses in
its extra array must each be the dominance error with the tree and none
without. Functions of one-row
blocks with no edges, at the 16-row batch's edges, and with one edge into or out of
an edgeless batch (#4492), must verify and give CFG rows whose edge arrays are null
where the function has no edges; the test checks no verdict or use list, so it stays
outside the digests.

The floating vector fixtures (#2806) check same-width signed and unsigned
32- and 64-bit conversions, invalid lanes' transactional failure and FMA's
NaN order and single rounding. `test-ir-interpreter` checks those conversions
against the existing scalar interpreter: unsigned fractions between -1 and
0 truncate to zero, and nonfinite or out-of-range lanes report
`INTERPRETER_ARITHMETIC` before a following store.

The asm-result fixtures (#2144) separately check every GPR/XMM primary and
secondary scalar width, the result/touched masks, and rejection of duplicate,
mistyped, cross-block or invalid-parent `IR_ASM_RESULT` projections. Both the
full and lowered verifier paths must agree and restore scratch.

`./build/compiler test-ir-lowering [--seed N] [--count N]` lowers generated
typed programs through both paths, compares every column and verifies each
function. A test-only executor with explicit call frames compares results and
global-memory effects with the existing typed-stream interpreter and with Tier
0's native code of the same streams, run in a child process. It runs `--count`
programs of values and as many each with frame objects and copies, with calls
through pointers to functions and with records passed and returned by value,
whose IR the executor runs as its ABI records say. Targeted fixtures exercise
conditional joins, entry-zero backedges, narrow shifts, wide pointer scales,
objects' slots, `COPY` of every size from 1 to 256, labels and computed gotos
(one, and two through the dispatch block), a variadic definition's frame, a struct by value's records, guarded source tails
and transactional failures. Asm register-result fixtures check mixed GPR/XMM
outputs, legacy single-result normalization, and rejection of malformed bundles
or branches entering their projections and stores. A call that never returns
(#3910, `Tier0Function.call_noreturn`) ends its block in an `unreachable` that
no edge leaves, at statement level and in an expression's middle, where the
entries after it start a block that keeps its stack; unmarked, the same call's
block goes on, and the interpreter, with a callee that does return, reaches the
`unreachable` only where the row is marked. A loop whose `?:` joins carry a U64 and an I32 at
one depth (#1189), and the same loop in a statement expression under a pending
U64, whose slot then crosses the backedge, must lower to a depth slot per depth
and type, each reached by one type alone, compute what C does, and promote to no
slot, load or store. A symbol's address taken more than once is one value
(#2574) defined where `ir_typed_plan_places` puts it (#2593): past an early
return, at a branch every path from which takes it, before a loop that takes
it, and not at all where a path takes it nowhere or only a loop's exits do,
each checked by its blocks and the function's results. Three more (#2618) leave
a loop's takes their own where every iteration calls or one iteration alone
takes the symbol, and keep one definition before a nest whose call-free inner
loop takes it on every iteration, as Lua's dispatch loop does. Three split a
symbol's takes by the child of P that dominates each: a definition before each
of two cases' loops, one at P where a path takes both groups, and one in each
group of a value join's (`ir_lower_test_hoisted_split`). Every lowered function
is also promoted by both SSA paths, verified, and must keep its objects' slots. Tier 0's random long double
and `__int128` programs (four times the count) run through the shared IR's
interpreter (#176) against their stack machines. The default count is 32
programs.

The optional `Tier0Function.table_addresses` column (#1217) identifies direct
jump-table symbol addresses to materialize once in the entry preheader. Its
ordered indices, entry kinds, classes and symbol access are validated before
lowering; inputs without the column keep ordinary entry placement. Targeted
tests cover two tables, mixed computed gotos, unreachable tables, a table
backedge to source entry zero, and malformed columns with output/scratch
rollback. [The lowering guide](lowering.md#jump-table-address-reuse-1217)
records the producer contract and the native dispatch check.

`./build/compiler test-ir-source [--print NAME] [preprocessor options] file...`
(`ir_source_test.c`) is #131's acceptance on real C: each file checked, selected
and emitted as `-c` compiles it (`ir_source_prepare`, as benchmark-backend-source
prepares its files), then every function's typed stream lowered by both paths,
which must agree column for column and verify, and promoted by both of
`ssa_ir.c`'s paths, whose results verify with dominance. A function's semantic
result type is its RETURNs' class, or its declared result's
(`ir_source_result`). A file the checker rejects, or whose program or emission
refuses a feature by name, is left out with its reason; any other failure, and
any function refused, lowered apart or unpromoted, fails the command, naming the
function and the first error. `--print NAME` prints that function's IR as lowered
and as promoted. The correctness list runs it on c-testsuite's subset, the frozen
`sqlite3.c` and the frozen musl's units.

`./build/compiler benchmark-ir-source [--only promote|gvn|
optimize|lower|verify] [preprocessor options]
file...` (`ir_source_benchmark.c`) prepares the files' functions as test-ir-source
does, lowers and promotes each once outside the time, and reports the IR's bytes
(each function's arena, alignment gaps and all, as an arena of its own) per
source token (the parser's), per typed entry and per instruction, lowered and
promoted, and the ten largest functions with their shares; then 21-pass medians
per typed entry and per IR instruction of each variant over every function. Any file or function that fails fails it. Run it
under the 9700X's lock with `taskset -c 2`; the 9700X job runs it on the frozen
`sqlite3.c` where the IR or its lowering changes.

`./build/compiler test-ir-source --benchmark-self-test [preprocessor options]
file...` prepares the actual source benchmark's corpus, including its twin
lowerings, promotion, GVN and optimizer checks, then runs both measured lowering
paths once. It opens no performance counters and reports no timings. Unlike
benchmark commands, this correctness mode also runs on baseline host builds.
Put `--benchmark-self-test` first. Shared correctness CI checks the classic bit
builtins with `-march=x86-64` and `-march=znver5`, including functions that add
and remove BMI, LZCNT and POPCNT through their target attributes (#1374).

`./build/compiler test-ir-source --passes [preprocessor options] file...`
(`ir_source_passes.c`) is #139's check on real C. It prepares, lowers and
promotes every function as `test-ir-source` does, then runs each of #139's
passes.
- SROA with Tier 1's options, on the lowered form;
- #866's solver on the lowered form: its acyclic numbering must give its
  complete-refinement oracle's function;
- the optimizer on the promoted form, with SCCP alone, dead-code removal
  alone, CFG cleanup alone and with its merges, the three together, Tier 1's
  set (the three with the merges, layout and identities), value numbering
  with memory alone (`memory`, #2718) and Tier 1's set with it
  (`tier1-memory`), one path since #2924, whose final verification must pass;
- LICM on the promoted form, by its one path (#2924): its result, given to
  LICM again, must move nothing, since each loop's one walk reaches its fixed
  point (#2979);
- the loop vectorizer (#2743), at every operation the IR has
  (`ir_vectorize_target_ir`), on the promoted form after Tier 1's optimizer
  set (whose exit tests are simplified), its refusals and loops alike by both
  paths;
- for each caller, the inliner on a unit of the caller and its direct callees
  among the file's functions, as the C driver's expansion builds one, with
  the caller alone rewritten and #2541's general splice on.

Each pass's result must verify, and the checks above hold. SROA's, the
solver's and the inliner's results must also promote. A refusal is counted,
not failed: `IR_ERROR_UNSUPPORTED`. Any other
error or difference fails the command, with a line naming the file,
function and pass; the inliner's unit of a caller with an unprototyped or
variadic call is no refusal (its signature is that call's decision, #2721:
c-testsuite's subset and `sqlite3.c` had 7 and 219 such units). The correctness list runs it on c-testsuite's subset, the
frozen `sqlite3.c` and musl, every pass agreeing on all 5,807 functions.

`./build/compiler benchmark-ir-source --passes [--only PASS] [preprocessor
options] file...` times the same passes on the same inputs, including #866's solver.
The inputs are prepared outside the time, and so are the callers' units that
both inliner versions take. Each pass runs over the whole corpus in 21 rounds after warm-up. A run is the public call with its checks, analyses, rewrite and
verification. The report gives each version's median total and its
nanoseconds, cycles and instructions per lowered IR instruction. Run it
under the 9700X's lock, pinned to one CPU.

`./build/compiler benchmark-ir [--instructions N] [--passes N] [--only
verify|uses|cfg] [--rows hint|indirect|atomic|stack|fence|abi [--every N]]`
measures the verifier and derived
builders on small and large synthetic functions. `--rows KIND` gives the
function one row in every N rows (16 unless given: one a batch of the
verifier's) of a kind its batches leave to the pass after each chunk: a
hinted or an indirect branch (each ending a block of N rows, 4 at least), an
atomic access, a stack pointer's row, a fence, or `abi`, a call of two
arguments with ABI records, the first a 24-byte record passed by value; only
the verification and the derived arrays are timed for it (#4317). `benchmark-ir-lowering
[--seed N] [--passes N] [--ordinary]` measures
the complete available typed-stream-to-verified-IR path on generated mixed
programs: small and larger value-only ones, and the larger shape with frame
objects and copies, reported apart. Both require optimized builds, calibrate samples to at least 2 ms,
rotate variant order and report 21-pass medians by default. TSC ticks are
labeled separately from core cycles. The 9700X workflow runs the tests and
pins each benchmark to one allowed CPU; it runs the verifier alone and the lowering
where the pull request changes the module
([Sharing the 9700X](ci.md#sharing-the-9700x)). [The guide](../../docs/ir.md) records
interfaces, measurement scope and the corpora's results.
