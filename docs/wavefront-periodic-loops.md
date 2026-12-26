# Skipping periods of counted integer loops

`buster-wf-opt -O2 -fperiodic-loops` can finish a loop whose counters never return
to an earlier value. It proves which changes to those counters leave the next
step's decisions unchanged. A runtime test then looks for **that relation**
between two states of this invocation. When it holds, the program computes
all the skipped updates, including changes in the cost of each period.

The option is experimental and off by default. It affects generated programs
at optimization levels above zero. The lean `buster-wf-cc` path is separate.
Build the [optimizing driver](commands/wavefront.md) and try the fixture.

```sh
build/buster-wf-opt -O2 -fperiodic-loops --opt-verify --opt-strict --opt-report \
    -DBUSTER_TEST_LONG -c tests/wavefront/opt_exec/periodic.c -o build/periodic.o
clang -no-pie build/periodic.o -o build/periodic
timeout 5 build/periodic
```

`--opt-report` describes compiler decisions. `homes` counts the input state
variables, `tests` counts linear tests modulo powers of two, `fixed` gives a known
power-of-two period or zero, and `drift` flags a possible second difference.
`residue` means there is an additional unsigned remainder. `direct` means its
divisor gives the period without a search. These are static facts. Whether a
particular call takes the jump depends on the data.

## Why look for a relation

Consider this body, where all counters are unsigned and the two arrays can
contain arbitrary runtime data.

```c
for (unsigned long i = 0; i < turns; i += 1)
{
    unsigned long slot = (sent - received) & 255;
    sent += produce[slot];
    received += consume[slot];
    wait += sent - received;
}
```

Comparing the entire state would require the counters and the accumulated
waiting time all to repeat. Here the only equality needed is

```text
(Δsent − Δreceived) mod 256 = 0.
```

A repeated slot implies that the two rates repeat. The difference in the two
absolute counts can still grow, so each turn in the next period adds an extra
`Δsent − Δreceived` to `wait`. Multiplying the first period's waiting time by
the number of periods gives a wrong answer.

For example, use a two-slot ring with rates `produce = {3,5}` and
`consume = {2,2}`, starting from zero. The first period has two turns and adds
`(8,4,5)` to `(sent,received,wait)`. The next two periods add 13 and 21 to
`wait`. After three periods the waiting time is `3·5 + 3·2·(8−4) = 39`.
This small example illustrates the arithmetic. The emitted code keeps short
calls in the original loop.

## The proof the compiler constructs

A *home* is a B1 variable that can be read in a block and assigned on its
outgoing edges. Work in the product of the homes' unsigned word rings, one
per declared width. Include the induction counter in the vector `x`. Let `F`
be the straight-line work of one taken turn, including writes in the header.
The exit comparison on a taken turn is true. The count calculation separately
proves which turns are taken.

`wf_period_transfer` propagates one vector of coefficients per value. Given a
translation `d` of the input homes, the dot product of a value's vector and
`d` gives the change in that value modulo its width. Entry values have zero
change. Home `h` starts with unit row `e_h`.

* Addition, subtraction, complement, negation, multiplication by a constant
  and left shift by a valid constant act on the coefficients. Truncation keeps
  the low bits. The compiler models each block's home writes in parallel.
* To get through a general nonlinear operation, require equality of its
  inputs and give its result a zero row. Widening a narrower integer takes
  this rule too. For a constant AND mask, equality through its highest set
  bit suffices. Remainder by a constant power of two needs just the low bits.
* Require equality of every load address. Only ordinary integer reads can
  be copied. There are no stores, calls, atomic or volatile accesses in the
  copied turns. For a defined execution the same reads therefore return
  the same values. A different input on another call needs a new observation.
* An unhandled operation rejects the transformation. A special rule for a
  direct unsigned remainder has additional range guards described below.

These requirements form a list `C` of linear forms, each to be zero modulo
its own power of two. Divide out common factors of two, decreasing the
modulus accordingly. For identical or opposite rows at the narrower width,
the wider test implies the narrower one. Subtract the identity from the final
rows to obtain `N`. By induction on the operations, on two taken turns,

```text
C d = 0    implies    F(x + d) = F(x) + d + N d.
```

In particular no difference from a narrow coordinate can leak into a wider
word unnoticed. The conversion has to establish equality first. Rows are
eight lanes of 64 bits, one per possible home. Sparse composition walks
the mask of nonzero lanes, operating on a whole row at a time.

`wf_period_close` requires two more conditions on a candidate displacement.

```text
C (N d) = 0            N² d = 0
```

The first protects the next lookups when a difference itself changes.
The second prevents an unaccounted higher difference in a third total.
Together, for every integer `j`, `d + j N d` passes `C` and its image under
`N` is still `N d`. Thus for any admissible starting point `y`, translating
its input by `d` translates its state after `p` taken turns by `d + p N d`.

Now observe exactly `p` turns from an anchor `x` to `x + d`. Use the actual
difference of **all** the homes. Successive period increments are
`d, d + p N d, d + 2p N d, …`. This follows by applying the preceding
identity to each pair of successive periods. Summing gives the simultaneous
assignment in `wf_period_jump`.

```text
q = floor(turns remaining at anchor / p)
F^(qp)(x) = x + q d + [q(q−1)/2] p N d
```

