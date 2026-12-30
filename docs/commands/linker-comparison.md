# Linker comparison

`wf_bench --linker` times a change to `buster-ld` against its merge base on the 9700X, for the 1% gate. It is for the
linker what [`--sweep`](wavefront-timing.md) is for the compiler: one command builds, sends and reports, and nobody
scripts it again. It runs [once, after the review](wavefront-timing.md#when).

Run commands from the repository root. Follow the [shared agent rules](../../AGENTS.md), including the 9700X's lock.
[Command index](README.md).

## Use

```sh
clang -O2 src/buster/tools/dev/bench.c -o build/wf_bench -lm
build/wf_bench --linker build build/linker-6269 /tmp/wf-inputs   # inputs: fetch-pinned wavefront /tmp/wf-inputs
build/wf_bench --linker send build/linker-6269 claude-6269 "Linker: base modules (#6269)" https://github.com/buster14a/buster/issues/6269
build/wf_bench --linker report build/linker-6269                 # 0 all within the limits, 1 not, 3 not finished
```

- **`build DIR INPUTS [REV]`** builds `buster-ld` of `REV` (`HEAD`) and of its merge base with `origin/main`, each at
  four places, and collects the sources of the inputs. It takes a minute.
- **`send DIR OWNER TITLE LINK`** copies all that to the 9700X, checks it there and starts the timing. That takes the
  lock for one hold after another, each under two minutes, at its turn in [the line](wavefront-timing.md#line) that it
  shares with the compiler's sweeps.
- **`report DIR`** fetches the samples and prints the tables, ready for the pull request. It does so with the `wf_bench` that
  timed them, `DIR/wf_bench`, since the form of the samples, the looks and the interval can change with this command. The
  manifest has that one's hash. If it isn't there any more, nothing is reported, and `qualify` judges only what its own
  `wf_bench` has timed.
- **`qualify equal DIR...`** and **`qualify delayed DIR...`** say what comparisons show whose difference is known, a line for
  each row. They are for a change to this command itself. Two equal builds have to lie within the row's limit on *both* sides: one that
  reads 4% faster is as wrong as one that reads 4% slower. A file `equal` in the directory lets their rows go on until they
  do. A delay of more than 1% is found, or not found, or missed, which is the one that fails.
- **`outputs BUILT DIR`** times nothing: it links the ten inputs with two revisions' programs, as `same-code` has built them,
  and compares the files. Each is linked by `buster-ld`, by a `buster-ldc` that has only the daemon, and by one that has none
  and starts `buster-ld`. The inputs are made here from `DIR`'s sources, which takes a few minutes the first time. At the end
  its daemons are ended, and the client that has nothing else has to fail. If it doesn't, the evidence is void.
- **No setting of yours reaches a linker:** each one, timed or not, gets the environment without any `BUSTER_` variable. With
  `BUSTER_LD_SOCKET` set, even a plain `buster-ld` would ask that daemon.
- **`BUSTER_LINKER_ONLY`** names what `build` prepares: inputs for their two links (`hello_pie,raddbg`), `daemon` for all
  relinks, or single rows (`hello_pie-one`, `letter-synth_o`), each once. Any other name ends the command.
  **`BUSTER_LINKER_BASE`** is another base.
- **`BUSTER_LINKER_SPIN`** plants a delay in the head, to see what the comparison makes of it: `6000` for that many
  nanoseconds at the end of each link, or `daemon:6000` in the daemon, in front of each answer.

## What it times

**Whole links** of ten inputs, on the default lanes and on one lane pinned to CPU 2:

| Input | What it is |
| --- | --- |
| `hello_pie`, `hello_static` | The smallest program |
| `sqlite_o`, `sqlite_g` | SQLite and its shell, `-O2`, without and with `-g` |
| `raddbg` | The RAD Debugger's one unit, `-O0 -g`, with its shared libraries |
| `synth_o`, `synth_g` | 512 generated C units of 200 functions |
| `synthcpp_o`, `synthcpp_g` | 128 generated C++ units over 64 templates |
| `buster_self` | Buster's own 45 objects at `fe606dc70`, static, with `-g` |

**Relinks through the daemon** after an edit of one object of `synth_o`, `buster_self` and `synthcpp_g`: a function's
byte, an unwind record, a letter of a string of its own, a letter of a string that another object has, a byte of a
constant, and a string that grows, with `--incremental`: 15 rows, since not every input has each. An edit goes there and
back again. For both directions the report says whether the daemon patched the output or linked it in full, and whether the
result is a fresh link's, byte for byte.

**A string that grows is also looked up in the output.** No run of these programs has to read it, so a stale one wouldn't show
by running them. The tool follows the edited object's references to it into the linked program, which has to have the new
text there, and the old one after the edit back. If a daemon patches such a string into the room that `--incremental`
leaves, only that is checked, and the report says so. What wasn't checked is a fault.

**Leave the relinks out only if the change can't touch them.** The report then says that they weren't timed, and the pull
request has to say why. A change to the daemon, to patching, the writer, memory or threads may not leave them out.

The 9700X's clang compiles the inputs in the first holds, for its C library. They stay in
`~/buster-fast-bench/linker-inputs` for later comparisons, about 2 GB for each version of the sources, the commands,
clang or glibc. Old ones can be deleted.

## How it times

**A round has both builds twice:** main, the head, and both again. For a link each is there at four places of its code. The
round's ratio is that of the geometric means, and a build's second run is its control. For a relink a round starts four
fresh daemons, two of each build. A daemon's time is the middle of its fifteen relinks' where it patches the output, and of
its five where it links in full.

**Rounds that share files are a block.** Ten rounds of a quick link run from the same copies of the executables. A slow
link (`synth_*`, `synthcpp_*` and `buster_self`) has fresh ones in every round. In four rounds of a relink each daemon has
each of the four sets of files once. What a block shares can favour a build in all of its rounds.

**A row is timed for 5 s in a hold.** It has five holds at least and twenty at most, and stops at the first
[look](#reading-the-report) that decides it. A whole comparison takes about 22 minutes of timing, in about 14 holds of
the lock.

**The 18 rows that scatter most have a limit of 2% each, and 1% together:** six links on the default lanes and twelve relinks, by the
list `linker_noisy`. To show that each of them is within 1% took more than half of the time.

The inputs are those of [the last linker record][record]. Earlier comparisons and earlier versions of this command went
wrong in thirteen ways, and it is built around them:

| What went wrong | What it does |
| --- | --- |
| One place of the code read up to 3.8% ([#5955](https://github.com/buster14a/buster/issues/5955)) | It links each build at four 16-byte places in the 64-byte line, of its code and of its constants |
| Main ran twice in a round and the head once. A build that runs twice is faster, so the smallest program read [1.3% slower than it was][sampling] ([#6385](https://github.com/buster14a/buster/pull/6385)). Two equal builds don't show that | Both run twice |
| An output file of its own favours a build by up to 6% ([#5841](https://github.com/buster14a/buster/issues/5841)) | The files are dealt by the order of the round, which is new each time |
| Two copies of one executable read up to 1.5% apart ([#5789](https://github.com/buster14a/buster/issues/5789)) | Fresh copies, which trade places in memory, every ten rounds or in each one |
| The waiting harness shared a CPU with a link on one lane ([#5897](https://github.com/buster14a/buster/issues/5897)) | It waits on another core |
| Two holds of one row were 5% apart | Each row has five holds at least, and the table shows each |
| A daemon has a speed of its own for as long as it lives, and 80 relinks of four daemons counted as 80 samples ([#6385](https://github.com/buster14a/buster/pull/6385)) | A daemon is one sample, and lives for one round |
| Before a link the harness slept for 4 or 8 ms. That was nine tenths of a quick row's time, and made one [scatter three times as much][faster] | It doesn't sleep. So its links are faster than in reports from before 2026-12-29 |
| Before a relink the harness slept. The idle cores' clock then made the daemons of one build [scatter by 16%][sampling] | It keeps asking the daemon whether it's there |
| Each daemon had its own object and output for a whole hold. That favoured one of two equal builds by [up to 4%][sampling], and the interval didn't show it | Each round deals the four sets of files anew, and in four rounds each daemon has each set once |
| Ten rounds with the same copies counted as ten samples, though they can depend on each other | One interval counts blocks and not rounds |
| With the same time for every row two equal builds passed all 35 of them in only [one of ten comparisons][sampling]: too many stayed undecided | The rows that scatter most got three times as much, and now have a limit of 2% each and 1% together |
| One of two equal builds read [1.3% and 1.6% faster][sampling] in two holds, and no number of rounds in a hold shows that | One interval counts holds. The row's spans all three |

**Only whole samples count.** The last line of a cell's samples is its receipt. It names the comparison, what was linked
and the count of the rounds, and each of them has to be there once, for every build at every place, or for each daemon.
A daemon that didn't have each set of files once in every four rounds isn't whole either, and neither are samples with a line or
a number that the harness doesn't write. Anything else is timed again, and a comparison without it isn't finished.

- **What is linked** is hashed in each hold: the objects, the link lines, the system's objects in them, and the C and
  C++ libraries. If that changes after the first hold that times, the comparison ends and has to start over.
- **The sources** are checked against their hashes before an input is made of them.
- **The CPUs** are checked too. A hold that may not use all of the machine, or that can't take CPU 2, times nothing.

**The places have to differ in fact.** `build` ends if one of the linker's hot functions
(`src/buster/tools/dev/hot_functions.h`) has the same place in its line in two of the four. By hand, for any linked
executables of `buster-ld`:

```sh
build/wf_bench --check-placements --linker --line-places 4 P0 P1 P2 P3
```

The first padding in front of the code moved only the functions of the start order. That order ends with functions of
the C library that are aligned to 64 bytes, and everything behind them stayed where it was. So there is a second padding
behind them.

## Reading the report

- **A row is within its limit** if the upper end of its interval is at most that, and *over* it if the lower end isn't. The limit is 1.01, and 1.02
  for a noisy row. The table has it for each.
- **The noisy rows together** have one more line. It has the geometric mean of their ratios, which has to be within 1% in the same way. If one
  of them lacks a number in one of the first five passes, the mean is undecided. A comparison of fewer than eight noisy rows has none.
- **A part is no comparison.** With `BUSTER_LINKER_ONLY` the report says how many of the 35 rows it has, and that it says nothing for a pull
  request. The receipt of a change that only moves code needs all 35 and the mean, which is evidence only if all 18 are in it.
- **Each comparison keeps the rule that it was timed by,** since only its own `wf_bench` reports it. One that was sent before the noisy rows had a
  limit of their own has 1% for every row, and neither the column nor the line. A receipt with such a report is refused, because the mean
  is missing.
  Any other row is *open*, and so is one with fewer than eight blocks.
- **It's looked at up to six times:** after 5, 8, 11, 14, 17 and 20 holds, until a look decides it. One that is open after
  twenty is *undecided*.
- **Undecided is no pass.** The command then fails and names the rows. More exactness, a smaller change or the owner's
  decision about that pull request can settle it, not another run of the same.
- **Links and relinks have the same limit,** and the report has a verdict for each of the two.
- **Main again / main** and **head again / head** are each build against itself. If one isn't level, the row is open whatever
  the head reads: then the machine wasn't quiet enough to say anything.
- **Output** says whether both builds wrote the same file. If they didn't, the programs are run, and a program that then
  behaves differently is a wrong one. One hold that says so is enough.
- **Path** says what the daemons did for the edit there, and for the one back where that differs. **The row is at fault** if not
  all daemons of both builds did the same in each direction: then the times are of different work, even if both builds patched
  equally often. It is at fault too if a result isn't a fresh link's or wasn't checked, or if no object in the input is treated
  as the edit wants it. More holds don't change that.
- **The first that applies counts:** a fault, then a control that isn't level or too few blocks, and only then the head's
  interval.

## How exact it is

A row's number is the mean of its rounds' ratios without the lowest and the highest fifth. Its interval spans three. One has
each round as a sample and one each block, both by their winsorized variance, and one has each hold, by Student's t. Mostly
the last one is the widest, since a row has few holds.

- **Each interval stands around its own middle,** and the row's goes from the lowest of the three ends to the highest. A hold
  counts once however many rounds it had, so the holds' middle needn't be the rounds'.
- **A round's ratio has two runs of each build.** Any of the four could have traded places, so two equal builds read 0 also
  where the times have a long tail.
- **Each interval is a fifth wider than its 95% for a single look,** since a row that is open gets more of them, and each is
  another chance for a slower build to pass. How often a row passes with all its looks is a number of its own, and the only one
  that says how safe a verdict is.

**What a single row says,** on average over the 17 rows with a limit of 1% and over the 18 noisy ones with 2%: 2,500 comparisons for
each, drawn from the samples of [three real ones][faster] on December 28 and 29, 2026.

| The head is slower by | A row with 1%: passes | *over* | A noisy row: passes | *over* |
| ---: | ---: | ---: | ---: | ---: |
| nothing | 99.98% | 0% | 99.9% | 0% |
| 1% | 1.5% | 1% | 87% | 0% |
| 1.5% | 0% | 97% | 37% | 0% |
| 2% | 0% | 99.9% | 0.9% | 0.9% |
| 3% | 0% | 100% | 0% | 87% |

**What the noisy rows say together,** if all of them are slower by the same:

| The head is slower by | Their mean is within 1% | *Over* 1% |
| ---: | ---: | ---: |
| nothing | 100% | 0% |
| 0.5% | 68% | 0% |
| 0.75% | 6% | 0% |
| 1% | 0% | 0% |
| 1.5% | 0% | 67% |

- **What the 2% let through:** a slowdown of 1% to 2% in some of the noisy rows, and in no other. In all of them the mean refuses 1%, and in
  half of them it lets 1% pass in two of three cases. What also slows a link on one lane is found there as before. The owner chose
  that on December 29, 2026, for half of the machine's time: with 1% for every row a comparison took 41 minutes in about 27 holds.
- **The worst row** of the 17 passes a head that is 1% slower in 5%. It's `synth_o-one`.
- **An undecided row is no pass,** but it doesn't say that the head is slower either.
- **Two equal builds pass everything** in about 98%, if the rows are independent. The mean of [the one real comparison][faster] of such builds
  is 0.9986 [0.9966, 1.0005].
- **The draws take each row's holds by themselves.** So they don't have what a hold of the lock does to all rows in it. The mean's interval does: it
  also takes each of the first five passes over the rows for a sample. In the real comparison of equal builds each pass had four holds of its own, and
  rows of one hold had [no more in common][noisy] than rows of different ones. Some holds end one pass and begin the next. In made-up
  comparisons a head that is 1% slower then passes in 1.3% to 1.5%, as if none did.
- **Most rows had only five holds to draw from.** Tried on made-up samples with known answers, such draws gave the 1% column up to 0.7
  points too low, and the others a bit too pessimistic.
- **No calculation says how wide the interval has to be.** The fifth was chosen with such draws.
- **An interval in the table is one row's.** All rows seldom have the truth at once, so a single row that reads 0.995
  [0.991, 0.999] is no finding. The gate asks each row one question: whether it is at most 1% slower.

## Limits

- **One machine and one clang.** The inputs are compiled there, so an update of the 9700X's clang or glibc makes new
  ones, and times from before it can't be compared.
- **No other linkers.** `benchmark-link` and `benchmark-foreign --linkers` compare with those
  ([guide](link-benchmark.md)).

[noisy]: https://github.com/buster14a/buster-performance/tree/main/docs/measurements/linker-comparison-noisy-2026-12-29
[faster]: https://github.com/buster14a/buster-performance/tree/main/docs/measurements/linker-comparison-faster-2026-12-28
[sampling]: https://github.com/buster14a/buster-performance/tree/main/docs/measurements/linker-sampling-6269-2026-12-25
[record]: https://github.com/buster14a/buster-performance/tree/main/docs/measurements/linker-merge-default-5841-2026-12-23
