# Wavefront: two versions of a vector kernel (`wf_equiv pair`, `wf_equiv layer`)

Whether two versions of a vector function do the same for every input. Part of [the wavefront guide](wavefront.md), which has the
tools, the builds and the gates. [The guide of `wf_equiv`](wavefront-equiv.md) says how it compares machine code, and what its
verdicts mean.

[#6270](https://github.com/buster14a/buster/issues/6270) builds the engine's vector code a second time, for x86-64-v3, with a layer
of functions that do what the AVX-512 instructions do. `pair` proves two versions of a function equal, and `layer` proves each
operation of that layer:

```sh
build/wf_equiv layer --known src/samples/compiler/equiv/layer.tsv src/buster/isa.h
                                                                # each operation, against the instruction of its name
build/wf_equiv pair --all kernels.c                             # one file with both versions, under #ifdef __AVX512BW__
build/wf_equiv pair --function NAME first.c second.c -- -Isrc   # two files, and why one function isn't proved
```

## What `pair` compares

It compares the functions of one name. The first version is compiled at `-O0` with clang's traps, so it is what C says. The second
is compiled at `-O2`, so it is the code that would run, and mistakes of clang's optimizer show as well, such as
[#6419](https://github.com/buster14a/buster/issues/6419). `--first` and `--second` replace the flags for their processors. A
function should take its vectors through pointers, since the two ABIs pass them by value in different places.

- **Results, memory, registers and calls** must be the same, as `wf_equiv` has it for one compiler against another. Any two
  pointers may overlap. A narrow argument comes extended to 32 bits, since clang's callers do that and its code relies on it.
- **Reads:** the second version may read another byte than the first only in a 4 KiB page that the first uses as well, or in a
  constant of its own. So it can't fault where the first doesn't. A masked load that reads all 64 bytes must have looked at the
  page and at an empty mask.
- **Writes:** only bytes that the first version writes, too. A masked store that writes back what was there differs.
- **Static functions** that clang didn't inline may have a calling convention of their own. They are followed on both sides, and
  have no verdict of their own.
- **Loops** of either version are followed for up to 3 turns, or as many as `--turns` says (64 at most). A loop over the bits of a
  mask ends after as many turns as there are bits, so with those it is proved for every mask. `proved in part` says how many
  instructions of the first version, or else of the second, no compared input reached.

**What a proof assumes:** ordinary memory. Reading a byte has no effect and gives what was written last, so no device's registers and no other
thread that writes there meanwhile. Reads are compared by pages, since that is what decides whether they fault, and writes byte by byte. So
a proof doesn't say that both versions read the same bytes. It says that the second faults nowhere where the first doesn't, writes the same
bytes, and gives the same results. A variable of its own that only the second version reads is a difference, though it couldn't fault.

It also assumes C's default floating-point environment: rounding to nearest, exceptions masked, and nobody who reads the status in `MXCSR`. **Only
the bits of results are compared, and not that status.** The 32 comparisons of `vcmpsd` ask 16 questions, each once quietly and once so that a quiet NaN raises
the invalid exception. Both of a pair give the same bits, so a version with the other one is `proved`. `eq_test_signals` shows both sides of that
on the processor, and the pair `compare_signals` that the tool doesn't look at it. Whoever teaches it that has to change both, and this paragraph.

What it can't do is `undecided`: a branch for each bit of a mask of 64, a byte compress whose mask comes from the same bytes, a
vector passed by value, and a few instructions that clang doesn't make for either processor. A function may take ten seconds.

## The layer

`layer` reads the operations from the header. It writes a function for each, and for each value that clang accepts as an immediate, and
compares them with 33 turns. All must be proved. An alias such as `_kand_mask16`, which shares a function of the layer with `_mm512_kand`, is
compared with the instruction behind its own name. The tool fails if it doesn't understand an operation (`tests/compiler/equiv_layer.c`
has a table of those with an immediate), and for a name that the header takes away from clang with `#undef` without defining
it in that form.

**What is proved,** for the 249 operations of the layer (Host 1, [#6407](https://github.com/buster14a/buster/pull/6407)). A proof is about the bits of
the result and about memory, and not about the floating-point status, also in the class `every input`:

| Class | Operations | |
| --- | ---: | --- |
| `every input` | 245 | Of `_mm512_castsi128_si512` and `_mm512_castsi256_si512` only the lower part is compared, since the upper one has no defined value |
| `chosen masks` | 3 | `_mm512_maskz_loadu_epi8`, `_mm512_mask_storeu_epi8` and `_mm512_mask_storeu_epi16`: a loop over their masks has too many paths. They are proved with any half of a mask beside an empty and a full other half, and with masks that repeat 16 bits. A mistake that only shows if both halves are partly set and differ may not be found. The independent control for that is `wf_host_isa_test`, which runs each operation with 256 random masks and every contiguous one beside the real instruction, with guard pages. It notices such mistakes in all three, but it's a test and no proof |
| `no defined result` | 1 | `_mm512_undefined_epi32` |

**`src/samples/compiler/equiv/layer.tsv` has a line for each operation:** its public name, its class and the exact immediates. The gate fails for a
name that is missing, new or there twice, for another class, and for another set of immediates. What counts are the proofs: each must be
there
once, and none stands in for another. A header without the layer fails. For a new operation the failure prints the line that it needs:
add that to `layer.tsv` in the pull request that adds the operation.

## Tests

- **`src/samples/compiler/equiv/kernels.c`** has 28 vector operations in both versions, and 15 with a mistake that such a version could
  have. `kernels.tsv` has the verdict of each: 28 proofs, two of them to 3 turns, and 15 differences. Any other verdict
  fails.
- **The self-test** has 79 pairs of versions, 22 small layers and lists, and one in eight of 14,954 forms of vector instructions against the
  processor. After a change to `tests/compiler/equiv_vector.c`, test all of them: `--self-test --every-form` takes 39 s
  on four CPUs, and the self-test alone 24 s.
- **56 of these forms are never tested,** and the tool leaves them undecided. clang doesn't make these for the engine: 36 expansions from memory,
  10 moves of one lane with a mask, and 9 `vpermilps` with a vector of indices. The last one is AVX10.2's `vmovd` between vector registers.
  `eq_wide_gaps` has the list. The self-test counts them among all forms every time, and fails for any other that it can't test.

`wf_gates --only kernels` runs all of this. The result is the same whichever version `wf_gates` builds, so the queue runs it once, on the item `t1`.

## How it works

A vector register is eight terms of 64 bits, a mask bit is a condition, and an index into a small table or buffer is a choice among
its entries. A table may have up to 4,096 bytes: of a function that reads a larger one with an index, the tool says nothing. The words that choose something, such as masks and indices, have to come first in the diagrams' order. Which ones
these are shows only when the code runs, so it runs a few times.
