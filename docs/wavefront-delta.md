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
