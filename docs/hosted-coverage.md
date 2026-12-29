# Hosted host-path coverage map

This map describes what the hosted correctness contract can establish about
the **compiler's host implementation**. The authoritative commands are in
[`correctness.tests`](../src/buster/tools/ci/correctness.tests); its headings and the
[command guides](commands/README.md) describe their individual fixtures. A
passing row means its shards completed that inventory, subject to the
exceptions below. It is not a function-level coverage report. The selection,
draws and qualification rules are in [CI](ci.md#the-vector-row).

## Rows and evidence

| Run | Vector host | Other coverage |
| --- | --- | --- |
| Code-changing pull request | `vector`, plain, with the constrained arenas | No sanitizer rows, libFuzzer campaigns or AVX2 jobs; the Wavefront `w1` to `w3` gates without `calls` and the AVX2 comparison; Clang Static Analyzer over the compiler, `buster-ld` and the Wavefront drivers; the performance readers and the CI glue fixtures where it changes their inputs |
| Merge-queue candidate and full daily/dispatched runs | `vector`, plain (with the constrained arenas), ASan/UBSan, TSan and MSan | The Wavefront gates `w1` to `w3`, `m1` (MSan) and `t1` (TSan); Clang Static Analyzer over the compiler, `buster-ld` and the Wavefront drivers; the performance readers' job; the CI glue fixtures on candidates; the expanded linker libFuzzer item `fl1` and the Wavefront C17 libFuzzer item `fw1`, each with a planted crash/replay proof |
| Plain-scope nightly runs | `vector`, plain, with the constrained arenas | The Wavefront `w1` to `w3` gates where the hosted rows run |

Each vector configuration runs as one item since #5464 (4 before), and the
`native` plain row, which ran beside the vector row outside pull requests and
was the plain scope's only row, is gone: it repeated the vector plain
configuration's inventory on the same qualifying CPUs.

The `x86-64` rows, which built the scalar host's compiler, are gone (#2924, the
owner's decision on 2026-11-17), and so is the scalar host: `isa.h` refuses a
target without every AVX-512 feature it names.

The table describes runs that execute hosted tests; a nightly dispatch may
reuse qualifying earlier plain-row evidence. The selector may exempt a pull
request with no relevant code changes. A failed, cancelled, skipped or
incomplete row is not a passing execution. Each `vector` compiler is built for x86-64-v4 plus the
additional features in [`isa.h`](../src/buster/isa.h), which
must take them. A candidate's CPU and OS must pass the
feature probe before it receives an item; no vector emulation is used. A
configuration's one item builds its own compiler (until #5464 its four shards
shared one verified compiler product). The `native` row, until #5464, drew
qualifying CPUs too (#2924) and each of its items built its own compiler there,
vector evidence of `-march=native` builds on whichever qualifying CPU models
the draw found.

Each drawn item records its target and predicate, then runs
the vector kernel check (`src/buster/tools/ci/vector-kernels.c`): `test-link`'s
checks of the link representation, whose programs' objects the vector import reads,
which must pass on that CPU (`test-x86-encoder` until #5383 deleted it). This is
direct execution evidence for those kernels, not a counter proving that every
vector implementation ran. Until #5156 deleted the lexer, the check was
`benchmark-lexer` over `x86_64_encoder.c`. The verdict
requires a passing qualified execution of every item. The plain vector
builder also runs the [seeded failure fixture](../src/tests/tools/ci/vector-seeds.c): a
one-item draw through the real evidence producer and verdict, with a stand-in
compiler whose `test-link` passes, then reports a difference and fails,
then crashes. Only the passing run may record the item's kernels and pass the
verdict.

The wavefront gates' items, `w1` to `w3` (#5466, #5966; [CI guide](ci.md#wavefront-gates-on-hosted-runners)), are drawn the
same way and have their own evidence. In `w3`, `buster-wf`, built for the vector target, runs `--test` on that CPU (the
`self` gate: the engine's own oracle checks, the `>32,768` floating-point cap and the `__LINE__` tile straddle). `w1` runs
the gates that compare its objects across tile sizes and drivers, and its programs' outputs with
clang -O0's, on c-testsuite, SQLite, Lua, musl and the RAD Debugger, and the optimizing compiler's suites and the C++ checks. `w2` runs the
ASan+UBSan+LSan driver over the same corpora. Where the
test job runs the sanitizer configurations (merge-queue candidates and the full scope), the `wavefront` row adds
`m1` (MemorySanitizer with origins over `--test`, every corpus and the preamble pool's fixtures) and `t1`
(ThreadSanitizer on `--wf-pipe` across SQLite at four tile sizes, Lua's units and `raddbg_main.c`, checking
bit-identical objects against `buster-cc`), each with `sanitizers.c` probe and report audit (#5467). As with
`test-link`, this is direct execution evidence for the engine's kernels on that CPU, not a per-kernel counter.
The 9700X's native `znver5` preparation runs all of `wf_gates`' gates before any benchmark block, and its
`wavefront` measurement block tracks `wf_bench` on the pinned SQLite, Lua 33-unit, musl 1,336-unit, c-testsuite
220-unit and RAD corpora (#5469).

The full suites use the same inventory; since #5464 each vector configuration
runs it as one item (four shards before), while the row-specific costs tables
still deal any sharded row's commands.
The following are useful entry points into that inventory, not an exhaustive
claim about every kernel or input:

| Host implementation area | Inventory evidence | Boundary or oracle covered |
| --- | --- | --- |
| Linkers and executable writer (`src/buster/linker/`) | `test-link`, `test-foreign --cross-check`, `test-foreign-corpus`, `test-executable` | Byte, ELF and execution checks against GNU ld, lld and GNU as where specified. Consult each [command guide](commands/README.md); execution of every host kernel is not separately attested. |
| Wavefront compiler (`src/buster/compiler/`, `src/tests/compiler/`) | `wf_gates --arch vector`, shared by `w1` to `w3` (#5466, #5966); `--only msan,equiv --other-arch v3` (`m1`) and `--only tsan,csmith,number,gen,kernels` (`t1`) on merge-queue and full runs (#5467, #5524, #6249, #6274); `src/tests/compiler/fuzz.c` (`fw1`, #5468) | `buster-wf --test`; byte-identical objects across tile sizes, drivers, `--wf-pipe` and batches; program output against clang -O0 on c-testsuite (220), SQLite, Lua (5 scripts, 3 link orders), musl (1,336 units) and the RAD Debugger (5 programs, 8 tests); ASan+UBSan+LSan and the label check over every corpus; MSan with origins (including preamble pool fixtures) and TSan on `--wf-pipe` with fatal symbolized probes and report audit; machine code proved equal to clang -O0's for every input, function by function (`wf_equiv`); the integer code for floating constants against x87, SSE, libgcc and glibc, and the corpora's objects with every constant computed by it (`wf_number_test`); `fw1` compiles arbitrary inputs in-process under ASan+UBSan+libFuzzer with the label check, seeded by the `src/samples/compiler/` corpus, with crash preservation and exact replay. |

There is no scalar host build to fall back to: a host without the predicate
can't build the compiler. Conversely, `-march=znver5`, `--simd`, and vector
widths in a fixture can describe the **generated program**, not the host
compiler. Those options alone do not establish host-vector execution.

## Limits and unqualified areas

- A vector item attests the encoder test above and completion of its suite;
  it does not measure per-function, feature-subset, branch, lane-mask or
  instruction coverage. The other production vector kernels, including cases
  absent from the table, have no separate runtime execution attestation here.
  A passing row therefore does not qualify every vector implementation or
  every tail, alignment and fallback boundary.
- Pull requests have no sanitizer rows or hosted libFuzzer campaigns in their
  own run, no AVX2 jobs, no generated calls and no comparison with the AVX2 version's output
  ([why](ci.md#queue-only-checks)); they do run the Wavefront `w1` to `w3` gate items and Clang Static Analyzer.
  The merge-queue candidate runs the full contract on its own revision,
  including the Wavefront MSan/TSan `m1`/`t1` items and both fuzz items. The
  drawn `fuzz` row (#2924, #5468) runs two parallel items, both
  built and run for the explicit vector target on a drawn AVX-512 runner:
  `fl1` (the expanded linker libFuzzer entry, its 100-input override proof and
  the planted crash/replay proof, with first-parent compiler-object reuse
  where eligible) and `fw1` (the Wavefront C17 fuzzer from
  `src/tests/compiler/fuzz.c`, ASan+UBSan+libFuzzer with
  `BUSTER_WF_CHECK_LABELS=1`, seeded by `src/samples/compiler/` fixtures, and its
  own planted crash/replay proof). `hosts.yml`'s `v3-5` runs `fw1`'s campaign
  for the AVX2 version on any runner (#6270). Their attestation covers only the inputs
  their seeds and deterministic seed 133 reach, not per-function, feature,
  branch, lane-mask or instruction coverage.
- ASan combines address, undefined-behavior, bounds, leak and stack-lifetime
  checks; standalone UBSan is manual. Generated machine code and
  external tools are not instrumented by the host build. Some FS-switched
  fixture code is deliberately uninstrumented, and sanitizer resource-failure
  tests substitute injected failures for some OS-limit tests. See the detailed
  [sanitizer policy](ci.md#sanitizer-builds-and-detection-policy).
- The vector target has the measured `znver5` build's flags (#5827), but hosted
  virtual machines have different CPU, OS and page-policy
  behavior. Each nightly snapshot runs the full native suite and the native
  `znver5` `wf_gates` and `wf_bench` wavefront measurements before and beside
  its benchmark blocks (#5469). A backlog state
  with qualifying full hosted evidence runs the [native smoke](../src/buster/tools/ci/znver5-smoke.tests)
  and its selected measurements. Other backlog states run the full native suite. Neither the hosted row nor this map establishes
  native performance or complete Zen 5 equivalence.

When the workflow, host predicate or inventory changes, update this map along
with the detailed CI and command guides. A new test or a selected host target
alone does not prove that all its intended vector branches executed.
