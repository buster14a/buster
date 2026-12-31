# A correctness architecture: what is checked while compiling, and what is qualified offline

This is a design. [What is built of it](#what-is-built) is listed below. It combines six techniques (translation
validation, independently checked certificates, differential testing, metamorphic testing, generated C programs and
self-hosting) into one structure for the wavefront compiler ([#4961](https://github.com/buster14a/buster/issues/4961)),
its optimizing path ([#5520](https://github.com/buster14a/buster/issues/5520)) and the linker, and it decides,
transformation by transformation, which can be verified during an ordinary compile and which need offline qualification.

It extends two plans and replaces neither: the optimizing path's verification stack
([#5524](https://github.com/buster14a/buster/issues/5524): IR verifier, interpreter, `--bisect-fn`, certificates) and
the battletesting plan ([#5630](https://github.com/buster14a/buster/issues/5630): projects, oracles, reconciliation of
expected results). [The wavefront guide](commands/wavefront.md) has the gates that exist. The censuses and the order of
work are tracked in [#5715](https://github.com/buster14a/buster/issues/5715).

**What is measured and what is planned.** The cycle prices are the 9700X's, from existing records, and each is cited.
The defect counts, the unit counts and the self-hosting probe were taken for this design in a cloud container and are
counts, not timings:
[correctness-architecture-2026-12-21](https://github.com/buster14a/buster-performance/tree/9b80529d4/docs/measurements/correctness-architecture-2026-12-21).
Every cost of a check that does not exist yet is an estimate, marked *planned*, and
[the censuses](#the-censuses-that-decide-the-open-numbers) say how each is tested before anything is built on it.

### What is built

On 31 December 2026: the skip census (C3), the object validator (`wf_objcheck`,
[layer 2](#layer-2-the-object-validator)), generated initializers and expressions (`wf_gen`,
[#5638](https://github.com/buster14a/buster/issues/5638)), generated calls between compilers (`wf_calls`,
[#6284](https://github.com/buster14a/buster/issues/6284)), types and constant expressions by form and context
(`wf_sema`), spellings by macro place (`wf_pptok`, [#5895](https://github.com/buster14a/buster/issues/5895)), changed
token sequences (`wf_tokfuzz`, [#6325](https://github.com/buster14a/buster/issues/6325)) and the comparison with clang
for every input (`wf_equiv`, [#6249](https://github.com/buster14a/buster/issues/6249)).
[The guide](commands/wavefront-checks.md) has their commands. [The coverage model](coverage-model.md) says what the
generators have to reach next.

## In brief

- **Three kinds of transformation, and the kind decides.** A step whose answer is *expensive to find and cheap to
  check* (liveness, value numbering, register allocation, branch relaxation, section garbage collection) emits a
  certificate and is checked while compiling. A step that is a *pure table over a domain that can be enumerated* (the
  encoders, the matcher's patterns, rewrite rules, conversion tables, relocation formulas) is qualified offline, once
  per revision of its table, and costs a compile nothing. A step that *defines the meaning* of the output from the
  C source (lexing, preprocessing, typing, constant evaluation, layout, ABI lowering, loop restructuring) has no
  second representation to check against but another compiler, and is qualified offline by differential, generated,
  metamorphic and self-hosting tests.
- **At `-O0` almost nothing is worth verifying inline, and the data says so.** Wavefront at `-O0` is one fused
  translation from tokens to machine operations, the third kind. Of 100 wavefront defects filed since 2026-12-17, none
  is a broken invariant of the emitted machine code ([Where the defects are](#where-the-defects-are)). What *is* cheap
  and worth having in every compile is refusal and accounting: 38 of the 100 are input that was accepted, skipped or
  wrapped at a limit without a diagnostic, and the checks against those sit on cold paths.
- **On the optimizing path and in the linker, certificates pay.** `K-LiveDCE`, `K-Match` and `K-RA` already have
  independent validators that run only under `--verify`. A *planned* price for running them in every optimizing
  compile is about 2.3 M cycles on `sqlite3.c`, 4.7% of B2's measured 48.16 M; the first census measures it.
- **A mispredict buys 135 to 184 straight-line instructions on Zen 5**, so an inline checker is a branch-free sweep
  that ORs its verdict into one word, or it is not inline.
- **Offline, spend where the defects are.** Bounded-exhaustive generators over the lowering's own dispatch space
  (operator, type, operand form, pending depth), an initializer generator whose oracle is clang's `.data` bytes,
  metamorphic relations judged by run-time equivalence, byte-stability relations as determinism signals, a registry
  of limits with boundary programs, and a self-hosting ladder whose first rung holds today.

## Where the defects are

The 100 defects, each given one class from its title and body
(the record's `results/classes.tsv`; `scripts/classify.sh` prints the counts and the 152 issues left out):

| Class | Issues | What it is | The cheapest mechanism that catches it |
| --- | ---: | --- | --- |
| Silent accept | 25 | Invalid or unsupported input compiles with exit 0; a construct is skipped or half-applied ([#5564](https://github.com/buster14a/buster/issues/5564), [#5574](https://github.com/buster14a/buster/issues/5574), #5572, #5584) | Refusal discipline, inline and free; accept/reject differential offline |
| Wrong run-time value | 23 | Conversions, promotions, widths at calls, compound assignment, `_Generic` typing, bit-fields ([#5557](https://github.com/buster14a/buster/issues/5557), [#5566](https://github.com/buster14a/buster/issues/5566), #5587, #5669) | Bounded-exhaustive expression and ABI matrices against clang and gcc |
| Static initializer | 16 | The constant evaluator, brace elision, anonymous members ([#5577](https://github.com/buster14a/buster/issues/5577), #5578, #5585) | Generated initializers compared with clang's `.data` bytes; three-evaluator agreement |
| Lexing, preprocessing | 14 | Splices, escapes, `__COUNTER__`, stringizing (#5312, #5317, #5452) | Token-stream differential against `clang -E`; tile invariance |
| Limit | 13 | A depth that wraps, a size past 2 GiB, a table that fills (#5373, #5418, #5606) | Limit registry with boundary programs; saturating checks on cold growth paths |
| Names, linkage | 5 | Scopes, tags, `inline` linkage (#5595, #5597, #5605) | Symbol-table differential against clang's object |
| Object, host | 4 | `.eh_frame`, mtime; undefined behaviour in the compiler (#5615, #5527) | The object validator; the sanitizer fuzzer that exists |

Two readings follow, and the rest of the design is built on them.

1. **Machine-level checks of the output do not address these defects.** An unplaced label, an unbalanced stack or a
   relocation outside its field is not among the 100; one (#5615, objects without `.eh_frame`) was a missing table
   that an object-level coverage rule would have reported. The label check (`BUSTER_WF_CHECK_LABELS`) did find a real
   one earlier, so such checks keep their place in the checked builds; they have not earned cycles in the production
   compile.
2. **Random whole programs are not where the yield is.** Csmith gave four root causes on 2026-12-20 (#5552, #5556,
   #5558, #5566) and then ran dry; the other defects came from features with their own path and from boundary sizes.
   Generators have to be aimed at the lowering's dispatch space and at each special path.

## The price of an inline check

`sqlite3.c`, one cold `buster-cc` process on the 9700X. Measured rows are #5520's reference at `d3d4ae780`
([record](https://github.com/buster14a/buster-performance/blob/10097b6735e7f70d3e53ec87c95f9b9eeb4daf0b/docs/measurements/wavefront-4961-t1m-rolling-intern-2026-12-19/README.md)):

| Stage | Cycles | Instructions | Mispredicts | A unit |
| --- | ---: | ---: | ---: | --- |
| Front end, file scope, ELF write (measured) | 21.32 M | 47.9 M | 259 K | |
| `FUNC_BODY` (measured) | 20.59 M | 46.4 M | 365 K | 37.94 cycles a body token |
| `ENCODE` (measured) | 1.83 M | 5.79 M | 15 K | 6.31 cycles a mop |
| Kernel (measured) | 2.87 M | | | |
| **Total (measured)** | **46.61 M** | | | |

Two prices convert a check into cycles. A straight-line instruction costs about 0.19 cycles (the engine's
mispredict-free rate, a fit to the stage rows of
[the #5221 record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/wavefront-5221-lex-intern-9700x-2026-12-20));
a mispredict costs 25.6 to 35 cycles. So:

- **one mispredict equals 135 to 184 straight-line instructions**: a checker with one data-dependent branch an item
  costs more than a checker that does twenty operations an item without one;
- **1% of the compile is 466 K cycles**: 2.45 M instructions (8.2 a mop at today's 299,266 mops, 3.5 a token) or
  13 K to 18 K mispredicts, one in every 16 to 23 mops;
- **the body stage has no room for code**: `.text.wf_hot_be` and `.text.wf_warm_be` held 28,323 bytes of their
  28,672 when #5486 measured them. A check lives in the encode sweep (3,509 bytes hot, already 16 mops wide) or on a
  cold path, never in the fused loop.

### The rule

A step is verified in every compile only if all six hold; otherwise it is qualified offline.

1. **Two representations exist as data.** The step's input and its output are both in memory in a form the checker
   reads, and the producer did not derive one from the other through the checker's own code.
2. **Checking is asymptotically cheaper than finding.** The checker confirms a fixpoint, a closure or a simulation in
   one sweep or a fixed number of sweeps. A checker that recomputes the answer costs what the step costs: that is a
   second implementation, which [#2924](https://github.com/buster14a/buster/issues/2924) removed, not a check.
3. **It is branch-free on valid input**: at most about 20 straight-line instructions an item, verdicts ORed into one
   word tested once per flush or per function.
4. **It costs at most 6% of the step it checks**, within the path's allowance: 0.15% of a `-O0` compile; 5% of what
   an optimizing compile adds over `-O0`. Both allowances are the owner's to set; these are proposals.
5. **Its certificate is a by-product**, at most 16 bytes an item written to a buffer that stays in L1, and the output
   is bit-identical with or without it (as `record_certs` already guarantees for `K-RA`).
6. **The checker is independent and qualified**: its own translation unit, sharing layout headers and nothing else
   with the producer, and proven by mutation ([Independence](#independence-and-the-trusted-base)).

## Every transformation, classified

### The `-O0` compiler

Counts are today's `sqlite3.c`: 699,918 tokens, 2,602 functions, 299,266 mops, 28,292 branches, 13,324 calls, 5,793
relocations.

| Step | Kind | During a compile | Offline qualification |
| --- | --- | --- | --- |
| Lexing (bytes to tokens) | Meaning | Nothing | Token-stream differential against clang on corpora and generated lexical inputs; tile-target invariance |
| Interning, literal values | Meaning | Nothing | Literal generator (every base, suffix, exponent form, escape) against clang's values |
| Preprocessing | Meaning | Conditional balance per file (exists, #5294) | Expanded-token differential against `clang -E` and `gcc -E`; macro-abstraction relation |
| Header replay, headers on demand, baked predefines | Cache | Key validation (exists) | Byte-identical objects with each cache off (`buster-wf --check-batch` for the headers) |
| Typing, conversions, constant evaluation, layout | Meaning | Refusal discipline | Expression, conversion, layout and initializer generators against clang and gcc |
| Lowering to mops (the fused loop) | Meaning | Refusal and token accounting, cold | The same generators; operand-form and pending-depth relations; Csmith; corpora |
| Calls and returns (SysV) | Meaning | Nothing | Cross-compiler ABI harness, 3 × 3 callers and callees |
| Encoding (mop to bytes) | Table | Nothing | Enumerate the tables against LLVM MC, as `wf_opt_enc_test` does for K-Enc |
| Label resolution, branch patching | Checkable | *Planned* 57 K instructions | Label check in checked builds (exists) |
| Frame and stack discipline | Checkable | *Planned* 214 K instructions | Object validator |
| Relocations, symbols, sections, `.eh_frame` | Checkable | *Planned* 39 K instructions | Object validator; `readelf` differential against clang |
| Tile pipeline, `--wf-pipe`, batch | Schedule | Nothing | Byte-identical objects across tile targets, threads and batch (exists) |

**The planned `-O0` checks, priced.** A target inside the branch's own function, two instructions a patched branch:
57 K. A stack delta per mop by one byte lookup and a 16-lane prefix sum, with the delta equal at a branch and its
label and a multiple of 16 at each call: 6 instructions per 16 mops and 2 a call, 139 K. Every `rbp` displacement
inside the frame: 4 instructions per 16 mops, 75 K. Each relocation inside an operand field of the right width, each
defined function with a symbol and a range, sections disjoint: 4 a relocation and 6 a function, 39 K. In all about
**310 K instructions, 59 K cycles, 0.13% of the compile**, with no data-dependent branch. *Planned*; and since they
address none of the 100 defects, the proposal is to build them in the object validator first and promote one into
the compile only when [census C2](#the-censuses-that-decide-the-open-numbers) shows it catches lowering mutants that
`wf_gates` misses.

**What is refused inline at `-O0`.** Decoding the emitted bytes back and comparing them with the mops costs about what
`ENCODE` costs, 1.83 M cycles or 3.9% of the compile, to re-test a table that an offline enumeration tests completely.
A second typing or lowering pass is a second compiler. Neither is proposed.

### The optimizing path

Measured on the 9700X for `sqlite3.wfir`, 282,115 IR rows: B2's Arm B takes 48.16 M cycles and 99.71 M instructions
(170.7 cycles a row): `K-LiveDCE` 14.48 M, `K-Match` 11.04 M, `K-RA` 22.64 M
([record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/wavefront-opt-b2-5523-2026-12-20)).
Its output is about 343 K physical mops (the 5,486,097-byte `WFMOP1` dump at 16 bytes a mop).

| Step | Kind | Certificate and its check | Inline | Offline qualification |
| --- | --- | --- | --- | --- |
| B1, tokens to SSA IR | Meaning | None; `wf_opt_verify` checks form, not meaning | Structural verifier if within allowance | Interpreter against `.expected`; external compilers. `-O0` against `-O1` is blind here: both share the lowerer's typing |
| Dominance facts | Checkable | A tree over the reachable blocks, rooted at entry, in which each block's parent is an ancestor of every predecessor (one pass by Euler-tour numbers). It proves that every ancestor in the tree dominates; it does not prove the parent is the *immediate* dominator ([below](#what-the-dominance-certificate-proves)) | Yes, for consumers that act only on "a dominates b" | |
| Immediate dominators | Checkable | The same tree with a low-high order of it; one pass over the edges confirms the order, and a tree with both is the dominator tree | Yes if the order's cost is within the allowance, *planned* | The verifier's own dominators, kept as the reference |
| Loops, acyclicity | Checkable | The claimed back edges and a numbering of the blocks; every other edge goes forward in the numbering, and each back edge's target is a tree ancestor of its source | Yes | The independent SCC check that exists |
| Liveness and DCE (`K-LiveDCE`) | Checkable | Live bits; closure (a live row's operands are live, a block's live-in covers its successors' needs): any closed set is safe | Yes, *planned* 8 instructions a row | Least-fixed-point exactness stays offline: it is quality, not safety |
| Value numbering ([#5694](https://github.com/buster14a/buster/issues/5694)) | Checkable | A number per row; a row and its leader have the same opcode and operands of equal numbers (phis only within one block), the leader dominates, memory epochs match | Yes, and required: random-evaluation signatures are a filter, and only this check makes a merge sound | |
| Known bits and ranges | Checkable | The facts; each row's transfer of its operands' facts is within its own fact | Yes | Transfer functions enumerated at 8 bits against the interpreter |
| Folding, algebraic rewrites | Table | A rule number per rewrite; the instance matches the rule's shape and side conditions | Instance check, constant per rewrite | Each rule proven once: exhaustive at 8 and 16 bits, sampled at 64, through the interpreter |
| Instruction selection (`K-Match`) | Table and checkable | Rows covered by each mop; each live row covered once, folds single-use with no memory barrier between | Yes, *planned* 10 instructions a row | Each pattern proven once against the interpreter's semantics |
| Register allocation (`K-RA`) | Checkable | Block-entry states, 16 bytes a mop; an abstract interpretation confirms each use reads its value and each edge's parallel move transfers the state | Yes if within allowance, *planned* 20 instructions a mop | The validator that exists, kept as the reference |
| Frame slots, callee-saved registers | Checkable | Slot intervals; no two live values share a slot; saves match uses | Yes, with `K-RA`'s check | Object validator |
| Layout, `rel8`/`rel32` relaxation | Checkable | Final offsets; each displacement decodes to its label | Yes, 2 instructions a branch | |
| Wide encoder | Table | | Nothing | Byte-for-byte against LLVM MC (exists) |
| Switch tables, bit tests | Checkable | The table; each case value lands on its target, the range check covers the rest | Yes | |
| If-conversion, tail calls | Checkable | The arms; both are speculatable; argument moves are a parallel move | Yes | |
| LICM, store motion | Side conditions checkable | Hoisted row and loop; operands defined outside, the row cannot trap or runs on every iteration, no aliasing write by epoch | Side conditions, constant per row by Euler-tour numbers | Alias rules themselves are meaning: see below |
| Unrolling, rotation, peeling | Checkable | The copy map; each copy is the body under a renaming | Yes | |
| Induction variables, LSR | Checkable | A linear form per new variable; base and step identities | Yes | |
| Vectorization, T1 to T5 | Meaning | Flags only (no `NSW` on a reassociated sum, FP reassociation only under its flag) | Flag scan | Interpreter with guard pages on generated inputs; YARPGen; legality fixtures; bounded equivalence checking of small loops |
| Alias reasoning (TBAA, `restrict`, address-taken) | Meaning | | Nothing | An alias-assumption build that checks each asserted no-alias pair at run time on the corpora |
| Inlining by token replay (B3) | Meaning | None: there is no callee IR instance to compare | Nothing | Inline on against off; per-call-site bisection; interpreter before and after |
| TU IPA (dead internals, `pure`, `noreturn`) | Checkable | The summaries; each is inductive over the call graph, with fallback functions' references counted | Yes | |

#### What the dominance certificate proves

The parent-is-an-ancestor-of-every-predecessor rule accepts trees that are not the dominator tree: a tree that makes
entry the parent of every block passes it, for a straight-line chain too. What a passing tree does establish is that
each of its ancestor relations is a true dominance (its ancestor sets are below the greatest solution of the dominance
equations), given that the checker also confirms the array is a tree rooted at entry that contains every reachable
block. So the rule is enough for a consumer that acts only when dominance is *claimed*, and wrong for one that acts on
its absence or on immediacy:

| Consumer | Needs | Certificate |
| --- | --- | --- |
| A definition dominates its use; a value-numbering leader dominates the merged row; a hoisted row's operands are defined outside the loop | "a dominates b" claimed | The tree with the predecessor rule |
| Dominance frontiers and phi placement; any pass that reads `idom` as the nearest dominator | Immediacy | The tree with a low-high order: a preorder in which each block either has its parent as a predecessor, or has one predecessor before it and one after it that is not its descendant. A tree with the predecessor rule and such an order is the dominator tree (Georgiadis and Tarjan), and the order is checked in one pass over the edges |
| The acyclic fast path; loop transforms that must see every loop | No cycle is missed | The back-edge set and numbering of the loops row: if every edge outside the claimed set goes forward, every cycle contains a claimed back edge. A backward edge whose target the tree does not show as a dominator of its source fails the certificate, and the function falls back |

A weak tree therefore costs optimizations and never soundness, provided no consumer of the first certificate reads
more from it than the first row says; the checker's interface gives those consumers an `ancestor(a, b)` query and no
`idom`. Producing the low-high order is extra work for the builder and is unpriced: if it does not fit the allowance,
immediate dominators are qualified offline against the verifier's own.

**The planned price.** Liveness 2.3 M instructions, cover 2.8 M, allocation 6.9 M, edges and the rest under 1 M:
about 12 M instructions, **2.3 M cycles, 4.7% of B2's 48.16 M** and 2.6% of #5520's `-O1` hypothesis of 88.72 M.
*Planned.* The validators that exist are written for independence and clarity
(`BUSTER_B2V_NOVEC` keeps them scalar); [census C1](#the-censuses-that-decide-the-open-numbers) measures them as they
are, and the production checkers are separate sweeps written to the rule above.

**The rule for a new pass.** A pass merges with its row in this table: a certificate and a checker, or an enumerated
table with its instance check, or a named offline plan with the reason no certificate exists. "Verified by the
differential gates" alone is not a row.

**When a check rejects.** The function falls back to `-O0` code where #5520's Fallback Compatibility Contract allows
it, and the compile reports it; under `--opt-strict`, which every gate uses, it is an error. A miscompile becomes a
missed optimization for the user and a counted failure for CI: the driver reports the count and the reasons, as the
optimizer track of #5630 asks, so a run of fallbacks cannot pass as coverage.

### The linker

The linker's prices need their own arithmetic from the `benchmark-foreign` and `benchmark-link` records; none is
derived here. The classification does not depend on them.

| Step | Kind | Certificate and its check | Inline | Offline qualification |
| --- | --- | --- | --- | --- |
| Symbol resolution | Meaning (the ABI's rules) | | Nothing | `--cross-check` against GNU ld and lld (exists); compile-option matrices on real programs, which is where its defects were found |
| Section garbage collection | Checkable | Keep bits; roots are kept and every relocation of a kept section targets a kept section | Yes: one gather and compare a relocation | |
| String merging | Checkable | The offset map; each input string equals the output at its offset | Sampled, or under a verify flag: a full compare costs what the copy costs | Full compare offline |
| Unwind pruning and CIE pooling | Checkable | The FDE table; sorted, disjoint, one FDE for each kept function's range | Yes: a linear compare of `.eh_frame_hdr` | |
| Relocation application, relaxations | Table | | Nothing | Each relocation type and relaxation enumerated against GNU ld and lld over boundary addends and distances |
| Layout, segments, headers | Checkable | Sections disjoint and aligned; offsets congruent to addresses | Yes: work in the number of sections | |
| Lanes | Schedule | | Nothing | Byte-identical output at 1, 2, 3 and 8 lanes (exists) |
| Incremental relink, the daemon | Cache | The incremental output equals a link from scratch | Deferred: the daemon verifies on an idle core after it answers, and poisons its state on a difference | |

## The architecture

Five layers. Each has one job, one cost model and one place in the schedule.

| Layer | Job | Cost to a compile | Technique |
| --- | --- | --- | --- |
| 0 | Refuse what is not handled; account for what is | None on a hot path | Accounting certificates |
| 1 | Check each checkable step's certificate | Within the allowance | Translation validation by certificate |
| 2 | Validate the object from its bytes alone | None: a separate process | Translation validation of the output |
| 3 | Qualify tables and meaning-defining steps | None: offline | Enumeration, differential, generated and metamorphic tests |
| 4 | Build the project's own C | None: offline | Self-hosting |

### Layer 0: refusal and accounting

In every compile; no instruction on a hot path.

- **Nothing is skipped silently.** Every arm of the lowerer that consumes tokens without emitting either fails or
  records why the tokens are inert. The trace build counts tokens consumed by each skipping arm (a *skip census*
  beside `--census`); a gate requires the corpora's skip census to match a reviewed list, so a new silent skip is a
  diff in review. This is the single mechanism aimed at the largest class, 25 of 100.
- **Limits saturate.** Each capacity fails with a diagnostic at its bound. A registry lists every limit macro
  (`compiler/engine.h` has 44 `BUSTER_WF_MAX_*`, `*_CAP` and `*_LIMIT` names), its boundary generator and its
  expected behaviour at the bound; CI fails when a limit has no row. 13 of 100.
- **Definitions are accounted for.** At a unit's end, each file-scope definition has a symbol or a recorded reason
  (an unused static); each function's token span, taken from the structure stage's brace matching, equals the span
  the lowerer consumed. A dropped definition (#5584, #5594) fails here.

### Layer 1: certificates checked inline

The rows marked "Yes" above. Each checker is a sweep over columns the producer already wrote, under the rule's six
conditions, on by default once its measured cost is inside the allowance and otherwise behind `--opt-verify`. The
linker's closure and table checks are the same idea at link time.

### Layer 2: the object validator

*Built* in [#5837](https://github.com/buster14a/buster/issues/5837); [the guide](commands/wavefront-checks.md#the-object-checker-wf_objcheck-5837)
has its rules, its record and its limits. One tool, `wf_objcheck` (a C file in `src/tests/compiler/`), reads any object the
compiler wrote and nothing else:

- decodes `.text` with `llvm-objdump`, so that the decoder is not ours, and fails on bytes that are no instruction;
- rebuilds each function's control flow and checks stack balance, alignment at calls, frame bounds, callee-saved
  registers, branch targets on instruction boundaries, relocations inside operand fields, symbols, section layout and
  `.eh_frame` coverage.

It generalizes #5524's `wf_opt_cert` to both paths. It costs a production compile nothing: `wf_gates` runs it on every
corpus object. Fuzz outputs and a deferred job beside the link are still open.

### Layer 3: offline qualification

**Tables, enumerated.** Each table-driven step has an enumerator that walks its domain and an external oracle: the
`-O0` encoder's mop kinds × sizes × registers × boundary displacements and immediates against LLVM MC; conversion
and promotion tables against clang's `_Generic` (the 20 × 20 check of
[the class-byte record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/c-semantics-bytes-4961-2026-12-21));
matcher patterns and rewrite rules against the interpreter. A receipt binds the result to the table's hash, so a
changed table without a new receipt fails.

**Differential, with two external oracles.** clang and gcc, each at `-O0` and `-O2`. Generators build programs to be
defined by construction; clang's sanitizers (MemorySanitizer included) then remove some undefined programs, and a
clean run is a filter, not a proof that a program is defined. A disagreement between the oracles, or between both and
Buster, goes into one of three bins, and only the first two close it:

| Bin | What puts a case there | What happens to it |
| --- | --- | --- |
| Documented implementation choice | The C17 clause or the ABI document that leaves the behaviour to the implementation, cited | Buster's expected result is set from the cited text and the choice it documents |
| Invalid fixture | The undefined behaviour or constraint violation is shown in the program, not inferred from a sanitizer's silence | The program is fixed or removed, with the generator's rule that produced it |
| Unresolved oracle disagreement | Everything else, including a suspected defect in a reference compiler | Kept in a triage list with an owner and a date, reported in every run, and counted against the suite's completeness |

A reference compiler can be wrong on defined code, so agreement with one oracle against the other settles nothing by
itself; the C17 text does. `-O0` against the optimizing path qualifies the middle and back end only.

**Proved against clang.** *Built* in [#6249](https://github.com/buster14a/buster/issues/6249); [the
guide](commands/wavefront-equiv.md) has its rules and limits. `wf_equiv` takes
clang's `-O0` code of a function as its meaning and compares ours with it for every input, without running either. A
generated program shows a wrong value only if some input reaches it, and this needs no input. It covers the steps that define
the meaning, which have no certificate, as far as clang is right about them.

**Generated programs.** [The coverage model](coverage-model.md) replaces the table of eight generators that stood here.
They share one set of tables for types, forms, places, numbers, run states and observers. A pair of rows counts only
when it was generated, had the expected outcome, ran, and was checked by an observation that notices a planted wrong
answer. The rows come from C17 and the references' manuals, not from the engine's own events. A search runs them with
new seeds, and a new version replaces an old one after a comparison on defects that neither knew. Csmith, which exists,
and YARPGen add whole programs and loops, against clang, gcc and the interpreter.

**Metamorphic relations.** Two kinds, kept apart because they answer different questions.

*Semantic relations* give verdicts. The transformed program must behave as the original: the oracle is run-time
equivalence (the same output and exit status on the same inputs), never a byte comparison.

| Relation | Transformation of the source | Required |
| --- | --- | --- |
| Three evaluators | `E` in `#if`, in a static initializer, and at run time on `volatile` operands | Equal values |
| Static and automatic | One initializer for a static and an automatic object | Equal bytes of the two objects at run time |
| Operand form, depth | One expression over each operand form and at each pending depth | Equal values |
| Parenthesize | Redundant parentheses around an operand or expression | Equal run-time behaviour |
| Rename | Locals and statics renamed | Equal run-time behaviour |
| Permute | Independent file-scope definitions reordered | Equal run-time behaviour |
| Pad | Unused declarations, typedefs and static functions added | Equal run-time behaviour |
| EMI | Code unexecuted on an input deleted or mutated | Equal output, optimizing path |

*Byte-stability relations* give signals. They ask whether the compiler is a function of what it should be a function
of; they need no execution, and a `sqlite3.c` compile is 8.5 ms. A difference is a determinism finding to triage (a
lexer or preprocessor defect, state leaking between units, an order taken from a hash table), not a wrong-code
verdict, and an equal result proves nothing about the code's meaning.

| Relation | What varies | Expected |
| --- | --- | --- |
| Tile, pipe, batch, cache | Engine parameters; the source is the same bytes | Identical object (exists) |
| Reformat | Whitespace, comments, splices between tokens, CRLF, under fixed `#line` | Identical object: the token stream is the same |
| Abstract | A token run replaced by a macro that expands to it | Identical object: the expanded token stream is the same |
| Parenthesize, rename, permute, pad | The semantic relations' transformations | Reported, not required. Reordering definitions legitimately moves data, changes PC-relative references and renumbers local symbols, so objects are compared only after normalizing every relocation, symbol index and section offset, and what still differs is listed for triage |

**Corpora and projects.** The [real-project qualification matrix](wavefront-project-qualification.md) applies
#5630's inventory to this layer. Freeze the expected observations independently for each profile. A missing
result prevents qualification even when a duplicate preserves the total.

### Layer 4: the self-hosting ladder

| Rung | What builds what | Gate | State |
| --- | --- | --- | --- |
| S0 | `buster-cc` and `buster-ld` build the repository's plain-C tools | Each tool's self-test, and its output over the repository equal to the clang-built tool's | Probe: the 11 tools tried compile; `style` and `single_return` match their clang builds on six invocations |
| S1 | The self-built `wf_gates` runs the gates | The same verdicts as the clang-built runner | Open |
| S2 | The linker, then the engine | `test-link`, `test-foreign`; `wf_gates` by a self-built compiler | Blocked at `isa.h`'s `#error`: no target-ISA macros (#5611, #5287), 87 of the about 100 `ia32_*` builtins that it needs, counted at `bff2643` (#5520 M4), alignment above 16 (#5571), attributes (#5572) |
| S3 | Stage 2 builds stage 3 | Stage 2 and stage 3 byte-identical; clang-built and self-built compilers emit byte-identical objects on every corpus | After S2 |
| S4 | The optimizing path builds the compiler | S3's gates at each level; then the self-built compiler is a benchmark (#5520) | After `M4` |

The engine is the hardest C program the project owns, and S3's second gate turns its determinism into a test: any
difference in the self-built compiler's behaviour shows as a differing object, on corpora that compile in under a
second. A self-built `-O0` compiler is a test artifact, never the measured one.

## Independence and the trusted base

A check proves something only if it can disagree with what it checks.

- **Separate units.** A checker includes layout headers and nothing of the producer; CI checks the include graph.
- **Separate semantics.** The interpreter is the definition of the IR. If opcode tables come to be generated from one
  row per opcode ([#5679](https://github.com/buster14a/buster/issues/5679)), the verifier's traits would share a
  source with the producer's, so an enumeration then confirms each trait against what the interpreter does.
- **Checkers are qualified by mutation.** Seeded faults in the producer (a dropped reload, a swapped register, a
  missing barrier) must be rejected, and the corpora must pass with no rejection. A surviving mutant that changes
  behaviour is a hole in the checker.
- **What is trusted in the end:** the checkers, the interpreter, clang, gcc, LLVM MC, GNU ld, lld and the hardware.
  Self-hosting's last gate, with compilers built by both clang and gcc as stage 0, is the check on the first of the
  external ones.

## Where each layer runs

| When | What |
| --- | --- |
| Every compile | Layer 0; layer 1 within its allowance |
| Every pull request (`wf_gates`) | The existing gates; byte-stability relations on the corpora; the object validator on corpus objects; table enumerations when a table changed; S0 |
| Merge queue | MSan, TSan and the fuzzers (exist); the machine code against clang's (`wf_equiv`, exists); validators under `--opt-strict` |
| Every hour, on spare runners | [The search](coverage-model.md#the-search): the generators with new seeds, planned |
| Nightly | Bounded-exhaustive generators; Csmith; limit registry; alias-assumption build; project profiles |
| Qualification of a release or a benchmark build | YARPGen, torture suites, S1 to S3, mutation of the checkers; a receipt naming the binary's hash, the tables' hashes, generator seeds and oracle versions |

## The censuses that decide the open numbers

Each is falsifiable and comes before the work it gates.

| Census | Question | Decides |
| --- | --- | --- |
| C1 | On the 9700X, what do the existing `K-LiveDCE`, `K-Match` and `K-RA` validators cost a row on `sqlite3.wfir`, each alone? | Whether the planned 4.7% is a fair start, and which checker is rewritten as a sweep first |
| C2 | Of mutants seeded in `compiler/lower.c` and `compiler/encode.c`, how many does each machine-level check catch that `wf_gates` misses? | Whether any `-O0` check enters the production compile |
| C3 | How many tokens do the corpora's skipping arms consume, by arm? | The skip census's reviewed list, and the first refusals to write |
| C4 | How many census cells (event × type × form pair) do the corpora reach, and how many does the expression generator add? | The generator's bound |
| C5 | In its first run, how many new defects does each generator find an hour? | The order of the generators; one that finds nothing stops |
| C6 | What does the linker's closure check cost a relocation on `benchmark-foreign`'s inputs? | Whether it is on by default |

## What would refute it

- **A checker over its price.** If `K-RA`'s check, written as a sweep, still costs more than 6% of `K-RA`, it stays
  behind `--opt-verify` and runs on a fixed fraction of functions chosen by hash.
- **Inline `-O0` checks that catch nothing.** If C2 shows the machine-level checks catch no mutant the gates miss,
  none enters the compile, and the 0.13% is not spent.
- **A generator that finds nothing.** The classification predicts that the expression, initializer and limit
  generators find defects in their first hour, as the hand-written probes did. If they do not, the classes are
  exhausted for now and the order of work changes.
- **A certificate that is a twin.** If a checker turns out to recompute the producer's answer, it is deleted and the
  step moves to offline qualification.

## The order of work

By defects addressed for the effort, from the classification:

1. Refusal discipline, the skip census and the limit registry: 38 of 100, no hot cost (C3).
2. The expression, ABI and initializer generators with their relations: 39 of 100 (C4, C5). They exist, and
   [the coverage model's steps](coverage-model.md#the-steps) go on from there.
3. The lexical differential and the byte-stability relations over identical token streams: 14 of 100. `wf_pptok` exists.
   The preprocessor's rows are in the coverage model's step 2.
4. The declaration generator (step 2 of the coverage model) and the object validator, which exists: 9 of 100, and C2.
5. C1, then the optimizing path's checkers in the order C1 gives; from then on, each new pass with its row.
6. S0 as a gate now; S1 to S3 as their blockers close.

## What this design does not claim

- No throughput number is measured here, and no check's cost is known until its census runs.
- The classification is one reading of 100 issues, one class each; the record lists the border cases.
- A certificate proves the step it covers. The meaning-defining steps stay covered by testing, however thorough, and
  this design does not turn the compiler into a verified one.
