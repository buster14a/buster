# Dominators, frontiers and natural loops

`src/buster/compiler/dominators.c` implements #174's entry-rooted CFG analysis.
It accepts the predecessor and successor CSR columns produced by #131's
`ir_build_cfg`, without copying them into another graph representation. The
analysis supplies dominance intervals for the IR verifier, frontier bitsets
for #134, and natural-loop membership for #139 and #140. These consumers must
explicitly integrate the interface; the existence of this module does not
establish their acceptance or source-corpus coverage.

The implementation and fixtures are original. The solver is SEMI-NCA,
as Georgiadis, Tarjan and Werneck describe it in
[Finding Dominators in Practice](https://jgaa.info/index.php/jgaa/article/view/paper119)
(JGAA 10(1), 2006): Lengauer and Tarjan's semidominators, from
[A Fast Algorithm for Finding Dominators in a Flowgraph](https://doi.org/10.1145/357062.357071)
(TOPLAS 1(1), 1979), followed by a nearest-common-ancestor step.
The loop definitions agree with the published
[Cornell compiler notes](https://www.cs.cornell.edu/courses/cs412/2008sp/lectures/lec29.pdf)
and [LLVM's loop terminology](https://llvm.org/docs/LoopTerminology.html).
No implementation, external fixture or generated source table is imported.

## Producer and consumer contract

Include `dominators.c` after `lane.c`. `DominatorCfg` borrows the complete
function's two CSR views:

| Field | Meaning and logical extent |
| --- | --- |
| `block_count` | Number of compact u32 block IDs, `[0, block_count)` |
| `edge_count` | Number of edges in each CSR edge column |
| `entry` | Root block; `BUSTER_DOMINATOR_NONE` for an empty CFG |
| `successor_offsets`, `predecessor_offsets` | `block_count + 1` u32 offsets; first zero, last `edge_count` |
| `successors`, `predecessors` | `edge_count` u32 block IDs |

Offset columns are monotone. Unsorted edge lists and duplicate edges are
accepted, but both CSR views must describe the same multiset, including
multiplicity. Bounds and monotonicity are checked 16 lanes at a time with
AVX-512; a branchless single-pass multiset verifier accepts sorted predecessor
lists directly and falls back to a degree-specialized transpose verifier only
when a predecessor list is unsorted. #131 deduplicates targets, so its phi
predecessor semantics remain unchanged. Both columns use 4-byte element
alignment and stride, with no readable padding and no vector-alignment
requirement. Empty graphs have no edges and may supply null column pointers;
nonempty offset columns are mandatory, and zero-edge columns may be null.

The producer finishes the whole CFG before calling the analysis. Its block
IDs stay stable, arrays remain immutable throughout the call, and no incomplete
batch is retained across a dependency. The borrowed input can be discarded
after the call: the output contains no input pointers. The caller owns the
input, output arena and scratch arena; the two arenas must be distinct and
nonoverlapping, and input/result objects must not overlap unused arena space.

```c
DominatorOptions options = dominators_options();
DominatorStatus status = dominators_analyze(&function_arena, &scratch, &cfg, options, &analysis);
```

The call returns `DOMINATOR_OK`, `DOMINATOR_INVALID`,
`DOMINATOR_NO_MEMORY`, or `DOMINATOR_MATRIX_LIMIT`. Invalid columns, unknown
options and an invalid entry are errors. Counts/indices are u32; products and
allocation extents are u64, checked by the arena allocator. With u32 blocks,
the simultaneously live matrices fit in u64 arithmetic even before the byte
budget is enforced. Failure leaves the result object and the output arena's
length unchanged. Scratch is restored on every outcome. Output lives until
the caller releases or rewinds its arena. Recompute after any CFG change;
there is no incremental maintenance or stale-result detection.

`dominators_options()` requests frontiers and loops, and limits simultaneously
live bitset storage to 64 MiB. Callers may request
only `BUSTER_DOMINATOR_FRONTIERS`, only `BUSTER_DOMINATOR_LOOPS`, both, or zero
for tree-only analysis. Tree-only SEMI-NCA storage is linear in blocks and
edges. The two quadratic output families are optional; a large sparse CFG
never silently allocates an unlimited frontier or loop-body matrix.

`max_matrix_bytes` is a memory limit, **not a measured performance threshold**.
It bounds the requested output matrices, the frontier rows and the loop bodies;
the analysis builds no other matrix. If they don't fit, the entire call fails.
Zero permits tree-only analysis and loop analysis with no natural loops. Arena
exhaustion is a distinct failure.

All output bitset rows contain `row_words` u64s, rounded up to a multiple of
eight, and start at a 64-byte boundary. Bits are original block IDs; inactive
tail bits are zero. The padding is allocated, readable and writable, separate
from the logical block count. No kernel reads past the row. Matrices are
disjoint; consumers must preserve their zero tails. Empty outputs have null
matrix pointers and zero rows. Both the analysis and its consumers operate on
whole rows with 512-bit vector loads and stores ("Data-parallel design and
9700X measurements" below).

## Results

Only blocks reachable from `entry` participate. Incoming edges from unreachable
blocks have no effect on reachable dominance or natural loops. The entry's
immediate dominator is itself, including when it has incoming reachable edges.

| Output | Consumer contract |
| --- | --- |
| `idom` | One u32 per block; entry is self, unreachable is `BUSTER_DOMINATOR_NONE` |
| `rpo`, `rpo_index` | Reachable RPO in the first `reachable_count` entries; unused entries and unreachable inverse entries are `NONE` |
| `tree_offsets`, `tree_children` | Children CSR; logical child count `reachable_count - 1`, sorted by block ID within each parent |
| `preorder`, `subtree_end` | Half-open subtree intervals; reachable blocks have nonempty intervals, unreachable blocks have `[0, 0)` |
| `frontiers` | Optional block-major bitset rows |
| `loop_header`, `loop_parent`, `loop_size` | Optional loop columns; IDs follow ascending header ID; root loops have parent `NONE` |
| `loop_bodies` | One optional bitset row per loop, including its header |
| `loop_depth`, `block_loop` | Optional per-block nesting count and innermost loop; nonmembers have zero and `NONE` |
| `irreducible`, `loop_irreducible` | Optional byte flags; see the conservative SCC rule below |

`tree_children` reserves `block_count` elements; only the logical count above
is initialized and readable as output. For an empty CFG all output columns
are null and all counts are zero. No dominance query is true for an unreachable
block, even against itself. `dominators_dominates`,
`dominators_frontier_contains` and `dominators_loop_contains` reject
out-of-range IDs and query those representations directly. `outputs` records
which optional families were requested; a missing family is not evidence
that its mathematical sets are empty.

The interval columns can be borrowed directly as #131's `IrDominance.enter`
and `leave`; its unreachable contract is also `[0, 0)`. No transpose or
per-consumer interval copy is needed. Phi uses occur at the corresponding
predecessor's end, as #131's verifier specifies. An instruction before another
in the same block still needs the verifier's instruction-order check.

For loop consumers, a backedge's source is a latch. A header's predecessors
inside its body are its latches; predecessors outside the body are its entries.
This module does not create preheaders or prove that moving an instruction is
safe. LICM must require a suitable unique outside predecessor, dominance,
instruction semantics and noninterference, and must reject
`loop_irreducible[loop] != 0`. Loop block ordering can start from RPO, use
membership/parents to group reducible loops, and retain RPO in flagged regions.

## Algorithms and bounded storage

`dominators_validate` checks offset monotonicity and endpoint bounds 16 lanes
at a time with AVX-512, then verifies CSR multiset equality in one branchless
pass when predecessor lists are sorted in ascending source order (exiting after
16 unsorted edges into a degree-specialized transpose verifier with AVX-512
in-degree checks and branchless sorting networks for `in_deg <= 4`).

An iterative DFS from entry builds preorder and reverse postorder directly into
`rpo` in one pass, assigns each tree edge as the provisional immediate
dominator, folds forward non-tree edges directly into `semi[]`, and records in
one-bit-per-vertex bitsets both targets of back/cross edges (`has_gt`) and, when
loops are requested, sources of edges to unfinished ancestors
(`back_edge_sources`, updated branchlessly). Unreachable cleanup uses AVX-512
comparisons (`cmpeq NONE`). If every non-tree edge returns to an unfinished
ancestor, the DFS parents already give the dominator tree.

Otherwise sparse SEMI-NCA reuses the DFS frame scratch for its `(ancestor,
least)` links and stack, packs links from `min_gt + 1` with AVX-512
`vpermt2d`, visits only vertices with a set `has_gt` bit in decreasing preorder
using stackless single-pass path-halving evaluation, and scans
`semi[i] < parents[i]` 16 vertices at a time with AVX-512. Four inline parent
hops handle short immediate-dominator climbs; deeper joins populate skew-binary
jump links on demand in O(log depth).

`dominators_tree` builds `tree_offsets`, `tree_children`, `preorder` and
`subtree_end` branch-free without an explicit DFS stack in three passes: a
fused reverse-RPO pass counting children and aggregating subtree sizes followed
by an AVX-512 Hillis–Steele prefix sum over `tree_offsets`; a fused descending
scatter filling `tree_children` in ascending block order while assigning each
child's relative preorder offset inside its parent's subtree; and a fused
forward-RPO pass turning relative offsets into absolute `[preorder,
subtree_end)` intervals. Result columns and scratch share single arena
allocations; alignment and rollback contracts are unchanged.

For frontiers, `dominators_frontiers` scans join blocks (`in_deg > 1`) 16 lanes
at a time with AVX-512, performs three unrolled direct ancestor hops per
incoming edge with no calls inside the hot loop, and marks pending 512-bit
packet ranges only for paths longer than three hops. `dominators_frontiers_propagate`
propagates pending 512-bit packets up the dominator tree in reverse RPO using
unconditional 512-bit ORs with branchless change detection (`_mm512_cmpneq_epi64_mask`),
stopping propagation when a parent already contains all incoming bits and never
propagating into `entry`.

Backedges are edges whose target dominates their source. All latches at one
header contribute to one natural loop. Because every reachable edge
`block -> target` is a DFS back edge iff `rpo_index[target] <= rpo_index[block]`,
`dominators_components` classifies outgoing edges of marked back-edge sources
without reading `dfs_begin` (using 8-wide AVX-512VL gathers for high-fanout
blocks) and marks natural headers branchlessly. Only graphs with a
non-dominating back-edge witness run the reverse BFS SCC pass
(`dominators_components_scc`), which uses a single queue for both traversal and
member recording and stops as soon as all reachable blocks are visited. Every
block in a witness's SCC and every natural loop touching it receives the
conservative irreducibility flag. This deliberately excludes some legal motion
in reducible subloops of such an SCC; it is a safe optimization boundary, not a
minimal irreducible-cycle decomposition. Unreachable SCCs and acyclic exits
remain unflagged.

Loops sharing a header are merged first; natural loops with different headers
are nested or disjoint, and an outer loop's header dominates its inner loops'.
Headers are sorted by ascending dominator-tree preorder via insertion sort
(`<= 32` loops) or scatter plus AVX-512 compaction (`> 32` loops), then
discovered innermost first. Each walks back from its latches over predecessor
CSR and stops at its header or as soon as `size == subtree_end[header] - preorder[header]`
(every block in the header's dominator subtree is already in the body). Body
rows are initialized lazily with masked 512-bit stores, inner loops are
absorbed whole via union-find and 512-bit ORs (with a call-free single-vector
kernel for reducible `<= 512`-block CFGs), and per-block `loop_depth` is filled
by AVX-512 in-register permute (`<= 16` loops) or masked 512-bit gather
(`> 16` loops). There is no recursion and no stack grows past the block count.

The public `output_bytes` and `scratch_peak_bytes` include alignment padding;
`matrix_peak_bytes` counts only bitset payload: the frontier rows and the loop
bodies.

### Data-parallel design and 9700X measurements

Earlier dense-matrix and window-sweep experiments established what does not
scale on Zen 5:

- Until #2924, `dominators.c` had an AVX-512 bit-matrix solver (O(B²/512) per
  sweep and O(B × depth) bit enumeration) and a vector loop-body sweep; both
  lost to scalar SEMI-NCA at every measured size on `sqlite3.c` (1.27–3.3×
  slower on tree-only, 1.44× overall) and up to 90× on deep 8,192-block
  synthetic shapes ([raw logs](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/scalar-paths-removal-2924-2026-11-17/c-dominators-gate),
  [#1352](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/dominators-semi-nca-1352-2026-11-07)).
- An earlier #2953 prototype (`claude/2953-window-sweep`) used a u64 sliding
  window over RPO with skew-binary jumps and Cooper–Harvey–Kennedy fallback; it
  reached 0.98× overall on `sqlite3.c` tree-only but regressed above 128 blocks
  (1.10–1.19×) and on synthetic shapes (1.06–2.75×).

#2953 instead keeps sparse SEMI-NCA's O(E log B) asymptotic complexity while
vectorizing and making data-parallel every bulk pass (AVX-512 CSR validation,
link packing, diff scanning, Hillis–Steele prefix sums, join scanning,
change-gated 512-bit frontier propagation, AVX-512VL back-edge classification,
512-bit loop-body init/merges, and AVX-512 permute/gather depth lookup) and
eliminating Zen 5 microarchitectural bottlenecks (4B-to-wide store-to-load
forwarding stalls on `< 16`-block CFGs, stack-spilling `memset` calls inside
hot loops, redundant DFS/tree passes, and redundant BFS/loop walks after full
subtree coverage).

Authoritative 9700X qualification (`main` `9174a3cd` vs #2953 candidate,
`znver5` Release, Clang 23.1.4, CPU 2, median of 3 alternating processes with
one `exclusive.sh` hold per process and zero busy warnings; [raw logs and
receipts](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/dominators-data-parallel-2953-2026-12-08)):

- **sqlite3.c's 5,204 exported CFGs, tree only (19/19 rows faster):**
  `29.055 -> 17.768 ns/block` (`0.611×`, **-38.9%**, 1.64× faster overall);
  `0.623–0.637×` for 2–8 blocks, `0.463–0.576×` for 8–64 blocks (`blocks[32,64)`
  at `0.463×` / **2.16×**), `0.611–0.678×` for 64–2,048 blocks, and
  `0.639–0.694×` across `largest-1`..`largest-8`.
- **sqlite3.c's 5,204 exported CFGs, tree + loops (19/19 rows faster):**
  `35.461 -> 22.202 ns/block` (`0.626×`, **-37.4%**, 1.60× faster overall);
  `0.487–0.675×` across buckets `blocks[2,4)`..`blocks[512,1024)` and
  `0.591–0.864×` on `largest-1`..`largest-8`.
- **sqlite3.c's 5,204 exported CFGs, all outputs (19/19 rows faster):**
  `43.150 -> 29.395 ns/block` (`0.682×`, **-31.8%**, 1.47× faster overall);
  `0.594–0.695×` across `blocks[2,4)`..`blocks[512,1024)` and `0.608–0.868×` on
  `largest-1`..`largest-8`.
- **Synthetic CSR shapes, `--phase analysis` (21/21 rows faster):**
  `0.669–0.716×` on `diamonds`, `0.560–0.742×` on `nested`, `0.770–0.812×` on
  `irreducible`, `0.621–0.755×` on `dispatch` (`dispatch all` -37.9%), and
  `0.459–0.706×` on the 8,192-block `ladder`, `nested-ifs` and `fan-in` shapes
  (`fan-in tree` `0.459×` / **2.18×**).
- **Adversarial deep-join fixture (`h = 8..16,384`, 32,769 blocks):** stays
  O(log h) per query, `105.39 -> 66.87 ticks/block` (`0.634×`, **-36.6%**) at
  `h = 16,384`. Peak scratch memory also drops ~10–13% across workloads.

## Tests and benchmark

`test-dominators [--seed N] [--count N]` analyzes original chains, diamonds,
nested suffix loops, irreducible regions, random graphs, unreachable
components, and #1352's goto ladder, nested-if joins and a `?:` chain's single
join, whose dominator trees are half the graph deep. Fixed sizes include
empty/singleton graphs and boundaries at 63/64/65, 511/512/513 and 1,025
blocks. Every result is checked against the definitions below and the order
and tree columns' contract (`rpo` and its inverse, each block after its
immediate dominator, each block's children in ascending order), analyzed again
to the same result, and must keep its rows aligned and their tails zero. A
100,000-block chain requests only the tree and a zero matrix budget, checking
the explicit stacks and linear storage.

The independent dominance oracle deletes each candidate block and searches
for paths from entry. Frontier checks use that relation's definition. The loop
oracle searches forward to backedge latches with the header removed; it checks
bodies, strict-containment parents, depths and innermost loops. It costs
O(loops × blocks × edges), so it runs on the generated graphs of up to 127
blocks, the random ones and one of 513 blocks, whose rows take two vectors.
The rest get every other definition check. Deleting all dominance backedges
independently checks reducibility by topological removal.

On the default seed, the 36 generated graphs of 511 blocks and more must also
match frozen digests of their complete results. They were taken from main at
295417ae7, where SEMI-NCA and the bit-matrix solver gave equal results on every
generated graph and every one passed the whole definition, loop bodies
included. Another seed checks those graphs by the definitions alone.

Fixtures cover several latches, repeated/self edges, entry incoming edges,
an unreachable predecessor of reachable code, and natural self-loops inside a
two-entry SCC. They verify its conservative flags exclude exits and unreachable
cycles. #2924's mutation check added three paths no generated shape takes: two
6-block graphs on which SEMI-NCA's evaluation must climb through the vertex
numbered right after the one being processed, and carry a compressed link's
least semidominator; and a 3-block acyclic graph whose cross edge into a
just-finished DFS subtree the SCC pass must not flag. #2953's mutation check
skipped an absorbed loop's body OR or its parent, found outer loops first, and
took every predecessor of a header for a latch: each fails `test-dominators`.
CSR arrays end at
inaccessible pages. Malformed columns, mismatched CSR views, invalid IDs, arena
exhaustion at every allocation, and matrix budgets one byte short of the
frontiers alone, or of the frontiers and loop bodies, check rollback. These are
module checks, not corpus or frontend coverage. `test-ir-source --dominators`
analyzes the IR CFGs of real C sources twice each, and checks them against the
whole definition and the columns' contract.

`benchmark-dominators [--seed N] [--phase analysis|pipeline]` measures
seven fixed synthetic shapes, the last three the 8,192-block `ladder`,
`nested-ifs` and `fan-in`. It reports tree-only, tree-plus-loops and full
analysis. Analysis timing includes validation, all allocation, RPO, the
solver, requested derived data and ordinary dominance/loop/frontier consumers.
Pipeline timing additionally creates the input edge stream and both CSR views;
it includes preparation and handoff cost. Source parsing/lowering is absent.
`benchmark-dominators --cfg EXPORT [--form N] [--outputs tree|loops|all]`
times the analysis on the CFGs that `test-ir-source --dominators-cfg` exported:
by block-count bucket, the eight largest alone, and all of them together.

Each measurement takes 11 samples with a repetition count calibrated so a
warm batch takes at least 2 ms. Medians and ranges are nanoseconds per block and useful blocks per
second. Hardware cycles per block come from a nonmultiplexed `perf` counter;
unavailable or multiplexed samples are reported as unavailable, not zero.
The output also records blocks, edges, reachable blocks, loops, output bytes,
scratch peak and matrix peak. Repeat independent processes and inspect emitted
assembly when drawing a performance conclusion.

On the shared 9700X, acquire the lock **separately for every build, test and
benchmark**, and pin benchmark processes to CPU 2:

```sh
EXCLUSIVE_OWNER=codex-138-dominators EXCLUSIVE_TITLE='Tier 1 issue 138' EXCLUSIVE_LINK=https://github.com/buster14a/buster/issues/174 ~/buster-fast-bench/exclusive.sh ./build/compiler test-dominators
EXCLUSIVE_OWNER=codex-138-dominators EXCLUSIVE_TITLE='Tier 1 issue 138' EXCLUSIVE_LINK=https://github.com/buster14a/buster/issues/174 ~/buster-fast-bench/exclusive.sh taskset -c 2 ./build/compiler benchmark-dominators --phase pipeline
```

Local sanitizer checks and benchmark smoke runs are diagnostic. The
data-parallel design rests on the 9700X measurements above; integration
acceptance in #134/#139/#140 remains outstanding. Postdominators are not
provided; #139 must request them if control dependence requires them.
