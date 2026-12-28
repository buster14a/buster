# Putting the most used locals within reach of RBP

[Issue #6314](https://github.com/buster14a/buster/issues/6314) · [Register allocation](wavefront-registers.md) · [Census, source pins, code and reproduction](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/wavefront-frame-distance-6314-2026-12-27)

**Status:** step 1 (bounded static-local ranking before K-Match address folding and independent frame-map checking in `b2_verify.c`) is implemented in `compiler/opt/b2_soa.c` (#6314). The census and counterfactual tables below are from the pre-move offline model ([what is left](https://github.com/buster14a/buster-performance/blob/main/docs/measurements/wavefront-frame-distance-6314-2026-12-27/RECOVERY.md)).

**First try a bounded change to K-Match.** A frame reference at `-128(%rbp)` can take three fewer bytes than one at `-129(%rbp)`. On RAD, the largest opportunity comes from placing whole locals before selecting instructions. Spill slots alone offer little room behind the objects. This design uses the last main before Mod 2, [26024aa7f](https://github.com/buster14a/buster/commit/26024aa7ff434c8013c06b9e750b89f694c0c2c9). The numbers below are an offline test of the idea.

## Compiler budget

The [Zen 5 single-core reference](https://github.com/buster14a/buster-performance/blob/79fe69651681305810c01b9e8002a1d3f7a90e37/docs/measurements/wavefront-packed-operands-2026-12-26/README.md) measured SQLite at 153.575 instructions per expanded token, 2.289 IPC and 67.081 user cycles/token. Retiring that work at eight per cycle needs at least 19.20 cycles/token. At 25.6–35 cycles per miss, the measured 0.939 branch misses/token cost 24.04–32.86 before overlap. The second sample counted 5.599 L1I tag misses, 9.366 Op Cache misses and 0.239 L2 data read events/token. L1I holds 32 KiB. Cold kernel work added 4.737 cycles/token excluding part of exit. These costs overlap. Keep this unoptimized path byte-identical.

Only the optimizer pays for ranking. Reuse its live row masks and use counts. A second mask scan where the static frame exceeds 80 bytes would read 1,496 words and rank 272 rows on SQLite. The proposed reductions would read 247 vectors of keys. Even at one instruction per vector that part takes at least 247 / (8 × 689,270) cycles/token at peak retirement. The limit omits key construction, horizontal reductions and alignment. Keep the helper out of the hot loop. A full pass after allocation would have 229,132 physical and edge operations to inspect. Measure the cold cost against the same main, with every corpus and placement.

## What changed since the issue

Each pair of numbers below is **radbin / radlink**. A site is one instruction with an explicit negative RBP-based address, including LEAs and restores. We checked the displacement encoded in the object, excluding jump tables, positive arguments and RSP. Neither of the two objects has indexed or EVEX sites in that set.

| Pre-move main, static counts | radbin | radlink |
| --- | ---: | ---: |
| Text bytes | 610,169 | 1,313,536 |
| Negative RBP sites | 44,333 | 99,347 |
| With four displacement bytes | 30,625 | 66,952 |
| Of those in local objects | 24,915 | 50,221 |
| In synthetic objects | 910 | 2,843 |
| In physical spill slots | 4,157 | 11,397 |
| In reserved and emitter areas | 643 | 2,491 |

- **The original estimate** gives each function thirteen independent eight-byte cells. A reconstruction reproduces all four rows of #6314 including the 27,333 / 83,496 bytes. The issue provided no object hashes. Accounting for actual pushes and keeping objects whole cuts the upper bound on the reconstruction to 7,557 / 32,292 bytes. We could not identify the rule behind the separate inlined percentages.
- **[#6292](https://github.com/buster14a/buster/pull/6531)** replaces pairs of address and memory operations with direct references. With the census flags, text falls by 15,088 / 49,356 bytes even though long sites rise by 3,020 / 7,950. Its own flags and counting method also reproduce the published LEA counts.
- **[#6548](https://github.com/buster14a/buster/pull/6548)** reports steps 4 and 2 of the register work with step 1 on both sides. More values have a slot, including register values saved over a call. On step 4's exact merge pair, long spill executions fall from 52.85M / 242.68M to 41.10M / 175.89M on the two inputs below. The private combined revert has a different tree from our reconstruction. The record includes the individual merge pairs.
- **[#6525](https://github.com/buster14a/buster/pull/6525)** at `77a32f95a` is a separate comparison against `74ad17758`, before #6292. Promotion removes locals but adds some spills. The first candidate's projection falls from 14,766 / 38,097 to 9,411 / 22,881 bytes. Its earlier published `frame_mem` counts are in IR. Remeasure after any integration.

### Bounds and experiments

The push prefix is rounded up to 16 bytes. The remaining distance is 128, 112, 96 or 80 bytes. A three-register save leaves 12 eight-byte cells and a five-register save leaves ten. For each function, allow one object to straddle the boundary, count only the references in its shallow end and fill the remaining cells by a knapsack over complete objects. Preserve each interior offset. Relax 16-byte alignment to eight and ignore whether the far tail fits. This bounds savings under fixed sizes, references, pushes and instruction selection. A separate optimum uses execution frequencies.

| Unchanged instruction selection | Net displacement bytes saved | Net executions changing from long to short |
| --- | ---: | ---: |
| Independent whole-item bounds, locals, temporaries and colors, alignment relaxed to 8 | 18,735 / 48,912 | 133.61M / 311.95M |
| The same, locals alone | 17,145 / 44,457 | 130.88M / 232.70M |
| **Rank the first 256 locals by uses per cell** | **16,524 / 42,645** | **71.14M / 156.86M** |
| Stop at 128 locals | 14,625 / 41,682 | 60.02M / 149.24M |
| Stable small-first, up to 16 bytes | 1,320 / 9,723 | −44.57M / −1.01M |
| Rank locals by final sites per cell | 16,917 / 42,507 | 77.57M / 159.46M |
| Move the best prefix of colors by site count ahead of the objects | 1,587 / 5,835 | −6.25M / 75.42M |
| Rank colors behind the objects | 51 / 114 | 0.003M / 0.60M |

Callgrind recorded 454,614,535 / 719,272,646 executions of long sites on a debug SQLite shell and the 241-object COFF input used for #6292. We joined self counts to exact instruction boundaries and checked the native and interpreted output files. The last column estimates the net change on those same traces, subtracting references that become long. For example, `u64_array_sort` in the linker loses 2.75M under the first candidate. The same operations still execute. Neither code fetches nor recoverable cycles follow from counting displacement bytes. Text size also depends on branch relaxation and padding.

With the real alignments and the old end of the frame as a limit, the first bound becomes 18,735 / 48,909 bytes.

**Leave small frames alone.** Ranking only functions with at least six live static rows keeps over 97% of the projected bytes: 16,131 / 41,400, and 71.13M / 154.70M executions. No function of Lua's has six, so its objects should stay the same. Within the 256 rows the best possible is 16,623 / 43,182 bytes, of which this gets 97.0% / 95.9%. By executions it gets 54.4% / 67.2% of a separate optimum, which needs a profile.

**Don't weigh uses by loops yet.** Counting a use inside a loop twice adds 18.64M short executions on radbin and costs 78 / 189 bytes. Nearly all of that gain is one function, `dw2_read_tag`, which loses 20.11M by the same rule on the base of #6525.

## Order of work

1. **Place the live static rows before K-Match folds addresses.** For a frame over 80 bytes with at least six such rows, collect at most 256 of them in IR order. Let `u` be the size in eight-byte cells rounded up, counting a zero-size row as one. For `u ≤ 16` rank by `min(use_count, 65535) × floor(256 / u)`, earlier row first on ties. Give larger rows a zero score. Compact the keys, take vector maxima and stop when no positive key remains or the aligned prefix reaches or crosses 128 bytes. At most 16 rows win. Append the other rows in order. Apply the result only if it fits within the old prefix end. Keep any gap and the old frame extent.
2. **If a gate fails, test a guard or a cheaper score.** Require positive net uses in reach summed over the four possible budgets, or count passed thresholds of 1, 2, 4, 8, 16 and 32 uses per cell. The guard keeps almost all projected bytes. Coarse scoring gives more ties and a different mix of hot sites.
3. **Defer post-allocation ranking.** Its small extra static gain on radbin comes with a loss on radlink. A late rewrite needs the original object and interior offset of every address, including both ends of a copy. A numerical displacement can denote a member, a one-past pointer or a different region.
4. **Leave colors intact.** A slot has 16 bytes and can have several occupants with disjoint intervals. Only 506 / 1,431 of the 522 / 1,468 slots pass a preliminary eight-byte filter on widths, spans and address-taking. Compacting those behind the objects projects just 351 / 576 bytes and requires a new access and alignment proof.

## Contract for the prototype

- **Move an IR row as a unit.** A late local can take a reserved row or share a larger allocation with fixed offsets. Preserve the slack and explicit rounding for over-aligned C objects. For the supported 8- and 16-byte stack alignments, a row of size `s` starts at depth `align_up(previous + (s ? s : 8), alignment)`. Skip dynamic allocations, unsupported alignments, saturated frames, returns-twice functions and indirect dispatch.
- **Freeze everything below the prefix.** Keep synthetic copies, register assignments and spill identities. Color reuse requires the previous interval to end strictly before the next starts. Calls, folded reloads, rematerialization and parallel edge moves must see the same layout. Keep the two emergency slots, any extra borrowed slots and the wide region. A nonnegative displacement denotes a 32- or 64-byte slot only in a slot consumer. Wide slots can be RSP-relative or, with a moving stack, based below the fixed frame.
- **Keep the ABI.** K-Emit pushes through the highest used callee-saved register in its fixed order. Only it knows the final bias. Restore locations, incoming arguments, scratch, hidden returns, variadic saves, parameter pairs, outgoing space and stack alignment stay fixed. Preserve the encoder's signed disp8 and disp32 tests and EVEX scaled disp8 rules. Check combined offsets including room for the bias before narrowing. Keep a register base when a fold cannot fit.
- **Check independently.** Recover live rows, sizes, alignments and the old extent from IR. Check each published depth for range, alignment and non-overlap, including rounded tails. Check every use against its own IR address, including copy sources and destinations. Keep the physical map alive across work-arena resets for the machine interpreter. Preserve logical allocation order and the spill boundary. Mutate the map and uses separately in rejection tests.
- **Prove the result on exact main.** Check actual object bytes, dynamic counts and native products. Run the Wavefront gates, differential tests and the byte-identical unoptimized control. Keep the full cold sweep and the generated-program limits in [#5520](https://github.com/buster14a/buster/issues/5520) and [the register design](wavefront-registers.md#timing-generated-code-on-zen-5). Use the [#6092 owner's comparison](https://github.com/buster14a/buster/issues/6092) for the wider context. Report any failed cells even if the size result looks good.
