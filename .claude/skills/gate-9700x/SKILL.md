---
name: gate-9700x
description: Times a change to the wavefront compiler against its merge base on the Ryzen 7 9700X and decides the 1% gate. Use once a review has cleared a pull request that changes src/buster/compiler/ or its build flags, before queueing it. Not before the review, whose fixes would make the timing worthless. Not for the linker or for documentation.
---

Use `wf_bench --sweep`. Don't write build, gate or summary scripts for this: the command has the placements, copies, arm
order, lock and repeats that the guide asks for (docs/commands/wavefront-timing.md, "Timing and code placement").

Run from the repository root, with the change committed. The inputs are the ones `wf_gates --inputs` reads.

```sh
clang -O2 src/buster/tools/ci/fetch-pinned.c -o build/fetch-pinned && build/fetch-pinned wavefront /tmp/wf-inputs   # once a session
clang -O2 src/buster/tools/dev/bench.c -o build/wf_bench -lm
build/wf_bench --sweep build build/sweep-ISSUE /tmp/wf-inputs                                          # about 2 minutes
build/wf_bench --sweep send build/sweep-ISSUE claude-ISSUE "SESSION TITLE" SESSION_OR_PR_LINK
build/wf_bench --sweep report build/sweep-ISSUE                                                        # until it isn't 3
```

- **Once, after the review.** Open the pull request without the table and say that the timing comes after the review. A sweep
  sent before it is lost when the review finds something, and other sessions wait behind it.
- **Correctness first.** Run `wf_gates` before you spend the machine's time.
- **Which corpora:** `sqlite3,shell` by default, 31 s of the machine for `buster-cc` and 112 s for `buster-opt`. Set
  `BUSTER_SWEEP_CORPORA=sqlite3,shell,lua33,musl1336,ctest220` when the change is in the lexer or preprocessor or is large, and
  add `raddbg,radbin,lnk` for big units. All eight take 4.4 and 12.6 minutes: don't take them to be safe.
- **Every driver that compiles the change:** all of `src/buster/compiler/` but `opt/`, `cxx/` and `predefs.h` is shared by the three. A change
  there needs two more sweeps, each in a directory of its own: `BUSTER_SWEEP_DRIVER=buster-opt`, and `BUSTER_SWEEP_DRIVER=buster-cxx`,
  22 s, without `BUSTER_SWEEP_CORPORA`. `predefs.h` needs both C drivers' sweeps, and `opt/` and `cxx/` only
  their own driver's.
- **What `buster-opt` generates:** each change of `buster-opt` also needs speedtest1, radbin and Lua compiled to the same objects by both
  builds, or else timed. The guide says how (docs/commands/wavefront-timing.md, "Which programs").
- **`report` exits 3 while it waits** for the lock or runs. Check back in a few minutes; don't poll in a loop.
- **0, within 1%:** put the table in the pull request's body.
- **1, over 1%:** it was already timed twice. Profile for one place to fix. Only then ask David for an exception, for this
  pull request alone, with the table and the cause.
- **A new head** needs a new sweep only if its change can move the compiler's code. Have a fix reviewed first.

Put `results/raw/`, `results/machine`, `manifest` and the whole report in one directory of a buster-performance record, and remove the directory that `send` named from
benchpress.
