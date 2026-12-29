# What w1's comparison of the two host versions builds

On every run but a pull request's, w1 compares the engine's AVX2 version with its Zen 5 version on one AVX-512 machine
([the CI guide](ci.md#wavefront-gates-on-hosted-runners)). It has the Zen 5 drivers from its own gates. **For the AVX2 side it builds the three
programs that it uses:** `buster-cc`, `buster-opt` and `buster-cxx`, with every check of a build (static links, instruction audit, QEMU's Haswell and
Nehalem, the size of B1's hot code). Until December 29, 2026 it built all 24 that `wf_gates --only build` has, 466 CPU seconds in about 130 s of the item
that often ended last ([#6507](https://github.com/buster14a/buster/issues/6507)).

## Where the other programs are built

The comparison never ran the others. In a merge-queue candidate each of them is built, and used by its gate, in one of the AVX2 jobs:

| Programs | Item | Gates |
| --- | --- | --- |
| `buster-wf`, `buster-cc`, `buster-opt`, `buster-cxx` and its sanitized build, `wf_cxx_check`, `wf_objcheck`, the five plain test programs of the optimizer | `v3-1` | all but the others' |
| The sanitized `buster-wf`, `buster-opt` and tests of the optimizer | `v3-2` | `san` |
| Both number tests, both drivers with a `long double` of 64 bits | `v3-4` | `number` |

- **Nothing has to be proved in time.** A candidate needs all of these items, whichever ends first: the `hosts` job is one of the results that
  `src/buster/tools/ci/qualification.c` requires, and `src/buster/tools/ci/nightly.c` requires each of its items by name.
- **`wf_equiv` alone is built for AVX2 no more.** It's a tool that judges both versions' code, and m1 and t1 build it for their own processor.
- **A new program can't be forgotten.** `wf_build_users` in `src/tests/compiler/gates.c` gives each program the gates that use it, and `v3-1`
  names what it leaves out, so it runs every new default gate. `src/buster/tools/ci/changes.c` rejects a split in which a gate has no item.
- **The `plain` scope** (nightly backlog runs and admitted snapshots) has only `v3-1`, `v3-2` and `v3-6`. Its number tests and long-double builds aren't
  built for AVX2 there. The commit's candidate built and ran them. `v3-6` has `calls` there, since `v3-3` doesn't run.

## Why `equiv` runs once

[`equiv`](commands/wavefront-equiv.md) proves machine code equal to clang's from the objects alone, so the same objects have the same verdicts.
**m1 judges the Zen 5 drivers' objects, and in the same run builds the AVX2 version's drivers (`--other-arch v3`) and requires each of
them to write the same object, byte for byte.** So the verdicts are about both versions. Until December 29, 2026 `v3-3` ran `equiv`, too, which took 219 s
at the median. In the last four candidates before that, both runs' output was the same but for the name of the processor and the vector instructions
that `v3-3`'s couldn't run.

- **Nothing has to agree between two jobs.** The other version's driver gets the very text and flags whose object is judged, right after this version's.
- **It fails** for another byte, one more or less, a unit that only one version refuses, and another message. A crash, a failure without an error and a driver that
  leaves no object are no refusals, so they fail also where both versions do the same, and where the unit is listed as refused. `wf_equiv --self-test` plants all
  of these.
- **If the versions ever differ on purpose,** `equiv` has to run on both again.

`kernels`, the rest of the old `equiv` gate, compares both versions of the vector code whichever host runs it, so it runs once, too, on t1. An AVX-512
machine tests more of the instructions than the AVX2 jobs' machines could.

## What was measured before

The comparison was studied when pull requests still ran it and only two AVX2 jobs. Its records stay useful for the next change of the builds:

- [The commands, inputs and outputs of all 24 programs](https://github.com/buster14a/buster-performance/tree/95c6769dbde50c19c988b1d4b7f1c5cc9f3ac5c3/docs/measurements/ci-w1-v3-6507-2026-12-27)
  on three revisions. 12 of them matched those of v3-2 byte for byte. A match of the commands alone proves nothing: a change to the lowering left all
  commands as they were and changed 13 outputs.
- The plan of that time shared the 12 only if v3-2 had proved them before w1 asked, and wanted a trial of 20 matched pairs. The jobs moved to the queue the next
  day, which made both needless.
