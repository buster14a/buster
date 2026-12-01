# Tier 1 loop vectorization for array loops (#2743): design

Status: the implementation is `ir_vectorize_loops.c`, which `--tier1` runs by
default since #2743's stage 4 ("By default" below; `--tier1-passes=-vectorize`
turns it off). "The first implementation" below has its rules and 9700X
results; the rest of this document is the design it follows. The ranking
measurements are main `c471f32f0136bbb21cfe083c9947f86346de2a0a` on the 9700X
(Release, CPU 2, under the lock), except where the desktop's preliminary Zen 4
result is named. The 9700X's x86-64 runs cover four builds at four placements.
Its completed znver5 short run covers six builds as linked, including both
explicit-vector builds and clang's scalar comparisons; the other build
configurations were not run.
The measurement sources, raw lines, counters, placements and tables are in
[the record](https://github.com/buster14a/buster-performance/tree/21eb224efc366eaa1ca1bb7a1426d95fcdc9fc2b/docs/measurements/tier1-array-loops-2743-2026-11-14)
(buster-performance#535). The issue is
[#2743](https://github.com/buster14a/buster/issues/2743).
[#2750](https://github.com/buster14a/buster/issues/2750)'s independent fix for
inlined by-value vectors is implemented in #2752; it is a prerequisite for
good vector code below AVX-512, not an implementation of this design.

**In one paragraph.** On the 9700X at `-march=x86-64`, `--tier1` takes 3.32
times clang -O2's time, geometrically averaged over 19 array loops that clang
vectorizes, and 1.08 times on six scalar controls; at `-march=znver5` those
ratios are 17.50 and 1.09. Taking clang's pieces apart puts 2.18 of the x86-64
gap on vectorization and 1.41 on unrolling, and 9.36 and 1.64 respectively at
znver5. Tier 1 is only 1.08 and 1.14 times clang with its vectorizer and
unroller disabled. On the completed znver5 explicit-vector probe, Tier 1 runs
12 vector loops 13.53 times faster than the same C loops, but still takes
1.29 times clang compiling the same vector source. The largest unowned lever
is therefore a loop vectorizer over the existing vector IR, with the measured
same-source back-end residual tracked separately rather than mistaken for the
main gap. This design recognizes countable innermost natural loops and affine
array accesses in parallel over IR rows, clones the accepted body into vector
lanes, guards it with exact trip count and run-time overlap checks, and leaves
the original loop as the scalar fallback. Integer reductions use the existing
reduction operations; strict floating-point reductions are never reassociated.
The data-parallel analyses are checked against their definitions, and every
fixture's result against a frozen digest and the interpreter (#2924 deleted
the exact scalar twin that was their oracle).

## The first implementation

`ir_vectorize_loops(function, options, output, scratch, result)` runs in
Tier 1's pipeline after if-conversion and LICM, before the optimizer, by
default (`--tier1-passes=-vectorize` turns it off), and gives `--tier1-report` its
`tier1-vectorize` line. It takes the IR as the passes before it leave it, not
the optimizer's cleaned form: the lowering's `sext (const)` chains are
evaluated as constants, `inttoptr`/`ptrtoint` pairs and copies are seen through,
rows no root needs are ignored, if-conversion's unreachable stubs stay where they
are, and the body may be a chain of blocks. Its own verification is therefore
structural; the optimizer that follows verifies dominance once it has removed
the stubs, and `test-ir-vectorize` runs that optimizer on every result.

The C typed stream still loses volatility on indirect loads. With the pass on,
the driver conservatively skips a function containing a volatile-qualified
expression and carries that decision through calls it actually inlines.
Other functions in the same translation unit remain eligible.

**What it takes.** An innermost, reducible loop with one preheader whose only
successor is the header; a header of phis, its exit test and dead rows; a body
that leads back to the header through a chain of blocks, optionally containing
a min/max reduction diamond. The induction is an `i32` or
`i64` phi from an invariant start, `+ 1` on the back edge; the exit test is
`iv < n` or `iv + k < n` (unsigned or signed, either operand order and either
branch sense) against an invariant `n`. A plain `iv != n` also qualifies. With a
unit step, the unsigned trip guard proves that a vectorized induction reaches
`n` before wrapping. When the bound is below the start, the original loop
executes through wraparound until the values are equal. Every other header
phi must be an integer reduction: one wrapping `add`, `mul`, `and`, `or` or `xor` of the phi
and another value at `i32` or `i64`, or a signed or unsigned `i32` min/max.
A count, `c += (x < y)` at either width (the comparison's `zext` from `i1`, then any extensions of that 0 or 1), is a
reduction too (#2808, "Counts, strided loads and 32-bit indices" below).
The reduction's partial value must be private to its update. For min/max, the
vectorizer matches the two operands of an ordered comparison to the values
selected by a scalar `select` or the join of a one- or two-armed conditional.
An arm may reload the element already compared when its address and the
absence of an intervening write prove it reads the same value. Volatile
accesses and conditional stores refuse the loop.
Each needed row of the body is then, in order:

- **uniform:** no lane depends on the induction. It is cloned once, in the guard
  block where LICM would speculate it, else in the vector loop. A uniform load
  is admitted only in a loop without stores; a uniform floating operation never.
- **an index:** the induction, `sext`/`zext` of an `i32` induction (no wrap where
  the exit test bounds it), unary `neg`, or 64-bit `add`, `sub`, `mul`/`shl` by a constant of
  an index and a uniform: affine modulo 2^64, as the address is; the same 32-bit
  arithmetic of an `i32` induction, whose `sext`/`zext` to 64 bits G tests for a
  wrap (#2808).
- **a pointer:** an `address` of a uniform base and an index, or of a pointer and
  a uniform, and their integer conversions, advancing by a constant number of
  bytes per iteration.
- **a vector:** a load or store whose pointer advances by a nonzero constant
  multiple of its access's bytes, in either direction (strided, #2808);
  element-wise integer arithmetic and shifts, and floating `fadd` to
  `fdiv` and `fma`, of vectors and uniforms (splatted); `sitofp`, `uitofp`,
  `fptosi` and `fptoui` between i32 and f32 or i64 and f64; `icmp` into a mask
  (of two extensions alike from one narrower type, at that type, #2808);
  `select` on one; `zext`/`sext` of a mask (a `vselect` of 1 or -1 and 0);
  `zext`, `sext` and `trunc` between integer lanes (`extend`, `truncate`);
  `popcnt` of each lane (`lane_unary`).

For `i32` and `i64` elements, a division or remainder can vectorize when the
divisor has a known power-of-two magnitude of at least two. Unsigned division
uses a packed right shift and unsigned remainder masks off the high bits.
Signed operations bias negative dividends before masking or shifting so that
the quotient rounds toward zero and the remainder keeps the dividend's sign.
The target must support each packed operation at the chosen width. Shifts
with a known count use an immediate where the target provides that form.

Anything else refuses the loop, counted by reason: `shape` (unmatched control
flow in the body, no dedicated preheader, an outer loop), `induction`, `phi` (a recurrence
that isn't a reduction, a float sum), `operation` (a call, an unsupported divisor, a fence,
a volatile or atomic access), `address` (a data-dependent index, overlapping
elements or a stride that isn't an element multiple), `use` (the induction as data, a reduction's partial value),
`dependence` and `width`.

**Dependences.** A load of the store's own address is in place, element by
element, and needs nothing. Two accesses of one base at other addresses (a
prefix sum's `a[i]` and `a[i - 1]`) refuse: a run-time test would find them
overlapping on every call. Every other pair of a store and another access gets
an exact test in the guard: `d = b - a` and `a - b` modulo 2^64 against each
access's covered range length. Its count N is `vector_n`, or the full trip
count for a masked tail. A reverse stream's range starts at its lowest
address. Positive strides of up to eight elements retain the conservative
`N * stride` length; other streams use
`(N - 1) * abs(stride) + element_bytes`. With any test, N must be below 2^56,
and a larger stride further limits N so its range length fits in 64 bits.
For grouped loads, a store that already guards the lowest field tests its
range once. Each field ends within one stride of the lowest, so this range
covers every member through the final vector iteration. Each store keeps
its own test. The narrow-index and field-offset checks still run.
More than eight pairs refuse.

**The rewrite** keeps every original row. The preheader enters a trip test.
Guarded loops and loops with scalar tails branch to the original scalar
header when fewer than a vector's lanes remain, with the initial induction and accumulator values. The comparison uses
the induction's signedness and checks that adding the exit offset and lane count
preserves order. At a zero start and constant offset the optimizer folds this
to one comparison with the bound. On the full-vector edge, the guard (G)
prepares the uniforms and checks the memory ranges. G enters the vector loop
(VB) or falls back to the scalar header. The vector exit (VX) reduces each
accumulator (`reduce`, then `lane_extract` of lane 0) before the scalar remainder. Min/max
broadcasts the incoming accumulator into every lane in G and uses `lane_op`
in VB. The other reductions start at their identity and combine their scalar
result with the incoming value in VX. The original
loop is the remainder and the fallback. The vector loop's induction is lane
0's, the original's type, stepping by the lanes to `start + vector_n` by the
original's predicate.

**The scalar loop's `int` index (#3479).** Without the vector loop, Tier 1's
induction certificate (`tier1_select_ranges.c`) proves a signed 32-bit index
that starts at 0 nonnegative. Its 64-bit address then reads the 32-bit
register as it is, with no sign extension. The rewrite gives the scalar header
one more incoming value, the vector loop's end, `start + trunc(vector_n)`, whose
32 bits the certificate can't bound. The extension came back into the scalar
loop with one more live value, and so did spills: at znver5, `clamp_i32`
stored and reloaded `n` and reloaded `a` on every iteration. Where the
induction is signed and 32 bits wide, starts at a constant in [0, INT32_MAX]
and is tested with a nonnegative offset, the trip count, `bound - first`, is
below 2^31. G ANDs it with `INT32_MAX`, and every vector end and the scalar
loop's start from VX or TX with it where the start isn't 0. No value changes,
and the certificate holds again.

**The masked remainder (#2807).** Where the target makes the lanes' mask from
a general register (`IrVectorizeTarget.mask`: Tier 1's `kmov` of the mask's
bytes, `kmovb`, AVX512DQ's, for 8 lanes or fewer), has masked moves of each
vector load's and store's lanes (`IrVectorizeTarget.masked`: `vmovdqu8` to
`vmovdqu64`, EVEX's alone) and the loop's vector rows compute no floating
value, the remainder is one masked vector iteration instead
(`ir_vectorize_masked_legal`). A loop with no vector load or store, a
reduction of a uniform, needs the mask too. A floating loop keeps the scalar remainder: its
inactive lanes would raise flags the scalar loop never raises. On this path, the trip test still sends short calls directly to the scalar loop.

- Where a masked loop needs neither an overlap guard nor a narrow-index check
  and has more than four lanes, the entry takes the scalar path below four
  elements. For a partial vector at or above four elements, G enters T with
  the initial accumulators. A full vector enters VB. On leaving VB, T uses
  its updated accumulators. T enters TM for a nonempty remainder and TX
  otherwise.
- Loops with range checks use the full-width entry test. G checks all addresses
  through the end of the trip before entering VB.
- TM makes the mask, `(1 << remainder) - 1` at the mask's type: `bzhi(~0,
  remainder)` where the target has BMI2 (`IrVectorizeTarget.bzhi`, #3479), whose
  count can be in any register. A shift takes its count in `cl` alone, which moved
  the scalar loop's values out of `rcx` around the tail, and on the short calls'
  path too. Under it come
  masked loads (zeros in the inactive lanes) and masked stores, and each
  reduction's update is selected by the mask, so that its inactive lanes keep
  the accumulator. A min/max's `lane_op` reads those zeros too, and the select
  drops its result there: an inactive lane keeps the broadcast incoming value
  or VB's partial result, which the reduction includes anyway.
- TX joins the accumulators, reduces as VX does and enters the original header
  at the trip's end, whose exit test fails at once.

`IrVectorizeResult.masked` counts these loops (`test-ir-vectorize` checks it).

**Counts, strided loads and 32-bit indices (#2808).** Three rules take the rest of
#2743's kernels:

- **A count** (`count_eq_u8`'s `c += a[i] == v`, a `size_t` total of bytes'
  comparisons) keeps a scalar accumulator, starting at the incoming value: each
  iteration adds the population count of the comparison's mask's bits (`kmov`
  to a general register, `popcnt`), so the lanes are the comparison's, not the
  total's 8 bytes, and VX reduces nothing. The masked tail ANDs the bits with
  its mask's (`IrVectorizeTarget.count`: the mask's move to a general register
  and `popcnt`). A comparison of two extensions alike from one narrower type
  compares the sources at that type (a zero extension's signed predicate
  becomes the sources' unsigned one), so the bytes promoted to `int` compare as
  64 lanes of bytes, not 16 of doublewords.
- **A strided load** (`aos_sum`'s `p[i].x`, 16 bytes apart; `rgb_to_gray`'s
  `rgb[3 * i + k]`) of k = 2 to 8 elements per iteration covers the bytes from
  lane 0's element to the last lane's, never past them: with 64-byte loads where
  the target permutes and moves them and the lanes are narrower, else loads of
  the lanes' width, as many as those bytes take, the last ending at their end
  (one 64-byte load of fewer bytes is masked to them). Permutes of two tables
  (`vpermt2b` to `vpermt2q`, `IrVectorizeTarget.permute2`), whose index vectors
  G holds (`IR_VCONST`), fold the loads into the lanes, one fewer than the
  loads (a single load is permuted with itself), and the lanes' part of a
  64-byte result is extracted. Compatible fields now share those loads, as
  described below; each field keeps its own permutes. Its tail is the scalar
  loop's.
- **A 32-bit index** (`3 * i + 1` of an `int` i, then `sext`): its 64-bit
  extension is affine where the 32-bit value doesn't wrap over the vector
  iterations. G clones the index's chain at the first and the last vector
  iteration's induction and requires their extensions' difference to be the
  coefficient times their distance: the 32-bit value is the exact affine one
  modulo 2^32, so the extension is that less a multiple of 2^32 that can only
  move one way with the induction, and equal at both ends it is the same
  between them.

**Shared structure loads (#2808).** `ir_vectorize_groups.c` groups ordinary
loads of the same element width and positive stride of two to eight elements.
Their address expressions must normalize to the same base and affine index,
with constant, element-aligned offsets whose spread is smaller than one
stride. The first load in source order leads the group; the lowest address
may belong to a later member. Every store closes the active groups, so sharing
never reuses a value across a write. Different widths, different strides and
unproved pointer relations retain separate accesses.

Normalization removes constant pointer offsets and index arithmetic. For a
relation that crosses a 32-bit index's extension, it only proposes the group:
G also compares the original pointers at the starting induction and requires
their modular difference to equal the proposed field offset. Both pointer
chains must be safe to compute in G. The existing no-wrap tests prove that
each chain advances by the same classified stride throughout the vector
iterations; the start equality therefore proves the field relation for every
lane. A failed equality or wrap test uses the original scalar loop.

For L lanes, stride S bytes, element width E bytes, and field offsets from
Fmin to Fmax, the shared loads cover exactly
`(L - 1) * S + (Fmax - Fmin) + E` bytes, starting at the leader's pointer plus
Fmin. The last load ends at the highest field of the last lane; a single
partial load is masked. Each member's permutes select
`(field - Fmin + lane * S) / E`. Neither unaccessed structure padding at the
end nor bytes before the first field are needed. The plan holds at most eight
groups of eight loads; a bounded SIMD comparison filters candidate widths and
strides before the structural equality checks.

At the 64-byte target, the `aos-sum` IR fixture's two i32 fields share two
64-byte loads per eight scalar iterations, where the earlier implementation
emitted four. `rgb-gray`'s three channels share one 48-byte masked load per
sixteen scalar iterations, where it emitted three. These are structural load
counts, checked by `test-ir-vectorize`, without a new execution-time claim.

**Other constant strides (#2808).** `ir_vectorize_memory_kind` chooses the
memory operation at the loop's selected lane count. The elements packed into
one vector must be disjoint, the stride must be an element multiple, and the
largest within-vector offset must fit in signed 64 bits. These limits are checked
before emission. The original scalar loop handles unsupported targets and
all strided remainders.

| Access | Emission when the target permits it |
| --- | --- |
| Load with stride magnitude up to eight elements, either direction | Bounded dense loads and de-interleaving permutes. A reverse stream starts at its lowest element and selects lanes in reverse order. |
| Larger i32/i64 or f32/f64 load or store | `IR_GATHER` or `IR_SCATTER`, using integer lane forms to transport the bits. Signed dword indices are preferred; qword indices require a complete index vector of 16 to 64 bytes, reducing the data lane count when necessary. |
| Strided byte/word access or small-stride store without a legal dense load | Sparse masked vector chunks and permutes, touching only the scalar elements. |

G holds constant gather/scatter indices `lane * stride_in_elements` and an
all-active mask. The instruction's scale is the element width, so negative
indices preserve a reverse stream directly. `ir_vectorize_target.c` checks
the exact gather/scatter forms and the selector's supporting mask moves,
index moves and gather zeroing instructions. Dword/qword streams with strides
larger than eight elements require a real indexed form: the lane search
shrinks the batch when qword indices do not fit at the current width. For
example, a huge i32 stride uses eight data lanes in 32 bytes with eight qword
indices in 64 bytes. A target with no legal indexed width keeps that loop
scalar. Byte/word streams and small-stride stores can use sparse chunks when
their exact masked moves and permutes are legal.

For sparse chunks of V bytes, the planner computes each scalar element's
offset, its chunk `offset & -V`, and its bit within that chunk eight elements
at a time. Adjacent equal chunk keys combine their masks. Empty chunks are
never emitted, so even a very large stride needs at most one chunk per lane.
Loads fold the occupied chunks into the result with two-table permutes;
stores place the original lanes at the enabled positions and mask every
other position off. A reverse stream uses its lowest address as the chunk
base and maps each source lane to the corresponding reversed position.
Inactive bytes are neither read nor written, including gaps and the bytes
past the last scalar element.

`test-ir-vectorize` compares the new streams with their scalar input and
their optimized result in the interpreter: positive and reverse strides,
strides beyond eight, gathers and scatters, byte and word stores, mixed
widths, pointer overlap, exact first/last-byte boundaries, and repeated reads
separated by a store. Grouping also has out-of-address-order members and a
partial structure ending before inaccessible padding. A signed-versus-
unsigned index-extension fixture checks the starting-pointer equality guard
independently of the no-wrap tests; disabling that guard must be detected.

Below AVX-512 the counts, permutes and indexed memory forms admitted here are
EVEX's alone, so x86-64 to x86-64-v3 keep these loops scalar; x86-64-v4 takes
the dword/qword streams and the original kernels except `rgb_to_gray`, whose
byte permute is VBMI's. Byte sparse loads and stores likewise require the
byte permute; word sparse accesses use the target's word permute.

On the 9700X at znver5
([the record](https://github.com/buster14a/buster-performance/tree/49570f32f/docs/measurements/tier1-vectorizer-strided-2808-2026-11-23),
main `1b9821af` against #3321's merged head), the three rules take the
vectorized kernels from 16 to 19 and the 19 loops' geometric mean from 2.05 to
1.30 times clang -O2's time as linked (1.96 to 1.28 at the best placement);
the controls stay at 1.09. `count_eq_u8` runs at 0.19 times clang's time
(clang widens the bytes into vector accumulators), `aos_sum` at 1.57 and
`rgb_to_gray` at 1.41, from 12.9, 6.5 and 16.2 without the rules; most of the
last two's remainder was that each member loaded its own vectors. Compiling sqlite3.c
with the option costs 0.06% more user cycles and 0.11% more instructions than
main's pass.

**Widths.** The lanes per iteration are the widest whose vectors are all 16 to
64 bytes and at which every row's operation is the target's.
`ir_vectorize_target.c` derives that from Tier 1's own forms and the target's
allow-list (`tier1_select_lane_form`, the compare and blend tables, the
conversions', reductions' and lane operations' forms), so the pass never emits a
row whose emission would send the function to Tier 0. Below AVX-512 that is the
element-wise operations and splats at 16 bytes (SSE2) or 32 (AVX2); masks,
conversions between lane widths, reductions and population counts are EVEX's.

**Floating FMA and conversions (#2806).** Packed `fma` keeps the scalar
operation's one rounding and first-NaN order at both f32 and f64, including
when the destination aliases two inputs. The same-width numeric conversions
are signed i32/f32 at SSE2, AVX and AVX-512 widths, unsigned i32/f32 with
AVX512F, and signed or unsigned i64/f64 with AVX512DQ. The 16- and 32-byte
EVEX forms also require AVX512VL. The target table queries the exact form for
each lane kind; a target without it keeps the scalar loop. These rows keep
the original scalar remainder, since an inactive floating lane could still
raise an exception. Conversions between different lane widths remain outside
this operation family.

The original SAXPY, matrix and i32-to-f32 kernels already have a
[9700X digest and timing record from #3421](https://github.com/buster14a/buster-performance/blob/main/docs/measurements/tier1-vectorize-default-2743-2026-11-23/README.md).
The selector's exact-form Zen 5 costs for these operations came later, with
#3643: 40 measured register rows, the ten packed FMA forms at 4 cycles of
latency and the 30 signed and unsigned conversions at 3, each issued at 0.5
cycles per instruction on the 9700X ([`x86-zen5.md`](x86-zen5.md) and
[their record](https://github.com/buster14a/buster-performance/tree/9799f023d1467831095141b0fb5ab3ed4f8d199d/docs/measurements/packed-numeric-costs-2806-2026-11-26)).

`test-ir-vectorize` exercises f32/f64 FMA and signed/unsigned integer-to-float
loops through the interpreter at every vector width and with overlapping
buffers. The driver's floating-loop fixture adds all eight same-width
conversions, SAXPY at both precisions and the matrix inner loop. It compares
Tier 1's generated objects with Clang's scalar loops using a shared driver,
all lengths from 0 through 129, unaligned starts, overlapping SAXPY arrays,
numeric boundaries and untouched destination tails. Explicit vector selector
tests cover every FMA destination/input alias assignment and exact target
feature refusals.

**Data-parallel part.** Every row's admission kind is one two-register byte
lookup of its opcode per 64 rows, with the volatile and atomic flags folded in
(`ir_vectorize_kinds`), and each loop's blocks are scanned 64 rows at a time
for a refusing kind (`ir_vectorize_forbidden`). `test-ir-vectorize` checks both
against their definitions on random columns (#2924, which deleted their exact
scalar twins). The classification, which reads each row's operands' classes in
order, and the emission are the ordered part. A function without a phi on a
back edge in block order walks no blocks.

**Finding the loops.** The pass builds no CFG and no dominator tree: one
iterative depth-first walk over the blocks' terminators marks the reachable
blocks, counts each block's reachable predecessors and collects each back edge's
header once. The admitted shape needs nothing more: a header (not the entry)
with exactly two reachable predecessors, one of its branch's targets starting a
chain back to the header, and the other predecessor ending in a `br` to it.
An internal conditional must reconverge at a private two-predecessor join,
directly or through one single-entry block on each side.
That loop is natural, reducible and innermost by construction: the only way into
the chain is from the header, including at a matched join. On sqlite3.c the CFG
and the dominators were 84% of the pass's time
by in-process cycle counters in a local build (890 of 2,602 functions have a
candidate phi); with the walk, the measured kernels' objects are byte for byte
the same. The report's `loops` count is every back edge's header, outer loops
included (they refuse as `shape`). A function none of whose loops has the
admitted shape (651 of sqlite3.c's 890 candidates) allocates no per-row arrays
and computes no kinds, and the candidate test reads each block's leading phis
alone.

### Results

On the 9700X ([the record](https://github.com/buster14a/buster-performance/tree/46134556e/docs/measurements/tier1-loop-vectorizer-2743-2026-11-14)), on the 25 kernels of #2743's record and
its harness, as linked / at each build's best of four placements:

| Geometric mean of time ratios | znver5: 19 loops | the 12 vectorized | x86-64: 19 loops | the 5 vectorized |
| --- | ---: | ---: | ---: | ---: |
| Tier 1 / clang -O2 | 16.75 / 16.41 | 19.32 / 19.24 | 3.44 / 3.39 | 6.50 / 5.92 |
| Tier 1 + vectorize / clang -O2 | 3.44 / 3.23 | 1.53 / 1.47 | 2.31 / 2.31 | 1.36 / 1.38 |
| Tier 1 / Tier 1 + vectorize | 4.86 / 5.09 | 12.60 / 13.12 | 1.49 / 1.47 | 4.78 / 4.30 |

The six controls stay at 1.09 (znver5) and 1.08 (x86-64), and nothing the pass
refuses changes: without the option the objects are main's, and both paths give
one object. At znver5 the element-wise loops reach clang (`add_i32` 0.99,
`scale_u8` 0.82, `blend_u8` 0.86, `fill_u32` 1.04 times its time); the
reductions stay 1.65 to 2.82 times behind, clang's loops keeping four
accumulators where the vector loop has one chain (#2755's unroller) and using
`vpmaddwd` for `dot_i16`. At x86-64 only `add_i32`, `saxpy_f32`, `fill_u32`,
`copy_u8` and `matmul_f32`'s inner loop are taken: masks, reductions and lane
conversions are EVEX forms in Tier 1. The refusals that remain have issues:
`max_i32` (#2805), the masked
remainder (#2807), and strided accesses and narrow-into-wide counts (#2808).
Compiling sqlite3.c with the option cost 2.30% more user cycles at znver5 and
1.51% at x86-64 in the first build, which built a CFG and dominators for each
candidate function; with the terminator walk and no row work in functions
without an admitted loop, 1.04% and 0.44%. Without unit inlining on both sides
the pass costs 7.9 M instructions (+0.17%) at either target; the rest is the
pass running on inlined bodies and, at znver5, Tier 1's later stages on the
64-byte loop that inlining copies into `sqlite3VdbeExec`, about 61 M
instructions more than the same loop at 16 bytes (#2831).

### By default (#2743's stage 4)

`--tier1` runs the pass since #3421; `--tier1-passes=-vectorize` turns it off.
Its objects are the ones `+vectorize` gave before: on the kernels, the
branch's default objects are byte for byte main's `+vectorize` ones, and its
`-vectorize` objects main's default ones, at znver5 and x86-64.

**No vector motion out of a loop that holds a call.** The default needed one
change elsewhere: the vector-only LICM policy (#2781, [the loop motion
guide](ir-loop-motion.md)) now moves nothing out of a loop that holds a call,
since every vector and mask register is caller-saved. On main `b7d0b5ed`,
unit inlining copied the sorter's vectorized `nDiv *= 16` loop (six trips at
most) into `sqlite3VdbeExec`, and LICM moved its two splats out of the
interpreter's loop (#2831's localization). At znver5 the function grew from
87,473 to 130,652 bytes, and the unit's stores around calls from 17,907 to
19,695. On the 9700X that cost speedtest1 1.34% more instructions and 1.90%
more cycles (`measure-tier1-programs --runs 11`, `-march=znver5` against
`-march=znver5 --tier1-passes=+vectorize`). With the rule, the function is
89,931 bytes and LICM moves nothing there. The rule also takes the compiler's
own lexer, built by `--tier1` at znver5, from 3.725 to 3.289 cycles a byte in
`c_tokenize` (`measure-tier1-rows --runs 11` against main), because the
lexer's loops hold calls too. Its rows and scan programs don't change.

**The record**
([buster-performance](https://github.com/buster14a/buster-performance/tree/8d4254292/docs/measurements/tier1-vectorize-default-2743-2026-11-23)).
This is the 9700X under the lock, CPU 2, Release builds of main `b7d0b5ed` and
#3421's code (`d682e67a`). Every digest equals clang -O2's. On #2743's kernels,
the geometric means of the time over clang -O2's, as linked and at each build's
best of four placements, are:

| | znver5: 19 loops | znver5: 6 controls | x86-64: 19 loops | x86-64: 6 controls |
| --- | ---: | ---: | ---: | ---: |
| `--tier1`, before | 15.27 / 15.68 | 1.09 / 1.09 | 3.27 / 3.26 | 1.08 / 1.08 |
| `--tier1`, by default | 1.32 / 1.29 | 1.09 / 1.09 | 2.04 / 2.06 | 1.08 / 1.08 |

At x86-64, 6 loops of the unit vectorize; at znver5, all 19.

Short calls pay for the vector loop before it tests whether there is a
vector's worth of work (#3479). At znver5, the 19 loops' time per call over
main's is 1.40, 1.57 and 1.23 at 0, 1 and 4 elements. It is 0.99 at 7, 0.47
at 16 and 0.20 at 64. At x86-64 it is 1.07, 1.05 and 1.00, then 0.84 at 16.
Clang tests the trip count first.

Compiling with the default, against main, in 11 alternating runs:

| Unit | Target | Cycles | Instructions | `.text` |
| --- | --- | ---: | ---: | ---: |
| `sqlite3.c` | znver5 | +1.01% | +0.42% | +0.2% |
| `sqlite3.c` | x86-64 | +0.63% | +0.24% | about the same |
| the compiler's `main.c` | znver5 | +0.64% | −0.03% | −2.9% |

`main.c` gets smaller because the LICM rule cuts its stores around calls from
12,944 to 10,868.

On speedtest1 and Lua's scripts (`measure-tier1-programs --runs 11`, the pass
on against `-vectorize` in one executable), the default moves cycles within
code placement's noise: speedtest1 0.9952 and Lua 1.0036 at x86-64, 1.0054 and
0.9936 at znver5. Instructions change by at most +0.19% (speedtest1 at znver5).
Both builds pass the code-size gate at x86-64. Few loops in those programs
vectorize: one in Lua, and one or three in `sqlite3.c`.

## What the measurements rank

The suite has 25 loops over 8 KB arrays, without `restrict`, intrinsics or
pragmas. Nineteen are loops clang -O2 vectorizes: integer and byte sums, a
dot product, maximum, conditional sum, count, population count, an
array-of-structs sum, element-wise arithmetic, saxpy, scaling and blending,
clamp, integer-to-float conversion, fill, copy, a stencil, RGB to gray and
matrix multiply. Six controls remain scalar in clang: a strict float dot
product, prefix sum, histogram, byte search, table CRC and FNV-1a. The harness
is always clang -O2, checks a digest of every result, and times the best of
seven calibrated samples. At placement 0 it also subtracts a one-repetition
`perf stat` run from the calibrated run, giving user cycles and instructions
for the loop itself.

### The cause split on the 9700X, x86-64

Each ratio is a geometric mean over the named kernels; a larger number is
slower. “Best placement” takes each kernel's fastest of four link placements.
The controls have no vectorization to recover, so their near-unity ratios are
also guards against attributing a general front-end or allocator gap to loop
vectorization.

| Ratio | 19 vectorized, as linked | 19 vectorized, best placement | 6 controls, as linked | 6 controls, best placement |
| --- | ---: | ---: | ---: | ---: |
| Tier 1 / clang -O2 | 3.32 | 3.39 | 1.08 | 1.08 |
| Tier 1 / clang -O2, no vectorizer or unroller | 1.08 | 1.10 | 1.03 | 1.03 |
| clang without vectorizer or unroller / clang without vectorizer | 1.41 | 1.42 | 1.05 | 1.05 |
| clang without vectorizer / clang -O2 | 2.18 | 2.17 | 1.00 | 1.00 |

Two examples make the instruction consequence concrete. `add_i32` retires
6.009 instructions and 1.079 cycles per element through Tier 1, against
1.392 and 0.329 through clang -O2. `sum_i32` retires 5.006 and 1.066, against
3.262 and 0.501. The strict `dot_f32` control is 1.949 cycles through Tier 1
and 1.941 through clang, so it must stay scalar without permission to
reassociate.

### The cause split on the 9700X, znver5

The shorter znver5 run used the same kernels and counters as linked (placement
0). All 150 timing runs and 150 counter runs completed with status 0, and all
six builds produced the same digests. Tier 1 compiled all 25 C kernels and all
85 functions in the explicit-vector unit with no fallback.

| Ratio | 19 vectorized loops | 6 scalar controls |
| --- | ---: | ---: |
| Tier 1 / clang -O2 | 17.50 | 1.09 |
| Tier 1 / clang -O2, no vectorizer or unroller | 1.14 | 1.03 |
| clang without vectorizer or unroller / clang without vectorizer | 1.64 | 1.05 |
| clang without vectorizer / clang -O2 | 9.36 | 1.01 |

The wider target makes the missing vectorizer more valuable, not less. It
also leaves a small scalar-loop difference (1.14 against clang without its
vectorizer and unroller) that must not be hidden by reporting only the 17.50.

The design consequently ranks the work as follows:

1. **Loop vectorization:** the 2.18 vectorization component at x86-64 and
   9.36 at znver5, and the only change that can turn the suite's scalar memory
   and arithmetic rows into the vector rows Tier 1 already emits.
2. **Loop unrolling:** the separate 1.41 and 1.64 components in clang's
   scalar loops. It should be designed and measured on the vector loops after
   step 1, not hidden inside their legality rules. #2755's pass
   ([loop unrolling](tier1-loop-unrolling.md)) unrolls today's scalar counted
   loops and takes a vector main loop the same way; it asks this pass to mark
   its scalar remainders, which it then refuses.
3. **Back-end residuals in explicit vector loops:** the 1.29 same-source gap
   at znver5, including constants and splats, rematerialized loop bounds,
   unfolded loads, extra moves around masked operations and the clamp/max
   shapes. The owned issues remain separate: #1344, #2676, #2718 and #2719.
   This design emits IR; it does not take over their instruction-selection or
   allocation work, and does not claim the whole 1.29 for those issues without
   a further decomposition.
4. **Code placement:** not yet a rule. The desktop showed large losses when a
   tiny loop crossed a 64-byte line. The 9700X does not reproduce that simple
   rule: most Tier 1 loops vary by only a few percent, while `saxpy_f32`,
   `matmul_f32`, `clamp_i32` and `blend_u8` have outliers not explained by the
   recorded crossing bit. No loop alignment change is justified until those
   placements are repeated and their cause is isolated.

### The back end carries a first vectorizer, with a measured residual

`src/kernels_hand.c` in the record writes 12 of the loops as a vectorizer
would: whole AVX-512 vectors, a masked final partial vector, and a run-time
overlap check before loops that store. It does not unroll. On the 9700X at
znver5, geometrically over those 12:

| Ratio | Geometric mean |
| --- | ---: |
| Tier 1 on the C loop / Tier 1 on explicit vector source | 13.53 |
| Tier 1 on vector source / clang -O2 on the C loop | 1.34 |
| Tier 1 on vector source / clang -O2 on the same vector source | 1.29 |

This is the acceptance measurement for the design's premise: the existing
back end carries explicit vector loops at 1.29 times clang on identical
source, so an IR loop vectorizer addresses the dominant missing piece without
being assumed to close the whole gap. Clamp (2.51), maximum (1.84) and byte
sum (1.68) have the larger same-source residuals; the record keeps every row.
The earlier desktop znver4 probe was directionally similar (13.25, 0.94 and
1.10 respectively), but remains preliminary and is not used for acceptance.

#2750 explains a second prerequisite. Before #2752, Tier 1 copied an inlined
intrinsic wrapper's by-value vectors as 8-byte integers below AVX-512. SROA
could not promote those slots, and each whole-vector load conflicted with the
integer stores. With the target's own 16- and 32-byte moves used instead, the
9700X A/B removes 57 to 71 times the cycles from the two intrinsic probes at
x86-64 through x86-64-v3. Plain C kernels do not exercise that bug, so it does
not explain their 3.32; it does mean a vectorizer's SSE2 and AVX2 output no
longer inherits an avoidable memory wall when wrappers are inlined.

## The IR the pass consumes

After promotion and if-conversion, a typical accepted loop has:

- a preheader whose only successor is the header;
- a header with an `i64` induction phi and zero or more reduction phis;
- an unsigned exit comparison against a loop-invariant trip count;
- a body whose addresses are an invariant base plus the induction value times
  an element-sized scale, with explicit `address.ptr`, `load` and `store`;
- one latch that increments the induction value and branches to the header.

This is the shape already produced by `test-ir-source` for the suite, including
its redundant conversion chains before cleanup. The pass consumes the cleaned
SSA, not C syntax. Natural loops, latches, parents and membership come from
[dominators](dominators.md); irreducible loops and loops without a suitable
outside predecessor are refused, as they are for
[LICM](ir-loop-motion.md). (The first implementation found that only its chain
shape needs neither: see "Finding the loops" above.) The pass runs after if-conversion and LICM and before
`ir_optimize_verified`, so ordinary cleanup sees both the vector and fallback
forms. `--tier1-passes=+vectorize` first exposed it as a measurement option;
making it a default was a later step with its own before/after evidence ("By
default" above).

The vector representation already exists. Vector types are 16-, 32- and
64-byte containers, and each element operation names `i8`, `i16`, `i32`,
`i64`, `f32` or `f64` lanes in its flags. Integer lane arithmetic, floating
lane arithmetic, `vcmp`, `vselect`, splats, width changes, conversions,
`masked_load`/`masked_store`, `reduce` and `lane_extract` are verified IR with
interpreter semantics ([the SIMD guide](ir-simd.md)). No vector opcode is
invented for this design. Below AVX-512, comparisons and selects use vector
carriers and the target's VEX/SSE forms; masks are not fabricated where the
target has none.

## Legality: recognize a small class exactly

The first implementation accepts only innermost, reducible, countable loops.
A candidate must satisfy every rule; otherwise it remains unchanged and a
report counter names the refusal. There is no best-effort partial vector body.

### Induction and trip count

The induction phi starts at zero or another invariant constant, advances by a
positive constant, and has no non-canonical users that observe a different
update order. The initial form is the suite's `i64` zero-based induction with
an `icmp ult` exit. Other widths, signed bounds, multiple latches, early
breaks and unknown strides are later extensions, each with their own overflow
proofs.

Compute the vector trip count only in the preheader. All division, rounding,
range calculation and end-pointer arithmetic must be proved not to wrap for
the actual scalar trip count. The guard selects the original loop when the
count is zero or the calculation cannot be represented. Neither the main
vector loop nor its tail may touch an element the scalar loop would not touch.

### Memory and dependence

Each load or store must be `base + induction * scale + constant_offset`, with
an invariant base and a width that divides the chosen vector width. The
initial design admitted one element width and stride one. The implementation
now also takes stencils, shared interleaved loads, positive and negative
constant strides, and their gathers/scatters, under the rules above.
Data-dependent gather/scatter indices and outer-loop vectorization remain
outside this affine class.

Read-only loops need no overlap check. For a loop that stores, an exact same
base and same per-iteration address is admitted for in-place element-wise
operations. Every other store-to-load base pair is either proved independent
by existing IR facts or guarded in the preheader. The guard compares the full
half-open byte ranges, including their overflow checks, and branches to the
scalar loop on overlap. A load may cross neither end of its proven object
without a guard, regardless of alignment.

A loop-carried scalar dependence is admitted only as a recognized reduction.
A loop-carried memory dependence is not: prefix sums, histograms and stores
with data-dependent collisions stay scalar. Volatile and ordered accesses, calls, atomics, irreducible
control flow and an address the analysis cannot classify all refuse.

### Operations and floating point

The initial whitelist is element-wise wrapping integer arithmetic, bitwise
operations, comparisons and selects, exact lane conversions, and `fadd`,
`fsub` and `fmul` in their original per-element order. Every operation must
have defined vector-lane semantics in the IR and a legal lowering at the
selected target and width. An operation available only at a narrower width
causes narrowing or refusal, never an accidental target-feature escalation.

Integer `add`, `mul`, bitwise and minimum/maximum reductions are admitted when
their phi and update form one associative wrapping or select operation and the
existing `reduce` operation covers the lane kind. Narrow reductions may be
widened only with a proof that this preserves C's promoted arithmetic and
final conversion. Float and double reductions are refused: the pass does not
reassociate, enable fast math, change rounding, or discard observable floating
exceptions. Element-wise floating vectorization keeps each element's operation
sequence and the IR's existing runtime-environment rules.

## The rewrite

For trip count `n` and vector lane count `w`, the preheader computes
`vector_n = n - n % w` with the guards above. The accepted loop becomes three
regions:

1. the preheader's guards and invariant vector constants;
2. a vector main loop over `[0, vector_n)`;
3. the untouched scalar loop for the remaining elements and for every guard
   failure.

The guard's rows come in the order that holds the fewest values at once
(#3479): each overlap pair's two starts, their distance, the lengths, the
clearance and the comparison, and the trip count's bound for those tests last.
The guard runs inside an outer loop as often as not, where every value it holds
at once is a register those loops pay for: `matmul_f32`'s guard held five of its
own, its bound's test from the start to the end among them, and holds three.

Sharing the original scalar loop as both remainder and fallback avoids two
copies whose legality could diverge. Its entry phis receive either zero or the
vector loop's final scalar values. Reduction results are reduced only on the
vector exit edge, then joined with the scalar remainder's phi.

The vector body replaces each affine scalar address with its corresponding
vector address, splats invariant operands, and applies the same operation with
lane metadata. It does not load `w` scalar elements and pack them. Integer
reduction phis become vector accumulators with the operation's identity;
`reduce` and `lane_extract` run after the main loop. The first step uses a
scalar remainder at every target. A later step replaces it at AVX-512 targets
with one `masked_load`/operation/`masked_store` iteration whose mask is exactly
the low `n - vector_n` lanes. No tail is masked at SSE2 or AVX2, where the IR
has no architectural mask to give it.

Width selection starts from the target's legal operations and moves, not from
the widest register alone: 16 bytes at x86-64, 32 with AVX2, and 64 with
AVX-512F where the lane operations support them. The cost input is the same
kernel suite's 9700X cycles per element and the emitted instruction rows. A
narrower vector is selected when a wider form needs scalarization, excessive
lane extension or a masked operation the target lacks. Set-up and tail costs
are included; short-trip-count profitability is measured separately from the
8 KB steady-state suite before the pass becomes a default.

## A data-parallel implementation

Add `ir_vectorize_loops.c` beside the other optimization passes and follow the
shared immutable-input, fresh-output, verified-result and arena-rollback
contract in [IR optimization](ir-optimization.md). Analysis uses columns, not
an AST walk:

- Flatten each loop's instructions in RPO into row ranges. Opcode, type,
  flags, operands, block and loop membership remain parallel columns.
- Compare opcode and lane-metadata columns against the admission tables a
  vector width at a time. Masks identify candidate phis, affine addresses,
  memory rows, reductions and forbidden effects; compress collects only those
  rows for the smaller ordered checks.
- Recognize affine addresses and reduction cycles with bounded pointer
  chasing. A per-loop bitset marks rows participating in each candidate cycle,
  so a value with an unrecognized external use vetoes the whole candidate.
- Evaluate dependence pairs over compressed load/store rows. Base and offset
  IDs are compared in parallel; only distinct symbolic bases reach the ordered
  overlap-guard builder.
- Build the old-to-new value map with a prefix sum over accepted rows. Clone
  the vector body by lanes of rows, replacing opcodes' lane metadata and
  operands from that map. CFG creation, phi cycle resolution and publication
  of one loop at a time remain the small ordered part.

The design had a scalar twin that walked the same rows independently, and both
paths had to give byte-identical IR. #2924 deleted it: the scans are checked
against their definitions, and every fixture's result and counts at every
target against a digest frozen where the two agreed.

Report `vectorized_loops`, split by width and reduction kind, and refusal
counts by reason in `--tier1-report`. These counts make a silently narrowing
implementation visible in the driver fixtures instead of letting it pass as a
performance fluctuation.

## Verification and acceptance

### Semantics

- Add before/after text fixtures under `tests/ir/optimize/` for each admitted
  shape and each refusal: zero and partial trip counts, in-place operation,
  exact and partial overlap, guard arithmetic at address-space limits,
  induction overflow, unsupported strides, calls, volatile access, irreducible
  loops and strict float reductions.
- Run both implementations over every fixture and compare canonical output.
  Verify the result again after the ordinary optimizer.
- Interpret original and vectorized functions on identical memory for lengths
  around zero, one lane, two lanes and the tail boundary. Vary every base's
  relative placement, including exact and one-byte overlap, and compare all
  bytes, not only the returned value. Include NaNs, infinities, denormals and
  signed integer extrema.
- Compile and run driver fixtures at x86-64, x86-64-v2, x86-64-v3 and
  x86-64-v4, by both host paths. Compare with clang -O0 and with the scalar
  fallback. The fixture must check both that expected loops vectorize and that
  forbidden loops do not.
- Mutation tests remove or corrupt an overlap guard, tail bound, reduction
  identity and lane flag; the verifier or output oracle must reject every
  mutant. Tier 0 objects and builds with `-vectorize` remain byte-identical.

### Performance

Use the record's harness, not a new benchmark selected to favour the pass. On
the 9700X, publish every kernel's ns/element, cycles and instructions at all
four placements, all digests, compiler revision and object comparison. The
primary comparison is the 19-loop geometric mean against the recorded 3.32;
the six controls and strict `dot_f32` are regression guards. Also run the
explicit-vector probe, so remaining losses can be assigned to the vectorizer's
IR rather than guessed to be the back end.

Before enabling the pass by default, measure short trip counts and compile
cost on the compiler itself and `sqlite3.c`, including first-call and scalar
host paths. The acceptance claim must state both generated-program results and
compile-time cost. It must not redefine the expected kernel set after seeing
which loops improve.

## Staged delivery

1. **Analysis and fixtures:** natural-loop, induction, affine-access and
   refusal classification with no rewrite; both twins and report counters.
2. **Element-wise loops:** guarded vector main loop and shared scalar
   remainder at all four targets, then integer reductions covered directly by
   `reduce`.
3. **Coverage:** proven narrow reductions and conversions, followed by the
   AVX-512 masked remainder (#2807, "The masked remainder" above). Each
   addition keeps the same oracle and target matrix.
4. **Default and follow-ups:** enable only with the full 9700X result and
   compile-cost record (done: "By default" above). Design unrolling on the resulting vector loops
   separately (#2755). Keep #1344, #2676, #2718 and #2719 with their existing owners,
   and file placement or address-selection work only when the remaining
   znver5 evidence isolates it.

The intended result is not an “AVX-512 pass”. It is one legality and rewrite
implementation that emits the best legal width for each target, with the same
correctness oracle at x86-64 and x86-64-v4 alike.
