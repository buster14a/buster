# C coding style

This document adapts useful conventions from **buster-legacy** for **buster**. It
is a coding standard, not permission to copy buster-legacy implementations or
inherit its portability layers, build system, or performance-acceptance machinery.

## Language, formatting, and naming

- Write code in **C** unless the goal or action explicitly disallows C or
  requires another language. This applies to supporting tools, tests, and
  automation as well as compiler code.
- Production compiler code is **C**. Use Clang as the host compiler;
  `__attribute__`, `ext_vector_type`, AVX-512 intrinsics, and other deliberate
  Clang/x86-64 extensions are allowed. Do not add compatibility wrappers for
  GCC, MSVC, or non-Linux host operating systems. The host is AVX-512 with the
  extensions `isa.h` names (#2924); an x86-64-v3 version of the shipped
  executables is being built beside it, and nothing older is a host
  ([#5672](https://github.com/buster14a/buster/issues/5672), "SIMD and Zen 5"
  below).
- Use four spaces, no tabs, `snake_case` functions and local variables,
  `PascalCase` named structs/types, and `BUSTER_`-prefixed uppercase macros.
- Put opening braces on their own lines. Use braces for conditionals and loops.
  Prefer single-line declarations and statements, including assignments,
  expressions, and function calls. Keep separate statements on separate lines.
  Split a statement only when doing so improves readability, rather than merely
  to meet a line-length target.
- Prefer single-line function headers, including the return type, function name,
  and parameter list, for both declarations and definitions. Keep the opening
  brace of a definition on its own line. Split a header only when it improves
  readability.
- Put each field in a `struct` or `union` on its own line, with one field per
  declaration. Put each aggregate initializer entry and each enum enumerator on
  its own line as well; apply the same layout to nested aggregates.
- CI's policy job checks the layout rules above and `goto` (`src/buster/tools/ci/style.c`,
  #5338): braces and their placement, one statement a line (a one-line `case`
  arm may end in `break;`), one field a declaration and one enumerator a line,
  tabs and the macro prefix. `src/buster/tools/ci/style-allowed.txt` lists what each file
  doesn't pass yet and only shrinks; a file off the list passes them all.
- Declare structs explicitly as `typedef struct Name Name;` followed by
  `struct Name { ... };`, matching the existing codebase.
- Use plain `static` for functions private to a translation unit. Do not
  import `BUSTER_F_DECL`, `BUSTER_GLOBAL_LOCAL`, or unity-build linkage macros.
  The one exception is a module's entry points that `main.c`'s units compile
  in one unit, their home, and call there: they take the module's macro
  (such as `BUSTER_LINKER_ENTRY` or `BUSTER_X86_DECODE_ENTRY`), which
  `main.c` defines and which is `static`
  anywhere else.
- Use named constants for shared sizes, limits, and invariants. For example,
  prefer `BUSTER_LEX_VECTOR_COUNT`, `BUSTER_LEX_VECTOR_BYTES`, and a derived
  `BUSTER_LEX_CHUNK_BYTES` to unrelated `VECTOR_COUNT` and `VECTOR_SIZE`
  macros. A truly one-off hardware or format literal can remain literal
  with a comment explaining its meaning.
- Open substantial source files with a short orientation comment documenting
  ownership, main entry points, and important invariants. For large files,
  provide a layout map using greppable symbol names rather than line numbers.
  Comments explain *why* and non-obvious safety constraints, not obvious C.

## Integer literals in new code

- Prefer plain literals when the suffix makes no difference. For a
  `uint32_t` counter, write `uint32_t i = 0;`, `i != 0` and `i += 1;`.
  Don't add `u` just because the variable is unsigned.
- For a mask, prefer `(uint32_t)1 << 31` to `1u << 31`, and write
  `(uint64_t)1 << 63` for the high bit of a 64-bit mask. Cast **before**
  shifting: the promoted left operand determines the shift width, not
  the destination or a cast of the result.
- Keep an explicit type when the expression depends on it. For example,
  `~0u` and `~0` give different values when converted to `uint64_t` on
  our hosts. Leave existing code alone; don't sweep it for suffixes.

## Base header and branch hints

- `src/buster/base.h` is the shared internal base header, included as
  `<buster/base.h>`. Project headers are included through the `src` root with
  angle brackets (`<buster/...>`), not quoted `"buster/..."` paths. It owns
  freestanding C basics and project-wide definitions
  modules need everywhere: currently `<stdint.h>`, `<stddef.h>`, `<stdbool.h>`,
  the unused markers and branch-prediction macros below. New or edited code
  includes it instead of repeating those standard includes; a module that already reaches
  it through its owning header needs no second include, and migration of
  existing includes is opportunistic.
- Keep `base.h` minimal. Add a definition only when it is project-wide, has no
  OS, host-ISA, or module-specific dependency, and has no better owner. OS and
  host headers (such as `src/buster/isa.h`), module types (such as
  `src/buster/string.h`), and subsystem macros stay in their owning
  headers. Shared standard C basics, project-wide compiler attributes, and
  shared project types may be admitted under this rule; do not add
  compatibility layers for other compilers or hosts.
- Project headers use `#pragma once`, not `#ifndef` include guards. Test
  fixture headers under `src/samples/` that deliberately exercise include guards are
  test data and keep their guards.
- Prefer `BUSTER_LIKELY(condition)` and `BUSTER_UNLIKELY(condition)` for branch
  expectations. `BUSTER_EXPECT(condition, truth)` is the underlying spelling
  for an explicit expected value. Each macro evaluates `condition` once,
  returns its value, and uses `truth` only as a compile-time 0/1 layout hint,
  never as a correctness requirement. Do not call `__builtin_expect` directly
  in project code. Add or change a hint only with measured evidence from the
  9700X, such as generated assembly or runtime counts, and do not add a hint
  where it does not change a branch.
- Use `BUSTER_MAYBE_UNUSED` for a declaration that some build configurations
  do not use, and `BUSTER_UNUSED(value)` to evaluate and discard a value
  explicitly, such as an unused parameter. Do not use either to hide dead code.

## Explicit control flow

- Use **one `return` per function**, at the end. Compute a result and converge
  on a single exit so eventual cleanup and instrumentation cannot be skipped.
  Avoid unnecessary result initializers when every path already assigns it.
  CI's policy job checks it (`src/buster/tools/ci/single_return.c`, #5182): a function
  with a second `return`, or one before its end, fails.
- Prefer direct calls, `if`, `switch`, and loops over callbacks or
  function-pointer dispatch in compiler execution paths. Function-pointer
  *values* in the C program being compiled are not restricted by this rule.
  An eventual worker-thread entry callback at the OS/runtime boundary is fine;
  keep the work inside the entry point explicit.
- Do not recursively traverse input-dependent structures. Use explicit stacks,
  queues, or worklists for include graphs, syntax trees, types, and IR. Trivial
  statically bounded recursion is an exception.
- Prefer explicit structured error propagation to `goto`. A shared error-unwind
  ladder is acceptable where necessary for several acquired resources; do not
  use `goto` to disguise an early return.
- Do not pass increments, assignments, function calls, volatile/atomic reads,
  or expensive expressions to macros that can evaluate their arguments more
  than once. Compute named temporary values first.

## Memory and representation

- Use bounded pointer-plus-length slices such as `String8` for source bytes,
  paths, and diagnostics. Do not use implicit NUL termination within compiler
  algorithms. Adapt to NUL-terminated strings explicitly at libc/syscall
  boundaries when the API requires them.
- Prefer arenas and region-oriented lifetimes to allocations per token, node,
  symbol, or instruction. Allocation failure, length overflow, and capacity
  exhaustion must have defined behavior; do not silently truncate.
- Favor contiguous arrays, compact records, offsets/indices, and explicit
  capacities. Consider struct-of-arrays layouts for operations that scan only
  some fields, but choose layouts based on measured access patterns.
- Separate frequently accessed data from diagnostics and cold metadata when
  that improves locality. Avoid hidden allocation, unnecessary copies,
  duplicate representations, and repeat full-input traversals.
- Use `restrict` only where non-aliasing is actually guaranteed by callers.
  Keep pointer lifetime, alignment, bounds, and aliasing contracts documented.
- Keep existing intentional build semantics (`-fwrapv`, `-funsigned-char`,
  `-fno-strict-aliasing`) unless changed by a deliberate, tested decision.

## Stable pointer-accessed values

Honor the host build's `-fno-strict-aliasing`: do not rely on different pointee
types to prove that stores cannot affect other loads. Clang documents the
optimization contract in [Strict Aliasing](https://clang.llvm.org/docs/UsersManual.html#strict-aliasing).
In new or modified code, **cache repeatedly used pointer-accessed values that
are proved unchanged over the relevant region into named locals**, especially
before hot loops and store-heavy scalar/SIMD kernels. Apply this to counts,
lengths, capacities, flags, strides, base pointers and nested descriptor fields.
Keep the flag enabled; restoring type-based assumptions is not this optimization.

- Cache the **value**, not merely another pointer to its owner. For example,
  `const size_t count = input->count;` snapshots a count; assigning `input` to
  another local and repeatedly reading `local->count` does not. Caching
  `input->values` snapshots that base pointer, not the array elements.
- Prove stability against all intervening writes, including writes through
  aliases, output buffers and helper calls. Document non-obvious ownership or
  mutation invariants. `const` on a pointer or pointee is not proof that other
  aliases cannot change the source. Do not invent a `restrict` contract or
  silently narrow the existing API's supported overlap cases to justify caching.
- Load only after the necessary pointer, bounds and lifetime validation, and
  only on paths where the access is valid. Do not hoist a conditional dereference
  onto an empty-input or error path that previously needed no such access.
- Keep each snapshot within its proven invariant region. Reacquire affected
  pointers and metadata after growth, reallocation, arena reset, or a helper
  that can mutate them. Do not freeze a live worklist bound when processing can
  append work. Unknown call effects are not evidence of immutability.
- Do not replace required volatile/atomic accesses, polling or synchronized
  observations with a cached ordinary local. This rule does not justify data
  races or delaying externally visible writes to mutable state.
- Prefer `const` locals for unchanged snapshots and keep their live ranges
  short; avoid taking their addresses or copying entire aggregates when only
  a few fields are needed. A local enables reuse but does not guarantee a
  register: excessive live state can introduce spills.

For example, after validating the descriptor and output bounds, with a contract
that the descriptor and input storage remain live and unchanged and that output
does not overlap either:

```c
const size_t count = input->count;
const uint32_t *const values = input->values;
const uint32_t bias = input->bias;
for (size_t i = 0; i < count; ++i)
{
    output[i] = values[i] + bias;
}
```

Agents and reviewers must check repeated pointer/field loads in touched hot
paths against this rule. For performance changes, inspect optimized assembly
with the actual project Clang flags, including `-fno-strict-aliasing`, for
remaining reloads, dependency chains and new spills; measure representative
throughput on the approved host rather than claiming a speedup from source
changes alone. Add regression coverage for relevant supported aliasing,
mutation/growth and empty-input cases. Do not claim existing code has been
fully audited merely because this rule was added.

## SIMD and Zen 5

- Optimize the host implementation for Zen 5: use AVX-512 intrinsics and
  `ext_vector_type` directly where they pay for themselves. Do not create a
  cross-architecture SIMD abstraction: the source uses AVX-512's names, and
  [the vector layer](hosts.md#the-vector-layer) gives them to hosts without it.
- A shipped executable (`buster-cc`, `buster-opt`, `buster-ld`) picks
  its version of the engine **once, when it starts**, from CPUID and XCR0
  (the owner's decisions of 2026-12-21,
  [#5672](https://github.com/buster14a/buster/issues/5672);
  `src/buster/cpu.h`): the Zen 5 version, on any CPU and OS
  with `isa.h`'s features, or the x86-64-v3 version (with AES-NI), and
  a CPU with neither gets a message, not SIGILL. Each version is the whole
  engine compiled for its target. Never dispatch per function: no ifunc, no
  function pointer, no feature test in a path that compiles. The code that
  asks the CPU is `BUSTER_HOST_BASELINE` and calls nothing else. Until the
  steps Host 1 to 3 of [the hosts' design](hosts.md#the-steps) land, a build
  holds the Zen 5 version alone and refuses an x86-64-v3 CPU by name.
- The x86-64-v3 version comes from the same source, through the vector layer
  (#5672). A stage gets a hand-written AVX2 kernel beside its AVX-512 one only
  once the owner has picked it from the ranked list of step Host 4, with its
  measurement on the 9700X; it is chosen when the x86-64-v3 version is
  compiled, never at run time. That is the only twin the next two items allow.
- Design every stage data-parallel, vectorized, and branch-free first, as
  the encoder (until #5396 deleted it) and the linker (`link.c`,
  `linker/`) are built. The tools
  include masks over many items, prefix sums, in-register permutes as table
  lookups, compress and expand, sorting and segmented scans, bitsets,
  nearest-smaller-values, and pointer jumping. Do not assume that a stage is
  inherently sequential: if it does not vectorize, the right data and
  algorithm have not been found yet. Where C fixes an order (macro state,
  typedef visibility), vectorize within each step and keep the ordered part
  small. Whole compilers have been built this way: Co-dfns (Aaron W. Hsu, "A
  Data Parallel Compiler Hosted on the GPU", 2019) and Pareas (Voetter,
  Huijben, and Rietveld, "Compilation on the GPU? A feasibility study", 2022);
  for expression trees, see Bar-On and Vishkin, "Optimal parallel generation
  of a computation tree form" (TOPLAS, 1985).
- Give each function one implementation, the vector one (the owner's decision
  of 2026-11-17, [#2924](https://github.com/buster14a/buster/issues/2924)).
  Handle the rare cases, the small inputs and the tails inside the vector path:
  masked loads and stores, wider limits, rare items buffered and processed
  after the loop. Add no scalar twin, no scalar oracle and no `--scalar` mode.
  Test the vector path against an external oracle where one exists (clang, GNU
  as and objdump, the system linkers), and elsewhere against frozen expected
  outputs or a semantic check (a decode round-trip, an assembled object's
  bytes). Make sure each test fails
  when the vector path is broken by trying it on a mutated copy.
- The scalar twins and fallbacks went module by module through #2924's gate,
  which closed on 2026-12-13: each was deleted once its vector path was at
  least as fast on the 9700X in Release. None comes back; a vector path that
  loses is an issue to make it faster, not a reason for a twin.
- A part with no vector implementation is not a twin. It says why it stays
  scalar with measurements on the 9700X, as "SIMD: what pays" in
  `docs/object-writer-and-linker.md` does.
- Design with Zen 5's measured costs from uops.info. On `zmm`, `vpgatherdd` is
  64 uops, one every 12.6 cycles or so, and `vpscatterdd` is 88 uops, one every
  17, so use scalar loads and stores or in-register permutes instead.
  Register-form `vpcompress*` and `vpexpand*` are 2 uops, but `vpcompress*` to
  memory is 8. `vpermb`, `vpermw`, `vpermd`, and `vpermi2b` (a 128-byte table)
  are 1 uop each, and `vpmullq` is 1 uop with a 2-cycle latency.
- Account for energy per unit of useful work as well as µops and latency in
  hot vector loops. [#199's 9700X measurements](https://github.com/buster14a/buster/issues/199#issuecomment-6297314071)
  are consistent with a per-core power cap slowing heavy AVX-512 work after
  lighter phases, including light vector code, have let the clock boost.
  Reduce unnecessary 512-bit loads and stores, spills and reloads, and repeated
  or overlapping stores. Keep loop-carried state in registers, and choose batch
  widths and unrolling from measured throughput in that workload; extra ILP
  can lose if it adds spills. The inferred mechanism and measured power levels
  are not an AMD specification or a universal threshold.
- Measure vector stages both back to back and immediately after 100–300 ms
  of warm lighter work, using a representative preceding phase. Report
  nanoseconds as well as cycles, compare across several processes, and
  distinguish the initial transition from sustained execution.
  The encoder's benchmark had `--only` for isolated runs and
  `--after-scalar MS` for conditioning before each timed vector sample; its
  default interleaved runs did not establish either state alone.
  Follow [the encoder's methodology](https://github.com/buster14a/buster/blob/e89523b587648a83e3fba8e75b093a8c36809900/docs/x86-64-encoder.md#both-states) (the encoder was deleted in #5396) and
  [the dataflow measurements](https://github.com/buster14a/buster/blob/8943d389662ccffbc61e7ff01b5182a67ba7f216/docs/dataflow.md#the-power-caps-state)
  (the dataflow module was deleted in #5156). Interpret
  raw event `0x1000008a0` only as an empirical indicator alongside clock,
  energy and temperature measurements; its throttle interpretation is
  inferred, and a zero reading can mean the counter was unavailable.
- Choose data layout and batch boundaries before choosing instructions.
  Prefer vectorized classification, masks, population counts, and compaction
  when they eliminate useful work, not just when they look branchless.
  Apply the [producer-consumer stage contract](#simd-producer-consumer-stage-contracts)
  to the handoff as well as the kernels on either side.
- Every vector load must be within readable memory, including on the final
  partial chunk. A `mmap` length or a `String8.length` does **not** authorize
  a full-width load across the end of the logical input. Use a proved padding
  contract, a bounded tail buffer, or masked loads as appropriate.
- A masked load's inactive lanes don't fault, but they aren't free at a page
  that isn't mapped: on the 9700X a load masked to no lanes at an untouched
  base page took 174 TSC ticks, against 35 at a written page, and every later
  one there costs as much, since nothing maps the page. Where a gate turns off
  every lane of a load over memory nothing wrote, load a line of zeros instead
  (`check_input_rare_line`, and [compile-time.md](https://github.com/buster14a/buster/blob/8943d389662ccffbc61e7ff01b5182a67ba7f216/docs/compile-time.md)'s "The rare
  columns read only where written", #628, both deleted with the C compile path in #5156).
- Nor are they free at lines the caches don't hold: a load masked to no lanes
  still reads its lines. On the 9700X a batch of one row and seven loads
  masked to no lanes took 135.6 ns where the seven addressed lines in memory
  and 111.3 ns where they addressed the row's own (20.7 against 19.5 ns in
  L3). Give a load that keeps no lane an address its batch reads anyway, as
  `import_vector_sections` gives the rows past an object's last ([the
  record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/link-foreign-headers-2924-2026-12-07)).
- A load that follows a store of the same bytes is forwarded them only in
  some shapes. In the others it waits until the store is in the cache, which
  stores reach in order: 3.61 ns a store and its load in a loop of their own
  on the 9700X, against 2.53 ns forwarded from a 32-byte store and 2.89 ns
  from a 64-byte one, but a hundred cycles and more behind the other stores
  of real code (98 of the 275 cycles of a bind join of a one-atom member).
  Forwarded: a whole vector store, or a masked one with every lane, to a
  narrower load within it, and to the same load; a scalar store to its own
  load, in 0.18 ns. Not forwarded: a store with part of its mask, to any
  load; the part of a 64-byte store in its second cache line, when it
  crosses one (a 32-byte store's is); a load wider than the store, or over
  several. So don't load what a batch just stored: keep it in registers, or
  read the input again, as `import_vector_fixups` reads each fixup's symbol
  from its entry. Where a load must follow, store whole vectors on a cache
  line's boundary: `_Alignas(64)` for a struct copied to the stack, whose
  address the kernel's stack randomization otherwise decides run by run, and
  an arena push at 64 for a table, as the binder's join view and its blocks'
  maps had (`bind_join`, `bind_join_block`, deleted in #5156). Keep a masked
  store where it saves a tail's branch and nothing loads it at once
  ([the record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/store-forwarding-3453-2026-12-07)).
- Spell out assumptions about sentinel bytes, alignment, vector widths,
  overlap, and inactive lanes. Test empty inputs, short inputs, page edges,
  and lengths around every vector/chunk boundary.
- Keep host ISA, generated-code ISA, and target ABI conceptually separate.
  Targeting Zen 5 for the compiler executable does not force every generated
  program to require AVX-512.
- Performance claims require a repeatable benchmark and, for significant SIMD
  changes, inspection of emitted assembly. Measure single-thread throughput,
  scaling, bytes scanned, allocations, and correctness; do not assume wider
  vectors or fewer branches automatically win.

## SIMD producer-consumer stage contracts

Every compiler stage **must** supply output representations, metadata and batch
parameters designed for efficient SIMD processing by the next stage and other
consumers. This applies to internal substages and shared side tables too, not
just the named frontend and backend passes. Optimize **producer + handoff +
consumer**, then validate the available end-to-end path, rather than minimizing
one stage's time by shifting work downstream.

The goal is the best measured useful throughput for the actual workload on the
intended host. "Optimal" does not mean a proved global optimum, maximum vector
width, maximum batch size, or a mandatory layout independent of its consumers.

- **Produce directly usable data.** Prefer contiguous ranges, appropriate SoA
  columns or compact records, compact IDs, and hot/cold separation according
  to the next consumers' access patterns. Avoid forcing them to reconstruct,
  transpose, classify, rescan or regroup information the producer already had.
  Retain or compute reusable information once where it reduces total work;
  charge its construction, storage and maintenance to that decision.
- **Expose the batching information consumers need.** Define ranges/counts,
  active and exceptional items, work classifications, dependency/readiness
  information and completion conditions. For variable output, expose counts,
  offsets or another bounded consumption protocol. Represent these as columns,
  masks, ranges or documented invariants as appropriate; do not allocate unused
  metadata or materialize what the consumer can derive more cheaply.
- **Specify the memory contract.** Document element widths and strides,
  alignment, logical lengths separately from readable/writable capacities,
  padding and tail rules, aliasing, ownership, lifetime and mutation rules.
  A batch count or spare arena capacity alone never authorizes out-of-bounds
  loads or stores. State how empty batches, partial batches, allocation failure
  and count/capacity overflow are handled.
- **Choose batch parameters jointly.** Keep logical batch size distinct from
  a kernel's vector width. Compare useful work per batch, active-lane occupancy,
  cache footprint, peak live/scratch memory, latency and fallback frequency.
  Preserve batching across calls rather than exposing only one-item APIs for
  batchable work. Specify when partial batches are flushed; do not wait for a
  full batch across a semantic dependency or retain unbounded buffered work.
- **Preserve meaning when grouping work.** Homogeneous groups or ready
  frontiers are useful only where reordering is legal. Preserve macro state,
  typedef visibility, dependencies, side effects and required diagnostic order.
  Keep stable identities/source locations or explicit remapping when regrouping,
  and handle exceptional cases exactly, in the vector path. Varying legal batch
  partitions or scheduling must not change the required results.
- **Remove unnecessary handoffs.** Prefer fusion, bounded streaming or direct
  emission when measurements show that they eliminate passes, materialization
  or conversion and improve the whole path. Where a boundary remains, include
  preparation, copies, allocation, sorting/compaction, synchronization and
  memory traffic in its cost. Do not add a generic batching framework or an
  intermediate representation solely to make an isolated kernel look faster.

PRs that introduce or change a stage interface must document its actual
producer/consumer entry points and contract in the relevant stage document or
source, and test it against an external oracle, frozen outputs or a semantic
check. Cover empty/tiny inputs, partial and exceptional batches, vector/chunk
boundaries, inactive lanes, guarded tails, capacity limits and required
ordering; compare legal batch partitions. Measure the producer, handoff and
consumer together on representative small and large workloads, reporting time,
useful-item throughput and memory costs. Follow the preceding Zen 5 measurement
rules for sustained vector work and work following lighter phases. Inspect
generated assembly for significant SIMD changes and preserve generated-program
quality.

When a consumer or full compilation path does not exist yet, record that gap
and its integration follow-up. Synthetic or kernel-only results do not prove
end-to-end performance. The initial boundary audit is tracked in
[#298](https://github.com/buster14a/buster/issues/298); adding this rule does
not establish that existing interfaces already satisfy it.

The pinned implementation inventory and its measured/blocked dispositions are
in the [SIMD boundary audit](simd-boundary-audit.md). Its stage-guide sections
record actual consumers; it does not replace this rule or imply that pending
compiler integrations are complete.

## Correctness, diagnostics, and dependencies

- Invalid C input should produce diagnostics, not assertions. Assertions are
  for broken compiler invariants. Distinguish recoverable errors from internal
  failures in API result types.
- Compiler/library routines should not print progress or debug traces on
  stdout. Reserve stdout for intentional compiler output; send diagnostics
  to stderr and gate optional instrumentation explicitly.
- Keep work ownership and synchronization explicit when adding threads.
  Outputs and diagnostics should be reproducible regardless of scheduling.
- Build with warnings treated as errors. Add narrow regression tests for
  new behavior, especially malformed inputs, bounds, and integer overflow.
  Use the repository's existing build/smoke commands until it grows tests.
- Do not add dependencies or vendor third-party code casually. Any deliberate
  external import requires license verification, clear ownership, and a
  separate review. Do not change repository licensing without authorization.
- Keep the project a small Linux/Zen 5 C compiler; do not import unrelated
  modules, CI matrices, portability frameworks, or historical Buster rules.
