# Branch sizing

`src/buster/compiler/branch_sizing.c` chooses the form of each branch inside a
function before the function is encoded: the 2-byte rel8 form (`EB rel8`,
`7x rel8`) where the displacement fits in [−128, 127], and the rel32 form
(`E9 rel32`, `0F 8x rel32`, 3 and 4 bytes longer) where it doesn't
([#144](https://github.com/buster14a/buster/issues/144)). It is what the
roadmap calls branch relaxation, and what `docs/x86-64-encoder.md` ("Labels")
leaves for a pass before encoding. This document records the contract, the
design, the statistics of compiled code that the benchmark's functions follow,
and the Zen 5 measurements behind each choice.

## Contract

Contracts 1 and 2 of
[the coordination comment on #135](https://github.com/buster14a/buster/issues/135#issuecomment-6293200394):

- **Input:** a function's `X86Instruction` records, every branch to a label
  in its rel8 form (`JMP_REL8` or one of the 16 `Jcc_REL8`) with displacement
  0, and two u32 columns: the branch records' indices, ascending, and each
  branch's target, the index of the record its label marks (the record count
  for the function's end). Calls and other symbolic operands are records
  marked `BUSTER_X86_FORM_FIXUP`, which sizing leaves alone, and it never
  changes an index, so `link.c`'s references stay valid.
- **Output:** each branch's final form and displacement in its record, so
  that every rel8 is in range and `x86_validate` passes; each record's offset
  in a u32 column, and the function's length. The caller then encodes the
  records with `x86_encode` (and its fixup ends) and adds their fixups with
  `link_add_code_fixups`.
- **Lengths** come from `x86_measure`, which gives the offsets and total
  length of the same valid 64-bit-mode records without a machine-code buffer
  ([the encoder's contract](x86-64-encoder.md#lengths-without-bytes)).

`size_branches` has one implementation, the vector one: #2924 removed its
scalar twin, `size_branches_scalar`, after
[the gate](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/scalar-paths-removal-2924-2026-11-17)
measured the vector path 6.4 to 20 times as fast in every row. #2946 tracks
the rank and write phases on small functions. The tests' oracle is their own
relaxation over the records. Like `x86_encode`, `size_branches` is an internal
function of the code generator: it takes what `branch_sizing_validate` accepts
and checks nothing about it in its loops, as the owner decided for the encoder in #182
("validation belongs to the tests and to debugging"). `branch_sizing_validate`
checks the record count, then each branch in order (its index below the count
and above the one before, its target at most the count, its form a branch's
rel8 one, without a segment override or the fixup flag), then every record
with `x86_validate`, and reports the first error. Sizing fails only on what
costs nothing to check: more records than `x86_encode` takes, a function
that could pass `INT32_MAX` bytes with every branch long, or no scratch
memory; then the records are as they were.

`branch_sizing_validate_branches` is that check without `x86_validate`: the
record count, then each branch, with the same first error, taking records
`x86_validate` would reject. It is for a code generator whose records are valid
by construction, but whose branch columns sizing still reads and writes by: an
index or a target past the function would have it read and write outside
the records and the offsets. The C driver's emission ran it on Tier 0's code
until #5156 deleted both, and ran `x86_validate` only under `--verify` (#532).
On the 9700X, `-c` of the frozen `sqlite3.c` wrote the same object with either
check. #520's stage clock put the driver's branch sizing at 5.620 ms with `x86_validate` of every record,
14.4 times `x86_encode`'s 0.389 ms of the same records. With the columns alone
it took 0.517 ms, 1.33 times the encoder's time. The whole compile was 5.9 ms
(3.1%) faster against main, and 5.0 ms faster on one executable with a switch
between the checks, in 133 M fewer user instructions ([the
record](https://github.com/buster14a/buster-performance/tree/518da9bd10a7e23b2d84bdd783f6feb0a6bceab7/docs/measurements/branch-columns-532-2026-10-27)).
It takes 16 branches at a time: masks of the indices that aren't
below the count or above the branch before (the vector before's last lane, by
`valignd`), of the targets past the count and of the forms that aren't a
branch's, then the first lane with an error, whose error is the first in the
contract's order (the index's, the target's, the form's). It gathers the forms only
for the records below the count, and looks each up in a bitmap of the 17 forms
over the 512 form numbers from `JMP_REL8`'s: `vpermd` takes the dword and
`vprorvd` rotates the form's bit to bit 0. It is `branch_sizing_validate`'s
first part; its scalar twin, `branch_sizing_validate_branches_scalar`, went
with #2924.

## Results

The results below are from the original branch-sizing implementation, before
[#305](https://github.com/buster14a/buster/issues/305) introduced lengths-only
measurement. They describe its encode-and-discard lengths phase and are kept
as historical evidence. The current implementation's comparison and
reproduction commands are in
[the lengths-only refinement record](https://github.com/buster14a/buster-performance/blob/a00d16e47b6f1090b8a0424ab0dd8cb4e6016713/docs/measurements/x86-lengths-2026-10-23/refinement.md).

On the Ryzen 7 9700X, CPU 2, `benchmark-branch-sizing`'s medians, in cycles per
record (instruction). Each row is a pool of about 262,000 records of generated
functions: shaped like clang's code (see "Compiled code"), tier 0's like -O0's
and optimized ones like -O2's, of the records the row's number says or, for
`mix`, of sqlite3's -O0 function sizes; and chains of 1,000 links. `x86_encode`
is the caller's encode of the same records after sizing, the reference.

| Row | Functions | Long branches | Rounds | `x86_encode` | `size_branches` | `size_branches_scalar` | Sizing ÷ encode | Vector ÷ scalar |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| tier0-mix | 2,814 | 21.8% | 1.42 | 4.02 | **7.63** | 12.08 | 1.90 | 1.58 |
| tier0-40 | 6,554 | 4.9% | 1.20 | 4.35 | 8.91 | 9.87 | 2.05 | 1.11 |
| tier0-250 | 1,049 | 25.9% | 2.11 | 3.26 | 5.71 | 10.67 | 1.75 | 1.87 |
| tier0-2000 | 132 | 32.1% | 2.73 | 3.22 | 5.24 | 10.27 | 1.63 | 1.96 |
| tier0-10000 | 27 | 34.3% | 3.11 | 3.19 | 5.47 | 10.48 | 1.72 | 1.92 |
| optimized-40 | 6,554 | 5.6% | 1.28 | 4.30 | 9.53 | 11.65 | 2.22 | 1.22 |
| optimized-250 | 1,049 | 32.8% | 2.25 | 3.26 | 6.21 | 12.94 | 1.91 | 2.08 |
| optimized-2000 | 132 | 40.5% | 2.92 | 3.23 | 5.70 | 12.61 | 1.77 | 2.21 |
| optimized-10000 | 27 | 42.8% | 3.22 | 3.19 | 5.99 | 12.85 | 1.88 | 2.15 |
| chain-forward | 18 | 100% | 5 | 3.14 | 14.01 | 42.30 | 4.46 | 3.02 |
| chain-backward | 18 | 100% | 5 | 3.14 | 14.06 | 42.63 | 4.47 | 3.03 |

- `size_branches` costs 1.63 to 2.22 times an encode of the same sized
  function (1.90 on the mix), and the first round's `x86_encode`, its lengths
  phase, is 58% of it on the mix: sizing proper costs about 3.2 cycles per
  record there, and 2.0 on functions of 2,000 records.
- The vector path is 1.87 to 2.21 times its scalar twin on functions of 250
  records and more, 1.58 times on the mix, and 1.1 to 1.2 times on functions of
  40, whose costs are the calls' and the gathers' latency more than their work.
- A chain of 1,000 branches, each pushed out of range by the next (a round per
  link), costs 14.0 cycles per record, 3 times less than the scalar twin:
  linear, through the worklist.
- Every result is the test's reference's (relaxation over the records, as an
  assembler does it) and GNU as's: on 404 functions with 98,920 long branches,
  its relaxation of the same functions printed with labels gives the same
  bytes.

## Design

### Branch space

The rounds work on the branches alone. With every branch short, branch k (at
record r_k, aiming at record t_k) has the displacement

    D0_k = offset(t_k) - offset(r_k) - 2

that `x86_measure`'s offsets give (the first round's lengths). With growths g
(0 for a short branch, 3 for a long jmp, 4 for a long jcc) and P their
exclusive prefix sums over the branches, its displacement is

    d_k = D0_k + P[rank_k] - P[k + 1]

where rank_k counts the branches before record t_k. This difference is the net growth between
a branch’s end and its target. For a backward branch (rank_k ≤ k) it includes
the branch’s own growth with a negative sign. So a round is one pass over the branches, 16 at a time:
gather P at the ranks, compare the displacements with the rel8 range into a
mask, grow the masked branches (a long branch stays long), and take the next
round's prefix sums with in-register scans (four `valignd` and adds, and the
last lane carried). P is double-buffered: a round reads the one and writes the
other. The offsets change once, at the end.

A displacement's magnitude only grows with the growths in its span, so the
rounds grow a branch only when it is out of range with lengths no longer than
the smallest fixpoint's: every order of growing ends at that fixpoint, the
unique smallest one, which is also GNU as's (it starts every branch short and
grows the ones out of range until none is). The rounds use the previous round’s growths for every target.

### A short branch's reach, and the worklist

Every branch is at least 2 bytes, so one with 64 branches or more between it
and its target is out of range with all of them short and grows in the first
round. A branch that is short after that has at most 63 branches in its span:
a growth can change only the displacements of the short branches within 63
branches of it, and their displacements are sums of at most 64 growths.

Each round settles the branches whose spans held a branch that grew in the
round before, so a chain of branches each pushed out of range by the next takes
a round per link: quadratic, if the rounds went on. Past
`BUSTER_BRANCH_SIZING_ROUNDS` rounds, `branch_sizing_worklist` grows the rest
one branch at a time: it marks, in a bit per branch, the short branches whose
spans hold a branch the last round grew (found by comparing the two prefix
buffers), takes the lowest marked branch, sums the at most 64 growths in its
span, and if it is out of range grows it and marks its own neighbours. A
verification round follows. Each growth costs a bounded amount of work, so
sizing is linear in the branches whatever the function's shape. It marks 16
neighbours at a time (their indices and ranks against the grown branch's, and
their growths against zero, as a mask).

### Ranks

If the first round leaves all branches short, each final displacement equals D0.
When all branches fit in one 16-lane packet, setup scatters these displacements
directly into the records. The function keeps the offsets from `x86_measure`.

- **Fewer than 512 records and at most 16 branches.** Each subsequent round
  visits the long branches in the packet. A long branch contributes its
  growth to every target whose record index is strictly greater than the
  branch's index. A masked vector add accumulates these contributions for up
  to 16 targets together. This computes P at each target directly. Only the
  worklist needs target ranks, which it computes on entry by counting
  preceding branch records.
- **Fewer than 512 records and more than 16 branches.** A register holds
  the branch bits for up to sixteen groups of 32 records. Each target's rank
  comes from the group's exclusive count and the population of its bits
  below that target. The offsets pass reuses the table.
- **Larger functions** build the bits from a byte map with `vptestmb` (64
  records at a time), gather each target's entry as a qword (8 at a time) and
  count with `vpopcntd` (`branch_sizing_ranks_table`).

The first #2946 refinement replaced a byte map previously built for every function. That map cost a `memset`, a store per branch
and a 64-byte load of those stores, then gathers of the table just stored. The
first register build took 4.2 and 4.7 cycles per branch on the 40-record rows
against 5.3 and 6.2, and 2.0 to 3.3 on the rows of 250 records and the mix
against 3.6 to 4.7, below the removed scalar path's figures in nine of the
eleven rows.

### Offsets

Each record's final offset is its first round's plus P at its rank. In the
single-packet case below 512 records, every record after a long branch
through the next long branch receives the same increment. Masked updates
apply that increment to 16 offsets at a time and stop at the record count.
For functions that built the rank table, the pass starts at the table entry that holds the first long branch, since the records
before it keep theirs. It takes 16 records at a time: the branches
before them come from the table, the branches among them before each record
from a `vpopcntd` of their branch bits masked per lane (at most 15), and a
`vpermd` looks each one's P up among the 16 from there. No step waits for the
one before.

### What a small function stores

The benchmark times a phase as the difference between a run through it and a
run that stops before it, so a phase pays for every store before it that
hasn't reached the cache. On functions of 40 records, where most functions
settle in the first round, that made the last phase, the write, measure 2 to 3
times the removed scalar path's cycles with the same code. Setup stored six
512-bit columns per 16 branches, two of them across a cache line; two are gone
(#2946):

- D0 is no longer copied into the displacement column, which the rounds write
  and which the write reads only after a round.
- The round before's prefix sums are no longer zeroed. Only
  `branch_sizing_worklist` reads them, and it is only reached from the first
  round when the round limit is 1 (the tests'), where `branch_sizing_run`
  zeroes them for it.

A function whose branches stay short keeps all its measured offsets. With more
than one packet it reads D0 for the final write.

Each relaxation round counts the long branches from its 16-lane growth masks.
The final write stores forms and displacements in branch order.

The earlier separate write stored every form, including `form + 0` for a short
branch. Skipping those form stores in that loop made sizing 1.5% faster and the
caller's sizing and encoding together (`size_encode`) 5 to 6% **slower** on
the 40-record rows: the encode reads every record's form straight after.

### What a pass of 8 branches cost

The write's loop ends at a branch the predictor misses 0.64 times per function
of 40 records, since their branch counts vary. Taking 8 branches a pass, with
the lanes past the last storing to sink records so that every pass stores 8,
removed those misses (perf: 836,000 extra mispredicts over the pool to 48,000)
and took 0.3 cycles per branch off this phase. It is not in the module:
`size_encode` was 1 to 5% slower in nine of the eleven rows, because stores to
8 records at once leave the encode after them more to wait for. Nor is a
2-byte mask of the jmps per 16 branches in place of the growth-if-long column,
which was slower in every row measured (60.80 against 60.28 cycles per branch
on tier0-40), or a pass of its own after setup for the growth columns and the
first prefix sums, which made the ranks and the write measure less but cost
the functions of 250 records 2% of the whole path.

### What the phase figures mean

The first register-table refinement measured 4.2 cycles per branch on tier0-40 and 4.7 on
optimized-40, above the removed scalar path's 2.7 and 3.4, and the write 7.2
and 6.5 against 3.0 and 2.0, although the whole path is 4.7 and 5.4% faster
there than before that refinement (4.1% on the mix) and the caller's sizing and encoding
together 3.0 and 3.7% faster (3.3% on the mix). The
figures hold the stores of the phases before them: with the growth columns
moved into a pass of their own, the same ranks code read 1.2 to 1.5 cycles per
branch, and with an `mfence` closing every run, so that each phase pays only
for its own stores, the write read 3.6 to 3.9 with the 8-branch passes above.
The [small-function measurements](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/branch-sizing-small-2946-2026-11-23) record these earlier experiments and the comparison with direct target growth.

### Lengths and memory

The lengths phase passes the whole function to `x86_measure`, which computes
16 records' lengths at a time and writes their offsets directly. It reads
only the template flags needed for length, shares the encoder's length rules,
and omits machine-code assembly and stores. There is no encoded-byte scratch
column, `BUSTER_BRANCH_SIZING_CHUNK`, or pass to rebase chunks' offsets. It
produces the same initial offsets and total length as `x86_encode`.

The branch map, ranks, growths, prefixes and worklist still come from one push
on the thread's scratch arena (lane.c), cut into cache-line-aligned columns,
before the lengths phase. The caller retains the offsets and encodes the
sized records once to produce the final machine code and fixup ends.

## Current benchmark

`benchmark-branch-sizing` retains the workload rows described below and
accepts:

```text
./build/compiler benchmark-branch-sizing [--seed N] [--rounds N] [--only ROW]
    [--measure NAME] [--samples N] [--after-scalar MS]
```

With no `--measure`, it reports `x86_encode` of already-sized records,
`size_branches`, and `size_encode`, followed by the phase comparisons. `size_encode` sizes each function and immediately encodes
its final records in the same timed interval; it checks that encoding returns
the sized length. Both encoding rows produce offsets without collecting
fixup ends. Adding the separately timed sizing and encoding rows does not
measure the combined interval.

`--only ROW` selects a workload, `--measure NAME` isolates one entry or one
path through a phase (for example, `vector-lengths`), and `--samples N`
changes the default 21 samples. `--after-scalar MS` keeps the core busy with
scalar work (an FNV-1a hash of the pool's records) for at least that many
milliseconds before every recorded sample, outside its timed interval. A
nonzero value, at most 1,000 ms, requires one isolated measurement. For
example, under the benchmark host's
lock and pinned to an allowed CPU:

```sh
taskset -c 2 ./build/compiler benchmark-branch-sizing --only tier0-mix --measure size_encode --samples 21
taskset -c 2 ./build/compiler benchmark-branch-sizing --only tier0-mix --measure vector-lengths --samples 21 --after-scalar 100
```

Each sample processes the pool in groups, restoring and reading each group's
records outside the timed interval. The benchmark reports median nanoseconds
per record with p10 and p90, using `CLOCK_MONOTONIC_RAW`, as well as cycles per
branch and per record and IPC when hardware counters are available. It
subtracts the measured clock and counter-read overhead. Nanoseconds remain
available when `perf_event_open` is denied; zero cycles or IPC in that case
do not describe the processor's throughput. The default phase table reports
differences between cumulative phase medians, in both cycles and nanoseconds
per branch.

Compare old and new versions with the same workload, harness and conditioning,
and include `size_encode` when assessing the effect on the caller. The
"Results" (above) and "Zen 5's costs" (below) sections are historical: their scalar
columns are the path #2924 removed.

## Compiled code

The benchmark and the tests generate functions (`branch_sizing_generate.c`)
until the code generator's exist (#136). Their shapes follow what clang 23
makes of sqlite3 3.53 and Lua 5.4.8 (`clang -c` at `-O0` and `-O2`, read back
with `objdump -d -r`: every direct `jmp` or `jcc` whose target is inside its
function, by the instruction its target is):

| | sqlite3 -O0 | Lua -O0 | sqlite3 -O2 | Lua -O2 |
| --- | ---: | ---: | ---: | ---: |
| Functions | 2,603 | 1,052 | 1,576 | 635 |
| Instructions | 236,385 | 65,216 | 248,719 | 51,740 |
| Instructions per branch | 7.94 | 11.16 | 5.99 | 7.85 |
| jmp | 43.7% | 46.0% | 27.7% | 29.8% |
| Backward | 5.5% | 5.3% | 22.4% | 23.9% |
| Long (rel32) | 22.5% | 16.2% | 35.2% | 28.6% |
| Distance, median (instructions) | 8 | 8 | 17 | 16 |
| Distance, 90th percentile | 102 | 53 | 228 | 127 |
| Distance, 99th percentile | 3,440 | 1,639 | 4,340 | 793 |
| Bytes per instruction | 4.10 | | 4.00 | |

Long branches are rare in small functions and common in large ones: in
sqlite3 at -O0, 2.9% of the branches of functions of 16 to 63 instructions,
21.0% of 64 to 255, 27.5% of 256 to 1,023, 32.6% of 1,024 to 4,095 and 35.1%
past that; at -O2, 3.9%, 26.0%, 40.2%, 44.7% and 56.1%. Half the functions
have at most 41 instructions, but most instructions are in functions of 64 to
1,023.

The generator's compiler-like shape takes a branch every `branch_period`
records, a jmp `jmp_per_mille` times in a thousand, a target within `near`
records (or, `far_per_mille` times in a thousand, within the function's size)
at a distance whose logarithm is about uniform (an octave, then a distance in
it), backward `backward_per_mille` times in a thousand. The benchmark's tier 0
profile (a branch every 9 records, 45% jmp, 5.5% backward, near 64, far 15%)
gives functions of 40, 250, 2,000 and 10,000 records 4.9%, 25.9%, 32.1% and
34.3% long branches, against -O0's 2.9%, 21.0% to 27.5%, 32.6% and 35.1%; its
mix of sqlite3's -O0 function sizes (the table of quantiles in
`branch_sizing_benchmark_sizes`, 90.8 records per function on average, as
sqlite3's) gives 21.8% against 22.5%, at 4.06 bytes per record against 4.10.
The optimized profile (a branch every 7 records, 29% jmp, 23% backward, near
128, far 20%) gives 5.6%, 32.8%, 40.5% and 42.8%, against -O2's 3.9%, 26.0% to
40.2%, 44.7% and 56.1%: close, if a little short on the largest functions.

## Zen 5's costs, measured (historical)

This section records the implementation before #305: its lengths phase
encoded and discarded bytes, and both sizing paths used `x86_encode` there.
The phase costs and chunk-size sweep below are historical; the current
lengths-only path has no chunk-size setting.

Every number here is a median of `benchmark-branch-sizing` on the 9700X, CPU 2,
and every comparison was run three times in turn under the machine's lock
(the same build measures within about 1.5% from run to run, so smaller
differences are noise).

### The benchmark's method

A sample sizes a pool of about 262,000 records of different functions, a group
of at least 2,048 records at a time, around rdpmc reads of this thread's cycles
and instructions (66 cycles a read pair, subtracted). Before each group,
outside the time, the branches' records are put back as generated (or, for the
reference `x86_encode`, as sized, the records the caller encodes; the warm-up
checks that every whole run comes to the sized functions' lengths) and the
group's records and branch columns read, so that they are in cache as a
function the code generator has just written is. The pool is larger than the
branch predictor learns: the first version sized a pool of 33,000 records 13
times a sample, and the scalar path's offsets phase ran three times faster
there (11.5 cycles per branch) than on a pool of 137,000 (33.9), its branches
learnt. A phase's cost is the difference between runs that stop after it and
before it (`branch_sizing_benchmark_through`, which runs `branch_sizing_run`'s
phases in its order, checked to give the same records and offsets).

### The phases

In cycles per branch, and the whole run in cycles per record:

| Phase | tier0-mix vector | scalar | tier0-2000 vector | scalar | optimized-2000 vector | scalar |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| lengths (the first round's `x86_encode`, and the columns) | 39.87 | 39.84 | 28.66 | 28.49 | 22.37 | 22.25 |
| setup (D0 and the first round) | 8.55 | 23.33 | 4.23 | 18.69 | 4.15 | 21.61 |
| ranks | 4.90 | 6.28 | 2.91 | 1.40 | 2.67 | 3.57 |
| rounds | 4.33 | 12.48 | 5.75 | 18.30 | 6.20 | 22.62 |
| offsets | 5.54 | 16.88 | 3.45 | 16.64 | 2.71 | 13.34 |
| write (the records) | 4.46 | 3.01 | 1.92 | 0.53 | 1.96 | 1.13 |
| whole, per record | 7.51 | 11.30 | 5.24 | 9.40 | 5.70 | 12.03 |

A phase's cost here is what it adds in its place, not what it costs alone: the
scalar setup leaves the core idle enough that the scalar ranks phase measures
1.4 cycles per branch after it, though the vector path, given that same
function, takes 5.4 (see "What was tried"). The write phase is the same code on
both paths. The lengths phase is the encode, plus the per-call costs (the
scratch columns, the chunks) that small functions feel: about 10 cycles per
branch over the caller's encode on 40-record functions (about 40 a call), 3.6
on the mix, and none measurable on large ones. The vector path's setup does
three gathers per 16 branches (the branch records' offsets, the targets' and
the forms), the ranks phase two of 8 qwords, and each round one.

### What was tried

The handoff of #144 proposed two alternatives to the vector path's gathers,
which the benchmark keeps as paths of its own (`compress` and `window`), each
checked to give the same records and offsets. Whole runs, in cycles per record:

| Row | vector | compress | window |
| --- | ---: | ---: | ---: |
| tier0-mix | **7.51** | 7.83 | 7.64 |
| tier0-40 | **8.92** | 9.55 | 9.04 |
| tier0-250 | **5.78** | 5.84 | 6.08 |
| tier0-2000 | 5.24 | 5.46 | **5.08** |
| tier0-10000 | 5.49 | 5.65 | **5.26** |
| optimized-40 | **9.54** | 10.14 | 9.70 |
| optimized-250 | **6.22** | 6.50 | 6.57 |
| optimized-2000 | 5.70 | 5.85 | **5.44** |
| optimized-10000 | 6.01 | 6.15 | **5.69** |
| chain-forward | 14.04 | 14.24 | **13.63** |
| chain-backward | 14.09 | 14.29 | **13.69** |

- **compress**: setup takes the branch records' offsets compressed out of the
  offsets column by the branch map (`vpcompressd`, 16 records at a time) in
  place of their gather, building the map for it, which the ranks phase then
  reuses. Building the map in every function costs more than the gather it
  replaces (setup 15.29 against 8.55 cycles per branch on the mix), and the
  ranks phase's saving (2.24 against 4.90) is only for the functions where a
  branch grew. Slower on every row.
- **window**: the rounds after the first take a short branch's P at its rank
  from the 144 prefix sums around its block of 16 (four `vpermi2d` and a
  `vpermd`; its rank is within 63 branches of it) in place of a gather, and a
  last pass gathers the long branches' displacements, which the window doesn't
  reach. It pays where functions take three rounds or more (3% to 5% faster on
  2,000 and 10,000 records) and loses where they settle in two (1.3% to 6%
  slower on 40 and 250 records, 1.8% on the mix): the last pass is a gather
  pass of its own. A dispatch by size could take the gain on large functions;
  not done, for less than 1% on the mix.
- **Masked gathers**: a `vpgatherdd zmm` costs the same 13 cycles or so with
  0, 1, 4, 8 or 16 lanes active (a loop of independent gathers from L1), so
  masking the lanes that don't need one saves nothing; skip the gather or
  replace it.
- **The rank table without the byte map**: building the table's bits as the
  scalar path does (in a register, branch by branch) rather than from a byte
  per record read 64 at a time, with the ranks looked up 16 at a time or one
  at a time, cost the vector path 4.71 and 5.45 cycles per branch in the ranks
  phase on tier0-2000, against the byte map's 2.89 (3% to 4% on the whole).

What was kept, each against the version before it:

| Change | tier0-mix | tier0-40 | tier0-2000 | chain-forward |
| --- | ---: | ---: | ---: | ---: |
| One push for every column, offsets without a carried sum | 8.11 → 7.80 | 9.58 → 8.89 | 5.57 → 5.33 | |
| Offsets by `vpermd` from the table, not a scan | 7.67 → 7.60 | 8.88 → 8.80 | 5.29 → 5.16 | |
| The worklist's marks 16 at a time, the worklist out of line | 7.62 → 7.68 | 8.86 → 8.89 | 5.20 → 5.20 | 54.07 → 15.01 |

The scalar mark ORed into its dirty word once per neighbour, so each waited for
the store before it; gathering the marks in a register first helped one chain
and slowed the other (a 127-iteration loop's code moves with small changes),
so the vector path marks 16 at a time. Inlined into `branch_sizing_run`, that
worklist changed how clang allocated the hot phases' registers, and functions
that never reach the worklist were sized up to 20% slower; out of line, they
are as before.

### Tuning

- **`BUSTER_BRANCH_SIZING_ROUNDS` = 4.** The benchmark's functions shaped like
  compiled code take at most 4 rounds, so from 4 up the limit changes nothing
  for them, and each round before the worklist costs a chain a pass over its
  branches. In the rounds phase, in cycles per branch:

  | Limit | 2 | 3 | 4 | 5 | 6 | 8 |
  | --- | ---: | ---: | ---: | ---: | ---: | ---: |
  | tier0-10000 | 10.25 | 7.32 | 6.97 | 6.97 | 6.96 | 6.97 |
  | optimized-10000 | 10.65 | 8.08 | 7.40 | 7.39 | 7.39 | 7.38 |
  | chain-forward | 138.2 | 141.2 | 145.1 | 148.1 | 152.8 | 159.2 |
  | chain-backward | 139.2 | 142.0 | 146.1 | 149.0 | 153.1 | 160.0 |

  With 2, 25 of tier0-10000's 27 functions reach the worklist; with 3, 2 of
  them.
- **Former `BUSTER_BRANCH_SIZING_CHUNK` = 1,024.** The old lengths phase,
  in cycles per branch:

  | Chunk | 256 | 512 | 1,024 | 2,048 | 4,096 | 16,384 |
  | --- | ---: | ---: | ---: | ---: | ---: | ---: |
  | tier0-10000 | 29.95 | 28.01 | 29.07 | 29.06 | 28.85 | 28.66 |
  | tier0-mix | 40.59 | 40.07 | 39.85 | 39.78 | 39.94 | 39.49 |

  Within the noise from 512 up (the caller's `x86_encode`, the same code in
  every build, moved 1.4% between them), and 256 a little slower on large
  functions. 1,024 keeps the buffer at 15 KB.

## Correctness

`./build/compiler test-branch-sizing` ([Branch sizing tests](commands/branch-sizing.md#branch-sizing-tests)): every
function sized is one `branch_sizing_validate` accepts, and each result must be
the reference's (relaxation over the records, each record
re-encoded by `x86_encode`), pass `x86_validate`, have
`x86_encode`'s offsets and length, aim every branch at its label's
record, and be long exactly where a rel8 can't reach. The checks cover every
form number, `branch_sizing_validate`'s errors at every place, probes at every
displacement around both rel8 limits over branches that grow or don't, random
functions of every shape (with filler of every form, and with other round
limits), chains of 1 to 1,000 links both ways, every column ending at a
`PROT_NONE` page, and no scratch memory to spare. `branch_sizing_validate_branches`
must take every function sized, give each of `branch_sizing_validate`'s errors
but `x86_validate`'s on every form number and at every place, give the
contract's first error (as the test states it, with the forms from the form
table) on random functions broken 0 to 3 times at random, and stay inside
columns that end at `PROT_NONE` pages. With `--cross-check`, GNU as
relaxes 404 of the functions printed as source with labels, and its bytes must
be `x86_encode`'s of the sized records.

## Next steps

- **Real functions**, once the code generator emits them (#136): the
  benchmark's rows for its output and the corpora.
- **Retaining first-round bytes as an alternative.** Where no branch grows
  (most small functions), a full first-round encode could supply final bytes
  except for the displacements, which the caller could patch. The current
  lengths-only path produces no such bytes; this alternative would change
  contract 1's output and must be compared on the combined sizing-and-encoding
  cost.
- **The window rounds for large functions**, behind a dispatch by size (see
  "What was tried").
- **Loop-head alignment** with multi-byte NOPs, which changes offsets and so
  belongs in the same rounds, and the forced-disp32 record bit, both outside
  #144.

## Boundary audit #298

Audit pin: `42630114aeb0553c3e2fabfd7fe9bc84b0ce6126`;
[scope and evidence](simd-boundary-audit.md).
[The source contract](https://github.com/buster14a/buster/blob/42630114aeb0553c3e2fabfd7fe9bc84b0ce6126/src/buster/compiler/branch_sizing.c#L4)
is implemented: Tier 0/test records and sorted u32 branch/target columns →
`x86_measure` offsets → branch-space rank/prefix rounds → bounded worklist if
needed → final record forms/displacements and u32 offsets → `x86_encode`.
Fixup references and source side tables remain indexed by the unchanged record
order. Future scheduler consumers must remap those columns before this stage.

The input is one complete function, valid under `branch_sizing_validate`;
records and offset output are separate, and branch/target arrays have exactly
`branch_count` logical elements. Natural typed alignment suffices; caller
padding is not required. Internal scratch is explicitly allocated, with checked
count/INT32_MAX extent. Failure leaves records unchanged and offset contents
unspecified. A target equal to record count means function end. Initial short
branches and zero displacements are producer obligations, not repaired inputs.

Sixteen-branch vector rounds do not change the semantic batch. Growth is
monotone to the same least fixpoint; late chains use the worklist. The producer
already exposes branch locations/targets, so no opcode search or disassembly is
needed to rediscover them. Ranks and distances depend on the chosen lengths and
are derived here once. Arbitrary independent function chunks cannot decide
branches that cross chunk boundaries.

Disposition: retain the **eliminated** full-encode/discarded-byte handoff.
`x86_measure` replaces old encoded scratch/chunk rebasing; the caller emits
machine bytes only after sizing. `test-branch-sizing` covers independent
fixed-point expectations,
GNU as, partial/guarded arrays, exhaustion and long chains. Existing matched
[qualification](https://github.com/buster14a/buster-performance/blob/a00d16e47b6f1090b8a0424ab0dd8cb4e6016713/docs/measurements/x86-lengths-2026-10-23/refinement.md) distinguishes
complete sizing/encoding from kernel screens. Future source-driven selection /
scheduling + sizing + encoding totals remain [#136](https://github.com/buster14a/buster/issues/136)/[#138](https://github.com/buster14a/buster/issues/138)/[#145](https://github.com/buster14a/buster/issues/145), with preparation,
allocations, scratch, fallback and code quality included.
