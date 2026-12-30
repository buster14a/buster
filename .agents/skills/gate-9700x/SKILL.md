---
name: gate-9700x
description: >-
  Times a change to the wavefront compiler against its merge base on the Ryzen 7 9700X (benchpress) and decides the 1% gate.
  Use once a review has cleared a pull request that changes src/buster/compiler/ or its build flags, before queueing it. Not before the review, whose fixes would make the timing worthless.
  Not for the linker or documentation-only changes.
---

# Gate 9700X (`wf_bench --sweep`)

Use `wf_bench --sweep` directly. Do not write custom build, gate or summary scripts: `wf_bench --sweep` encodes the required placements, copies, interleaved arm order, host lock and repeats (`docs/commands/wavefront-timing.md`).

Run from the repository root with the change committed:

```sh
clang -O2 src/buster/tools/ci/fetch-pinned.c -o build/fetch-pinned && build/fetch-pinned wavefront /tmp/wf-inputs   # once per session
clang -O2 src/buster/tools/dev/bench.c -o build/wf_bench -lm
build/wf_bench --sweep build build/sweep-ISSUE /tmp/wf-inputs                                          # ~2 minutes
build/wf_bench --sweep send build/sweep-ISSUE agy-ISSUE "SESSION TITLE" SESSION_OR_PR_LINK
build/wf_bench --sweep report build/sweep-ISSUE                                                        # repeat until exit != 3
```

## Rules

- **Once, after the review:** open the pull request without the table and say that the timing comes after the review. A sweep sent before it is lost when the review finds something, and other sessions wait behind it.
- **Correctness first:** run `wf_gates` before spending 9700X lock time.
- **Corpora selection:** default `sqlite3,shell` (31 s on `benchpress` for `buster-cc`, 112 s for `buster-opt`). Set `BUSTER_SWEEP_CORPORA=sqlite3,shell,lua33,musl1336,ctest220` for lexer, preprocessor or large changes, and add `raddbg,radbin,lnk` for large units. All eight take 4.4 and 12.6 minutes: do not take them to be safe.
- **Every driver that compiles the change:** all of `src/buster/compiler/` except `opt/`, `cxx/` and `predefs.h` is shared by the three. A change there needs two more sweeps, each in its own directory: `BUSTER_SWEEP_DRIVER=buster-opt`, and `BUSTER_SWEEP_DRIVER=buster-cxx` (22 s, without `BUSTER_SWEEP_CORPORA`). `predefs.h` needs both C drivers' sweeps, and `opt/` and `cxx/` only their own driver's.
- **What `buster-opt` generates:** each change of `buster-opt` also needs speedtest1, radbin and Lua compiled to the same objects by both builds, or else timed (`docs/commands/wavefront-timing.md`, "Which programs").
- **Waiting cleanly:** `report` exits `3` while waiting for the lock or running. Use `/schedule` (one-off check-in) rather than polling in a tight loop.
- **Verdict:**
  - Exit `0` (within 1%): include the table in the PR body.
  - Exit `1` (over 1%): already timed twice. Profile for a concrete fix; only then ask the owner for a PR-specific exception with the table and root cause.
- **New head:** re-sweep only if new commits can change the compiler's machine code. Have a fix reviewed first.
- **Evidence & cleanup:** commit `results/raw/`, `results/machine`, `manifest` and the whole report, in one directory, to `buster14a/buster-performance` under `docs/measurements/`, push straight to `main`, and delete the directory that `send` created on `benchpress`.
