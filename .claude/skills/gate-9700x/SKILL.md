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
- **Which corpora:** `sqlite3,shell` by default, 42 s of the machine. Set
  `BUSTER_SWEEP_CORPORA=sqlite3,shell,lua33,musl1336,ctest220` when the change is in the lexer or preprocessor or is large, and
  add `raddbg,radbin,lnk` for big units. All eight take six minutes, in four holds: don't take them to be safe.
- **Both drivers:** if the change is in code that `buster-opt` also compiles, sweep again in another directory with
  `BUSTER_SWEEP_DRIVER=buster-opt`.
- **`report` exits 3 while it waits** for the lock or runs. Check back in a few minutes; don't poll in a loop.
- **0, within 1%:** put the table in the pull request's body.
- **1, over 1%:** it was already timed twice. Profile for one place to fix. Only then ask David for an exception, for this
  pull request alone, with the table and the cause.
- **A new head** needs a new sweep only if its change can move the compiler's code. Have a fix reviewed first.

Put `results/raw/`, `results/machine`, `manifest` and the whole report in one directory of a buster-performance record, and remove the directory that `send` named from
benchpress.
