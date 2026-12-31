# link-benchmark

Run commands and resolve source paths from the repository root. Follow the
[shared agent rules](../../AGENTS.md), including the 9700X lock and `cores`
requirements. [Command index](README.md).

## Module overview

- `src/buster/tools/dev/link_benchmark.c` provides `benchmark-link`, the whole
  link (step 5's last part): generated programs that call libc linked, from
  the objects clang assembles of them (`link_program.c`), by `buster-ld` and by GNU ld, lld, mold and
  wild as the design's appendix links them, with the work each does. Its
  direct path's side (`--only direct`, `--cache`) went with the direct path
  (#5001).
  `floors_benchmark.c` provides `benchmark-floors`: what the machine and the
  kernel charge a linker (the design's "The floors"). The two take over the
  appendix's harness and floor programs.

For a change against its base, with the 1% gate, there is `wf_bench --linker`
([guide](linker-comparison.md)).

## Link benchmark

`./build/compiler benchmark-link [--functions LIST [--filler N]] [--seed N]
[--directory PATH] [--cpus LIST] [--linkers LIST] [--runs N]
[--kinds LIST] [--no-linker-fork] [--keep]` (about 121 s on the 9700X)
links generated programs that call libc, without `SIZE32` and `SIZE64`, as
dynamic PIEs, static executables, static PIEs and shared libraries (`--kinds`, a
list of `dynamic`, `static`, `static-pie` and `shared`, every kind by default),
by each linker, and reports medians:

- the programs: one worker and 2,000 workers (about hello world's and tcc's
  outputs), and one of synth's shape, 102,400 workers in 512 units with up to
  64 filler instructions each (44 MB); or with `--functions`, a program of
  each count of workers, of up to `--filler` (8) filler instructions each;
- the objects, each unit's as clang assembles its assembly (`link_program.c`): their
  files, bytes and records, untimed (the object writer's timed writes went with it in #5396);
- each linker of `--linkers` (`ld.bfd`, `ld.lld`, `mold`, `wild` and `link-foreign`) linking
  them with the appendix's command, the clang driver's with the matched
  options (its `-static` one for a static executable, with
  `--start-group -lgcc -lgcc_eh -lc --end-group`, and its `-static-pie` one
  for a static PIE: `-static -pie --no-dynamic-linker -z text`, `rcrt1.o`,
  `crtbeginS.o` and `crtendS.o`, with the same group), with its own threads
  and on one (pinned to the first of `--cpus`):
  the wall time from `posix_spawn` to the wait's return, over the output of
  the run before, the median of 41 runs after a warm-up with a 20 ms pause
  before each, or past 4 MB of output 11 runs after 200 ms, and GNU ld's 5
  after 500 ms (`--runs N` sets every count). Then one run more without
  forking, through the command itself as a helper (`--rusage`), whose rusage
  gives its page faults and peak resident set: a program spawned from the
  benchmark would have the benchmark's peak resident set as its own when that
  was higher, which Linux carries over at `exec`. The helper's own floor, a
  program that does nothing, is printed first;
- `link-foreign` (#86, #394), which is the `buster-ld` beside `build/compiler`,
  given the same command line, for every
  kind: by default for its threads (the lanes its objects pay for, #594),
  with `--lanes=8`, the most its default takes, and with `--lanes=1` for one,
  on every CPU as its threads run and pinned as one thread runs: a default
  link of one lane runs where the scheduler puts it, on the 9700X up to 60%
  slower than on CPU 2.

`--no-linker-fork` passes `--no-fork` to mold and wild for version probes,
warmups and timed runs. The supervised native campaign uses it so those
linkers finish teardown inside each observation. The recorded wall time
includes that teardown.

Every program written must run and print what its model predicts, but wild's
static executables and static PIEs of a program whose `.tbss` is more aligned
than its `.tdata`, whose TLS segment wild 0.10 starts at `.tdata`'s
alignment, off its own wherever the layout puts it there, so that glibc's
static startup faults: the benchmark doesn't run wild on such a program, and
says so. `--keep` leaves the directory.
Run it under the 9700X's lock without `taskset`: it pins its lanes and the
linkers' runs on one thread itself, and the linkers' other runs need every CPU.
`docs/object-writer-and-linker.md` ("The whole link") has the numbers. The
default 9700X job runs it with its lane on the job's first allowed CPU; like
the others, its measurements are informational. Most of it times other
programs on the machine, the same for every pull request: the job runs every
linker on the daily and dispatched runs and on pull requests that change
`link_benchmark.c`, `floors_benchmark.c` or their files in
`src/buster/unity/` (`c027`), and link-foreign alone
(`--linkers link-foreign,link-foreign-plain`, `c028`) on the other pull
requests whose changes reach the benchmark or the `buster-ld` that it starts.
`link-foreign-plain` is
link-foreign with `--no-merge-strings` and `--no-dedup-unwind`: by default it
merges, as the other linkers do.

**The rows `link-foreign` are `buster-ld`'s** since Mod 4a of
[#6269](https://github.com/buster14a/buster/issues/6269). Until then they were the command
`build/compiler link-foreign`, the same linker in another executable, and they keep
their names so that a history of them goes on. `buster-ld` is the program that
ships: static, and with its functions in the order that a link first calls them.
A link of hello world takes 0.508 instead of 0.515 ms on one of the 9700X's cores,
and that step in a history is no gain of the linker. The benchmark ignores
`BUSTER_LD_SOCKET`: a daemon there would do its links. It needs a Release build,
which makes `buster-ld`.

**`link-foreign` changed its meaning in
[#6108](https://github.com/buster14a/buster/pull/6108)**, which made merging the
default. To compare a log with one from before it, match the rows that do the
same work:

| Work | Before #6108 | From it on |
| --- | --- | --- |
| Without merging | `link-foreign` | `link-foreign-plain` |
| With merging | `link-foreign-merging` | `link-foreign` |

The step from one `link-foreign` to the other is the merging's cost, 0 to 13%,
and not a regression. No job compares these rows with an earlier run's: `c027`
and `c028` time the pull request's own binary, and no case records a move
([docs/ci.md](../ci.md), "Bisection on a move").
