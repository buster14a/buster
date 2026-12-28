# How much of a C compile can disappear?

Independent development experiment for [#4961](https://github.com/buster14a/buster/issues/4961).
The reference tree is `1c4e6c05de1031a2c9f0b822fff075fa416a6d90`. Keep that tree fixed for all
comparisons. Use identical Clang 23.1.4 release flags from `src/buster/app/drivers.flags` and
`BUSTER_HOST_ARCH=vector ./build.sh print-host-flags`.

## Price the target first

The 22 December budget in #4961 puts SQLite at 153.4 user instructions per expanded token, 0.961
branch misses per token, 2.30 IPC and about 70 cycles per token including a cold start. Its body
stage owned 22.1 M of 47.2 M cold cycles. Erasing those cycles would yield 1.88×. Erasing lexing,
interning and preprocessing together would yield 1.61×. Even cutting **both** of those pools in
half leaves 27.25 M cycles, or 1.73×. A 2× design retaining the rest would have to remove 59%
of the combined cost. A 10× design would have to replace some of the remaining stages as well.

At eight dispatch slots per cycle, a stream with one operation per instruction and no stalls
would still cost 19.2 cycles per token. This is a conditional budget for the old instruction
stream. Fusion, instructions with several operations, dependencies, instruction supply and memory
traffic all matter. At 25.6–35 cycles per miss, today's misses alone expose 24.6–33.6 cycles per
token. That cost overlaps other stalls. It must not be added to measured stage time. The old
profile also predates work on C diagnostics. Measure this pin before using the figures to decide.

## Experiment

Investigate whether the one-byte kinds can drive **several** grammar steps per lookup. The key
question is how much binding, stack state and emitter state can stay implicit until a consumer
actually needs it. Price construction, misses, rare cases and all code still needed for diagnostics.
On the input side, test consuming lexical masks at the producer instead of classifying a second
materialized token stream. Check the cost of those boundaries against the full byte and instruction
budget. Do not count the same misprediction or data movement twice.

Use a new process per source, one thread, resident source files, a new regular tmpfs ELF object and
no compiler state from another invocation. Sum over every translation unit for a project. Separate
native timing and instruction counting. Compare objects and diagnostics independently of timing.
Census and stage builds are for attribution only. Preserve the existing C driver, diagnostic and
object contracts, including the contents of emitted functions and relocations. Leave qualification
to the owner.

## Reprice on the pin

For this screening run on CPU 2 of the 9700X, the production driver starts from exec for each
source. Each cold row below uses medians of four complete counter rounds on the reference side
of the `pp2` comparison. Groups ran 100% of enabled time. The denominators and stage attributions
come from separate reference `buster-wf --perf-stages` runs, seven iterations of SQLite and five
of RAD Debugger. Driver construction, tracing code placement and process lifetime differ. Use
stage costs as estimates and leave the residual unassigned. No stage is charged twice.

| Measured reference | SQLite | RAD Debugger |
| --- | ---: | ---: |
| Expanded tokens | 671,742 | 2,935,264 |
| User instructions per token | 158.30 | 171.34 |
| User branch misses per token | 0.950 | 0.441 |
| User IPC | 2.29 | 3.02 |
| Child cycles per token, including kernel | 74.70 | 66.33 |
| Kernel cycles per token | 5.65 | 9.52 |
| Cold user cycles, M | 46.38 | 166.77 |
| Cold kernel cycles, M | 3.79 | 27.93 |
| Warm lex + intern + preprocess cycles, M | 8.86 + 3.82 + 5.36 | 26.46 + 21.79 + 22.03 |
| Warm body cycles, M | 22.20 | 60.32 |
| Warm structure + file scope cycles, M | 0.69 + 2.22 | 3.87 + 17.29 |
| Warm encoding + ELF cycles, M | 1.85 + 0.40 | 5.12 + 1.93 |
| Warm stage sum / uninstrumented user cycles, M | 45.48 / 45.37 | 158.81 / 163.39 |
| Warm retired ops, M | 99.1 | 460.6 |

A child-cycle budget excludes the parent's launch work. Holding kernel cost constant, doubling
throughput would leave **31.70 and 23.65 user cycles per token**. Keeping the instruction streams
would take 4.99 and 7.25 IPC. Even perfect use of eight dispatch slots with today's measured
retired operations would consume about 18.44 and 19.62 cycles per token. This conditional floor
ignores wrong-path work. At constant miss counts, 25.6–35 cycles per miss expose 24.33–33.27
and 11.30–15.44 cycles per token. Don't sum these two bounds. At 10×, SQLite would have just
1.82 user cycles per token and RAD's kernel work alone would exceed its budget.

| Counterfactual with all other cycles fixed | SQLite | RAD Debugger |
| --- | ---: | ---: |
| Erase all body work | 1.79× | 1.45× |
| Erase lexing, interning and preprocessing | 1.56× | 1.57× |
| Halve both pools | 1.67× | 1.50× |
| Fraction to remove from both pools for 2× | 62.4% | 74.5% |

Each speedup divides cold child cycles by those cycles less the estimated saving. The last row
divides half the child cycles by the sum of those two stage pools. A different algorithm
can change these costs. For musl, the same cold sample gave 747 M
user and 699 M kernel cycles, and for c-testsuite 65 M and 76 M. Preserving those kernel costs
puts 2× close to the limit for musl and beyond it for c-testsuite before any launch overhead.

The body is the primary instruction delivery problem. With 32 KiB of L1 instruction cache, the body
accounts for 221 K of 374 K measured L1I misses and 3.89 M of 6.69 M op-cache misses on SQLite.
On RAD the corresponding counts are 859 K of 1,290 K and 12.60 M of 20.93 M. For data access,
SQLite's interner has 140 K L1D misses versus the body's 181 K, and RAD's has 888 K versus 839 K.
Those misses include L2 hits. Counts do not assign separate cycles to memory stalls. This motivates
attempts to remove control transfers in the body and to avoid dependent address construction in name
handling. The actual savings have to survive a complete source-to-object comparison.