`q` includes the observed copy. Compute the triangular number as
`(q >> 1) * ((q - 1) | 1)` in unsigned 64-bit arithmetic. Halving the even
factor first preserves the bit that would be lost by dividing a wrapped
product. Truncate each result to the corresponding home. This arithmetic
works even for `q = 2⁶⁴ − 1`. For signed source arithmetic the argument
concerns executions defined by C. It does not require the source program to
perform an overflowing signed operation.

## Unsigned remainder by an arbitrary divisor

For `x[h] % m`, where `m` is invariant, divisibility of a difference by `m`
does not generally survive a wrap modulo `2^w`. For one such dividend read
at the start of a turn, the search also requires

1. `N d` is zero in coordinate `h`.
2. Every observed turn leaves the dividend unchanged or increases it.
3. `d[h] % m == 0`.
4. `d[h] <= (MAX_h − anchor[h]) / q`, with `q > 0`.

Every interior observed dividend lies between the two endpoints. Translating
it by `j d[h]` for `0 <= j < q` preserves its residue and stays in range.
The same reasoning by induction now applies at every interior step. On a
decrease or an unsafe endpoint, the original loop resumes **after** the last
turn already executed. No step is run twice. A second unrelated remainder
uses the general equality rule.

When the sole test is `i % m` on a unit-step counter bounded by unsigned
`<` or `>`, the counter cannot wrap. Its period is exactly `m` as a safe
choice, regardless of the starting offset. The emitted test
`m - 1 < (turns >> 1)` in unsigned 64-bit arithmetic covers both a positive
divisor and room for two periods. A zero-trip loop need not have a nonzero
divisor or valid table pointers.

## Runtime schedule and costs

* With only low-bit tests on the induction counter use the largest required
  power of two `P`, or 1 for an empty list. Use the direct divisor in the
  special case above. Take the fast path only for at least two periods.
  Execute one period, apply the formula and finish fewer than `P` turns.
* Otherwise, below 128 turns use the original loop. For longer inputs,
  save the homes at elapsed counts `a = 0,1,3,7,15,…`, comparing each next
  state with the current anchor until count `2a + 1`. A window starts only
  while `a < floor(turns / 32)`. The probes cover fewer than one sixteenth
  of all turns on a miss. This bounds the number of instrumented turns,
  not their extra time.
* For a projected trajectory with a tail of length `μ` and period `λ`,
  a sufficient window begins at
  `a = nextPowerOfTwo(max(μ + 1, λ)) − 1`, if it fits the budget and the
  displacement passes all the guards. The work is then at most
  `a + λ + ((turns − a) mod λ)` original turns. Storage is constant in the
  trip count and table size. No copying or pre-scan of a table is needed.
* The emitted code has a second loop body, extra branches and often extra
  register saves. Short calls can regress. A long transient consumes the
  search budget and leaves linear work. Unpredictable trip counts and the
  cost of register spills matter even when the proof is cheap.

## Scope and implementation

[The pass](../src/buster/compiler/c_wavefront_opt_period.c) accepts one loop
in four or five blocks, with a straight entry, a pre-test, a straight body,
an optional increment block and a return. There must be 2–8 initialized
32- or 64-bit integer homes, at most 128 original rows, no phis and one
counter write of ±1. The bound is invariant. The accepted relations are
`!=`, signed or unsigned `<` with increment, and signed or unsigned `>` with
decrement. Distance uses unsigned subtraction at the counter width after
testing that the initial range is nonempty. This also handles a signed
range spanning zero. The original header does the final failed test and
any terminal decrement from `while (n--)`.

The pass refuses an expensive proof or a full temporary buffer. It allows
at most 16 tests, eight terms in the remaining tests, 16 terms including
the correction, and rejects an induction-only test wider than 24 bits.
The generated graph can add at most eight blocks and 320 instructions.
[Code generation](../src/buster/compiler/c_wavefront_opt_codegen.c) uses
an arena copy of B1, rebuilds its edges and loop information, then restores
the original for the inliner. With `--opt-verify` both B1 graphs and the
selected B2 result are checked. The verifier checks the IR and lowering.
The semantic evidence comes from the proof and execution tests.

[The execution fixture](../tests/wavefront/opt_exec/periodic.c) covers
feedback that would fool a one-index match, third differences, wrap in
and beyond the observed period, descending counters, short calls, null
pointers on empty ranges and huge counts. Runs of 2⁶⁰ turns, which end only if
the jump happens, cover the search with a second difference, the search with a
guarded remainder, and the period taken from the divisor. Their results come
from binary lifting, which looks for no period. An orbit longer than the
probe budget covers the miss. `wf_gates` checks the hit list
and compares its ordinary cases against Clang. It also checks the disable
flag and refuses side effects, nonunit stride and early exit.

## Relation to previous work

The anchor schedule follows [Brent's cycle search](https://en.wikipedia.org/wiki/Cycle_detection#Brent's_algorithm).
[Chains of recurrences](https://doi.org/10.1145/190347.190423) and
[LLVM scalar evolution](https://llvm.org/doxygen/classllvm_1_1ScalarEvolution.html)
provide precedents for algebraic treatment of loop values. Related work on
[ultimately periodic relations](https://doi.org/10.1007/978-3-642-14295-6_23)
and [loop acceleration in C verification](https://doi.org/10.1007/978-3-642-39799-8_26)
also reasons about many steps at once.

The specific proposal here is to infer a sufficient congruence on *observed
displacements* from the load addresses and operations of a C loop, close
it under the first difference, and emit the conditional jump with exact
second differences in ordinary generated code. The comparison above gives
context. It does not establish priority for that combination.
