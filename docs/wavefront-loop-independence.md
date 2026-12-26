# When a plain C loop can run in lanes

Design for [#6091](https://github.com/buster14a/buster/issues/6091), Opt-6 of the
[optimizing path](commands/wavefront-optimizer.md) ([#5520](https://github.com/buster14a/buster/issues/5520)).
Implementation follows [inlining](https://github.com/buster14a/buster/issues/6090) and
[S2](https://github.com/buster14a/buster/issues/6126).
Today the compiler recognizes some shapes for a census and leaves plain loops alone.

**Choose what one lane computes.** For a matrix product it can be a whole dot product. For an ordinary loop, prove
that each such iteration has its own state and that **no byte one writes is read or written by another**. Keep the
order within each iteration. Account for every value and effect that survives it. This supplies the
[`_Foreach` promise](spmd.md#independence) without asking the C programmer to make it.

**Test only what is cheap to settle on entry.** Of the [19 core loops](#how-many-checks), nine need no dynamic
alias test, seven need one range comparison and three need two. The cost of the checks still has to fit the savings.

| Decide while compiling | Can test once on entry | Keep plain without a stronger proof |
| --- | --- | --- |
| Control flow, effects, carried state, affine form, target operations | Count, endpoint arithmetic, alignment, disjoint ranges, equal bases for proven maps | Unknown extent for an extra load, data-dependent scatter, arbitrary recurrence |

Compaction and first match need specific execution orders. A table CRC needs an algebraic proof. None of the
three follows from disjoint input and output alone.

## What goes between B1 and B2

In [`wf_opt_codegen_fn`](../src/buster/compiler/c_wavefront_opt_codegen.c), use the final, inlined `WfOptFunc` in
`WfOptIr` before `wf_b2_soa_build_func`. Work per function. Keep the original IR available until the replacement
passes verification. Use one loop analysis and [K-Gang](spmd.md#k-gang) for both forms of C.

1. **Skip.** Trust `BUSTER_WF_IR_FN_ACYCLIC` only for the current CFG. Invalidate or recompute it on edits.
   A callee can introduce a loop. Reuse summaries already available from B1 and inlining to skip functions
   known to have no work. Keep unknowns. No extra walk, dominators, SSA or allocation on that exit.
   A cyclic component can contain several loops. `loop_count` alone cannot tell which level to widen.
2. **Find.** Share the dominators and pruned promotion of locals from `wf_opt_homes_to_ssa`. Its result can share
   the input when there are no homes. Build natural loops from edges whose target dominates the source. Walk
   predecessors to the header, nest by containment and visit inside out. Require a preheader, one entry at the
   header, one latch and a counting test with one normal exit. Normalize only equivalent tests. Refuse side
   entries, irreducible or intersecting loops, unaccounted exits, and paths that skip or repeat the update.
   [First match](#t3-first-match) has its own exit rule.
3. **Describe.** Seed the chosen counter with its step and values defined outside with a uniform shape. Use
   K-Gang's opcode table on 16 rows at a time. Propagate uniform, affine in the iteration number, or varying.
   Revisit users when a phi changes. A varying choice of two different constants varies. Lose the affine fact on
   an unproved conversion, product of two varying values or disagreement at a join. Keep width, signedness,
   base, byte stride, offset and the condition for each access separately from the shape of the value loaded.
4. **Prove and price each level.** Include all work in its inner loops. Compare legal alternatives, including
   leaving the loop alone. Count the cost of any checks at their actual frequency. Pick one level in a nest
   initially. Reuse an invariant check outside a nest only if it is safe there and covers the whole nest.
5. **Hand off.** Record the header, entry, latch, exits, count, induction, carried values, live-outs, access
   plans, proofs or guard operands, required operations and cost. Give K-Gang one iteration and these facts.
   It owns the block order, masks, width, last turns and vector rows. B2 owns selection and registers. Refuse a
   plan whose semantics the receiving stage cannot yet express. No new syntax or second widening pass is needed.

On an unconditional proof, replace the loop. Otherwise branch **before any changed effect** to the new region
or the original optimized loop. Join the live-outs on the corresponding exit edges, including zero turns. Preserve
phi predecessor order. Rebuild invalidated CFG facts. Check the original and the replacement with `--opt-verify`,
including that the guards dominate every use of their facts. An internal verification failure is a compiler error.
A refused loop is still plain optimized C and does not by itself fail `--opt-strict`.

The [T1](../src/buster/compiler/c_wavefront_opt_t1.c) and [T3](../src/buster/compiler/c_wavefront_opt_t3.c)
censuses find shapes. For example, change the output subscript of `t1_fir_f32_norestrict` in a copy of the
[legality fixtures](../tests/wavefront/opt_bench/track2_legality.c) to `y[(unsigned char)i]`.
`wf_opt_b1_test --t1-list` can still report `unit`. At 257 outputs, iterations 0 and 256 write the same float.
The narrowing is harmless only with a range proof, here `outputs <= 256`.

### Which pass owns a loop

After inlining, run the optional [periodic-loop rewrite](https://github.com/buster14a/buster/pull/6473) first
when `-fperiodic-loops` is enabled. It needs the original integer recurrence. A successful rewrite owns the
whole region, including its probes, guards, short path, tail and the original header it reuses. A refusal
leaves the loop available to Opt-6. With the option off, go straight to Opt-6.

Build the Opt-6 worklist once from the selected CFG. Track source loops by origin through rewrites. Exclude
owned regions and candidates that cross them. Never enqueue a generated loop, including Opt-6's own guarded
fallback. After either rewrite, discard stale dominators, loop membership, induction and alias facts. Recompute
what remaining candidates need on the current CFG. Retain an extent only if its defining object, value and
offset still prove it on every incoming path. A reused row number proves nothing.

With `--opt-verify`, check each selected graph before the next stage uses it. B2 consumes the final graph.
Restore the inliner's original function before releasing temporary storage, including on failure.

## Counting and state

Number iterations by `t` from zero. Require a pure invariant limit and `I(t) = start + t * step`, with a nonzero
constant step towards the limit. Use the actual promoted comparison and the type stored back on the latch.
Check the initial test first. If false, take the original zero-turn exit without forming addresses or loading a
table. If true, let `D` be the distance to the limit in the direction of travel and `q` the magnitude of the step.

| Test in the direction of travel | Number of turns N |
| --- | --- |
| Strict, `<` or `>` | `1 + floor((D - 1) / q)` |
| Inclusive, `<=` or `>=` | `1 + floor(D / q)` |
| `!=` | `D / q` only if the step reaches the limit exactly |

Use widened or checked unsigned arithmetic, including for the magnitude of the most negative step. Prove that the
sequence through **the final update**, its comparisons, the count and every affine subexpression agree with C.
Test invariant endpoints when that settles it. Check intermediate products, shifts, narrowing, signed promotions,
pointer offsets and the units of nested bounds. A 32-bit counter compared with a 64-bit length can wrap forever.
Even defined wrap, including under `-fwrapv`, can invalidate a linear address. Keep the original on overflow,
uncertain monotonicity or an unrepresentable result. A failed test must itself be defined. Pass the exact count
to K-Gang. Rounding it up to a multiple of the width could overflow even when every scalar update fits.

Classify every back-edge value and every use after the loop.

- Reconstruct inductions at exit. Privatize only nonescaping iteration-local state whose initialization dominates
  use. A local whose old value reaches the next turn is carried even if its address is never taken.
- Recognize an isolated reduction with a supported identity, operation, type, initial value and final use. Apply
  the initial value once. No other use may observe a partial sum. Combine integer sums and products modulo
  their width, retaining extensions and conversions. Even if the source cannot overflow, a partial sum can. Give the
  new operations no signed or unsigned no-overflow promises. Check signedness for min and max. Keep strict
  floating-point reductions in order.
- A last value needs the last iteration that actually assigned it, or the incoming value if none did. Require
  K-Gang support for that case. Refuse other recurrences, including prefix sums and histogram updates.
- Inspect opcode traits **and** row flags, including volatile and memory order. Refuse atomics, fences, volatile
  or device memory, unknown calls or effects, inline assembly, nonlocal transfers and observable changes to the
  floating-point environment. A recognized pure operation still needs safe operands. On a conditional arm,
  preserve its condition for loads, stores and any operation that could trap or raise a flag. A blend after a
  divide or a load is too late. Follow the [floating-point rules](wavefront-vectors.md#the-floating-point-environment),
  including division implemented with floating point.

## The byte proof

Let `R(i)` and `W(i)` contain the shared bytes read and written in iteration `i`, including inner turns, the
storage unit of a bit-field update and accesses through every alias. Overestimates are safe. For every **ordered**
pair of distinct iterations require

```text
W(i) intersect (R(j) union W(j)) = empty
```

This rules out flow, anti and output dependences. Two readers can share bytes. A load and a store in the same
iteration can share bytes if their order is kept. Once the state and effect checks above hold, adjacent operations
from different iterations can exchange places without changing an operand or a visible effect. Repeating those
exchanges gives the lane order. Separately prove any reduction or change in the set of bytes accessed.

### Static tests

Describe an access by the half-open interval `[a + i*s, a + i*s + w)` in **bytes**, with positive width `w`.
Include the self-pair of each write. Discard read/read pairs and pairs proven separate by object identity or
applicable `restrict` rules. Carry the basis for those rules through inlining. Different argument names, `const`
and different base addresses prove no separation. For a common base, keep known relative offsets.

For equal strides let `delta = b - a`, `d = j - i`. Two intervals overlap exactly when

```text
1 - wB <= delta + s*d <= wA - 1
d in [1 - N, -1] or [1, N - 1]
```

The bounds follow by requiring each start to precede the other end. For `N < 2` there is no pair. Otherwise
for `s = 0` test the constant difference. For nonzero strides the domain is symmetric, so use the magnitude of
`s`. Subtract `delta`, divide the lower bound rounding up and the upper down, then intersect with the two
intervals. Use mathematical floor and ceiling even for negative numbers. With unknown `N`, the nearest nonzero
solution of magnitude `m` permits `N <= m`. No nonzero solution proves independence at every length.

A write stream alone thus needs `abs(s) >= w` for two or more turns. An exact in-place map can pass. A shifted
copy with distance one fails for two turns in **either** direction. Differently sized fields can overlap by a
single byte. For unequal strides try disjoint envelopes next. A remaining uncertainty is a refusal.

### Entry tests

For a nonempty stream form `last = a + (N - 1)*s` and the envelope
`[min(a,last), max(a,last) + w)`. For rectangular nests add each dimension's minimum and maximum displacement.
An empty dimension contributes no accesses. Include every offset before merging adjacent ranges. Use target
`uintptr_t` values, checked scales, checked additions and subtractions, and representable exclusive ends.
Never order unrelated C pointers or form a speculative pointer. Use only already available values or expressions
safe to evaluate on entry. An integer bound proves neither allocation size nor permission to issue extra loads.

Two envelopes pass if `endA <= startB || endB <= startA`. Touching ends are safe. Permit equal starts as an
alternative **only** for a pair whose equal-base mapping passed the static proof. Check all other pairs too.
For `k_stencil3_u8` with `n > 2`, the union of reads is `[s,s+n)` and writes cover `[d+1,d+n-1)`.
Equal input and output would read a neighbour's store. For `k_rgb_to_gray` first check `3*i+2` in its C type.
On any failed condition run the original loop from its original state.

Group accesses with the same base and bounds. For W write streams and R read streams there are at most
`W*R + W*(W+1)/2` pairs. Remove proven pairs before generating checks. Compare batches of 16 bounds in the
compiler, compact unresolved pairs and stop when the plan exceeds its cost budget. Cap work **before** expanding
a large cross product. Start with one batch of pairs after grouping and at most two dynamic range comparisons,
then measure refusals. Never walk the input to establish independence.

## Access plans and choice of level

| Observation across iterations | Ask K-Gang for | Additional proof |
| --- | --- | --- |
| Same address | Load once and broadcast | Unchanged, and loaded only when demanded |
| One element forward | Contiguous load or store | Each active element is accessed by the source |
| One element back | Contiguous access in reverse order | Reverse the lane conditions too, including a partial group |
| Fixed interleaving | Load and deinterleave | Every extra byte touched is safe, including padding and the last record |
| Small byte lookup | Permute from registers | [T4](#t4-byte-tables) |
| Append in iteration order | Register compress and store | [T2](#t2-compaction) |

An irregular read still needs valid addresses and independence from writes in other iterations. Price a supported gather
explicitly. An unknown scatter has no proof that destinations are distinct. Refuse it. Keep the conditions of
[#5831](https://github.com/buster14a/buster/issues/5831) for all five cases below. A recognized pattern requests
a plan from the shared implementation. It grants no general exemption from the byte rule.

### T1. Strict sums

In `i,j,k` matrix multiplication choose adjacent columns `j`. Broadcast `a[i*n+k]`, read adjacent `b[k*n+j]`,
and keep one accumulator per column through the **same ordered k loop**. In the FIR choose outputs `i`, broadcast
`h[j]` and read adjacent `x[i+j]`. Require a common inner count and unit stride or broadcast for the operands.
Prove distinct output elements and disjointness of the entire output from both inputs. Check `n*n` and byte
scales, or `outputs + taps - 1` for the samples when both counts are positive. Zero taps still write the initial
zero to every output without loading either input. For `i,k,j` choose the innermost `j` and keep `k` in order.

Keep the plain path's precision, operand order, rounding and contraction decision at each operation. Carry
the flags from `wf_b1_fn_fp_flags` through inlining. Permission to contract does not establish that the plain
operation fused. Keep separate operations where B1 emits a multiply and add. Unroll across outputs only.
Do not raise additional sticky flags, even in the last group. Require exception suppression or proven neutral
operands for **all** inactive inputs. Zero times infinity is invalid. Refuse widening under `FENV_ACCESS ON`,
observable traps or a changing environment. The [default treatment of inactive lanes](spmd.md#lanes-that-arent-there)
allows extra flags. Require the stronger guarantee here.

This needs S3's inner loop. A lone strict dot product has no such outer dimension. `plain_matvec_f32` has
independent rows but stride `n` across them. Report that case separately. Price independent ordered chains
(the hand version uses eight) or a legal strided plan before claiming the T1 gate.

### T2. Compaction

Recognize one conditional `out[k++] = f(in[i])`, with `k` starting at zero, no other use of the running count,
no other exit and only the count and output live afterwards. Prove the count fits even if all are kept. The
condition and value are pure. Evaluating a discarded value must be harmless, including traps, loads through the
element and floating-point flags. A branchless loop that also writes rejected elements has different effects.

**Only the primary forward read `in[i]` and append `out[k++]` get the scheduling exception below.** In both
the disjoint and in-place cases, collect every additional read made by the predicate or value expression.
Check each against all possible output writes using [the byte proof](#the-byte-proof), conservatively covering
the maximum output range. If a pair cannot pass statically or with a guard, require a separate proof for its
actual execution order or keep the loop plain. Purity alone says nothing about which value a read observes.

Use S3's ordered `lane_claim` for the retained counts. For disjoint input and maximum output envelopes, stable
compression gives each kept element its serial position. Store **exactly** the number kept. Zero kept must cause
no output access, even if there is no writable space. Partial overlap takes the plain loop.

For identical bases with identical forward element layout an extra scheduling proof is essential. On entry
to a group starting at `i`, `k <= i`. Read all its `g` inputs before any conflicting store. If `r` are kept,
the exclusive end `k+r <= i+g` cannot reach the next group. Process groups in ascending order. This also proves
the invariant for the next group. A later iteration can write an earlier one's input, so plain `_Foreach`
independence would be false. Keep this case plain until K-Gang can guarantee that order.

For a negative control, start `k` at zero and both unsigned arrays at `{1, 1, 1}`. Run this body for
`i = 0, 1, 2` with distinct arrays and again with `in == out`.

```c
if (in[i] != 0)
{
    out[k++] = in[i] + (i == 0 ? 1u : out[i - 1]);
}
```

Serial execution writes `{2, 3, 4}`. Reading all three values before storing gives `{2, 2, 2}`. The read of
`out[i - 1]` needs the preceding store, even with separate input. Move the read into the predicate by testing
`in[i] != 0 && (i == 0 || out[i - 1] == 1u)` and appending `in[i] + 1u`. The serial count is two, while
testing all three before storing gives three. Refuse this compression plan in both variants.

### T3. First match

Allow a bounded or sentinel search with just a pure, nontrapping predicate on ordinary elements, no stores
**on either side of the break**, and only the exit index or pointer and values derived from it. The exact trip
count is unknown. A bound limits results but promises no storage beyond the hit. For a table predicate, require
the [T4 proof](#t4-byte-tables) before testing any element beyond the hit.

1. For an empty bounded search return without a load. Require a supported target with ordinary readable 4 KiB
   pages, element size dividing 64 and a start aligned to the element. Disable extra reads under instrumentation
   that observes them. Preserve the counter's width and exit semantics. Prove that the index cannot wrap before
   the bound or hit. For an unbounded search with a narrow counter, refuse it or resume the plain search from
   the next demanded element before a group could wrap.
2. S4 may read the **aligned 64-byte block containing the next element the plain loop must read**. It lies wholly
   in that element's page. Ignore positions before the start and beyond the remaining count. Avoid shifts by 64
   and forming `p+n` for a possibly oversized bound. Return the first valid hit in order.
3. Only a miss with another demanded element permits the next block. Never unconditionally read ahead. With
   `p = page_end - 16`, `n = 4096` and a hit at 3, the correct answer is 3 with no access to the following page.

This is a target-specific first-match operation. The [interpreter](../src/buster/compiler/c_wavefront_opt_interp.c)
checks that `WF_IR_OP_LOAD_ALIGNED_PAGE` stays mapped **and** that every active lane is in the object. The first
hit is unknown before the load, so a bound mask alone cannot meet that contract. For an unknown extent require
an S4 operation that exposes only the first-match result. Its oracle checks the mapped block and demands defined
elements only through the hit or the bounded miss. Verify the block progression and that no extra bytes escape.
Keep the existing load's checks intact. Refuse the plan until the operation and its checker exist.

### T4. Byte tables

A table held in registers is an extra read of the **whole table**. Require both a bounded index and readable
ordinary storage for all 16, 64 or 256 bytes. `& 63` proves only the former. Use a visible array, a genuine array
object accessed through a pointer to that array, or a valid C17 `[static N]` parameter contract. A decayed
`t[N]`, a cast and an arbitrary `restrict` pointer provide no such size.

[`wf_opt_proven_extent`](../src/buster/compiler/c_wavefront_opt.c) returns **elements**. Preserve that fact with
the originating value through lowering and inlining. Check the element size, remaining extent after offsets and
lifetime at the use. At joins keep only what holds on every path. Drop stale facts. Require that extra reads
are unobservable and that no write changes the table. Check output against the table and independently against
the input. Exact in-place mapping can pass the second check. `out = in + 1` for several elements fails it.

For a counted byte stream request S4's replicated 16-byte shuffle, 64-byte permute, or two 128-byte lookups
and a selection on the high bit for 256 bytes. Load once after the entry tests. Refuse an unsupported table size
or element width.

### T5. Table CRC

The state is carried. A range check cannot justify parallel updates. Require a separate, verified fold operation
with the same raw input and output state. Match exactly the unsigned width, byte order, index, shift direction
and XOR, with no other carried result. For example, the reflected 32-bit update is
`t[(crc ^ byte) & 255] ^ (crc >> 8)`. Keep complements outside as written.

- For a fixed table recover the polynomial from entry 128 for the reflected form or entry 1 for the forward
  form. Regenerate **all 256** entries with the corresponding eight single-bit steps and compare exactly.
  The linear table `u[i] = t[i] ^ (i & 1)` shares the reflected entry 128 and fails this test. Require a
  known definition and initializer with no unresolved relocations or possible interposition. For a mutable
  static object also prove no writes or address escape anywhere in the unit.
- For a runtime table first prove **1,024 readable bytes** for CRC-32 by the same extent rules as T4, with
  stable, initialized contents. Only for a profitable length compare every entry once per invocation against
  a supported table. Take the plain loop on mismatch. Never probe an unknown pointer or cache an answer across
  calls. Skip validation for short inputs. The hand fold starts at 16 bytes.
- Require the implementation to establish that advancing a block multiplies the old state by the corresponding
  power of x modulo the polynomial and combines it with the block's contribution in the same bit order. Compose
  blocks in stream order and finish remaining bytes with the original recurrence. Until that implementation
  exists, report the recurrence and keep it plain.

## What is cheap enough

### How many checks

Count **dynamic alias pairs**, before any benefit from type-based alias analysis. These are upper bounds for
the [core 19](../tests/wavefront/opt_bench/array_loops.c), omitting the `k_` prefix. They exclude count, extent,
arithmetic and profitability tests. A range comparison can take several instructions.

| Pairs per loop | Loops | Reason |
| --- | --- | --- |
| 0 | `sum_i32`, `sum_u8`, `dot_i16`, `max_i32`, `count_eq_u8`, `cond_sum_i32`, `popcount_u64`, `aos_sum`, `fill_u32` | Read-only reductions or one proven write stream |
| 1 | `saxpy_f32`, `scale_u8`, `clamp_i32`, `i32_to_f32`, `copy_u8`, `stencil3_u8`, `rgb_to_gray` | Output against one input envelope |
| 2 | `add_i32`, `blend_u8`, `matmul_f32` | Output against each input, with whole matrices checked outside the nest |

That is 13 pairs in 19 loops. For `add_i32`, once `2 <= n <= UINTPTR_MAX/4`, let `L = 4*n` and check
each base against `UINTPTR_MAX - L`. For each input use the unsigned gap between its base and the output's,
larger minus smaller. Here the equal-base mapping is safe, so `gap == 0 || gap >= L` suffices. For positive
`L` this is also `gap - 1 >= L - 1` with unsigned wrap. The wrap is confined to this comparison.

A size estimate for this one guard, with all arguments `uintptr_t` and a Boolean result, is reproducible with
Clang 23.1.4, `-std=c17 -O3 -march=znver5 -S`. Count instructions through the returns, excluding directives.
The following form has 34 instructions and no conditional jumps. A caller still needs to dispatch.

```c
#include <stdbool.h>
#include <stdint.h>

static unsigned same_or_disjoint(uintptr_t d, uintptr_t a, uintptr_t bytes)
{
    uintptr_t gap = d > a ? d - a : a - d;
    return gap - 1 >= bytes - 1;
}

bool guard_integer(uintptr_t d, uintptr_t a, uintptr_t b, uintptr_t n)
{
    uintptr_t bytes = 4 * n;
    uintptr_t room = UINTPTR_MAX - bytes;
    return (n - 2 <= UINTPTR_MAX / 4 - 2) & (d <= room) & (a <= room) & (b <= room) &
           same_or_disjoint(d, a, bytes) & same_or_disjoint(d, b, bytes);
}
```

All speculative arithmetic here is unsigned and the count test rejects any invalid product. The example
estimates code size and branch count. Time the actual generated version with the checks included.

### What compilation can afford

Start with a cold single-core compile to an object. In the [stage 0 record][stage0], B1 on SQLite cost
45.4 M user cycles, 188 instructions and 1.02 branch misses per token, 2.24 IPC, 1,868 K L1I misses,
8,982 K op-cache misses and 102 K L2 misses. At eight instructions per cycle the dispatch floor alone was
23.5 cycles per token. Branch misses at 25.6 to 35 cycles each cost about 26 to 36 cycles per token. The
observed 84 cycles per token from IPC already includes stalls. The full compile took 227.6 M user and 24.3 M
kernel cycles. These historical figures give scale. Rebaseline on the parent of the implementation.

Charge the skip test to B1 and candidate work to the loop pass. Plan for one summary test per function and
no extra per-row work on acyclic functions. For F functions and T tokens, measure the added instructions
per function `a` and branch misses per function `b`. The dispatch floor is `a*F/(8*T)` cycles per token.
Check the additional `b*F/T` misses, instruction footprint against 32 KiB L1I, op-cache and L2 data misses
and kernel time for newly touched arena pages. Keep the candidate code out of the hot path. Count rejected
cyclic functions too. The [T1 census][t1] found only two qualifying sites outside the suites, both very short.

### What execution can afford

Check the **generated function's** `WfOptFunc.isa` for every required operation, width, mask, conversion and
helper through the same tables as selection (`wf_vi_has` where applicable). Work from a supported recipe.
AVX-512F alone does not grant BW for byte operations, DQ for some 64-bit operations or VL for narrow masked
forms. Test VBMI for byte permutes, VBMI2 for byte compression, VPOPCNTDQ for wide population count, and
PCLMULQDQ or VPCLMULQDQ as used for folds. Neither `x86-64-v4` nor the compiler host guarantees the extras.
On `x86-64` and `x86-64-v3` keep plain code where K-Gang lacks a legal narrower recipe.

For each legal plan compare complete costs in cycles at length N. Estimate the success probability `p` from
the workload, and include failed checks in the mean entry cost. For the same plain path on failure, take a
guarded plan when the expected saving exceeds that cost.

```text
p * (plain(N) - widened(N)) > mean cost of checks and dispatch, including branch misses
```

Include setup, dependency chains, register pressure, memory traffic, masks, last turns and final combinations.
Use the measured break-even length as an entry test when needed. For a known count decide at compile time.
For unknown hit positions use the distribution of bytes actually examined. In the [search census][t3], only
51 of 1,110,857 searches went past 64 bytes. A large bound is poor evidence of a long search.

- The [Zen 5 model][model] prices straight-line work at roughly 0.12 to 0.18 cycles per instruction. For
  the 34 instructions above that suggests 4 to 6 cycles before dependence stalls or a dispatch miss. Even
  one miss can cost several times that. Measure passing, failing and mixed paths, especially for short loops.
- Start from the [S0 measurements][s0] and [K-Gang defaults](spmd.md#defaults). Register compress plus a
  masked store saved 11% to 16% against memory compress. Price [gathers and scatters](coding-style.md#simd-and-zen-5)
  by their work, 64 and 88 micro-ops for full-width dword forms. A single opcode can outweigh a short loop.
- The [runtime CRC row][stage0] took 0.049 microseconds by hand at 4,096 bytes. The hand path assumes the
  right table. A fold as fast as that has only about 12 ns extra under the 1.25× gate, including validation.
  Measure the 1 KiB comparison inside the timer. If it misses, report that gap and retain the safety check.

## How to tell what ran

Extend `--opt-report` with a stable decision per source loop, including skipped and nested loops. Count a
successful `wf_period:` report as that loop's decision. Give generated blocks no new source entries. When
reporting, enumerate loops even on a cheap refusal. Identify function, source site, header and chosen level.
Show the plan, count or bound, remaining guards, required ISA and estimated costs. For refusals, name the
first failed condition and the offending value or access pair. Distinguish an emitted guarded version from
the path taken on one invocation. Here are abbreviated examples of the proposed rows.

```text
k_fill_u32       loop=0 taken   level=i store=forward proof=self-disjoint
k_add_i32        loop=0 guarded level=i guards=extent-arithmetic,d/a,d/b fallback=original
plain_matmul_f32 loop=2 refused level=k reason=ordered-fp-sum chosen=j
plain_lut64      loop=0 refused level=i reason=unknown-table-extent need=64
```

Have the [benchmark driver](../tools/wavefront/wf_opt_bench.c) build the plain and legality units with
`buster-wf-opt -O2 --opt-strict --opt-report --opt-verify`. Keep the independent reference, hand and harness
builds. Check both the results and the expected decisions. Exercise both destinations of each dynamic check
with a test-only trace outside timings. For example, on a profitable length `k_add_i32` should take the lane
path with `d == a` and separate `b`, then the original path with `b == d + 1` even if `d == a`. Compare the
whole backing buffer in both runs. A compiler that leaves every loop alone can pass every checksum.

1. Start with counted S2 maps, integer reductions and last values. Compare counts against enumeration for
   small signed and unsigned counters, both directions, step magnitudes 1 to 8, strict and inclusive bounds,
   zero turns, final-update wrap and mixed widths. Compare the interval test against enumerating all distinct
   iteration pairs for lengths 0 to 9, strides −8 to 8, offsets −32 to 32 and widths 1 to 8. Include reversed,
   unequal, zero and cast-truncated strides and byte endpoints near `UINTPTR_MAX`.
2. Run all 28 array checksums. Check the 19 core plans individually. Also expect a map for `daxpy_f64`,
   ordered refusals for the three strict single sums or dots, and no ordinary independent plan for prefix,
   histogram, CRC or FNV. Check `find_u8` with T3. Use non-`restrict` buffers for shifts in both directions
   at every distance through a vector, equal bases, just touching ends and overlapping inputs with disjoint output.
3. Add S3 cases. For T1 demand the bits of the corresponding plain build and its flags in both contraction
   modes, including NaNs, signed zero and inactive infinities. With a binary32 sum of −1, adding
   `0x1.000002p0f * 0x1.fffffcp-1f` gives −2⁻⁴⁶ fused and +0 separate. The [current harness][harness]
   allows either rounding per element in the float matrix product. For T2 exhaust short selection masks.
   Check stable order, count and untouched suffix, including in-place, none kept and an output ending at
   a protected page. Repeat the [compaction example](#t2-compaction) at a profitable length, with the extra
   read in the value and then in the predicate. Require a dependence refusal in both cases.
4. Add S4 cases. For T3 vary every start offset, hits on both sides of block boundaries, sentinel, bounded
   miss, last readable byte and false hits outside the active interval. Protect the next page. Refuse a loop
   with a store before or after the first `break`. For T4 run all three sizes, output over table and shifted
   input. Add known-extent non-`restrict` cases. The existing `_norestrict` functions take unsized table
   pointers and can be refused before ever reaching the overlap check.
5. For T5 test constant and runtime tables, both directions, arbitrary seeds, lengths 0 through 1,200,
   a changed entry between calls and the linear impostor. For T4 and T5 put just the used entry before a
   guard page. Require refusal for unknown or decayed extent and acceptance of the corresponding proven cases.
6. Repeat for `x86-64`, `x86-64-v3`, `x86-64-v4` and `znver5`, plus individual missing features. Inspect
   generated instructions as well as the report. Run the normal wavefront gates.
7. Check [pass ownership](#which-pass-owns-a-loop) when both passes are available. Compile the periodic
   fixture's `relative` and the guarded map `k_add_i32` in one unit at `-O2 -march=znver5`. Test each pass
   alone, both together and both off, with `--opt-verify` and `--opt-report`. With both on, expect one
   periodic rewrite of `relative`, one guarded map for `k_add_i32` and no decisions for generated loops.
   Compare results with both off at lengths that exercise the short path, a successful period skip and
   both map guard outcomes. Reverse function order to catch leaked facts.

On the locked 9700X use [`wf_bench --sweep`](commands/wavefront-timing.md) for compile time. Use controls and matching
[code placements](wavefront-registers.md#timing-generated-code-on-zen-5). Compare medians over the same
placements for each of the 14 Track 2 rows against [the hand implementations][hand]. Require at most 1.25×
their cycles and parity with `clang -O3 -march=znver5` on the core 19. Compare compilation against the merge base.
Require at most 1% added time on files without a candidate, including files with rejected loops. Report
candidate files separately. Record sites, first refusals, coverage, trips and bytes for SQLite, Lua, musl,
RAD and the compiler. The separate 1% **program runtime share** threshold governs claims about real programs
only. All performance gates remain to be measured with the implementation.

[stage0]: https://github.com/buster14a/buster-performance/tree/e03d85fa48dce4e72db586936246e19c506eba86/docs/measurements/wavefront-opt-stage0-5520-2026-12-22
[t1]: https://github.com/buster14a/buster-performance/tree/e03d85fa48dce4e72db586936246e19c506eba86/docs/measurements/t1-recognizer-census-2026-12-21
[t3]: https://github.com/buster14a/buster-performance/tree/e03d85fa48dce4e72db586936246e19c506eba86/docs/measurements/wavefront-t3-census-4969-2026-12-21
[model]: https://github.com/buster14a/buster-performance/tree/e03d85fa48dce4e72db586936246e19c506eba86/docs/measurements/simd-payoff-model-2026-12-21
[s0]: https://github.com/buster14a/buster-performance/tree/e03d85fa48dce4e72db586936246e19c506eba86/docs/measurements/spmd-s0-2026-12-22
[harness]: ../tests/wavefront/opt_bench/track2_harness.c
[hand]: ../tests/wavefront/opt_bench/track2_hand.c
