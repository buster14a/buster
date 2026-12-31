# SPMD C and ISPC in `buster-opt`

**Status through [S2](https://github.com/buster14a/buster/issues/6126).** `buster-opt` accepts `_Foreach` and its
three clauses. It widens acyclic bodies on AVX-512 targets. Inner loops, calls, standalone gang blocks, lane operations
and ISPC are [later milestones](#milestones). This document gives the contract for all of them. Part of
[#5520](https://github.com/buster14a/buster/issues/5520). Every measurement is from the Ryzen 7 9700X, in [this
record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/spmd-s0-2026-12-22) unless another is
named.

SPMD code is written for one element and runs on many at once, one in each lane of a vector. There are two ways in:

- **SPMD C:** C with six reserved words, for loops and blocks inside ordinary functions.
- **ISPC:** unmodified `.ispc` files, compiled by a new driver, `buster-ispc`.

```text
.c with _Foreach -> B1 (the C front end) --------+
                                                 +-> per-lane IR -> K-Gang -> vector IR -> B2 -> K-Emit -> K-Enc
.ispc -> a new ISPC front end (buster-ispc) -----+
```

K-Gang is a new pass from IR to IR. `buster-cc` doesn't change by a byte: it compiles the serial loop that `<spmd.h>`
gives every compiler without SPMD.

### Compiling a loop

Put [spmd.h](../include/spmd.h) in `include/` next to the directory that holds `buster-opt`, for example
`bin/buster-opt` and `include/spmd.h`. The driver searches there after `-I` and `-isystem`, unless given
`-nostdinc`. In a checkout, `-Iinclude` works with all three drivers.

```sh
build/buster-opt -O2 -march=x86-64-v4 --opt-verify --spmd-report -c loop.c -o loop.o
build/buster-cc -Iinclude -c loop.c -o serial.o
clang -std=c11 -Iinclude -c loop.c -o reference.o
```

`--spmd-lanes=N` chooses 4, 8, 16, 32 or 64 lanes unless the source fixes the width with `_Gang(N)`.
`--opt-report` gives the width or the reason for taking the serial loop. `--spmd-report` reports just the
regions and adds possible conflicts. A width on the command line still allows [fallback](#errors-and-fallback).
For S2, `-march=x86-64-v4` or `-march=znver5` enables the vector path. At `-O0` a function with a required
gang goes through that path too. A refusal discards the whole function's rewrite.

**What it is for.** SQLite, Lua, musl and RAD hold almost no loops that would gain, by the counts that closed
[#4967](https://github.com/buster14a/buster/issues/4967) and [#4969](https://github.com/buster14a/buster/issues/4969). The
gain is for code written this way, and for ISPC code that exists.

## Contents

- [A first look](#a-first-look), [the words](#the-words), [shared and per-lane](#shared-and-per-lane)
- [`_Foreach`](#_foreach), [`_Reduce`](#_reduce), [`_Gang(N)`](#_gangn), [lane operations](#lane-operations)
- [Errors and fallback](#errors-and-fallback), [ISPC](#ispc)
- [How it is built](#how-it-is-built), [defaults](#defaults), [milestones](#milestones), [first tests](#first-tests)

## A first look

```c
#include <spmd.h>

// The kept elements, in their order. Returns how many there are.
int keep_small(uint32_t* restrict out, const uint32_t* restrict in, int n, uint32_t limit)
{
    int kept = 0;
    foreach (int i = 0; i < n; ++i)
    {
        if (in[i] < limit)
        {
            out[lane_claim(&kept, 1)] = in[i];
        }
    }
    return kept;
}
```

Read as a plain `for`, this is right, and that reading is its definition. `foreach` adds one promise: the iterations don't
depend on each other, except through the few constructs that say how. Here `lane_claim` gives each kept element the next
place, as `kept++` would.

## The words

| Word | Short name in `<spmd.h>` | Use |
| --- | --- | --- |
| `_Foreach` | `foreach` | A loop whose iterations may run together |
| `_Gang(N)` | `gang(N)` | Exactly N lanes, in step: a clause of a loop, or a block of its own |
| `_Reduce(op : names)` | `reduce(...)` | A clause: these float sums or products may be grouped in another order |
| `_Strict` | `strict` | A clause: slow vector code is an error |
| `_Ordered` | `ordered` | A block that iterations run one at a time, in order |
| `_Uniform` | `uniform` | A declaration inside: one object for the whole gang |

The words are reserved identifiers, which C leaves to compilers. The short names are macros, and `SPMD_NO_SHORT_NAMES`,
defined first, leaves them out. `buster-opt` defines `__SPMD_C__` as 1. Lane operations are functions of the header
(`lane_claim`, [and more](#lane-operations)).

**In every other compiler** the header gives the serial meaning. It needs C11 and nothing else:

```c
#pragma once
#ifndef __SPMD_C__
#define _Foreach for
#define _Reduce(...)
#define _Strict
#define _Ordered
#define _Uniform
#define SPMD_CLAIM_(type, name) \
    static inline type name(type* k, type n) \
    { \
        const type at = *k; \
        *k = (type)((unsigned long long)at + (unsigned long long)n); \
        return at; \
    }
SPMD_CLAIM_(int, spmd_claim_i_)
SPMD_CLAIM_(unsigned int, spmd_claim_u_)
SPMD_CLAIM_(long, spmd_claim_l_)
SPMD_CLAIM_(unsigned long, spmd_claim_ul_)
SPMD_CLAIM_(long long, spmd_claim_ll_)
SPMD_CLAIM_(unsigned long long, spmd_claim_ull_)
#define lane_claim(k, n) \
    _Generic((k), \
        int*: spmd_claim_i_, \
        unsigned int*: spmd_claim_u_, \
        long*: spmd_claim_l_, \
        unsigned long*: spmd_claim_ul_, \
        long long*: spmd_claim_ll_, \
        unsigned long long*: spmd_claim_ull_)((k), (n))
#ifdef SPMD_ONE_LANE
// Every gang has one lane: right only for code that is right at any width.
#define _Gang(lanes)
#define lane_index() 0
#define lane_count() 1
#define lane_any(c) ((c) != 0)
#define lane_all(c) ((c) != 0)
#define lane_sum(x) (x)
#define lane_min(x) (x)
#define lane_max(x) (x)
#define lane_first(x) (x)
#define lane_shuffle(x, from) ((void)(from), (x))
#define lane_shuffle_or(x, from, other) ((from) == 0 ? (x) : (other))
#endif
#endif
#ifndef SPMD_NO_SHORT_NAMES
#define foreach _Foreach
#define gang _Gang
#define reduce _Reduce
#define strict _Strict
#define ordered _Ordered
#define uniform _Uniform
#endif
```

Without `SPMD_ONE_LANE` a file that uses `_Gang` doesn't compile elsewhere, since a gang of N has no serial meaning.

## Shared and per-lane

These rules are about the source, never about what the optimizer can prove, so a program's validity doesn't change with a
compiler version.

- **A region** is the body of a `_Foreach` or of a `_Gang(N)` block. A function that it calls, whose body is in the unit,
  is checked as if that body were written in place.
- **A shared object** is declared outside the region, or inside it with `_Uniform`. Memory from outside, reached through
  any pointer, is shared. **Every other object is one per lane.** The index of a `_Foreach` is one per lane wherever it is
  declared.
- **A uniform expression** uses only constants, shared objects at uniform addresses, `lane_count()` and gang-wide results,
  with C's operators on those. `p[i]` is uniform if `p` and `i` are. A call is uniform if its arguments are and it is a
  `const` function or a math builtin. **Every other expression varies,** `lane_index() * 0` included.
- **A varying condition** decides about a statement if it stands in an `if`, `switch`, loop condition, `?:`, `&&` or `||`
  around it, or led to a `break` or `continue` before it in the same loop.
- **A lane is there** at a statement if its own conditions led it there. A lane that isn't there does nothing: no memory
  access, no trap, no call, no effect.

## `_Foreach`

```text
_Foreach ( init ; condition ; step ) clauses statement       clauses: _Gang(N), _Reduce(op : names), _Strict, in any order
```

### Form

- **`init`** declares one integer index with its first value, or assigns one to an outer local integer. An outer index has
  the serial loop's final value afterwards.
- **`condition`** compares the index with `<`, `<=`, `>` or `>=` to a bound that uses no object that the body assigns.
- **`step`** is `++`, `--`, `+= c` or `-= c`, for a constant c that isn't 0 and leads towards the bound.
- **The body** doesn't assign the index or take its address. A loop that would overflow its index or never end is
  undefined.
- **`continue`** ends the iteration. A `goto` stays inside the body.
- **Errors:** `break` and `return` of the loop, `goto` across its boundary, `volatile`, atomics, inline `asm`, `static`
  locals, arrays of variable length, `alloca`, and `#pragma STDC FENV_ACCESS ON`.
- **A `_Foreach` inside a region** is an ordinary loop of each lane.

### Independence

**For two different iterations, no byte that one writes is read or written by the other.** Three things are exempt:

- the variables of the constructs below;
- objects declared in the body, which each iteration has for itself;
- bytes written inside `_Ordered`, if other iterations touch them only inside `_Ordered` too.

A neighbour in one bit-field unit counts as the same byte. **Breaking this rule is undefined behaviour, as breaking
`restrict` is.** Within one iteration everything happens in C's order.

In [plain C loops](wavefront-loop-independence.md) the compiler has to prove this rule itself. Overlapping
accesses can have defined results that depend on the order of the iterations.

### What may cross iterations

Each construct gives what the serial loop gives, in the order of iterations, whatever lane or group they ran in.

| Construct | Meaning |
| --- | --- |
| `lane_claim(&k, n)` | Returns `k` and adds `n` to it, modulo 2ʷ. An iteration gets the first value plus the `n` of every earlier iteration that claimed. `n` may differ, and be 0 or negative |
| `_Ordered { ... }` | Runs for one iteration at a time |
| `s += e`, `s -= e`, `s++`, `s--` | An integer sum, modulo 2ʷ, also for signed types |
| `s *= e`, `s &= e`, `s \|= e`, `s ^= e` | The same for a product and for bits |
| `last = e` | A scalar that the body assigns and never reads. It ends with the value from the last iteration that assigned it, and is unchanged if none did |

- **Variables:** `k`, `s` and `last` are outer locals whose address is taken nowhere else, so no pointer reaches them. A
  name in a construct belongs to it alone: `_Ordered { out[j] = k; }` beside `j = lane_claim(&k, 1)` is an error.
- **One kind of operator for each `s`:** `s += x; s *= 2;` depends on the order, so it is an error. A sum's four forms are
  one kind.
- **One place each:** one `_Ordered` in a body and one claim for each counter, outside inner loops. Two blocks that write
  one log would give `A0 A1 B0 B1`, where the serial loop gives `A0 B0 A1 B1`. Sums and last values may stand anywhere,
  more than once.
- **A `_Uniform` object** takes only uniform values, and never under a varying condition. So it always equals the serial
  loop's copy.

```c
void histogram(uint32_t* restrict bins, const uint32_t* restrict value, int n)
{
    foreach (int i = 0; i < n; ++i)
    {
        const uint32_t bin = (value[i] * 2654435761u) >> 24;    // in every lane at once
        ordered
        {
            bins[bin] += 1;                                      // one iteration after another
        }
    }
}
```

### Calls

- **A function with a body in the unit** is checked as if written in place, as [above](#shared-and-per-lane). One that can
  call itself counts as having no body.
- **A function without one, and a call through a pointer,** may stand only in `_Ordered`, and must return. A `const` or
  `pure` function may stand anywhere, and runs for the lanes that are there.
- **`sqrt`, `fabs`, `floor`, `ceil`, `trunc`, `rint`, `fma`, `copysign`** and their `float` forms are operations that
  don't set `errno`.

S2 follows calls from the region before inlining. It checks each reached definition once, including the types of its
memory accesses. A recursive edge counts as a call without a definition. If B1 cannot read the whole callee to check
its effects, the unit fails at the call. A valid call can still require the serial path until S3.

### `_Strict`

A gather, a scatter, `_Ordered` or a serial fallback is an error that names the expression. The clause constrains the code
that is made. It promises no speed.

## `_Reduce`

`_Reduce(+ : s)` and `_Reduce(* : s)` let a `float` or `double` sum or product be made in another order. Without the
clause `s += e` on a float is an error, because the serial order can't be kept in lanes. `s` follows the rules for
variables above, and takes `+=` and `-=`, or `*=`.

**The order is fixed for each lane count W:**

1. Element i, counted from 0, belongs to lane i mod W. Every lane starts at `-0.0` for a sum or `1.0` for a product, and
   takes its own terms in order.
2. After the last element the lanes are combined in halves: for h = W/2, W/4, ... 1, lane r takes lane r + h, for each r
   below h.
3. The result is the first value of `s`, then lane 0. A loop without iterations leaves `s` as it was.

Each step is rounded in the type of `s`. A product and a sum are fused only where the plain loop's would be:
`-ffp-contract` decides that, and never the `-O` level. A result that is NaN is some NaN: its payload isn't defined.

**Who fixes W:**

- **`_Gang(N)`** fixes it in the source. Under one `-ffp-contract` the result then has the same bits at every `-O` level,
  but for the payload of a NaN, since such a loop [never falls back](#errors-and-fallback).
- **Without it** the compiler chooses, when it compiles the unit, and `--opt-report` prints the number. A loop that falls
  back has one lane, and its order is the plain loop's: `s` takes each term in turn. That is `<spmd.h>`'s meaning in other
  compilers too.

```c
float dot(const float* x, const float* y, int n)
{
    float s = 0.0f;
    foreach (int i = 0; i < n; ++i) reduce(+ : s)
    {
        s += x[i] * y[i];
    }
    return s;
}
```

## `_Gang(N)`

N is 4, 8, 16, 32 or 64. The lanes run in step: **those that are there finish each full expression before any of them
starts the next.** So lanes can see each other's work, which `_Foreach` alone never allows.

```c
void neighbour(int out[32])
{
    int box[32];                        // shared
    _Gang(32)
    {
        const int me = lane_index();    // one per lane
        box[me] = me;                   // every lane finishes this before any goes on
        out[me] = box[(me + 1) % 32];   // lane 15 reads 16, lane 31 reads 0
    }
}
```

- **Writing one shared object** needs a uniform value, and happens once if any lane is there. `total += 1` adds 1, not N.
  `box[0] = lane_index() * 0` is an error.
- **Any other way for two lanes to touch one byte in the same full expression,** one of them writing, is undefined. That
  includes `box[me] = box[(me + 1) % 32]`: read into a lane's own object first.
- **Conditions:** `if (c) A else B` runs A for the lanes where c holds, then B for the rest, and then they go on together.
  The lanes of a loop leave one by one, and the loop ends with the last. An arm that no lane takes does nothing.
- **`_Ordered`** runs for one lane at a time, in the order of lanes.
- **Per-lane objects** may have their address taken. Another lane may not use that address.
- **`_Gang(N) _Strict { ... }`** has the clause's meaning for a block.
- **Errors:** those of `_Foreach`, a `continue` of a loop around the block, and a gang inside a region.

**As a clause of a loop,** `_Foreach (...) _Gang(N)` runs iteration k in lane k mod N, one group of N after another. The
rules of `_Foreach` hold for every object outside the body. So there `total += 1` adds one per iteration, as in the serial
loop, and lanes talk only through lane operations. A `_Uniform` object inside follows the rules of a gang. In a last group
that isn't full, the other lanes aren't there.

## Lane operations

`lane_claim` stands in any `_Foreach`. The others need a `_Gang(N)`, since they show how many lanes there are. They look
only at the lanes that are there.

| Operation | Result |
| --- | --- |
| `lane_index()` | This lane's number, from 0. Varies |
| `lane_count()` | N |
| `lane_any(c)`, `lane_all(c)` | Whether c holds in some lane, in every lane. Gang-wide |
| `lane_sum(x)` | The sum, modulo 2ʷ or by [the tree of `_Reduce`](#_reduce) with `-0.0` for a lane that isn't there. Gang-wide |
| `lane_min(x)`, `lane_max(x)` | The least and the greatest. Which value, if one is a NaN, isn't defined. Gang-wide |
| `lane_first(x)` | x in the first lane that is there. Gang-wide |
| `lane_shuffle(x, j)` | x in lane j, for each lane's own j. Undefined if lane j isn't there. Varies |
| `lane_shuffle_or(x, j, other)` | The same, or `other` if lane j isn't there. Varies |

x is a scalar of any arithmetic or pointer type. A gang-wide result is uniform.

## Errors and fallback

**Whether a program is accepted never depends on `-O`.** The order is always the same:

1. The [reader that both drivers share](wavefront-one-front-end.md) learns the words' syntax and the types.
2. B1 applies this document's rules, at `-O0` too: `buster-opt` captures every function that holds one of the words.
3. `_Strict` is checked on what K-Gang makes.
4. Only then may a loop fall back. Each message names the loop's line and the expression.

**One kind of conflict beyond the rules is an error,** when nothing around it is conditional: every iteration writes one
address, or `a[i]` stands beside `a[i + c]` for a constant c that is a multiple of the step and not 0, and one of the two
is a write. Other suspicions are printed by `--spmd-report` and never refuse a program. When a helper changes a pointer
parameter, combines varying offsets or uses a non-affine subscript, the report can name the helper's write
even if the caller's address cannot be determined. This check also follows nested calls.

**Fallback:** a loop with neither `_Gang(N)` nor `_Strict` may take the serial loop. It gives the same result, but for the
order of a [`_Reduce`](#_reduce). `--opt-report` says so and why, and `--opt-strict` makes it an error. At `-O0` this is
the normal case.

**`_Gang(N)` and `_Strict` ask for the vector path.** They get it at every level, or the unit fails with the reason. The
[lane operations](#lane-operations) that show how many lanes there are need a `_Gang(N)`, so none of them ever runs with
one lane in silence. `lane_claim` isn't one of them. It stands in any `_Foreach` and gives the serial loop's result, so a
loop with it may fall back.

## ISPC

`buster-ispc` takes unmodified `.ispc` files and writes an object and a C header, for the targets `avx512skx-x4` to `-x64`
and `avx512icl-x4` to `-x64`. Another target is refused by name. The language is that of ispc 1.32.

- **The gang is the target's,** never split and never resized. Several registers for one gang are one step: each row is
  finished for all of them before the next row starts.
- **Writes are seen by the other lanes after the next sequence point,** as ispc promises. No memory row moves past another
  unless no two lanes can meet there.
- **Lanes meet again at the first point that all their paths reach.** The arms of a condition run in source order, so the
  guide's example of a uniform variable changed in both arms ends at 10.
- **C's differences:** `varying` is the default, there are no integer promotions, and `int64` ranks above `float`.
- **`launch` and `sync`** call `ISPCAlloc`, `ISPCLaunch` and `ISPCSync`, so a program's own task system links unchanged.
- **Tests:** ispc's own. Of its 1,641 test programs, its rules skip 6 at each width here (three for AMX, three for Xe).
  The expected values are computed by code that our compiler also compiles, so the arrays from ispc 1.32's build are
  frozen and compared too. The BSD-3 sources stay outside this repository, read from the release's archive by hash.

## How it is built

### K-Gang

It takes the per-lane IR of one region and writes vector IR. A row that is the same in every lane stays one row, a row
that varies becomes one for each register of the gang.

| Step | What it does | How |
| --- | --- | --- |
| Shape | Uniform, a stride times the lane, or varying, for each row. **A value that all lanes still in a loop share stays one value there,** such as its counter, and each lane keeps the one it left with. ispc compares a counter in every lane on every turn, and is 1.9 times slower on escape-time | 16 rows at a time: a table by opcode over the operands' shapes. Repeated while a phi changes, one more round for each level of loops |
| Order | A compact order of the blocks. A uniform branch stays, a varying one becomes masks | Block by block, after Moll and Hack, *Partial Control-Flow Linearization* (PLDI 2018) |
| Masks | One for each edge, from its block's mask and condition | Block by block |
| Count | How many rows each row becomes, and where they start | A table by opcode and shape, then a prefix sum |
| Write | The vector rows | Common operations in batches of 16. Memory, phis, blends and calls one by one, from a compressed list |

Shape, count and most of the writing work on rows, and are data-parallel. The order and the masks go by blocks, of which
there are fewer, and stay sequential because a block's mask needs its predecessors'. The
[S2 measurements](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/spmd-s2-2026-12-27)
time both steps.

In S2, [K-Gang](../src/buster/compiler/opt/gang.c) checks B1's block order for forward edges within the body.
It masks both arms of a branch, joins their masks and blends each changed value. The same row plan serves complete
gangs and one masked tail. Contiguous addresses stay scalar. Uniform loads use a mask with one bit set if any lane
needs the value. Runs of arithmetic have a fixed number of rows per operation, so multiplication gives the prefix
sum. Irregular rows go through the checked writer one by one. The entry test skips even the seed update on a zero trip.

An arm with a once-per-gang effect, a call, `_Ordered` or an inner loop is entered by a branch on its mask. Any other arm
of less than about 50 instructions runs masked, since a test costs more than it saves ([payoff
record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/simd-payoff-model-2026-12-21)). A
gather, a scatter or a division counts by its µops there, because it costs as much on an empty mask.

**The ISPC front end** reuses the lexer and the preprocessor, which are vectorized, with ispc's words. Copying a
template's tokens is data-parallel. Declarations with their scopes and the choice of an overload have an order in the
language. I1 has to measure what stays scalar.

### Vector rows in the IR

| Question | Decision |
| --- | --- |
| Values | `v256`, `v512` and the mask types that the IR has. No new types |
| Element type | Belongs to the row, not to the value, in the form of [#5994](https://github.com/buster14a/buster/issues/5994)'s rows: the operation in the low byte of the low aux word, its immediate in the second, the lane's size from the operation's table and the number of lanes from the row's type. On wide rows the next two bytes hold alignment and "every lane is active" |
| `flags` | Stays as it is: its 16 bits are all used |
| Rows shared with #5994 | `vec.un` and `vec.bin`, at 32 and 64 bytes. Comparisons differ, since at 64 bytes they give a mask |
| New rows | About 16 kinds, in [seven opcodes](wavefront-vectors.md#rows-in-the-ir) by their operands: load, store, gather, scatter, compress, expand, blend, compare, fused multiply-add, shift by a count for each lane, permutes of one and of two tables, conversions, operations on masks, a test of a mask, and moves between masks and integers |
| Gather | Three operands: base, index, mask. Lanes that aren't there read 0, and a blend follows where another value is wanted |
| Scatter | Four operands, one more than a row has, so its mask is in [a row of its own](wavefront-vectors.md#gathers-and-scatters) above it. The two stay in one block, with nothing between them but constants, addresses and copies |

### Lanes that aren't there

Each row is of one of two kinds. The IR verifier knows which, and refuses a row without the mask its kind needs.

| Kind | Rows | In a lane that isn't there |
| --- | --- | --- |
| Masked | Loads, stores, gathers, scatters | No access, so no fault. A load or a gather gives 0 |
| Total | All others | It runs, and its result isn't used |

**Integer division and remainder are no rows.** No instruction divides integers lane by lane, so they are
[written with total rows](wavefront-vectors.md#integer-division), through floating point. A divisor of 0 gives some number there and, in
the environment below, no trap.

**A total row has a result for every input and, with every exception masked, no effect but the floating-point status flags:**

- Integer arithmetic wraps, with no `nsw`, `nuw` or `exact`. A shift by the width or more gives 0 or the sign, for bytes
  too.
- Floating-point arithmetic, division, square root, fused multiply-add, comparisons and conversions give IEEE 754's
  result, NaN and infinities included. A conversion to an integer that doesn't hold the value gives x86's `0x80...`, or
  all ones if it is unsigned.

**The floating-point environment** in a region is C's default: round to nearest, every exception masked, no flushing of
subnormals. A region may raise flags that the serial loop wouldn't, by an integer division too. C allows both while
`FENV_ACCESS` is off, and makes running that code in another environment undefined (C17 7.6.1). So `FENV_ACCESS ON` at a region is an error. The
verifier also refuses [widened rows](wavefront-vectors.md#the-floating-point-environment) in a function that has it.
Changing the environment inside a region is undefined, in a function that `_Ordered` calls too.

The interpreter that runs per-lane IR marks every result of a lane that isn't there as undefined, so a use of one is
found.

### Machine operations, registers and the frame

[Vectors and masks in `buster-opt`](wavefront-vectors.md) has this design, with its reasons, worked cases and the
places in the code that it touches. In short:

| Question | Decision |
| --- | --- |
| Numbers | B2's stay below 128: today's vector operation, with an address for memory under a mask, and one that was never used, for the move into `k7`. K-Emit turns them into the encoder's 192 to 255 |
| Encoding | EVEX's four prefix bytes fit bytes 0 to 3 of the encoder's 16-byte lane, so branch relaxation and packing don't change. A function with a vector record gets a second step. Every other one runs today's code |
| At most three sources | For every record, the mask included. A masked store whose address has an index gets an `lea` first. A fused multiply-add and a permute of two tables take a memory operand only without an index |
| Gather and scatter | Both clear their mask, so a record of its own moves it to `k7` right before. `k7` never holds a value otherwise, and the allocator has `k1` to `k6`. The result of a gather is cleared first, and is never the index's register |
| Registers | `zmm16` to `zmm31` first for wide values, in functions with AVX-512. Masks need eviction, expiry and saves of 8 bytes. #5994's 64-byte builtins count as calls |
| Stack | 16-byte slots stay where they are. Wide ones, all of the function's widest size, lie above the outgoing arguments, aligned. With `alloca` or a variable length array they lie below the 16-byte ones, unaligned |
| Upper halves | A function that wrote a wide value to `zmm0` to `zmm15` runs `vzeroupper` before a call, unless it passes one in a register, and before its return, unless it returns one. VEX forms for its scalar instructions [come last](wavefront-vectors.md#what-is-built), if a loop needs them |
| Checkers | The IR verifier, both interpreters and B2's checker learn each row in the pull request that adds it |
| Allowed instructions | The gate disassembles each object and assembles it again with GNU `as`, given exactly the target's features. GNU `as` refuses `vpermb` and `vpcompressb` for `x86-64-v4`; LLVM's assembler takes them |

## Defaults

S0 timed **hand-written stand-ins** for K-Gang's output. S2 timed the compiled loops to choose the width for loops
without reductions. The rules were written down before the timings, and the record says where a prediction was
wrong. The figures are for `znver5` code; `x86-64-v4` differs only where it is named. None of these defaults belongs to
the language: `_Reduce`'s order for a given number of lanes is the only thing a program can see.

| Choice | Default | Measured |
| --- | --- | --- |
| The last turns of a loop | One masked copy of the body, all registers of the gang at once | Over lengths 1 to 256 within 0.1% of the best form at each length. A loop that is always masked takes 20% more cycles, a serial rest 81% more, and 93% more when lengths vary |
| Lanes, with a sum, a claim or an inner loop | Four registers of the widest element: 64 lanes of 32 bits | At 4,096 elements 3.2 times as fast as one register for a fused `dot`, 1.8 for one that isn't fused, 2.6 for byte sums, 2.4 for escape-time, 1.2 for a filter with `lane_claim`. In the mean over lengths 1 to 256 the first four are between 1% slower and 1.9 times as fast |
| Lanes, in other loops | Two registers of the widest element, up to 64 lanes | Under [the rule written first](https://github.com/buster14a/buster/issues/6126#issuecomment-8129687145), the worst ratio to clang on `axpy` and `clamp` across the two sizes was 1.080 with two registers and 1.556 with one |
| Very short loops | No serial copy | From one element on, the vector form is at most about 2% behind the serial loop. Byte sums lose 1 to 2 cycles at 1 to 4 elements. A table lookup for `x86-64-v4` loses 5 to 21% there, from loading its table, which S4 has to settle |
| Gather and scatter | The instructions | One move for each lane is as fast for a full gather. It is 15 to 20% slower for a full scatter in L1 and L2, and 15 to 33% slower with a quarter of the lanes there |
| What a claim stores | `vpcompressd` in a register, then a store of the kept lanes under a mask | 11% fewer cycles than `vpcompressd` to memory with one register, 16% fewer with four |
| `_Ordered` | Lane by lane | A gather, a conflict test and a scatter take 30 cycles for 16 lanes before any conflict. This CPU does 16 scalar histogram updates in 13 to 19 |
| Lanes that finish early | They wait. No refill | Refilling is 1.9 times as fast on random points of escape-time and 1.2 to 1.5 on hash lookups, but 0.92 on gcd and 0.69 on chains of one length |

**The ceilings:** how many times as fast as clang's better plain form.

| | K-Gang's model | By hand | ispc 1.32 |
| --- | ---: | ---: | ---: |
| Matrix product of order 96 | 2.1 | 4.8 | 4.3 |
| Matrix product of order 480 | 1.0 | 4.0 | 3.7 |
| 256-byte table lookup | 23.7 | 26.0 | 23.7 |
| The same for `x86-64-v4` | 12.2 | 14.3 | 1.2 |
| Escape-time, an image | 29.7 | 30.8 | 15.7 |

A matrix product written for one element gains little over clang's i-k-j loop. The two fast forms are tiled in their
source, and SPMD C needs the same. On escape-time the model leads ispc because it keeps the loop's counter as one value,
which [K-Gang](#k-gang) must do too.

## Milestones

| | Work | Gate |
| --- | --- | --- |
| **S1** | `v256`, `v512` and masks inside a function, after #5994's builtins are on `main`. C's own vector types stay as #5994 and [#5849](https://github.com/buster14a/buster/issues/5849) leave them | Encodings equal LLVM's; native code equals both interpreters; legal for `x86-64-v4`; objects of SQLite, Lua and RAD byte for byte the same, and compile time within 1% |
| **S2** | `_Foreach` on bodies without inner loops, the clause `_Gang(N)`, several registers, sums, last turns, `<spmd.h>`, `--spmd-lanes=N` | At 8 to 64 lanes and 8 to 64 bits an element: results equal clang's serial loop, and `_Reduce` its tree, with the same bits at every `-O` level under `_Gang(N)`, a NaN's payload aside; the report shows that the width was used. At 4,096 elements in L1 and in the mean over lengths 1 to 256, at most 1.1 times clang's cycles where clang vectorizes. One register against two for simple loops is settled by a rule written first |
| **S3** | Inner loops, per-lane arrays, calls, `_Gang(N)` blocks, lane operations, `lane_claim`, `_Ordered` | Native code equals an interpreter that runs the lanes in step; the matrix product written for one element takes at most 1.25 times the model's cycles (26.6 flops a cycle at order 96), and tiled by hand in SPMD C at most 1.25 times `hand_matmul_f32`'s (60) |
| **S4** | Byte arithmetic in bytes, strides of records, tables in registers, `break` in pure searches, `min` and `max` in `_Reduce` | At most 1.25 times the hand-written code's cycles, `v4` and `znver5` apart |
| **I1** | ISPC's core language, `task` and `launch`, `export` with a header, templates parsed | [261 named programs](#ispcs-first-261-programs) and a C caller at x4 to x64. Over all eligible programs: no crash and no wrong answer; refusals are counted apart |
| **I2** | Templates, overloads, references, short vectors | More named programs, the same rule |
| **I3** | The standard library, operators, `soa<>` | All 1,635 eligible programs at each width. Accuracy for each math function, with its mode, target and fusing fixed |
| **Q** | Against ispc 1.32 | Programs, data and flags fixed first. Geometric mean of ispc's cycles over ours at least 1, none under 0.95. Compile time apart. One worker in both task systems |

**Oracles:** clang's serial loop, first under UBSan, for code without lane operations; the tree of `_Reduce`; and an
interpreter that runs per-lane IR in step, written apart from K-Gang, for whatever can see its width.

### ISPC's first 261 programs

ispc 1.32's 271 `test-*`, `cfor-*` and `foreach-*` programs without `foreach-double-1`, `test-104`, `test-104_fast`,
`test-105`, `test-105_fast`, `test-139`, `test-140`, `test-141`, `test-147` and `test-148`. They use 12 functions of its
library: `abs`, `all`, `any`, `ceil`, `clamp`, `extract`, `floor`, `insert`, `min`, `reduce_add`, `round` and `sqrt`.

## First tests

| Test | Result it must have | In |
| --- | --- | --- |
| One element before a page that can't be read, then an empty mask; the same for a gather, a scatter and a divisor of 0 in a lane that isn't there | No access, no trap | S1 |
| Each total row on its worst inputs, with that lane there and not: NaN, infinities, a divisor of 0, counts past the width, values that no integer holds | IEEE's or x86's result; no trap; the lane that isn't there changes nothing | S1 |
| `if (s[i] < 32) out[i] = 1u << s[i];` for counts 1 and 32 | The second output is untouched | S1 |
| Wide values and masks alive across a call of a baseline function, and of one that writes all 32 `zmm` and all masks | Every value survives, and `vzeroupper` comes before the first call | S1 |
| Two scatters and a masked store with one mask, with few registers free | Each uses the whole mask | S1 |
| A gather and the scatter it feeds, each input used nowhere else, at 64 and 65 rows, in one block and across blocks, spilled or not | Every input is alive; the gather's result and index are in different registers | S1 |
| Each error of this document, at `-O0` and `-O2` | The same message | S2, S3 |
| A `_Reduce` under `_Gang(16)` at every `-O` level, for 0 to 33 elements: terms that cancel, `-0.0`, a NaN. Then the same with a forced refusal | The tree's bits each time, and some NaN where the tree has one; the unit fails | S2 |
| `neighbour`, and the same in ISPC at x32 | Lane 15 reads 16, lane 31 reads 0 | S3, I1 |
| `total += 1` in a `_Gang(32)` block, and in a `_Foreach` of 100 iterations with `_Gang(32)`; a uniform write in an arm that no lane takes | 1; 100; unchanged | S3 |
| In a plain `_Foreach`, a `_Uniform` object written after a varying `continue`, or after an inner loop's varying `break` | An error | S3 |
| A forced refusal of a block with lane operations; `_Gang` in clang without `SPMD_ONE_LANE` | An error; doesn't compile | S3 |
| Two iterations append after unequal work, the earlier one finishing last | The output is in input order | S3 |
| The ispc guide's uniform variable, with lanes in both arms | 10 | I1 |
| Wide arguments and results to and from clang's and gcc's code | The same values | With #5849's convention |
| A search whose hit is the last byte of a page before one that can't be read; a search that reads `*p[i]` | The right index and no fault; an error | S4 |

## Left open

- **ISPC's library (I3):** our own, or ispc's BSD-3 `stdlib.ispc`, which calls functions that exist only in LLVM and
  wouldn't by itself give ispc's bits.
- **After Q:** AVX2 and SSE lanes, filters in place, a gang inside a gang, `_Gang` on functions, `FENV_ACCESS ON`.
