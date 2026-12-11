# Generated-code instruction set

The default is **x86-64 baseline**, as the owner chose for #180 on
2026-10-21. The compiler executable still requires the Linux/Zen 5 host that
`build.sh` builds for. Its host intrinsics do not enable instructions in an
output program.

The preprocessor and assembler accept the same target options:

```sh
./build/compiler -E -march=x86-64 input.c
./build/compiler -E -march=x86-64-v2 input.c
./build/compiler -E -march=x86-64-v3 input.c
./build/compiler -E -march=x86-64-v4 input.c
./build/compiler -E -march=znver5 input.c
./build/compiler -E -march=native input.c
./build/compiler assemble -march=x86-64-v3 -o output.o input.S
```

The last `-march=` wins. Both take every x86-64 CPU clang 23 knows (79, and
`native`), and the preprocessor every `-m` feature switch, resolved as clang
resolves them by `c_predefines.c` (see "The predefined macros" in [the
preprocessor's design](c-preprocessor.md)). It writes their macros and fills the
`X86Target` from the result (`predefines_target`): the features this file knows
by name, with RDTSCP and CLFLUSH, which clang has no feature for, from the
profile where `-march` names one of the six above, and that profile's
architecture (`X86_ARCH_OTHER` for clang's other CPUs). Its `extensions` are the
features past those (`X86Extension`: AVX512-FP16, AVX-NE-CONVERT, AVX10.2, XOP,
SHA512, SM3, SM4, MOVRS, AVX512-BMM and the system instructions' RAO-INT,
CLDEMOTE, SERIALIZE, UINTR, PTWRITE, WAITPKG, LWP, RTM, TSXLDTRK, AMX-TILE,
ENQCMD and USER_MSR, and Key Locker's KL and WIDEKL), which form eligibility
doesn't classify and only the lowering reads (the x86 builtins' rows and leaves
and half-precision vectors' and scalars': [the checker's guide](c-checker.md)).
An unknown name or switch is an error, as in clang (the preprocessor takes only
the `-m` options clang 23 uses for x86-64 Linux), so no option silently leaves
baseline macros active. `-mtune=` accepts clang's names and `generic`,
independently of the ISA. It is recorded for the future scheduler, and currently
changes no costs, scheduling or allowed instructions. As with Clang 23, CPU
identity macros, including `__tune_*__`, follow `-march`. `--predefines` remains
an explicit replacement of the entire macro preamble.

`x86_target.c` supplies the bitset and target parser. A zero-initialized
`X86Target` means baseline. The v2/v3/v4 profiles are cumulative; the named Zen 5
profile includes its optional extensions. `native` reads CPUID at option parsing
time. It requires XSAVE/OSXSAVE and XCR0's XMM/YMM bits before exposing AVX,
and the opmask/ZMM state bits before exposing AVX-512 and AVX512-FP16's
extension, which tests read to run its code. Missing CPUID leaves
remain zero. Its feature catalogue covers the supported Zen 5 host; this is not
a CPU-dispatch mechanism or a promise of support for other compiler hosts.

Target macros come from that same resolution, without invoking another
compiler. `test-x86-target` compares the complete preamble with Clang 23 for all
six target choices, alongside the existing language/optimization configurations
(26 option sets total), and `test-preprocessor --clang` for every CPU and switch. Only `__BUSTER__` and the three Clang patch-version
macros are excluded from comparison. The preprocessor also queries the explicit
`x86_target_builtins` table for target-sensitive `__has_builtin` answers. Its
eleven names are compared with Clang at every target. This extends the existing
bounded query table; it is not a complete x86 builtin catalogue or implemented
builtin lowering (#148).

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
Tests cover every indexed form, all six profiles, `.S` macro-driven instruction
choices, option order and independent tuning. Initialization computes each
form's admission and operand roles from its descriptor. ISA filtering and final
record validation still apply per form.
The canonical policy retains #565's baseline string instructions and 512-bit
quadword moves; the latter require AVX512F, independently of AVX512DQ.

Default64 initialization builds base and FS entries, copies FS entries to GS,
and patches the optional segment byte in both byte halves. Layout and fallback
decisions are identical; the direct builder is retained when the expected prefix
location changes. Other modes and fixup copies keep their existing construction.
The backend selection/native test compares all 50,112 default64 entries, including segment variants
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

The requirement table is explicit. It covers the current Tier 0 templates and
generated deferred/ABI/frame records, including scalar SSE compares, XMM integer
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
taskset -c 2 ./build/compiler benchmark-x86-target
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

`test-x86-target` runs policy, profile and preprocessor checks in the frontend
unit, with that unit's encoder and preprocessor state. The separate
`test-x86-target-selection` command runs selector and native-emission fixtures
in the backend unit, with its encoder and selector state. Each command reaches
one copy of mutable state, and policy checks can run independently of selectors.

Both matcher paths validate a candidate before encoding it to choose the
shortest instruction. The scalar matcher does not repeat that same validation
inside a length-only call. Catalogue tests compare its length and every emitted
byte with the checked scalar encoder, alongside malformed operands and ISA
rejection checks.

The policy command compares every matcher's admitted form with the uncached
syntax predicate and scalar ISA policy over all six profiles, every individual
feature removal and an all-feature target. These checks have no selector dependency.

`test-x86-target-selection` replays the existing Tier 1 selector and native-emission
fixtures at baseline/v3/v4, with both covers and both allocation paths. Its
policy-owned Tier 0 consumer checks every compiled template under its selection
gate. The eight unsigned floating-truncation variants require AVX-512F; the
audit identifies their exact slots and instruction forms, verifies that targets
without F reject them, and checks every other template against each target.
Generated functions receive the requested target's AVX and AVX-512F flags before
compilation. Their records cover floating values, calls, aggregate objects,
indirect/TLS accesses and dynamic frames. Explicit register and frame-home
conversions check both unsigned widths from float and double, requiring the
native form only with F. Tier 0 also runs with AVX-512F enabled and AVX512VL disabled to
check that scalar conversions need F alone. The selector fixtures and their command stay in the
backend translation unit, reaching only one copy of mutable encoder state. These are bounded selector tests, separate
from full source/corpus acceptance.

Target feature macros are compared with both Clang and GCC for all six profiles,
including live `native`; compiler-specific macro differences are recorded
explicitly. GCC 16.2.1 has no `__INVPCID__` or `__RDPRU__` macro, and its named
`znver5` omits `__SHSTK__`, which its native resolver reports on the 9700X.
Those macro differences do not remove the actual target capabilities. Full
predefined-preamble equality remains a Clang contract.
The benchmark checks the table against its definition before reporting 21
medians for building a whole table (until #2924 it also timed the scalar twin,
interleaved, with `--only scalar|avx512`). `--after-predefines MS` emits target
macros for 100–300 ms before each sample, modeling the lighter configuration
work preceding selection. `--iterations 1` isolates the initial table after
that conditioning; the default 10,000 measures sustained repetition. Output
includes nanoseconds and hardware cycles (zero with an explicit notice if
unavailable). Both include timing/counter overhead, most visible with one table.
Compare several independent processes under the lock; a single interleaved
run does not establish both power states.
This is configuration work, not an end-to-end compiler speed claim.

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

Reproduce each command in a separate process under the shared lock, repeating
the set across processes:

```sh
taskset -c 2 ./build/compiler benchmark-x86-target
taskset -c 2 ./build/compiler benchmark-x86-target --after-predefines 100 --iterations 1
taskset -c 2 ./build/compiler benchmark-x86-target --after-predefines 100
```

## Remaining acceptance for #180

Tier 0 and the bounded Tier 1 selectors are on main. Tier 1 takes the shared
eligibility table and refuses denied forms before publishing records; its native
consumer checks frame/spill records as well. Tier 0's ordinary templates use
baseline instructions; its unsigned floating-truncation alternatives require
the function's AVX-512F flag, and AVX targets rewrite legacy SSE records to VEX.
Its implementation and source driver still need the
configured target at a final validation boundary, and every Tier 0-owned test
must adopt the check as families grow. The independent policy test audits the
current output but does not add that production guard. This integration stays
with #136/#133; the existing interface and handoff are recorded on
[#136](https://github.com/buster14a/buster/issues/136#issuecomment-6395663929).

Selectors must choose legal alternative sequences when they adopt optional
instructions, and extend the explicit requirements with independent negative
tests. Full target-sensitive builtin lowering remains #148. Complete c-testsuite
and SQLite acceptance at baseline/v3/v4 remains #145/#146. The bounded policy
work does not close #180.

## A function's target attribute

GNU's `__attribute__((target("...")))` gives a function an instruction set of
its own, which the lowering's x86 rows and leaves and the vector builtins' and
operators' rows use (`c_check_program.c`'s `check_program_targets`). The
features follow clang's rule (`ASTContext::getFunctionFeatureMap`): the
attribute's `arch=` CPU (or the unit's), the command line's features as written
(`-march=native`'s host features, read once for the unit, then the `-m` flags),
then the attribute's items in their order, then the soft rules, which leave a
feature any of them turned off as it is (`c_predefines.c`'s `predefines_apply`).
`predefines_target_attribute` reads the string as clang does: items between
commas, trimmed; `no-NAME` turns a feature off; `tune=` changes no feature. A
string clang ignores, with a warning, leaves the function the unit's: an item
that names no feature with a flag (an unknown one, `cmov`, `64bit`, an empty
one), an `arch=` or `tune=` of no x86-64 CPU or after another, `fpmath=`
anywhere, and `branch-protection=`. So does `"default"`.

The attribute applies as clang merges it: from the definition or a declaration
before it; one after the definition is dropped where none came before. A
function of several versions (two strings, `target("default")`, or
`target_clones`) is GNU's function multiversioning, made as clang makes it
(`docs/c-checker.md`, "Multiversioning by target strings", #1838): each
`target` version compiled with its own features at its mangled symbol, a
`target_clones` body with the unit's, and the resolver and IFUNCs that calls
and addresses reach. The calling convention stays the unit's, as
clang's x86-64 ABI level is the unit's, and so a function has vector values only
where both the unit's target and its own have AVX-512F and AVX-512VL.

`test-preprocessor --clang` checks the features against clang's IR
(`"target-features"`) for 298 attributes in units of eight command lines:
clang's headers' strings, `arch=`, `tune=`, the soft rules in each order, APX's,
what clang ignores, and every flagged feature on and off.
`test-checker --program-vectors` runs a baseline unit's BMI, BMI2 and CRC32
functions, each by an attribute of its own, inherited, `arch=`, trimmed and
`"default"`, against clang -O0's code, and checks each refusal by name.

### Code generation's check of target features

Clang's code generation refuses a call that would inline a function into one
without its features (`CodeGenFunction::EmitCall` and `checkTargetFeatures`):
at `-c` and when it links, not at `-fsyntax-only`, and so does the C driver
after `-c`'s selection, before lowering (#775, `c_check_target_feature.c`'s
`check_program_target_features`). A direct call of an `always_inline` function
where either function has a target attribute, or a call in a `flatten` function
where either has one, is checked: where the callee's attribute applies (one
version), the first feature of its map that the caller's lacks is an error,
the attribute's own features first in its order; otherwise, where the caller's
applies, each feature of the callee's map that the caller's lacks is one. The
maps are `predefines_apply`'s, and the attributes those of the declarations
before the call (the callee's) or up to the definition (the caller's), as clang
inherits them; `CheckProgram.attribute_keys` keeps them, in a unit with a target
attribute alone. The calls are those clang emits: the walk of the x86 builtins'
range errors (#487) reaches what a constant condition leaves running, and a
direct callee is the function's name alone, not `(*f)` or `(&f)`. The functions
are the selection's, which leaves out a function that only a constant `if`'s
dead arm reaches (#1108: the program writes no such arm, as clang emits none),
so the check never walks one: `if (BUSTER_VECTOR_PATH(vector))` in a baseline
build calls an AVX-512 kernel that clang, and `-c`, never emit. A `cleanup`
attribute's call (#147, `CallCleanupFunction::Emit`) is one too, of the function
its argument names, by that function's declarations before the argument. Clang
emits it where the variable's scope ends, as it pops the cleanup: once, however
many exits from the scope reach it, after the scope's statements and the
innermost variable's first, and reports it at the attribute
(`[[gnu::cleanup(f)]]`'s at its scope, `gnu`). So the walk marks each variable
whose cleanup it reaches at any exit (a statement expression's end marks its
block's own, which run once its value is computed), and the check places the
call at the CLEANUP control of its scope's closing token, in that control's
statement, or in a statement expression's, the statement that reached it.

The same check refuses the register floating point a function's features do
not carry (#4744): an emitted function whose result is a double (or holds one
in its first 16 bytes) where SSE2 is disabled and x87 is not — "SSE2 register
return with SSE2 disabled" at its name, once per function, and likewise
"SSE register return" under `-mno-sse`; a double parameter alone, which clang
23 reaches only by crashing in its FP stackifier, is "SSE2 register argument"
here — and a long double use where x87 is disabled, in any body, emitted or
not: the use named at its token ("'g' requires  'long double' type support,
but target '...' does not support it", once per object), a long double
parameter or result at the function's name. A float result, a double local
and an integer-only unit are silent, as clang's are, and with x87 also off a
double result is silent too. The last of `-msse2`/`-mno-sse2` (and of
`-m80387`/`-mno-80387`) wins, and no `-march` re-enables a disabling flag in
either order: the maps are `predefines_apply`'s. The tape path leaves a
function whose signature carries either shape, and a unit compiled without
x87 whole, to this check.

A `target_clones` body (#2211) is checked against its **first** version's
features, for every copy: clang's `checkTargetFeatures` asks
`getFunctionFeatureMap` for the function's `GlobalDecl`, whose version index is
0, whichever copy it emits. The first string is a target attribute's (`"avx2"`
is `+avx2`, `"arch=X"` X's CPU, `"default"` the unit's). Its errors come once for
each copy clang emits: each distinct version, a repeated one once
(`check_target_feature_clone_count`). So `target_clones("avx2", "default")`
calling an AVX2 `always_inline` function passes, and its `default` copy, whose
instruction set lacks the callee's, calls the intrinsic out of line, as clang's
does, through a mismatched vector ABI. A 256-bit builtin in the body itself (a
macro intrinsic's: `_mm256_extract_epi32`, `_mm256_shuffle_epi32`,
`_mm256_permute2x128_si256`) runs in a copy without AVX or AVX2 on its vector's
16-byte halves, as LLVM's type legalization splits it (#2426,
`check_lower_x86_split`, `check_x86_splits`): an in-lane operation's 128-bit
builtin on each half at that half's immediate, `vec_ext`'s and `vec_set`'s on
the index's half, and the lane and quarter moves (`vextractf128`,
`vinsertf128`, `vperm2f128`, `vpermq`, `vpermpd`) as moves of the halves and
quarters. The 128-bit builtins of SSSE3, SSE4.1, AVX and AVX2 that a copy's
features lack run as LLVM expands them into SSE2's sequences
(`check_x86_lower_sse2_row`, #1834): `palignr`, the blends, `pextrb`, `pinsrb`,
`pinsrd`, `pinsrq`, `vpermilpd` and the compares by predicates past 7 (in a
function without FENV_ACCESS), and so their 256-bit builtins on halves of them.
`roundps`, `roundpd`, `dpps` and `mpsadbw` stay refused by name there: clang's
backend can't select them without SSE4.1 and stops.

A copy without AVX-512F and AVX-512VL computes its AVX-512 macros' builtins, and
AVX2's gathers by a vector mask below AVX2, element by element where their rows
can't run (#2716, `check_lower_x86_lanes` in `c_check_program_x86_lanes.c`), as
`check_lower_vector_lanewise` computes C's operators no row takes. The arguments
go into frame temporaries; each element of the result (or each bit of a mask)
is the typed stream's own operations on theirs; the result is read whole. Each
is what clang's legalized code computes, whatever instructions that takes:

- **Compares into masks**: VPCMP's and VPCMPU's of every element size, and
  VCMPPS's and VCMPPD's by clang's fcmp predicates (`check_x86_lower_float_predicate`).
  The typed compares' C semantics give the unordered ones: a NaN is the value
  unequal to itself. A function with FENV_ACCESS keeps the float ones' refusal.
- **Rotates and funnel shifts**: `vprold` to `vprorq`, `vpshld` and `vpshrd`.
- **Ternary logic**: `vpternlog` of 16 bytes, and of 32 with AVX, as the OR of
  its immediate's minterms (or the complement of its absent ones'), merged by
  the mask. Clang's default copy keeps AVX-512VL's `vpternlog` itself, so its
  code needs that instruction where ours doesn't; the values are the same.
- **Element and lane moves**: `valignd` and `valignq`, the 64-byte `vpalignr`
  and byte shifts, the 128-bit lanes' shuffles, the 64-byte `shufps`, `shufpd`,
  `vpermilps`, `vpermilpd`, `pshufd`, `pshufhw`, `pshuflw`, `vpermq` and
  `vpermpd`, the 128- and 256-bit lanes' inserts, and the masked extracts.
- **AVX2's 16-byte gathers below AVX2**: each element's load from the address
  that its mask element's sign selects, either the gathered one or w's own
  element in its temporary, so that a masked-off element reads no memory of the
  program's and takes no branch. Clang's default copy emits AVX2's `vpgather`
  itself; the values are the same.
- **Round-scales of a constant mask**: `rndscaless` and `rndscalesd` with
  SSE4.1, the 32-byte `rndscaleps` with AVX. They are ROUNDSS's, ROUNDSD's or
  VROUNDPS's row of the whole immediate, as clang's legalized code takes it
  (those instructions ignore its scale bits), then the mask's merge.

The rest stay refused by name, where clang's backend fails:

- the 32-byte ternary logic without AVX, and the 64-byte one at every level
  ("Do not know how to split the result of this operator");
- a round-scale whose mask isn't a constant ("Cannot select" its `vselect` or
  its `v1i1` load), below SSE4.1, or with an exception's suppression;
- the 32-byte gathers without AVX2.

The lowering's entry room (`check_x86_lanes_room`) adds each such call's bound,
`check_x86_lanes_entries`, at a target without AVX-512F and AVX-512VL. `test-checker
--program-vectors` runs a `target_clones("avx10.2","default")` body of each
family natively against clang 23 -O0, at x86-64, -v2 and -v3 where clang takes
it (the ternary logic's and the gathers' only on a host with the AVX-512VL or
AVX2 that clang's copy keeps), and refuses each of clang's failures above by
name. buster-performance's
`target-clones-sweep-1834-2026-11-14` record listed 150 such refusals at
x86-64, 152 at -v2 and 150 at -v3; this change compiles every one of them.
Such a call's wide vector arguments and results take the AVX calling-convention
check below, against the same first version's features.

The same pass gives clang's AVX calling-convention diagnostics (#2367,
`X86_64TargetCodeGenInfo::checkFunctionCallABI` and `checkFunctionABI`), in a
unit whose types hold a vector wider than 128 bits where the unit or a target
attribute may lack AVX-512F (`check_target_feature_abi_unit`; such a unit's
bodies have their emission order, `CheckProgram.body_eager`). A vector argument
or result past 256 bits needs `avx512f`, one past 128 bits `avx`; where neither
function has it, the result is `-Wpsabi`'s warning ("AVX vector argument of type
T without 'avx' enabled changes the ABI", `CHECK_WARNING_ID_PSABI`, on by
default, its pragmas and `-Werror=` as any warning's), and where one of them
lacks it, the same words as an error. Clang is permissive where neither has the
feature and the callee is internal or `always_inline`. The checks are:

- **A direct call's.** After the call's own feature errors, each argument in
  order, by its converted type (a variadic one's promoted type), named by its
  parameter's declared type where it has one and by its own sugar otherwise, then
  the callee's declared result type. The first diagnosed one ends the call's
  checks. It is reported at the call's beginning (`check_target_feature_abi`).
- **An emitted definition's own.** These come before its body's calls, against
  its own features as both caller and callee, so they are warnings alone. The
  result is checked first and reported at its type's typedef, whatever follows.
  Then the parameters, up to the first diagnosed one, each reported at its name
  (an unnamed one's at its end) (`check_target_feature_abi_definition`).

Unlike a target feature's error, which ends the emission, these errors don't:
clang goes on to the next function and the deferred ones, and so does the pass
(`check_target_feature_stops`). Each target_clones copy reports them once.
`test-checker-driver` compares every line about its fixtures and the exit
status with clang `-c`'s, on both paths, for `-march=x86-64` and
`-march=x86-64-v3`, with `-Wpsabi`, `-Werror=psabi` and `-Wno-psabi`
(`c_check_avx_abi_driver_test.c`). Difference left: a K&R definition's parameter
is placed at its identifier list's name and printed by its canonical type, where
clang places it at the declaration list's name and prints its typedef.

That walk is Sema's reachability, its CFG's, which #487's range warnings
follow, as clang's do. Code generation emits other code in a few shapes, and the
check walks as it does there (`CheckTargetFeatureEmission`), #487's walk
unchanged:

- An expression statement whose code ends in a block that nothing branches to
  ends what is emitted, up to a label: a call of a function that doesn't
  return, by its declarations before the call (`noreturn`, `_Noreturn`,
  `[[noreturn]]`), leaves such a block (`EmitCall`'s dummy block), and so does
  `__builtin_unreachable()`, and `EmitStmt` erases it where only straight-line
  code followed the call in the statement. So `exit(1);`, `(void)fatal();`,
  `x = stopi();`, `g(stopi());` and `(stop(), x++);` stop it, and so do
  `0 ? (void)0 : stop();` and `1 && stopi();`, whose constant conditions code
  generation folds. A join after the call (`&&`, `||` or `?:` whose condition
  isn't a constant, but a `?:` of two constants, which is a select; `va_arg`; a
  statement expression with statements before its value) has a predecessor, so
  `c ? (void)0 : stop();` and `c && stopi();` don't, where `(stop(), c ? 1 : 2);`
  does; nor does a declaration's initializer (`int y = stopi();`), which
  `EmitStmt` doesn't erase, nor `__builtin_trap()`. Calls in the statement
  after the call are emitted (`stopi() + h(x)`).
- A `while` or `for` statement's body is emitted whatever its condition
  (`while (0)`'s too). A `for` statement's condition, a constant one too,
  branches to its end, but `while (1)` doesn't. A `do` statement's condition
  and end, and a `for` statement's increment, are emitted once their
  statement's code begins, whatever its body's code leaves (a `return`, or a
  call that doesn't return, at its end).
- Code after a label is emitted whatever precedes it: the walk starts from
  each source label of the body outside statement expressions too
  (`CheckProgram.label_positions`, which the control writer records).

An unscoped C23 `[[noreturn]]` or `[[_Noreturn]]` first added after a
definition is ignored, as clang's declaration-attribute merge ignores it.
The input marks that declaration's record ignored before this pass reads it;
an earlier accepted standard record stays effective. GNU's `noreturn`,
including `[[gnu::noreturn]]`, changes the function type instead, and the C
`_Noreturn` keyword is explicitly allowed after a definition, so those keep
their effect. A shared specifier list is copied per declarator before any
record is marked ignored.

And it emits a statement that holds a label from its start: an `if`, loop or
`switch` statement after a point where emission stops, an `if`'s or a
`switch`'s arm that a constant condition would leave out — the check walks the
whole statement or arm then, as a source label makes it, `ContainsLabel`'s
rule — and an operand a constant condition leaves out where a statement
expression in it holds a label, which its references keep (`0 && ({ l: h(x); })`
emits). `ContainsLabel` is syntactic, so a label inside a `sizeof` or
`__alignof__` operand counts too, though that operand's code doesn't emit. A
valued statement expression's last expression is emitted even where its earlier
statements' code stopped: `EmitCompoundStmtWithoutScope` calls
`EnsureInsertPoint()` before the value, so `({ stop(); h(x); })` checks `h`
wherever the statement expression itself is emitted, and the orphan block ends
the enclosing expression statement, so code after it may not emit; a void
statement expression has no value, so its last statement is an ordinary one
and a dead statement before it skips it. A call
through `*` or `&` to a function that doesn't return, and a call of a C library
function that clang knows doesn't return (`exit`, `abort`, `_Exit`, `_exit`,
`longjmp` and kin, by the builtins' attributes, which `-ffreestanding`,
`-fno-builtin` and `-fno-builtin-NAME` lift), end what follows them too. The
builtin declaration's noreturn merges into the user's declaration whatever its
result type (`int exit(int)` doesn't return), but `longjmp`'s needs `jmp_buf`,
and `siglongjmp`'s `sigjmp_buf`, as a file-scope typedef before the
declaration in effect at the call; `void longjmp(void *, int)` without one
returns, and so does an earlier call that a later `jmp_buf` typedef's
redeclaration doesn't reach. A call through a function pointer variable
doesn't end anything. A `switch` on a constant emits just the
case the value takes — its statements until the body's first break — where the
scan that finds it can skip the rest, which a label a skipped statement holds,
a declaration at the body's own scope the kept statements may use, a case
range the list's order puts first, or a kept statement's own break means it
can't; then the whole body's code goes, as a switch without a constant's. In
either, an unlabeled statement after one whose code stopped is skipped, as
`EmitStmt`'s insertion point skips it, while a case label or a value block
still emits. Finding a matching value in the case table is not sufficient:
clang's collector must reach the selected label through compounds and case
labels. A selected `case` or `default` inside an `if` or loop fails that
collection, so the check emits the whole switch instead (#891). A whole
switch, including one with a runtime selector, keeps each case's enclosing
controls from their starts; those roots stop at their owning switch. It does
not revive ordinary statements before the first case in a plain compound.

Named labels similarly retain every enclosing statement, not just the
outermost one: a return or noreturn call between two enclosing controls must
not hide the inner condition. The source label token supplies the ancestry,
including a label on a null statement whose following control is outside its
scope. The check activates roots only in the emitted body's or statement
expression's control interval; a label in an unevaluated region can make an
outer statement syntactically contain a label without emitting the region's
own code. Statement-head lookups are cached within the cold emission analysis.
The shared Sema/range-warning walk and the no-attribute/no-builtin gate are
unchanged; this describes the implementation, not an instruction-count or
performance measurement.

Clang's errors are unrecoverable. It emits the functions it must emit where the
unit defines them (`ASTContext::DeclMustBeEmitted`: an external definition, by
GNU's and C99's rules of inline functions, or a function with a `used`,
`constructor` or `destructor` attribute) and none after the first that has an
error, nor the functions it defers to the unit's end; where none of those has
one, it emits every deferred function, past their errors. It decides where it
emits a function when the parser hands over the definition, by the declarations
that exist then, those up to the definition: a later declaration is no emission
point. One that makes an inline definition external (C99's `extern int f(int);`
after `inline int f(int) {...}`, GNU89's plain `inline` declaration after
`extern inline`) only queues the function for the unit's end, where the deferred
functions are emitted, and a `used`, `constructor` or `destructor` attribute on
a later declaration adds nothing to the definition before it. So the driver
reports the first such function's errors alone, or else every deferred
function's, by the selection's classification of each body
(`CheckProgram.body_eager`, made by `check_program_body_eager` from the rules
that decide which inline definitions `-c` emits, applied to the function's
declarations up to the definition rather than to all of them): each function's
in clang's emission order, by statement in the lowering's order of them (a for
loop's increment after its body) and in a statement by the calls' ends (an
argument's call before its own), after its closing brace, as clang reports them
when it emits the function, or at the unit's end for a deferred one. Clang emits
the deferred functions in the order its emission first referred to them or a
declaration queued them, depth first, and the driver in source order: the errors
of two deferred functions come in the other order where their definitions are in
the other order from the first uses or the declarations that queue them. Where
clang evaluates a statement out of source order (an assignment's right side
first), the order of several errors in it may differ.

Where an error's feature is the first of the rest of a map (an `arch=` CPU's,
or a caller's attribute that turns several features off), it is the first the
map's `llvm::StringMap` iterates to, and a caller's attribute's errors come in
that order (#2093, `c_check_feature_map.c`). A `StringMap` iterates its
buckets, so the order follows from the keys' hashes (`xxh3_64bits`, truncated
to 32 bits: `xxh3_short.c`), its linear probing and its doublings past three
quarters full, and the order in which `X86TargetInfo::initFeatureMap` first
writes the keys: `sse2` and what it implies, the CPU's features in LLVM's
`FeatureInfos` order, each followed by what it implies, then the command line's
`-m` features (the driver's last of each, in order) and the attribute's items,
then the soft rules' `popcnt`, `mmx`, `xsave` and `crc32`. The features' order,
direct implications and CPUs' features are `c_check_feature_map.inc`, generated
from LLVM's `X86TargetParser` (`tools/generate_x86_feature_map.c`,
THIRD_PARTY_NOTICES.md). Differences left: under `-march=native`, whose
features the driver lists in the host's own map's order, and for a
`cpu_specific` version's map, the feature named is still the first by
`predefines_features`' order; and the driver's features that no `-m` feature
flag gives (`-mretpoline`'s, `-mharden-sls`'s), which are keys of clang's map
too, aren't modeled.
`--lower-all`, #129's test option, checks every definition it lowers, those
clang never emits among them.

`test-checker-driver` compares each fixture's first error at `-c` with clang
`-c`'s, by both paths and both routes, and checks that `-fsyntax-only` takes it:
callees' attributes before and after the call, callers' that add and turn off
features, `flatten`, calls through the address, dead branches, which function's
errors clang reports and in which order, `<immintrin.h>`'s `_bzhi_u32` at
targets with BMI2 and without, and a cleanup's call, with its controls: the
unit's features or the caller's attribute holding the cleanup function's, its
attributes declared after the cleanup, and cleanups that no exit reaches, in
dead code and after an endless loop; and calls after calls that don't return
(the shapes above that stop the code, `<stdlib.h>`'s `exit` and `abort`), with
a `noreturn` attribute declared after the call as their control.
Forty-five fixtures' every error, line for line, must be clang's: the first
external function's alone, calls in their
arguments in the order of their ends, an external function's that leave a
deferred one's unreported, two deferred functions', where no external function
has any, loops' and a statement expression's, a for loop's increment after its
body, and which functions clang emits where they are: GNU89's plain inline,
C99's extern inline and a `gnu_inline` plain inline definition before an
ordinary function, inline-only definitions, `used` beside `retain`, and a
destructor and a constructor. And where they are not: a C99 inline definition
released by a later `extern` or plain declaration, with an ordinary function's
errors before the declaration, after it, or both, or with none, which leaves the
released function's errors to the unit's end beside a static function's; an
earlier `extern` declaration, which makes the definition external where it is;
the same for GNU89's `extern inline` and a later or an earlier plain `inline`
declaration, and an earlier `gnu_inline` attribute, which the definition
inherits; and `used`, `constructor` and `destructor` on a later declaration (no
effect) and on an earlier one (as on the definition). And cleanups' calls: at
their scopes' ends among the calls, once where returns, breaks, continues and a
goto leave the scope (also where no path reaches its end), a statement
expression's after its value and a return out of one, a for statement's own
variable's after its increment, the innermost first, a `flatten` caller's (both
messages), a standard attribute's at its scope, one among other attributes and
two from a macro, and those no exit reaches in deferred functions. And code
generation's emission: the calls it emits around calls that don't return (in
a declaration's initializer, after a join, in the same statement, after a
label and after `__builtin_trap()`), a join after the call in its statement
and a `?:` of constants, a select, which isn't one, such calls in operands that
constant conditions leave out, loops' blocks it emits whatever their conditions
and bodies' code leave, code after labels (one that nothing names, one that
only a goto after the call names, and after a `return`), and cleanups after
calls that don't return. C23 fixtures compare the ignored late unscoped
standard spellings with effective earlier standard, late GNU, scoped GNU and
keyword spellings, including a mixed attribute list and shared declarators.

The nested-entry fixtures in `c_check_target_feature_emission_test.c` run
through the same driver's CC compatibility harness and its standalone entry.
The normal compiler build links this test as a separate translation unit after
the existing units, keeping its strings out of the production checker's string
pool. Its small callback interface uses the harness's existing process helpers,
private directory and counters; the standalone build includes the same test.
For Clang, default Buster and scalar Buster, they require syntax-only
acceptance and compare object-emission status, explicit error counts, and
every error's line, column, complete message and order. They cover selected
and default cases hidden inside controls, runtime switches, nested switches,
all loop forms, named labels and null statements, noreturn-separated
controls, cleanup and builtin errors, evaluated and unevaluated statement
expressions, and ordinary dead-prefix and dead-tail controls. These are
original source fixtures; no fixture's generated machine code is executed.

An x86 builtin's call is checked too (#148, `err_builtin_needs_feature`): the
builtin's required features, clang's expression of them from its definition
(`BuiltinIntrinsicInfo.features`: names joined by `,` for and and `|` for or,
with parentheses, as `Builtin::evaluateRequiredTargetFeatures` reads them),
against the calling function's map, whatever either function's attributes:
`'__builtin_ia32_palignr128' needs target feature ssse3`, at the call's
beginning, its name, which is where an intrinsic's macro expands
(`_mm_alignr_epi8`'s). Clang checks it where it emits the call
(`EmitBuiltinExpr`), after its constant folding: not where it folds the call
first (a builtin it may evaluate, `E` in its definition, with an integer or a
floating result and constant arguments: `__builtin_ia32_pdep_si(5, 3)`), nor in
a constant context. An argument is constant there where its evaluation has no
side effect (not `(side(), 5)`) and no floating work under `FENV_ACCESS`, whose
inexact operations clang doesn't fold; a division by zero stops the evaluation,
and a signed overflow or a shift past the width doesn't. Clang folds two calls
that the check takes as emitted, so that it reports clang's error where clang
has none: one of an argument whose floating work under `FENV_ACCESS` is exact,
which the value's flag (`BUSTER_CHECK_FP_ENVIRONMENT`) doesn't tell from
inexact work, and one of constant vectors
(`__builtin_ia32_vtestcps((v4sf){1, 2, 3, 4}, (v4sf){1, 2, 3, 4})`), as the
checker has no vector constants. Either is refused anyway: the lowering takes no
x86 builtin whose instructions the function's target lacks, folded or not
(`__builtin_ia32_pdep_si(5, 3)` at `-march=x86-64` is refused by name, where
clang folds it). Before the builtin's own features, it checks SSE's compares
(`__builtin_ia32_cmpps`, `cmpss`, `cmppd` and `cmpsd`), which take AVX's 32
predicates: one past SSE's 8 in a function without AVX is
`'__builtin_ia32_cmpps' needs target feature avx`, at the same place, and so is
`_mm_cmp_ps(a, b, _CMP_GE_OQ)` at `-march=x86-64`. A builtin's call is checked
before its arguments are emitted, so its errors come before its arguments'
calls': it is ordered by its beginning, where a function's call is by its end.
An expression's answer for a map is kept by the expression
(`CheckTargetFeatureBuiltins`), as a unit's builtins share a few expressions and
its functions a few maps. The check runs in a unit with a target attribute or
an x86 builtin's call, whose selection then classifies its bodies
(`CheckProgram.body_eager`), and walks only a body that calls a builtin that
fails. `test-checker` checks that every expression of the builtins' table names
only `predefines_features`' names, which the maps hold
(`check_test_target_feature_builtins`), and `test-checker-driver` compares
fixtures' errors with clang `-c`'s: a feature the unit lacks and one it has, one
that a caller's attribute adds or turns off, either of two features, both of
two with one or both the caller's or the unit's, builtins in dead code and in a
function nothing emits, one clang folds, ones of an argument with a side
effect, of arguments that overflow, of one that divides by zero and of an
inexact one under `FENV_ACCESS`, one in a deferred function and an intrinsic's
macro; SSE's compares of a predicate past 7, at a target with AVX
(`x86-64-v4`, whose vectors the lowering takes), a scalar double's and through
`_mm_cmp_ps`; and every error, line for line, of a builtin's call before its
arguments' calls', of builtins in a function's statements, of a compare's
predicate before its own feature (in a `no-sse2` function), of deferred
functions' compares (one of SSE's last predicate and one whose function's
attribute adds AVX among them, which aren't errors), of such a compare in a
function that another builtin's error makes the check walk, and of a compare
among a statement's builtins.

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

The live tests construct their own `__has_builtin` inputs from the recorded
name table. Clang is an external oracle; no implementation or external test
corpus is vendored.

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
`test-x86-target` validates policy and compiler predefines; [#180](https://github.com/buster14a/buster/issues/180)/[#141](https://github.com/buster14a/buster/issues/141) own
integration of all real selectors and corpus ISA checks. Table-construction
ns/table is not a measured selection or whole-compiler saving.
