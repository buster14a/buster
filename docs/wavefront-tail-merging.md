# Sharing identical tails after register allocation

**Drop post-allocation tail merging** ([#5763](https://github.com/buster14a/buster/issues/5763)). The best rule shared
whole short returns and saved 9,008 bytes of SQLite code without adding a jump. Most of the copies it removed never ran.
It missed the compile-time limit on retest and gave no runtime speedup across the suite. Both broader rules were slower.

[Recount, prototype patches, raw measurements and commands](https://github.com/buster14a/buster-performance/tree/66f9bd49e8090e394265cc904645c6734a70dec4/docs/measurements/wavefront-opt-tail-merge-5763-2026-12-27) ·
[Register allocation](wavefront-registers.md) · [Optimizer plan](https://github.com/buster14a/buster/issues/5520)

## What is left to share

The [recount](https://github.com/buster14a/buster-performance/blob/66f9bd49e8090e394265cc904645c6734a70dec4/docs/measurements/wavefront-opt-tail-merge-5763-2026-12-27/census.md) on `560d650c9`, after [#5620](https://github.com/buster14a/buster/issues/5620),
reproduced both counts, all nine lists of matches chosen by the three rules, 164 optimized objects and 48 linked programs
from the measured base `efa06771c`. Main at `703deb72c` differs from that recount only in documentation.

Within each function, group blocks ending in a direct jump by successor. Omit the jump and append the moves on its
edge. Group returns together and include the return. Skip no-ops, incoming parameters and undefined moves. Sort the
sequences in each group backwards by the complete 16-byte allocated operations. Sum the common suffix lengths of
neighbors, counting only lengths of at least two. Five identical tails count as four copies that might be saved.
Control flow and layout limit what can actually be removed.

| Shared operations | SQLite | `lvm` | `raddbg` |
| --- | ---: | ---: | ---: |
| All functions in the IR dump, as in [#5681](https://github.com/buster14a/buster/issues/5681) | 3,600 | 695 | 17,183 |
| Functions emitted by strict `-O2`, including inlined code | 3,669 | 674 | 5,573 |
| Of those, ending at a return | 2,324 | 57 | 744 |
| Emitted, regrouped by depth and call weight after protecting dispatch | 3,517 | 68 | 5,395 |

The dump includes 3,455 RAD functions. The optimizer emits 1,484. The biggest change since the issue is in SQLite.
Across [#6103](https://github.com/buster14a/buster/pull/6103) alone, `sqlite3VdbeExec` went from 2,470 shared operations to 69
in the dump. It now has 58 in the dump and 86 in the driver. Most of the reloads and edge moves in the old estimate have gone.

**Keep the handler paths separate.** In `luaV_execute`, 78 fetches have the same eight opcodes. Register assignments split them
into groups of 52, 25 and 1. That gives `(51 + 24) × 8 = 600` of the function’s 604 repeated operations. The 78 paths lead
to the one computed jump the compiler emits today. Combining them would get in the way of giving each handler its own
dispatch. All trials skip functions with address-taken labels, indirect branches or indirect targets. The broader
trials also exclude tails leading to an indirect branch or a switch table. The 23,501-byte interpreter body agrees across all four builds
after accounting for the displacements of six direct calls. The call targets, relocations and 83 label offsets agree too.

## When is it safe to share a label?

K-Emit drops a jump to the next block. That happens on 14,124 of SQLite’s 22,369 one-way jumps. Redirecting a taken jump
to a shared tail can also add a transfer if its owner still jumps. A return has no jump to spare.

* **Share short returns.** Bind the label of an entire 2–4-operation return block to an earlier identical block. In a
  16-entry table a fingerprint only selects a candidate. One masked 64-byte comparison checks all operands, including
  registers, offsets, flags and the return. The frame and restores are common to a function. Leave entries, page guards,
  blocks in cycles and blocks with moves before their first operation alone. Never drop a possible fallthrough target.
  Require equal loop depth. All observed pairs also agree on whether a call reduces their static weight. The 16 slots
  find 384 / 4 / 60 of the 398 / 4 / 64 matches possible with unlimited lookups in emission order.
* **Allow longer tails without an extra jump.** Also share a suffix before a common successor. Preserve incoming work and
  argument packs. Only alias a whole block reached by branches, or redirect a taken jump to a suffix that falls through
  to the successor. Compare at equal depth and call weight. Exclude outgoing edge moves.
* **Allow another jump outside loops.** As a cost check, allow a jump into a shared return or a tail that jumps again
  at depth zero, outside cycles. This relaxes the cost constraint and adds 281 / 13 / 99 net direct jumps.

| Encoded `.text` | SQLite | `lvm` | `raddbg` | K-Emit, M user cycles on SQLite |
| --- | ---: | ---: | ---: | ---: |
| Base, bytes | 905,909 | 31,846 | 3,406,642 | 15.634 |
| Short returns, change in bytes | −9,008 | −64 | −1,392 | 16.124 |
| Longer tails, no extra jump | −10,000 | −272 | −6,960 | 19.303 |
| Extra jump allowed | −17,552 | −291 | −25,200 | 19.312 |

## Cost on the Ryzen 7 9700X

A cold single-core compile of SQLite at `-O2` took 189.07 M user and 10.47 M kernel cycles at the first placement.
Per B1 function-body token that is 720.52 instructions at 2.087 IPC and 4.715 branch misses. At eight instructions per
cycle the retirement floor is 90.1 cycles per token. At 25.6–35 cycles per missed branch the exposure is 120.7–165.0.
These overlap. The 32 KiB L1I saw 22.735 M misses, the Op-Cache 34.94 M misses and L2 5.154 M data-cache accesses.

The short rule adds 0.490 M user cycles to K-Emit by the 28-round medians. K-RA and K-Emit together go from 43.79
to 44.39 M. The old 28 M Sweep 3 estimate covered the whole row. The [current plan](https://github.com/buster14a/buster/issues/5520)
starts from 227.6 M user and 24.3 M kernel cycles at `2f5b6515f` and defers this work until runtime calls for it.

The [full compile sweep](https://github.com/buster14a/buster-performance/blob/66f9bd49e8090e394265cc904645c6734a70dec4/docs/measurements/wavefront-opt-tail-merge-5763-2026-12-27/sweep/report.txt) **missed the 1% gate**. Across eight corpora and eight placements,
the short rule’s mean ratios ranged from 0.9999 to 1.0023. Two cells required a retest with eight copies per build.
`ctest220` at pad 2,112 cleared (1.0103 → 1.0006). `musl1336` at pad 1,584 went from 1.0109 to **1.0120**.
Comparing main with itself on the latter retest gave 0.9983.

For runtime, take the ratio of the two medians from 25 interleaved pairs, then the median across three placements.
On [#5521](https://github.com/buster14a/buster/issues/5521)'s `speedtest1 mix1` and five Lua scripts, the geometric mean in
user cycles was 0.99895 for the base against itself, **1.00162** for short returns, 1.01079 for longer tails without a new
jump and 1.01566 with another jump allowed. Short returns passed the median limits of 1.01 for SQLite and `radbin` and
1.02 per Lua script. Longer tails missed on `strings` (1.04641). The extra-jump rule missed on `calls`, `tables` and
`radbin`. Elapsed time gives the same decisions.

The median hides individual losses. With short returns, `strings` took 5.77% more cycles in the first link order, and
`closures` 4.08% more in the third. Relinking the same Lua objects with padding to put the interpreter back at its base
address recovered almost all of both losses. That also moves the surrounding code.

Across [12 further layouts](https://github.com/buster14a/buster-performance/blob/66f9bd49e8090e394265cc904645c6734a70dec4/docs/measurements/wavefront-opt-tail-merge-5763-2026-12-27/seeds/summary.tsv), the suite took 1.00760 times as many cycles with short returns.
In two of those layouts, `tables` took 22–23% more cycles with about 2.75 times as many branch misses.
The [six whole programs](https://github.com/buster14a/buster-performance/tree/66f9bd49e8090e394265cc904645c6734a70dec4/docs/measurements/wavefront-opt-tail-merge-5763-2026-12-27/whole) used for a separate check with a fixed Lua hash seed were flat
(0.99987 in cycles, 0.99998 in elapsed time).

The [execution counts](https://github.com/buster14a/buster-performance/tree/66f9bd49e8090e394265cc904645c6734a70dec4/docs/measurements/wavefront-opt-tail-merge-5763-2026-12-27/hits) help explain why there is little to gain. In the first placement `mix1` reached 64
of 387 removed copies, each Lua script four of 25, and `radbin` none of 13. For every group that ran, count the bytes
of all but one of the copies reached. [The duplication on executed paths](https://github.com/buster14a/buster-performance/tree/66f9bd49e8090e394265cc904645c6734a70dec4/docs/measurements/wavefront-opt-tail-merge-5763-2026-12-27/bodies) amounts to **945 bytes in
`mix1` and 0–29 bytes per Lua script**. These measurements use Callgrind in separate runs.

Static weight cannot guarantee that a hot path never redirects to a colder one. In 54 of the 64 pairs reached in
`mix1` the removed copy ran more often than the one the rule kept. With owners fixed, rejecting every such
redirection on the measured inputs leaves only ten active copies to share in `mix1` and none across the Lua scripts.

The [tests](https://github.com/buster14a/buster-performance/tree/66f9bd49e8090e394265cc904645c6734a70dec4/docs/measurements/wavefront-opt-tail-merge-5763-2026-12-27#correctness) include all three trials against the IR interpreter, a computed-goto fixture with
65,536 inputs and a check of the short rule with all three lengths ending at an unreadable page. The [trial patches](https://github.com/buster14a/buster-performance/tree/66f9bd49e8090e394265cc904645c6734a70dec4/docs/measurements/wavefront-opt-tail-merge-5763-2026-12-27/kit)
are kept with the measurements. The compiler stays unchanged.

Revisit sharing if a profile shows hot repeated tails outside dispatch after allocation. Check actual fallthroughs,
encoded size and runtime over varied placements again.
