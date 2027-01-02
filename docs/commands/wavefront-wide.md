# Wavefront: vectors of 32 and 64 bytes, and masks

What `buster-opt` does with them, and what other compilers do with C's. **Wide** means 32 or 64 bytes here. Part of
[the wavefront guide](wavefront.md). [The optimizer's guide](wavefront-optimizer.md) has the rest of that driver, and [the
design](../wavefront-vectors.md) the reasons.

[SPMD C loops](../spmd.md#compiling-a-loop) produce wide values and masks in registers on AVX-512 targets.
C's explicit vectors of these sizes [stay in memory](#vectors-wider-than-16-bytes-with-an-avx-target-5849).

## From a loop to vector rows (#6126)

```sh
build/buster-opt -O2 -march=x86-64-v4 --opt-verify --spmd-report --spmd-lanes=16 \
    -c src/samples/compiler/opt/spmd/lanes.c -o build/lanes.o
```

Check for `16 lanes` on each loop. `--opt-report` also gives the width and explains each refusal. A command-line width
allows serial fallback. In the source, `_Gang(16)` requires 16 lanes even at `-O0`. `_Strict` requires vector code and
also rules out gathers and scatters. A refusal discards the rewrite for the whole function.

1. [B1](../../src/buster/compiler/opt/b1_spmd.c) checks the source before choosing an implementation. It checks
   callees before their callers, substituting arguments at each call. For the two
   [definite conflicts](../spmd.md#errors-and-fallback), an access keeps its binding, field path, fixed indices and
   one index that can depend on the iteration. The caller still promises independence for every other access.
2. [K-Gang](../../src/buster/compiler/opt/gang.c) checks that the body has a forward order, assigns strides and
   counts uses, including assignments to homes. A gather can use the base and index directly while a store still
   needs the computed pointer. A multiply used by a last assignment must also survive contraction at another use.
3. Full groups and the masked tail use the same plan. Edge masks split and rejoin at branches. Memory rows use
   the active lanes, including on an empty arm. A last assignment keeps a mask of the lanes that wrote it. The
   highest such lane of the last group that wrote supplies the scalar. [Reductions](../spmd.md#_reduce) combine
   the lanes in halves, then apply the original seed. The zero-trip path skips both steps.

The [SPMD tests](../../src/tests/compiler/gates_spmd.c) run in the `self` gate. The generated functions of
`wf_opt_b2_test --exec` test the vector and mask rows independently. See also the
[floating-point environment](../wavefront-vectors.md#the-floating-point-environment).

## Values in registers (#6125)

The IR's `v256` and `v512` are loaded, stored, copied, chosen by `select`, merged by phis and homes, passed and returned.

- **Features:** a function has what its target allows (`WfOptFunc.isa`), which B1 takes from `-march` and `-m`. The text form has
  it beside the other flags, `[auto, x86-64-v3]`, or as `isa=0x...` where no level is just that. Nothing is printed for baseline
  x86-64. The IR's verifier refuses a value, a parameter or a home of 32 bytes without AVX2, and one of 64 without the AVX-512 of
  `x86-64-v4` (F, BW, CD, DQ, VL). It also refuses a wide argument in a call that may be variadic: an unnamed one goes in
  memory, and the row can't say which those are.
- **Registers:** `zmm16` to `zmm31` are numbers 48 to 63. They are for wide values alone, which take one of them first if the
  function has that AVX-512. Everything else keeps to `zmm0` to `zmm15`.
- **Spill slots** have two sizes: 16 bytes, from `%rbp`, and 32 or 64, that of the function's widest value. B2 gives wide slot J the
  displacement J times that size. K-Emit finds the place (`wf_ke_wide_needs`): right above the outgoing arguments, from
  `%rsp`, which it rounds down to a multiple of the size, or below all else, from `%rbp` and unaligned, if an `alloca` moves
  `%rsp`.
- **A borrowed vector register** is saved whole, in a wide slot, in a function with wide values, whatever it is borrowed for.
- **`vzeroupper`:** a function that writes more than 16 bytes to one of `zmm0` to `zmm15` has one before each call that passes
  nothing wide in a register, also of a library function that K-Emit calls itself, and before each return of nothing wide
  (`wf_ke_clean_uppers`). Its parameters, the results of its calls, borrowed registers and moves on edges count. C functions that
  pass or take a 32- or 64-byte vector in a register get theirs by this rule too.
- **`wf_opt_b2_test --dump-enc`** refuses a function with a wide value or a mask by name.

## Arithmetic (#6125)

`BUSTER_WF_VEC_LIST` (`compiler/opt/ir.h`) has 220 operations. 31 are for [masks](#masks-6125), and 24 for [memory under one and what
packs vectors by one](#memory-under-a-mask-6125). The other 165 are arithmetic on vectors, each with one instruction or two:

| For | Instruction | Its result |
| --- | --- | --- |
| `v128`, in 60 of them | A baseline one, for [#5994's builtins](wavefront-optimizer.md#optimized-code-buster-opt--o1-and-up-5829) | Overwrites its first operand |
| `v256` and `v512`, in 125, and `v128` in most of the 105 without a baseline one | The encoder's, from `BUSTER_WF_VI_LIST` (`compiler/opt/x86_64/mop_vec.h`) | Has a register of its own, but for [twelve](#which-operand-is-written-over) |

38 of these work on lanes of one size with one instruction for all widths:

| Operations | Lanes |
| --- | --- |
| `padd`, `psub` | 8, 16, 32 and 64 bits |
| `pmullw`, `pmulld`, `pmullq`: the product's low half | 16, 32, 64 |
| `pand`, `por`, `pxor` | Single bits |
| `psllwi`, `psrldi`, `psraqi` and so on: shifts by the immediate. Past the lane's end zeros are left, or signs | 16, 32, 64 |
| `addps`, `subpd`, `mulps`, `divpd` and so on | `f32`, `f64` |
| `splat.b` to `splat.q`, `splat.ss`, `splat.sd`: one number in every lane | 8 to 64, `f32`, `f64` |
| `half`: the lower half of a vector of twice the size, or with the immediate 1 the upper one | |

The other 87:

| Operation | In the IR | Its instruction | Lanes |
| --- | --- | --- | --- |
| Shift by a count for each lane. A count of the width or more gives 0, or the sign in every bit | `%3:v512 = vec.bin shl.d %1, %2 imm 0`, `shr`, `sar` | `vpsllvd`, `vpsrlvd`, `vpsravd` | 16, 32 and 64 bits |
| An integer as a wider one, with zeros or with its sign, or as a narrower one | `%2:v512 = vec.un zext.bd %1 imm 0`, `sext.bd`, `trunc.db` | `vpmovzxbd`, `vpmovsxbd`, `vpmovdb` | 8 to 64 |
| Between integers and floating point, and between `f32` and `f64`. To an integer it goes towards 0 | `vec.un cvt.i32.f32`, `cvt.f64.u32`, `cvt.f32.f64` | `vcvtdq2ps`, `vcvttpd2udq`, `vcvtps2pd` | 32, 64 |
| The smaller or the larger one | `vec.bin min.u8`, `max.i32`, `min.f64` | `vpminub`, `vpmaxsd`, `vminpd` | `i` and `u` 8 to 64, `f32`, `f64` |
| `%1 * %2 + %3`, rounded once | `%4:v512 = vec.ter madd.f32 %1, %2, %3 imm 0`; `msub` takes `%3` off, `nmadd` and `nmsub` negate the product | `vfmadd213ps` or `231` | `f32`, `f64` |
| Square root, and rounding to a whole number: 8 to nearest and ties to even, 9 down, 10 up, 11 towards 0 | `vec.un sqrt.f64 %1 imm 0`, `vec.un round.f32 %1 imm 9` | `vsqrtpd`, `vrndscaleps` | `f32`, `f64` |
| The lanes of `%2` that those of `%1` number | `vec.bin perm.d %1, %2 imm 0` | `vpermd` | 8 to 64 |
| The lanes of `%1` and then `%3` that those of `%2` number | `vec.ter perm2.d %1, %2, %3 imm 0` | `vpermt2d` or `vpermi2d` | 8 to 64 |
| `%2` above `%1`, each half as large as the result | `%3:v512 = vec.bin join %1, %2 imm 0` | `vinserti64x4` | |
| 16 bytes of 64, by their number | `%2:v128 = vec.un quarter %1 imm 3` | `vextracti32x4` | |

- **What a target has** stands in the encoder's list, and `wf_vi_has` reads it there, by the length of the operation's longest vector.
  `x86-64-v3` has 51 of the 87. It lacks 16-bit shifts and `sar.q`, integers made narrower, conversions of `u32` and of 64-bit integers, 64-bit
  minima and maxima, roundings, `quarter`, and all permutes but `perm.d`. `perm.b` and `perm2.b` need AVX512-VBMI, which `x86-64-v4` lacks too.
  The IR's verifier refuses the rest: "a vector operation that the target lacks". `tests/compiler/opt/finalize.c`, which
  writes
  baseline objects, refuses all without a baseline instruction. Without AVX-512, K-Emit puts an integer in a vector register
  before it repeats it.
- **Lanes of two sizes** are counted in the vector with the larger ones (`wf_ir_vec_two_sizes`), as in a gather. The other vector has as many in
  its lower part: `trunc.qb` makes 8 bytes of a `v512`, in a `v128`. What lies above isn't read, and is 0 in a result.
- **A minimum is `a < b ? a : b`,** and a maximum `a > b ? a : b`, for NaNs and for -0 too: then it gives `b`.
- **A number that an integer type can't hold** converts to `0x80...0`, or to all ones if the type is unsigned. So does a NaN.
- **Integer division** is [written with these](../wavefront-vectors.md#integer-division), and has no operation of its own.
- **Registers:** but for the twelve below nothing is copied to save an operand. If no register is free, the result takes that of an operand
  that dies in the operation (`wf_b2_soa_dying_lane`).
- **Of several NaNs** any may come out of a wide sum, a product or a fused multiply-add, since the encoder swaps the operands where that saves a
  byte. Both interpreters leave the sign and the payload undefined then.
- **Constants** are 1, 2 or 4 pieces of 16 bytes, repeated until the value is full: `%4:v512 = fconst 0x1 0x2`. K-Emit makes zeros,
  and all ones with AVX-512, without memory, repeats 8 bytes if that is enough, and loads the rest whole from `.rodata`, where it lies
  at a multiple of 16. K-RA weighs such a constant by its uses, so that a loop keeps it in a register. Every other constant
  weighs nothing: it is the first to go, and made again at each use.
- **Not there yet:** memory operands, so that each load or constant is an instruction of its own; arithmetic under a mask, for which a blend
  follows; counting bits, rotations, and the upper halves of products.

The inliner copies wide constants with all their pieces.

### Which operand is written over

The eight fused operations and the four permutes of two tables have no register of their own for the result. It takes that of one operand:

| | Can be written over | Never |
| --- | --- | --- |
| Fused | The third with `vfmadd231`, the first two with `213` | |
| Two tables | The index with `vpermi2`, the first table with `vpermt2` | The second table |

K-Match takes one that ends there, then a constant that nothing else needs, and else one that is copied first
([the order](../wavefront-vectors.md#machine-records)). So a loop's `s += x[i] * y[i]` is one instruction on each turn, as is `r = r * x + k`, with
a phi and with a variable that has a register. The machine operation has that operand first and says in its immediate which one it is. B2's
checker takes each order that means the same.

## Masks (#6125)

A mask has a bit for each lane, the lowest for the first, and says which lanes take part. Its type is the smallest of `k8` to `k64` with as
many bits, so `k8` for 2 and 4 lanes too. **It is a value like any other:** a constant, loaded and stored, chosen by `select`, merged by
phis and homes, spilled, and in a slot over a call.

| Operation | In the IR | Its instruction, for 32-bit lanes |
| --- | --- | --- |
| Compare, among the lanes of an active mask | `%4:k16 = vec.cmp cmp.i32 %1, %2, %3 imm 1` | `vpcmpd`, `vpcmpud`, `vcmpps` |
| Blend: `%2`'s lane where the mask has a bit, `%1`'s elsewhere | `%5:v512 = vec.ter blend.d %1, %2, %4 imm 0` | `vpblendmd` |
| Lanes of 0 and -1 | `vec.un mask.lanes.d` | `vpmovm2d` |
| Logic | `mask.and`, `mask.or`, `mask.xor`, `mask.not`; `mask.andn`, the second without the first's bits; `mask.shl` and `mask.shr` by the immediate; `mask.join`, the first above the second | `kandw`, `kandnw`, `kshiftlw`, `kunpckbw` and so on |
| Moves | `mask.from.int`, `mask.to.int`, `mask.size` | `kmovw` |
| Whether one, or every one, of the active lanes is set | `%6:i1 = vec.bin mask.any %4, %3 imm 0`, `mask.all` | `ktestw` or `kortestw` |

- **A comparison's immediate** is the instruction's: 0 equal, 1 less, 2 less or equal, 4 not equal, 5 greater or equal, 6 greater, 3 never
  and 7 always. For floating-point lanes there are all 32. The bits of its result above the last lane are 0, so that it is an
  active mask itself.
- **Every comparison names its active mask.** "All lanes" is a constant, which takes no register: K-Match leaves it out
  (`wf_b2_soa_is_every_lane`).
- **A branch on `mask.any` or `mask.all`** is the test and one jump.
- **An undefined bit** spreads to its own lane or bit. But `mask.to.int` with one gives an undefined integer, and a test is
  undefined if a bit of the active mask is, or the bit of an active lane.
- **Nothing else takes a mask.** The IR's verifier refuses one in a scalar operation, from `add` to `icmp`, as a parameter, an argument or a
  result, since C passes masks as integers.
- **A target needs all the AVX-512 of `x86-64-v4`** for any mask, also for a `k8`, whose own instructions need less. [The
  design](../wavefront-vectors.md#types-and-features) says why. Without a part of it, vectors of 16 and 32 bytes stay as they are.
- **Registers:** `k1` to `k6`, numbers 33 to 38, given out as the vector registers are (`wf_b2_soa_alloc_non_gpr`): a loop keeps the mask that
  it uses, and one that it doesn't goes to a slot of 16 bytes. An operation that needs one borrows it, saved with all 8 bytes. `k7` stays
  free for gathers and scatters, which clear their mask. `k0` can't be an instruction's mask. It carries masks from slot to slot on an edge.
- **Constants:** K-Emit makes a mask without a bit and one with all of its type in the register. Any other one it loads.

## Memory under a mask (#6125)

**A lane that the mask leaves out isn't accessed.** Its address may lead nowhere, and an empty mask may stand beside any pointer, `NULL`
too. A load and a gather give 0 there. The mask's bits above the last lane don't count.

| Operation | In the IR | Its instructions, for 32-bit lanes |
| --- | --- | --- |
| Load, of 8 to 64 bits a lane | `%4:v512 = vec.load load.d %0, %3 imm 0` | `vmovdqu32`, with zeros elsewhere |
| Store | `vec.store store.d %0, %4, %3 imm 0` | `vmovdqu32` |
| Gather: each lane from `%0` plus its index in `%1`, times 4 for `imm 2` | `%5:v512 = vec.gather gather.dd %0, %1, %3 imm 2` | `kmovw` to `k7`, `vpxord`, `vpgatherdd` |
| Scatter. Of two lanes for one place the higher one stays | `vec.mask %3`, then `vec.scatter scatter.dd %0, %1, %5 imm 2` | `kmovw` to `k7`, `vpscatterdd` |
| Compress: the mask's lanes side by side from the lowest on. Zeros above | `%6:v512 = vec.bin compress.d %5, %3 imm 0` | `vpcompressd` |
| Expand: the way back, the lowest lanes to where the mask has a bit | `%7:v512 = vec.bin expand.d %6, %3 imm 0` | `vpexpandd` |

**Gathers and scatters** name two sizes: `gather.dq` has indexes of 32 bits and loads 64. An index has a sign. It is extended to 64 bits and
multiplied by 1, 2, 4 or 8, for the immediates 0 to 3. `wf_ir_vec_gather_lanes` knows these forms and no other:

| | Index | Data | Index's vector | Data's vector | Lanes | Mask |
| --- | --- | --- | --- | --- | --- | --- |
| `dd` | 32 bits | 32 bits | `v128`, `v256`, `v512` | The same | 4, 8, 16 | `k8`, `k8`, `k16` |
| `qq` | 64 | 64 | `v128`, `v256`, `v512` | The same | 2, 4, 8 | `k8` |
| `dq` | 32 | 64 | `v128`, `v128`, `v256` | `v128`, `v256`, `v512` | 2, 4, 8 | `k8` |
| `qd` | 64 | 32 | `v128`, `v256`, `v512` | `v128`, `v128`, `v256` | 2, 4, 8 | `k8` |

- **With two lanes** only the lower half of the vector with the 32-bit elements counts. The upper half of an index or of what is stored isn't
  read, and that of a result is 0.
- **Lanes may overlap,** at one index or in part. A scatter writes them from the lowest to the highest
  ([the contract](../wavefront-vectors.md#gathers-and-scatters)).
- **A scatter is two rows,** since a row has room for three operands. [The design](../wavefront-vectors.md#gathers-and-scatters) has their
  rules, which every pass that touches one has to keep: both in one block, nothing between them but constants, addresses and copies, and
  both copied, moved or deleted together. The IR's verifier refuses a pair that breaks the first two, and a mask of another type. It can't
  see whether a `k8` was made for 2, 4 or 8 lanes.
- **Undefined bits** may be in a lane that isn't there, and in the data that a store or a scatter writes. Not in the mask's lane bits, nor in
  the address or the index of a lane that is there: which bytes are accessed would depend on them. An undefined bit in the vector that compress
  packs makes all of its result undefined.
- **An address** goes into the instruction as for a scalar load: a base, a displacement, a place in the frame and, for a load, an index with
  its scale. Three things take an addition before it: a global's address, a store's index, and an index in the base of a gather or a scatter,
  whose one index is the vector.
- **"Every lane"** as the mask of a load or a store is left out, as in a comparison. **A gather's or scatter's mask** goes to `k7` from its
  register, from its slot or as a constant (B2's operation `MASK_IN`). The instruction clears it there, and the value keeps its own place.
- **A gather's result** never gets its index's register, because its zeros come first.
- **`compress.b`, `compress.w`, `expand.b` and `expand.w`** need AVX512-VBMI2, which `x86-64-v4` doesn't have. Everything else here needs the
  AVX-512 of that level, as masks do.
- **Not there yet:** volatile accesses under a mask, compress straight to memory (slower on the 9700X than a store of a compressed register),
  and a test for lanes with the same index.

## Tests of all these

- **`wf_opt_test --ir`** runs each operation at each width on 4,000 random and extreme inputs, undefined bits among them, and compares with
  plain C that works lane by lane, and every order of a comparison with the processor. `tests/compiler/opt/ir_mem.c` does so with 4,000
  accesses of
  each form that has a mask: in a room of one page with nothing around it, with indexes that lead anywhere, empty masks and undefined bits. In
  3,600 scatters two lanes are for one place, and in 3,700 two overlap in part. `tests/compiler/opt/ir_arith.c` has the 87 operations of the
  second
  table: 512,000 vectors against a reference that uses integers alone, that against the processor's scalar instructions, and roundings, sums that
  nearly cancel and undefined elements by name. It also divides: every pair of 8 bits, and for the other widths random pairs and every pair of
  numbers next to powers of two. Text and dump must come back, and 485 malformed rows are
  refused, every wrong pair of a scatter's rows and every wrong combination of types among them, as is every wrong place and number of a
  constant's pieces.
- **`wf_opt_b1_test`** (suite `inlined_constants`) inlines a function whose finished rows got constants of 16, 32 and 64 bytes with 1, 2 and 4
  pieces, since no C source makes such a constant yet. `main` compares every word, in the IR and as machine operations. In the same way
  `inlined_scatter` inlines a gather and a scatter whose address is made between its two rows, and leaves them out where an argument says so.
  `scan_effects` asks T3 about loops with an access under a mask.
- **`wf_opt_enc_test --self-test`** asks the encoder about every instruction and width under 25 sets of features, and `wf_vi_has` must
  agree.
- **`wf_opt_b2_test --exec`** has `src/tests/compiler/opt/b2_exec_vec.c`: each operation for `x86-64-v3` and `x86-64-v4` on operands that
  live on or die, are the same, constant, in slots or a loop's; sums of all lanes; sixteen different NaNs in pairs; 20 functions with
  more vectors than registers; and 120 random ones. Then a twin, `X_constants`, of each of the 1,101 functions of
  `tests/compiler/opt/b2_exec_wide.c` that load or take wide values: every third of these is a constant there, in eight
  forms.
- **`src/tests/compiler/opt/b2_exec_mask.c`** has about 2,200 functions with masks there: each operation in the same places;
  `if (x < y) ... else ...` under an active mask, as a vectorizer writes it; tests as a value, a branch and both; 40 vectors and 20 masks at
  once; masks across a 64-byte builtin; and 120 random ones. 344 are twins, `X_masks`, of the wide functions that only move their values,
  whose loops change the places of up to 40. Calls go to a function that writes `k1` to `k6` and all 32 vector registers.
- **`src/tests/compiler/opt/b2_exec_mem.c`** has 1,161 functions with accesses under a mask, compress and expand: each access with 24 forms of
  address, and all with operands in the same places as above. Unused lanes have indexes that lead nowhere, and 48 functions work at the first
  and the last byte of a page beside missing ones, there and at `NULL` with empty masks. Others have more of all values than registers; a
  scatter's rows at rows 61 to 66 of a function, since the passes take 64 at a time, with operands that nothing else uses, in registers or in
  slots; and accesses between a call that returns an aggregate and its store. 120 random ones mix them with scalar loads and stores of the
  same bytes.
- **`src/tests/compiler/opt/b2_exec_arith.c`** has 3,730 functions with the 87 operations: each one at every length that `x86-64-v3` or `v4` has
  it at, with operands in the same places as above. Those with three operands also have each of them as a loop's variable that the result goes
  to, and four of them every choice of the operands that live on and of the constants. Then division at each width,
  `if (s[i] < 32) out[i] = 1u << s[i];`, and 120 random functions with lanes of all sizes, among calls, stores and loads of what was stored.
- **GNU `as`** gets the code of all functions with wide values or masks back from `objdump`, for each target with exactly its features
  (`tests/compiler/opt/b2_native_as.c`): 255,000 different instructions. It has to refuse a `vpcompressb` and a `vpermb` among those for
  `x86-64-v4` and a load under a mask among those for `x86-64-v3`.
- **Planted mistakes:** another operation, another immediate, a result in its first operand's register, half of a constant, another mask, none,
  and a test with its operands the other way round. For accesses also no mask in `k7`, another one or that of the next scatter; a gather into
  its index's register or over an old value; another scale, displacement or size of the index. For fused operations and permutes also the other
  form for the same registers, two operands exchanged, and a result outside the register that it is written over. In the division the four mistakes
  of [its proof](../wavefront-vectors.md#integer-division). They are planted in what the interpreter runs,
  in what B2's checker reads and in the native code. The checker also gets half of a mask spilled, masks in `k0` and `k7`, one row of a
  scatter marked dead, a load folded past a store or a scatter under a mask, and a call's result in its variable before a load or a gather has
  read that.
- **`wf_opt_b2_test --self-test`** has what a run can't show, since the code would only be slower. Of 33 vectors that live across a
  loop, a constant that the loop uses keeps its register, and one that is needed once behind it gives way. No operand is copied to
  save it. K-Emit writes a constant down once, and a number goes from a general register to every lane at once. Of eight masks the one that
  a loop uses keeps its register, "all lanes" takes none, and an edge saves none to move masks between slots. An access has its address in it,
  and a gather's mask goes from its slot straight to `k7`. A sum of products and a polynomial are one instruction on each turn of a loop.

## Vectors wider than 16 bytes with an AVX target (#5849)

With an AVX `-march` or `-mavx`, `buster-opt` passes and returns a 32-byte vector in a `ymm` register, and with AVX-512 a
64-byte one in a `zmm`, as the x86-64 psABI says, and so too a struct or union whose value is one such vector
(`WF_SYSV_WIDE`, `wf_opt_wide_class_cold` in `compiler/opt/capture.c`):

- **The class** comes from every eightbyte of every member. The aggregate takes the register if a vector of its whole size is
  at its start and any other member is `float` or `double` in the first eightbyte or a vector at the start. An integer, a
  pointer, a bit-field or a second element that reaches further puts it in memory. An empty member or an array of no elements
  counts for nothing. A vector of `__int128` is in memory.
- **Arguments:** the first eight, together with the other floating-point ones. What is left over goes in memory at the type's
  alignment. A variadic function's unnamed argument is always in memory, and so `va_arg` reads it from there. A function
  without a prototype gets its arguments in registers.
- **A parameter's address:** a parameter that came in a register gets a slot at a multiple of 16, and one at its type's
  alignment if the function takes its address, by `&` or as an array member's value (`wf_align_wide_params_cold`). That
  realigns the frame as an over-aligned local does, with the same two limits.
- **Without AVX,** or for a 64-byte vector without AVX-512, all of these stay in memory, as with gcc.
- **Optimized code** has the value in memory, as every vector but a 16-byte one (#5994), and moves it to and from the register
  at a call, a parameter and a `ret` (the IR's classes `WF_IR_ABI_VEC32` and `WF_IR_ABI_VEC64`). A packed
  structure of one goes in the same register, and at the next eightbyte on the stack: its class has `BUSTER_WF_IR_ABI_AT8` too (#6099). In
  the same way `BUSTER_WF_IR_ABI_AT16` places a structure of integers or doubles that is aligned to 16 (#6284).

`buster-cc` ignores `-march` and has none of this code.

clang 23 and gcc 13 disagree with each other in five places. Wavefront does what the psABI says, so a call between its code
and the other compiler's fails there, as one between clang's and gcc's does:

| What | psABI and wavefront | Differs |
| --- | --- | --- |
| a union of a vector and an array of over 16 bytes (`int[8]`) | memory | clang: a register |
| a struct of a vector and an empty member or an array of no elements | a register | clang: memory |
| a variadic function's named vector | a register | clang: memory |
| a 64-byte vector returned without AVX-512, or any wide one without AVX | memory | clang: two or more registers |
| a variadic function's unnamed union of a vector and a shorter member | memory | gcc: a register, and its own `va_arg` crashes gcc |

`opt/exec/wide_abi.c` passes 43 types, five of them in 40 more structures (#6956), between every two of clang, gcc and both of `buster-opt`'s paths, and what the first
three rows name between gcc and `buster-opt` alone. Both sides take an explicit width selector (`-DWIDE=32` for `x86-64-v3`, `-DWIDE=64` for `x86-64-v4`) rather than
testing `__AVX512F__`, so compilers with different predefined macros select the same interface and link cleanly (#7194; `-march` macros are tested independently by
`wf_dr_march_macros` in `src/tests/compiler/gates_driver.c`). Without `-DWIDE_PROBE`, `opt/exec/abi_main.c` and `wide_abi.c` carry no probe code, globals or assembly
(so `wf_opt_abi` with `abi.c` and ordinary `wide_abi.c` builds with only `-DWIDE` link cleanly). With `-DWIDE_PROBE` on `abi_main.c` and both `wide_abi.c` sides,
`--probe` runs SysV x86-64 assembly location probes for callee arguments, caller arguments, callee results and caller results over 13 rows (50 observations per side):
the six core shapes (`V32`, `One32`, `WithFloat`, `V64`, `One64`, `WithInts`), the documented clang exceptions (`WithNothing`, `NoneFirst`, `NamedVarV32`, plus clang's
v3 `ymm0+ymm1` return of `V64`), and four active-member union rows (`OverAlignedDoubleUnion`, `OverAlignedVec16Union`, `OverAlignedVec32Union64`, and the positive
register control `Aligned16DoubleUnion` for #7234-#7237 and #7240-#7241), checked alongside independent register, memory (modeling `buster-cc` and scratch-register
copies), split-register, 8-register snapshot (`ymm0..7` / `zmm0..7`), and malformed assembly control stubs, flipped-expectation refusals (`--flip-row`,
`--flip-control`), and rejected invalid flip selectors. A CPU without AVX-512 still builds and links all `x86-64-v4` objects and executables and executes none of them;
`buster-cc` stays out of the four-compiler gate until step 2.

To reproduce the manual `x86-64-v4` link and independent location observation between `buster-cc` (no forced feature macros) and `buster-opt` (both directions):

```sh
clang -DWIDE_PROBE -Wall -Wextra -Werror -c src/samples/compiler/opt/exec/abi_main.c -o build/abi_main.o
build/buster-cc -std=gnu17 -w -march=x86-64-v4 -DWIDE=64 -DWIDE_PROBE -DSIDE=a -DOTHER=b -DALL -c src/samples/compiler/opt/exec/wide_abi.c -o build/cc_a.o
build/buster-cc -std=gnu17 -w -march=x86-64-v4 -DWIDE=64 -DWIDE_PROBE -DSIDE=b -DOTHER=a -DALL -c src/samples/compiler/opt/exec/wide_abi.c -o build/cc_b.o
build/buster-opt -O2 -std=gnu17 -w -march=x86-64-v4 -DWIDE=64 -DWIDE_PROBE -DSIDE=a -DOTHER=b -DALL -c src/samples/compiler/opt/exec/wide_abi.c -o build/opt_a.o
build/buster-opt -O2 -std=gnu17 -w -march=x86-64-v4 -DWIDE=64 -DWIDE_PROBE -DSIDE=b -DOTHER=a -DALL -c src/samples/compiler/opt/exec/wide_abi.c -o build/opt_b.o
# Both link directions exit 0 (same explicit -DWIDE=64 interface, no forced __AVX512F__):
clang -no-pie build/cc_a.o build/opt_b.o build/abi_main.o -o build/cc_a_opt_b
clang -no-pie build/opt_a.o build/cc_b.o build/abi_main.o -o build/opt_a_cc_b
# Observe each side's actual locations independently of mixed-compiler execution (status 0 in report mode):
build/cc_a_opt_b --probe --side a --width 64 --compiler buster-cc --config "-march=x86-64-v4 -DWIDE=64" --mode report
build/cc_a_opt_b --probe --side b --width 64 --compiler "buster-opt -O2" --config "-march=x86-64-v4 -DWIDE=64" --mode psabi
build/opt_a_cc_b --probe --side b --width 64 --compiler buster-cc --config "-march=x86-64-v4 -DWIDE=64" --mode report
build/opt_a_cc_b --probe --side a --width 64 --compiler "buster-opt -O2" --config "-march=x86-64-v4 -DWIDE=64" --mode psabi
```

Every `buster-cc` observation reports `observed=memory` (all 50 observations per side, exit 0 in `--mode report`; exit 1 under `--mode psabi`), while `clang` (`--mode
clang`) and `gcc` (`--mode psabi`) pass all 50 expectations (exit 0) and `buster-opt` currently fails only the pinned `OverAligned*` union rows below until
`wf_opt_wide_class_cold` is fixed.

### Over-aligned nested aggregates in wide unions (#7234-#7237, #7240-#7241)

All six failures share one ABI classification defect in `wf_opt_wide_class_cold` (`src/buster/compiler/opt/capture.c`), called from `wf_sysv_classify_struct_cold`
(`src/buster/compiler/lower_c17.c`) and shared by both `-O0` lowering (`src/buster/compiler/lower.c`, `src/buster/compiler/lower_c17.c`) and `-O2`
(`src/buster/compiler/opt/b1.c`, `src/buster/compiler/opt/b2_soa.c`, `src/buster/compiler/opt/x86_64/emit.c`). Because both paths read the same classifier, `-O0` and
`-O2` agree with each other while both disagree with Clang 23, GCC 13 and the x86-64 psABI:

- **psABI §3.2.3 rule violated:** Step 4 classifies each aggregate field **recursively** (including post-merger cleanup on the nested aggregate) before merging into
  the enclosing aggregate. Under Step 5(c), any aggregate larger than 16 bytes whose upper eightbytes are not `SSEUP` classifies as **`MEMORY`**, and under Step 5(a)
  any `MEMORY` field forces the enclosing union to **`MEMORY`**:
  - `#7234-#7237`: `struct { double m1; } __attribute__((aligned(32)))` has `sizeof == 32 > 16` with eightbytes `[SSE, NO_CLASS, NO_CLASS, NO_CLASS]` -> **`MEMORY`**
    -> `union { struct ... m3[1]; signed char m4 __attribute__((vector_size(32))); }` -> **`MEMORY`**.
  - `#7240-#7241`: `struct { unsigned char m4 __attribute__((vector_size(16))); } __attribute__((aligned(32)))` has `sizeof == 32 > 16` with eightbytes
    `[SSE, SSEUP, NO_CLASS, NO_CLASS]` -> **`MEMORY`** -> `union { struct ... m6[1]; unsigned long m7 __attribute__((vector_size(32))); }` -> **`MEMORY`**.
- **Why `wf_opt_wide_class_cold` misclassifies it:** when peeling a 1-element array (`ai.elem_count == 1`) or visiting a nested struct/union member, it flattens the
  nested aggregate's fields straight onto its worklist without checking whether a nested aggregate with `si.size > 16` recursively classifies as `MEMORY`. It also skips
  a nested `si.size > 16` aggregate whose `si.first_field == 0` (such as `struct { int : 1; } __attribute__((aligned(32)))`, where unnamed bit-fields are absent from
  `struct_fields`). Any fix must reject a nested aggregate with `si.size > 16` unless that nested aggregate itself classifies as `WF_SYSV_WIDE` (checked before testing
  `si.first_field != 0`).
- **Scope and controls:** the misclassification affects arguments and returns (`sret` in `%rdi` vs `ymm0`/`zmm0`), `[1]` arrays and direct members, nested over-aligned
  unions, non-`aligned` >16-byte unnamed-bitfield structs (`sizeof == 24`), and `x86-64-v4` 64-byte unions (`struct { Char32 v; } __attribute__((aligned(64)))` in union
  with `Char64`). All four compilers agree on register passing when the nested aggregate has `sizeof <= 16` (`aligned(16)`, plain `UChar16`, or field-level `aligned(32)`
  on an 8-byte struct) or is itself a full-width vector struct (`struct { Char32 v; } __attribute__((aligned(32)))`), and agree on 32-byte-aligned stack passing once
  `ymm0..7` are exhausted by eight prior `Double32` arguments.
- **Wrong values vs. padding vs. documented ABI exceptions:**

| Category | What | Verdict |
| --- | --- | --- |
| Wrong values (Buster defect) | Defined-C active `.m4`/`.m7` (zero padding) and active `.m3[0].m1`/`.m6[0].m4` (padding poisoned with `0xA5` and never read) with flanking `double` + stack `tail`, plus returns | Clang 23, GCC 13 and psABI pass/return in `MEMORY`; `buster-opt -O0/-O2` pass/return in `ymm0`/`zmm0`, causing wrong values, stack-arg shifts, or SIGSEGV in both directions |
| Padding (not a defect) | `S0_2` bytes `8..31`, `S0_5` bytes `16..31`, `S0_11 { unsigned char m9; int : 19; }` bytes `1..3` | Never read by reduced defined-C tests; `ctl_s11_pad` poisons bytes `1..3` with `0xA5`/`0x5A` and passes all 16 pairings |
| `wide-union` (`src/samples/compiler/calls/known.tsv`) | Union of vector and multi-element array >16 bytes (`int[8]`, `UChar16[2]`) | Does **not** apply: Clang puts `int[8]` unions in `ymm0`, but Clang 23 and GCC 13 both put `[1]` of a >16-byte over-aligned struct in `MEMORY` |
| `unnamed-bits` (`src/samples/compiler/calls/known.tsv`) | Unnamed bit-field eightbyte class (`NO_CLASS` in Clang/psABI vs `INTEGER` in GCC) | Does **not** apply to `S0_11` (named `m9` makes eightbyte 0 `INTEGER` in both) or 24-byte `Bitfield24` (`sizeof == 24 > 16` -> `MEMORY` in both Clang and GCC) |
| `buster-cc` and `#6352` `-O2` fallback | `buster-cc` ignores `-march` (all >16B in `MEMORY`); Replay B's unshrunk 19-arg function fell back to `-O0` | Orthogonal: reduced `wide_overaligned_union.c` compiles at `-O2` with zero `--opt-report` fallbacks |

- **Regression tests:** `wf_opt_wide_abi` (`src/tests/compiler/gates_opt.c`) runs:
  - the four active-member probe rows in `src/samples/compiler/opt/exec/wide_abi.c` / `abi_main.c`;
  - the defined-C matrix in `src/samples/compiler/opt/exec/wide_overaligned_union.c` / `wide_overaligned_union_main.c` (`12` `v3` / `14` `v4` defect cases and `7` `v3` /
    `9` `v4` controls, every struct containing at least one named member, zero `-O2` fallbacks). The runner retries interrupted `waitpid`, reports `PASS`, `MISMATCH`,
    `SIGNAL`, or `ERROR`, and returns exit `2` for harness errors; the gate checks every expected `(case, direction)` exactly once, distinguishes observed `MISMATCH` from
    allowed `SIGSEGV` (`sret` / misaligned stack when Buster calls Clang or GCC), and verifies negative controls (failed launch, `SIGABRT`, disallowed `SIGSEGV`, and
    missing/duplicated observations with unchanged totals);
  - the separate GNU-extension `first_field == 0` diagnostic in `src/samples/compiler/opt/exec/wide_overaligned_union_ext.c` (`struct { int : 1; } __attribute__((aligned(32)))`,
    kept out of the defined-C matrix because C17 §6.7.2.1p8 leaves structs without named members undefined).

To run a single defined-C pairing manually:

```sh
clang -std=c17 -O2 -DWIDE=32 -c src/samples/compiler/opt/exec/wide_overaligned_union_main.c -o build/ou_main.o
clang -std=gnu17 -O0 -march=x86-64-v3 -DWIDE=32 -DSIDE=a -DOTHER=b -c src/samples/compiler/opt/exec/wide_overaligned_union.c -o build/ou_clang_a.o
build/buster-opt -O2 --opt-report --opt-verify -std=gnu17 -march=x86-64-v3 -DWIDE=32 -DSIDE=b -DOTHER=a -c src/samples/compiler/opt/exec/wide_overaligned_union.c -o build/ou_opt2_b.o
clang build/ou_clang_a.o build/ou_opt2_b.o build/ou_main.o -o build/ou_clang_opt2
build/ou_clang_opt2 --controls   # exits 0 (14/14 PASS)
build/ou_clang_opt2 --defects    # exits 1 (24/24 MISMATCH or allowed SIGSEGV until wf_opt_wide_class_cold is fixed)
```

