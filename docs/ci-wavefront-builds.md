# What w1's comparison of the two host versions builds

On every run but a pull request's, w1 compares the engine's AVX2 version with its Zen 5 version on one AVX-512 machine
([the CI guide](ci.md#wavefront-gates-on-hosted-runners)). It has the Zen 5 drivers from its own gates. **For the AVX2 side it builds four programs:**
`buster-cc`, `buster-opt` and `buster-cxx`, with every check of a build (static links, instruction audit, QEMU's Haswell and Nehalem, the size of B1's
hot code), and `wf_equiv`. Until December 29, 2026 it built all 24 that `wf_gates --only build` has, 466 CPU seconds in about 130 s of the item that
often ended last ([#6507](https://github.com/buster14a/buster/issues/6507)).

## Where the other programs are built

The comparison never ran the others. In a merge-queue candidate each of them is built, and used by its gate, in one of the AVX2 jobs:

| Programs | Item | Gates |
| --- | --- | --- |
| `buster-wf`, `buster-cc`, `buster-opt`, `buster-cxx` and its sanitized build, `wf_cxx_check`, `wf_objcheck`, the five plain test programs of the optimizer | `v3-1` | all but the others' |
| The sanitized `buster-wf`, `buster-opt` and tests of the optimizer | `v3-2` | `san` |
| Both number tests, both drivers with a `long double` of 64 bits | `v3-4` | `number` |
| `wf_equiv` | `w1` | `versions` |

- **Nothing has to be proved in time.** A candidate needs all of these items, whichever ends first: the `hosts` job is one of the results that
  `src/buster/tools/ci/qualification.c` requires, and `src/buster/tools/ci/nightly.c` requires each of its items by name.
- **A new program can't be forgotten.** `wf_build_users` in `src/tests/compiler/gates.c` gives each program the gates that use it, and `v3-1`
  names what it leaves out, so it runs every new default gate. `src/buster/tools/ci/changes.c` rejects a split in which a gate has no item.
- **The `plain` scope** (nightly backlog runs and admitted snapshots) has only `v3-1`, `v3-2` and `v3-6`. Its number tests and long-double builds aren't
  built for AVX2 there. The commit's candidate built and ran them. `v3-6` has `calls` there, since `v3-3` doesn't run.

## Why `equiv` runs once

[`equiv`](commands/wavefront-equiv.md) proves machine code equal to clang's from the objects alone, so its verdicts are the same for
the same objects. m1 runs it for the Zen 5 drivers. **The `versions` gate shows that the AVX2 drivers write the same bytes** for each of its
units, 1,857 objects at `-O0` and as many at `-O2`, in about 20 s. Running `equiv` on `v3-3` as well took 219 s at the median.

- **The objects are those that `equiv` judges:** `wf_equiv same` takes its list of units, its flags and its preprocessed text from the same functions.
- **It fails** for a changed byte, for one too many, and where only one version refuses a unit. The gate plants all three on every run.
- **If the versions ever differ on purpose,** `equiv` has to run on both again.

`kernels`, the rest of the old `equiv` gate, compares both versions of the vector code whichever host runs it, so it runs once, too, on t1.

## What was measured before

The comparison was studied when pull requests still ran it and only two AVX2 jobs. Its records stay useful for the next change of the builds:

- [The commands, inputs and outputs of all 24 programs](https://github.com/buster14a/buster-performance/tree/95c6769dbde50c19c988b1d4b7f1c5cc9f3ac5c3/docs/measurements/ci-w1-v3-6507-2026-12-27)
  on three revisions. 12 of them matched those of v3-2 byte for byte. A match of the commands alone proves nothing: a change to the lowering left all
  commands as they were and changed 13 outputs.
- The plan of that time shared the 12 only if v3-2 had proved them before w1 asked, and wanted a trial of 20 matched pairs. The jobs moved to the queue the next
  day, which made both needless.
