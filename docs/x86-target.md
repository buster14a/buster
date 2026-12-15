# Generated-code instruction set

The default is **x86-64 baseline**, as the owner chose for #180 on
2026-10-21. The compiler executable still requires the Linux/Zen 5 host that
`build.sh` builds for. Its host intrinsics do not enable instructions in an
output program.

The assembler takes the target options:

```sh
./build/compiler assemble -march=x86-64 -o output.o input.s
./build/compiler assemble -march=x86-64-v2 -o output.o input.s
./build/compiler assemble -march=x86-64-v3 -o output.o input.s
./build/compiler assemble -march=x86-64-v4 -o output.o input.s
./build/compiler assemble -march=znver5 -o output.o input.s
./build/compiler assemble -march=native -o output.o input.s
```

The last `-march=` wins. `x86_target_parse` takes these six profiles and fills
the `X86Target`; another name is an error. `-mtune=` changes nothing the
assembler emits. The preprocessor, which took every x86-64 CPU clang 23 knows
and every `-m` feature switch, resolved them as clang does and wrote their
macros (`c_predefines.c`), was deleted with the C compile path (#5156), and so
were the lowering's readers of the target's `extensions` (`X86Extension`:
AVX512-FP16, AVX-NE-CONVERT, AVX10.2, XOP and the others past the features
this file knows by name), which form eligibility doesn't classify.

`x86_target.c` supplies the bitset and target parser. A zero-initialized
`X86Target` means baseline. The v2/v3/v4 profiles are cumulative; the named Zen 5
profile includes its optional extensions. `native` reads CPUID at option parsing
time. It requires XSAVE/OSXSAVE and XCR0's XMM/YMM bits before exposing AVX,
and the opmask/ZMM state bits before exposing AVX-512 and AVX512-FP16's
extension, which tests read to run its code. Missing CPUID leaves
remain zero. Its feature catalogue covers the supported Zen 5 host; this is not
a CPU-dispatch mechanism or a promise of support for other compiler hosts.

`test-x86-target` compares each profile's features, live `native`'s
included, with the feature macros Clang and GCC predefine for the same
`-march` (below).

## Record eligibility

Include `x86_target_forms.c` after the encoder and build a byte table with
`x86_target_forms(&target, allowed)`, where `allowed` has `X86_FORM_COUNT` bytes.
It visits sixteen contiguous 32-bit feature-mask rows at once, using AVX-512 on the host,
its one implementation (its scalar twin went in #2924). There is no gather, allocation or
change to the 16-byte `X86Instruction` or the encoder's templates. The rows that
need a feature the 32-bit word doesn't project (AVX512BF16's, AVX512BITALG's,
AVX512IFMA's, AVX512VBMI2's, AVX512VNNI's, AVX512VPOPCNTDQ's and AVX-VNNI's: 125,
#760) are its rare case: `BUSTER_X86_TARGET_EXTENDED`'s rows, last in `x86_target_rows.c`, whose
compact words carry a mark no target has, so that the vector loop denies them.
Their rest words (`x86_target_rest_requirements`: the 31 features the compact
word doesn't project, 0 for every other row) and a compile-time bitset of the
blocks of 16 forms that hold one (`x86_target_extended_blocks`, 29 of 523) then
decide them: after the loop, each such block's 16 lanes again, by both words
(#3451, which replaced a scalar pass over their full requirements: 0.93 of its
time on the 9700X; buster-performance's `phase-d-3451-target-forms/`). A branch
inside the loop cost 31 to 36% more, and a rest word read in every block 23 to 43%.

`x86_target_rows.c` is the single source for immutable policy data. The vector
builder reads the compact32 table (8,358 forms, 33,432 bytes), and for the extended
blocks the rest32 table (33,432 bytes, all but the extended rows' words 0). The full requirements keep all 64
feature bits densely for 3,480 classified rows (27,840 bytes), with their form
indices (6,960 bytes).

A uint16 inverse map (16,704 bytes) gives full-width metadata queries their
canonical dense slot plus one. Zero means unknown, and the bounded query returns
zero for out-of-range forms. Forward/inverse/requirement/projection checks cover
every form; independent named-form expectations and external ISA checks remain.
The four arrays contain 84,912 payload bytes before alignment (66,782 before
#760's rows), replacing 116,894 bytes of sparse64, compact32 and dense-reference
data. A compact row with a requirement outside the 32-bit projection, an
extended row without one or before a compact row, and a row without the
classified marker fail at compile time.

The executable's main units share these arrays through the frontend's existing
hidden policy-data home; standalone inclusions stay static. Kernels read them
directly, with no initialization, allocation or mutable state. Both builders
capture the target feature word before any output write, preserving tested
target/output overlap and exact unknown-form denial.

The assembler builds its mnemonic index for one target, excluding ineligible
forms before either matching path runs. Its syntax is the form table's own
(#1134: every 64-bit form whose operands the parser reads, the assembler
guide's "The admitted forms"), so this table is what decides which of them a
target takes, and a form it doesn't classify is refused on every target. #1134
classified the user-level forms it hadn't (each by its CPUID features, with
AVX512VL for a packed instruction's 128- and 256-bit EVEX forms), which the GAS
architecture gate below checks like the others; the CET shadow stack's are
among the rows that gate skips, as GNU as 2.42's znver5 has no SHSTK. Its final
resolved records pass `x86_target_validate` at the external-input boundary.
Tests cover every indexed form, all six profiles, option order and independent
tuning. Initialization computes each
form's admission and operand roles from its descriptor. ISA filtering and final
record validation still apply per form.
The canonical policy retains #565's baseline string instructions and 512-bit
quadword moves; the latter require AVX512F, independently of AVX512DQ.

Default64 initialization builds base and FS entries, copies FS entries to GS,
and patches the optional segment byte in both byte halves. Layout and fallback
decisions are identical; the direct builder is retained when the expected prefix
location changes. Other modes and fixup copies keep their existing construction.
The backend selection/native test, deleted in #5156, compared all 50,112 default64 entries, including segment variants
and fixups, with direct per-form construction. Frozen before/after comparisons
cover the complete bytes of all five modes.

The default64 full-store encoder stages its final one-to-fifteen-record tail
in an inlined source helper. Tails of one to four records use one quad; longer
tails keep the existing computation, using only one- and four-quad source paths. It returns
the final byte count and takes the fixup cursor by value; no further encoding
follows that result. Actual stack retention and spills are checked in compiled
code and measurements. Full groups, other modes and alternative gather/store
paths keep their behavior, as do record format, bytes, offsets/fixups and capacity.

`x86_target_form_allowed` tests a form including its FS/GS and fixup flags.
`x86_target_validate` checks both ISA eligibility and `x86_validate`'s operands,
returning the first failing record index, or the count on success. Initialize
the encoder before operand validation, as for its existing validator. Use this
at external-input boundaries and in every selector test; the trusted encoder
and branch-sizing loops retain their existing contract.

The requirement table is explicit. It was written for Tier 0's templates and
generated deferred/ABI/frame records (deleted in #5156), and covers scalar SSE compares, XMM integer
moves and exchanges; baseline locked arithmetic/bit/atomic operations; x87
arithmetic, conversions and state operations; SSE3/SSSE3 families and bounded
SSE4 operations; scalar AVX moves, arithmetic and conversions; the FMA
families in VEX and EVEX; and Tier 0's vector values' 128- and 256-bit
`vmovdqu64` moves and `vpxord` (AVX512F and AVX512VL, #221: their slots' moves
through zmm16, and its zeroing), and EVEX's `vmovd` and `vmovq` (AVX512F: the
loads and stores of its vectors of 4 and 8 bytes); and the front end's X86 rows'
VEX and EVEX forms with their families (#760: VEX's 256-bit integer forms and those AVX2
has at every length, the broadcasts, permutes, masked moves, variable shifts
and gathers, by AVX2; the opmask registers' forms and their tests by their
sizes' AVX512F, DQ and BW; the byte and word elements' BW, the quadwords'
multiplies, conversions and mask moves' DQ, AVX512CD's conflicts and leading
zero counts; AVX512VBMI's byte permutes and AVX512VBMI2's byte and word
compresses and expands and concatenating shifts, each with BW, as
AVX512BITALG's vpshufbitqmb and byte and word counts and AVX512BF16's
conversions and dot product are, since clang's options and GNU as take BW with
them; AVX512VPOPCNTDQ, AVX512IFMA, AVX512VNNI, AVX-VNNI, AVX512VP2INTERSECT,
GFNI, AES, VAES, F16C's conversions and PREFETCHI's prefetches), each form's own requirement written out in
`x86_target_rows.c`'s last blocks. The compact word keeps the features to AES at
their bits and then PCLMUL, AVX512VBMI, AVX512VP2INTERSECT, GFNI, VAES and
PREFETCHI at the next six; AVX512-FP16, an extension the table doesn't
classify, leaves its forms unclassified, and so do AVX-IFMA and AVX-NE-CONVERT,
which the table has no bit for, their VEX forms of vpmadd52luq, vpmadd52huq and
vcvtneps2bf16. VEX's vbroadcastss and vbroadcastsd from a register are AVX2's,
from memory AVX's: the form's requirement is its register operand's.
`FISTTP` requires SSE3 even though its encoding uses x87 registers. A zero row means **unclassified and
unavailable**, including on `native`; it never means baseline. A newly added
form therefore cannot silently become eligible. The table is not a claim that
all of the encoder's catalogue has been classified. Extend it, with independent
ISA expectations, as selectors and the assembler adopt additional families.

The tests distinguish BMI's VEX forms from AVX, APX's EVEX forms from AVX-512,
128-bit AVX integer forms from their AVX2 256-bit counterparts, scalar EVEX
from packed AVX512VL, and KMOVW (F), KMOVB (DQ), and KMOVD/Q (BW). FMA eligibility
does not grant permission to contract an expression: floating-point semantics
still belong to the selector.

```sh
./build/compiler test-x86-target
```

Run each through `EXCLUSIVE_OWNER=... ~/buster-fast-bench/exclusive.sh` on the
9700X. Tests cover synthetic CPUID/OS state, bounded target names, invalid
options, all 65,536 encoded form values at six targets, random valid operands
for every admitted form, the table against its definition (each form allowed
exactly when `x86_target_requirement` classifies it and the target covers that
requirement) and protected page edges.
They also cover every subset of each distinct requirement mask, each profile
with each individual feature removed, and first-failure rejection for every
form at all six profiles. Every raw feature bit alone, reserved target bits,
unaligned output sentinels and every compact-row round trip are checked too.
These kernel checks use the requirement table as
their scalar specification; independent named-form expectations and GNU as's
architecture gate establish instruction legality. The assembler oracle checks
every classified form at baseline/v2/v3/v4/Zen 5 and with individual features
removed, including FMA and AVX512VL/BW/DQ, AVX2 from v3, and (#760) AVX512VBMI,
AVX512VBMI2, AVX512BITALG, AVX512IFMA, AVX512VNNI, AVX512BF16,
AVX512VP2INTERSECT, GFNI, VAES and AVX-VNNI from Zen 5. An unavailable tool,
malformed input, unknown architecture or unexpected diagnostic fails the oracle.
GNU as 2.47 has one explicitly reported coverage gap: its dual FMA/AVX512F
templates accept the 144 packed EVEX XMM/YMM FMA forms with AVX512VL disabled,
and its dual AVX/AVX2 and AVX512F ones 50 of the X86 rows' (#760: the variable
shifts, vpermd, vpermq, vpermps, vpermpd, vpermilps, the broadcasts, vaesenc,
vaesdec and vgf2p8mulb, their broadcast forms too). Those cases remain denied by
the policy and covered by independent F|VL minimal-feature negatives; they are
counted separately from external assembler comparisons. If a later assembler
rejects them, they follow the normal comparison.

`test-x86-target` runs the policy and profile checks in the x86 unit
(`main_unit_x86.c`), with that unit's encoder state. The
`test-x86-target-selection` command, which replayed Tier 1's selector and Tier
0's templates at each target, went with them (#5156).

Both matcher paths validate a candidate before encoding it to choose the
shortest instruction. The scalar matcher does not repeat that same validation
inside a length-only call. Catalogue tests compare its length and every emitted
byte with the checked scalar encoder, alongside malformed operands and ISA
rejection checks.

The policy command compares every matcher's admitted form with the uncached
syntax predicate and scalar ISA policy over all six profiles, every individual
feature removal and an all-feature target. These checks have no selector dependency.

Target feature macros are compared with both Clang and GCC for all six profiles,
including live `native`; compiler-specific macro differences are recorded
explicitly. GCC 16.2.1 has no `__INVPCID__` or `__RDPRU__` macro, and its named
`znver5` omits `__SHSTK__`, which its native resolver reports on the 9700X.
Those macro differences do not remove the actual target capabilities.
`benchmark-x86-target`, deleted in #5156, checked the table against its
definition before reporting 21 medians for building a whole table, in
nanoseconds and hardware cycles; `--after-predefines MS` emitted target macros
for 100–300 ms before each sample, and `--iterations 1` isolated the initial
table after that conditioning. This was configuration work, not an end-to-end
compiler speed claim.

## Historical 9700X measurements

The following 2026-10-21 results describe the earlier 64-bit vector table.
The compact-table and matcher follow-up is recorded separately with exact
revisions and qualification status in
[the optimization campaign](https://github.com/buster14a/buster-performance/tree/codex/180-isa-policy-20261025/docs/measurements/isa-policy-180-optimization-2026-10-26).

Measured on 2026-10-21 UTC with Clang 23.1.1, `build.sh`'s `-O3 -march=native`
and CPU 2 of the Ryzen 7 9700X, taking the shared lock separately for each
command. The workload builds all 8,352 eligibility bytes for `znver5`.
`6a84160` expanded each predicate to eight qwords, shifted them to ones and
narrowed them to bytes. `0e056d1` expands the predicate directly to bytes.
Each process reports the median of 21 samples. These are ranges of medians
from three independent processes per row and build.
Each cell is **ns/table (core cycles/table)**.

| Preceding work and sample size | Qword expansion | Direct bytes | Scalar source in the direct-byte build |
| --- | ---: | ---: | ---: |
| Isolated AVX-512, 10,000 tables | 384.0–389.5 (2,046–2,076) | 318.0–329.2 (1,688–1,758) | Not measured |
| 100 ms predefines, one table | 491–531 (2,890–3,066) | 431 (2,505–2,552) | 441 (2,565–2,566) |
| 100 ms predefines, 10,000 tables | 499.7–501.9 (2,756–2,771) | 410.0–411.3 (2,254–2,261) | 441.3–442.6 (2,433–2,439) |

In the qword-expansion build, the scalar source took 441 ns for one table and
435.9–438.9 ns/table for 10,000 tables after lighter work.
The scalar source was then the correctness oracle (its twin went in #2924), not
a claim of scalar machine code: Clang vectorized it with AVX-512 in both builds. Disassembly of the measured
binary confirms that direct byte packing removes `vpmovm2q`, `vpsrlq` and
`vpmovqb`, using masked byte moves instead. It wins in sustained repetition and
avoids the previous loss against optimized C after lighter work. These timings
alone do not identify a power mechanism; no energy or throttle counter was
measured. The one-table result includes instrumentation overhead.

They were taken with `benchmark-x86-target`, which #5156 deleted.

## Remaining acceptance for #180

Tier 0's and Tier 1's selectors, which took the shared eligibility table, were
deleted with the C compile path (#5156). A code generator that adopts the
table must choose legal alternative sequences when it adopts optional
instructions, validate its records against the configured target at a final
boundary, and extend the explicit requirements with independent negative
tests. The bounded policy work does not close #180.

## Sources and reproduction

The instruction-set levels follow the
[x86-64 psABI feature table](https://gitlab.com/x86-psABIs/x86-64-ABI/-/blob/master/x86-64-ABI/low-level-sys-info.tex).
Feature names, CPUID bits and instruction requirements are architectural facts;
the implementation and tests are original C. LLVM's
[X86 target parser](https://github.com/llvm/llvm-project/blob/main/llvm/lib/TargetParser/X86TargetParser.cpp),
[target macros](https://github.com/llvm/llvm-project/blob/main/clang/lib/Basic/Targets/X86.cpp)
and [host detection](https://github.com/llvm/llvm-project/blob/main/llvm/lib/TargetParser/Host.cpp)
were consulted for behavior, without copying implementation. Macro spellings
and profile membership were checked with Clang 23.1.3 locally and Clang 23.1.1
on the 9700X:

```sh
clang -march=x86-64-v3 -dM -E -x c /dev/null
clang -march=znver5 -dM -E -x c /dev/null
clang -march=native -dM -E -x c /dev/null
```

Clang and GCC are external oracles; no implementation or external test corpus
is vendored.

## Boundary audit #298

Audit pin: `42630114aeb0553c3e2fabfd7fe9bc84b0ce6126`;
[scope and evidence](simd-boundary-audit.md).
[The form table producer and readers](https://github.com/buster14a/buster/blob/42630114aeb0553c3e2fabfd7fe9bc84b0ce6126/src/buster/compiler/x86_target_forms.c#L351)
are `x86_target_forms`/scalar → one byte per `X86_FORM_COUNT` entry →
`x86_target_form_allowed` and `x86_target_validate`. The selected generated ISA
is independent of the host's AVX-512 capability. Unknown requirement rows fail
closed; encoder support alone does not make a form legal for a target.

Build the table once for an unchanged target, retain it through all selecting
consumers, and do not rebuild it per instruction. The complete table extent,
not a caller-chosen short slice, is the output capacity. The record validator
consumes a counted instruction array; table construction must match the
table's definition, including final partial groups. Initialization/ownership is external.
Disposition: retain the shared eligibility table and baseline default.
`test-x86-target` validates policy and the compilers' feature macros; [#180](https://github.com/buster14a/buster/issues/180)/[#141](https://github.com/buster14a/buster/issues/141) own
integration of all real selectors and corpus ISA checks. Table-construction
ns/table is not a measured selection or whole-compiler saving.
