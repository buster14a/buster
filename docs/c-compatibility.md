# Which C programs does Buster compile?

[Track compatibility in #6739](https://github.com/buster14a/buster/issues/6739).
The target is Linux x86-64, System V AMD64, LP64, ELF. The compiler host's
AVX-512 requirement says nothing about the instructions the compiled program
can use. [Other target designs](targets.md) get their own results when they
ship.

Check the spelling, dialect, environment, flags **and** driver on a result.
The production drivers are `buster-cc -O0` and `buster-opt -O2`. The latter
can compile a function again at `-O0`. Keep that outcome separate. For a
positive optimized execution, check `--opt-strict --opt-verify --opt-list`
and the result of the linked program. For preprocessing and compile-time
constraints the relevant evidence is the translation itself.

## Sources and scope

| Reference | What determines the row |
| --- | --- |
| [ISO/IEC 9899:1990](https://www.iso.org/standard/17782.html), [Amd 1:1995](https://www.iso.org/standard/23909.html) | C89 and C90 name the same language here. The amendment adds digraphs and library requirements. WG14 lists no public drafts for these two editions. |
| [C99](https://www.iso.org/standard/29237.html), [N1256](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1256.pdf) | Consolidated text through TC3. |
| [C11](https://www.iso.org/standard/57853.html), [N1570](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1570.pdf) | Include conditional features, available headers and feature macros separately. |
| [C17](https://www.iso.org/standard/74528.html), [N2310](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n2310.pdf) | Use the C17 side of the change marks. N2310 is an early C23 draft. |
| [C23](https://www.iso.org/standard/82075.html), [N3096](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n3096.pdf), [N3220](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n3220.pdf) | The published edition is 2024. [WG14](https://www.open-std.org/jtc1/sc22/wg14/www/projects) lists N3220 as an early C2y draft. Check any differences against the published edition. |
| [GCC 16.2.0](https://gcc.gnu.org/onlinedocs/gcc-16.2.0/gcc/), [CPP](https://gcc.gnu.org/onlinedocs/gcc-16.2.0/cpp/), [sources](https://github.com/gcc-mirror/gcc/tree/78d4ac73dd391005b895a6148cd9831e28e1208b/gcc) | C dialect options, extensions, implementation choices, attributes, pragmas, assembly, builtins, x86 headers and runtime interfaces. |
| [Clang 23.1.4](https://github.com/llvm/llvm-project/tree/7a941dfb2877a0b8cf30323fefa85ad019e0b0f5/clang/docs), [definitions](https://github.com/llvm/llvm-project/tree/7a941dfb2877a0b8cf30323fefa85ad019e0b0f5/clang/include/clang/Basic) | Language extensions, diagnostics, attribute spellings, builtin records, target features, resource headers and compiler-rt. The compiler revision matches [CI](../src/buster/tools/ci/hosted-tools.lock). |

### Experimental C2y

Keep [N3998](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n3998.pdf)
separate, including `c2y` and `gnu2y`. For instance, accepting a type operand
in `_Generic` under N3260 would tell us nothing about the C23 expression form.
If an earlier GNU mode accepts an experimental construct, record the extension
and the draft requirement independently.

## Four trackers, four different questions

The source baseline below is [ddd68523f](https://github.com/buster14a/buster/tree/ddd68523f1a107bb9c0165df8c6057a97ecee179).
Issue and PR states are a separate snapshot on 29 December 2026.

| Tracker | Use this evidence | Next check |
| --- | --- | --- |
| [#5630](https://github.com/buster14a/buster/issues/5630) | The [qualification plan](wavefront-project-qualification.md) describes the profiles. [The actual runner](../src/tests/compiler/gates.c) decides what ran. Q01–03, Q05–06, Q08–09 and Q11–14 have closed. | The open children are [Lua upstream](https://github.com/buster14a/buster/issues/5634), [GCC execute](https://github.com/buster14a/buster/issues/5637) and [wall-time calibration](https://github.com/buster14a/buster/issues/5640). Separate compile, object, link and execution results by producer. |
| [#6202](https://github.com/buster14a/buster/issues/6202) | [Types and constants](c-types-and-constants.md) owns the rules. [`wf_sema`](commands/wavefront-checks.md#types-and-constant-expressions-wf_sema-4961) crosses forms with their contexts. S0, T1, C1 and C2 landed. | Check both [known answers](../src/samples/compiler/sema/known.tsv) and the [optimizer overrides](../src/samples/compiler/sema/known-opt.tsv). A `right` override removes a failure only in that driver. |
| [#5564](https://github.com/buster14a/buster/issues/5564) | The [paired controls](../src/samples/compiler/diag/c17-diag-01/manifest.tsv) check the message and output policy. [The wider audit](https://github.com/buster14a/buster/issues/5564#issuecomment-8093509601) counted 246 silent cases shared by both drivers on an earlier build. | Recheck those cases on the new revision. Distinguish required diagnostics, warning-only behavior and a GNU extension under [pedantic options](https://github.com/buster14a/buster/issues/6493). Never execute an invalid unit. |
| [#5565](https://github.com/buster14a/buster/issues/5565) | [#6320](https://github.com/buster14a/buster/pull/6320) prevents an unhandled atomic name from turning into an external call. The [predefines](commands/wavefront-preprocessor.md) still mark C atomics unavailable. | Test each type and width, argument evaluation, ordering, public header and query. [#5754](https://github.com/buster14a/buster/issues/5754) concerns atomic objects. [#6675](https://github.com/buster14a/buster/issues/6675) and [#6676](https://github.com/buster14a/buster/issues/6676) concern builtin arguments. |

A test can pass while a feature is missing. For example, the driver test at
this baseline **requires** rejection of `-std=c23`. A diagnostic on a valid
program leaves the row open. A diagnostic on an invalid program proves only
that particular constraint, and only with a passing valid control.

### What ran at the baseline

The [run record](https://github.com/buster14a/buster-performance/tree/8d8670f1a8/docs/measurements/c-compat-6739-2026-12-29)
includes the compiler and input hashes, commands and logs. See the
[live scoreboard](https://github.com/buster14a/buster/issues/6739#issuecomment-8169079930)
for later revisions. These runs permit optimizer fallback.

| Observation | `buster-cc` | `buster-opt -O2` | Follow-up |
| --- | ---: | ---: | --- |
| GNU17 wrong values | 25 | 24 | Check the result type and lowering for each expression. |
| Unexpected semantic refusals | 888 | 887 | Separate language gaps from support limits. |
| Missing semantic refusals | 5,687 | 5,662 | 5,152 in T4 in each driver. Check the declaration visible at each use. |
| Abnormal ends | 3 | 0 | Separate from ordinary diagnostics. |
| C17 pairs passing | 272 | 272 | Six record locations and output files. The [other 266](https://github.com/buster14a/buster/blob/ddd68523f1/src/samples/compiler/diag/clauses.txt) check a message, the absence of an object and a valid control. |
| Preprocessing failures | 46 | 46 | Resolve separately from the 263 vendor splits. |

Neither driver added a failure to the frozen lists over 23,176 semantic
cases and 10,170 preprocessing cases. The diagnostic suite also checks
90 errors with 30 controls and 315 misplaced tokens with 114 neighbours.
Keep those outside the C17 pair count. For example, a GNU case range
can be a valid neighbour without being a valid strict C17 program.

### Shared work and reference disagreements

| Area | Work to integrate before crediting a fix |
| --- | --- |
| Declarators, specifiers and depth | T2 [#6694](https://github.com/buster14a/buster/pull/6694), T3 [#6696](https://github.com/buster14a/buster/pull/6696) and T5 [#6689](https://github.com/buster14a/buster/pull/6689) |
| Declarations and bindings | T4 [#6665](https://github.com/buster14a/buster/pull/6665) and [#6700](https://github.com/buster14a/buster/pull/6700), source order [#6172](https://github.com/buster14a/buster/issues/6172) |
| Expressions and initializers | C3 [#6672](https://github.com/buster14a/buster/pull/6672) precedes C4. C5 must retain [#6233](https://github.com/buster14a/buster/pull/6233)'s fixes. O1 and O2 then bring the shared rules into the optimizer. |
| Calls, assignments and control flow | [#6712](https://github.com/buster14a/buster/pull/6712) overlaps the diagnostic inventory. Count the same cell once per driver. |
| Dialect and preprocessing | [#6740](https://github.com/buster14a/buster/issues/6740) separates edition, strictness and trigraphs. [#6741](https://github.com/buster14a/buster/issues/6741) covers `#elifdef` and `#elifndef`. |
| Math builtins | [#6742](https://github.com/buster14a/buster/issues/6742) covers all six comparison predicates, including unordered operands. |

The existing [semantic answers](../src/samples/compiler/sema/expected.tsv)
use Clang 23.1.8 and GCC 13.3.0. Their [decisions](../src/samples/compiler/sema/picks.tsv)
explain, for example, why the C17 constraint on a variably modified member
wins over GNU acceptance, and why an atomic compound literal follows GCC's
answer. Preserve both answers and the rule used. The
[preprocessing corpus](../src/samples/compiler/pptok/expected.tsv) accepts
either answer on a recorded split. Its pass count alone cannot show which
vendor Buster followed.

## Reading a feature result

Keep one identity per edition or vendor, spelling, signature, target and
required options. Test strict ISO and GNU modes separately. Include hosted
and freestanding builds, the header and direct spelling, and a negative
control where a diagnostic is required. Record these observations separately.

* **Recognition** includes feature queries, macro values, required ISA,
  attributes, immediate constraints and the active header search path.
* **Meaning** includes conversions, result type, operand evaluation count,
  side effects, diagnostics, valid constant-expression contexts and folding.
* **Object and execution** include the actual instruction or external helper,
  symbol and relocation, target ABI in both call directions, and a defined
  observation checked independently. Never execute an instruction on a
  machine lacking the required features.
* **Qualification** ties each observation to a source revision, exact inputs,
  driver arguments and test. Preserve disagreements, skipped work and
  fallback. Run [hosted checks](commands/ci.md) first. Only the reviewed
  source goes to [the 9700X comparison](commands/wavefront-timing.md).

A missing observation stays open. Do not divide passing test cases by the
number of language features. The two sets have different units, and a single
defect can affect thousands of cases.
