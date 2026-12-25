# Linker comparison

`wf_bench --linker` times a change to `buster-ld` against its merge base on the 9700X, for the 1% gate. It is for the
linker what [`--sweep`](wavefront-timing.md) is for the compiler: one command builds, sends and reports, and nobody
scripts it again.

Run commands from the repository root. Follow the [shared agent rules](../../AGENTS.md), including the 9700X's lock.
[Command index](README.md).

## Use

```sh
clang -O2 tools/wavefront/wf_bench.c -o build/wf_bench -lm
build/wf_bench --linker build build/linker-6269 /tmp/wf-inputs   # inputs: fetch-pinned wavefront /tmp/wf-inputs
build/wf_bench --linker send build/linker-6269 claude-6269 "Linker: base modules (#6269)" https://github.com/buster14a/buster/issues/6269
build/wf_bench --linker report build/linker-6269                 # 0 every row within 1%, 1 not, 3 not finished
```

- **`build DIR INPUTS [REV]`** builds `buster-ld` of `REV` (`HEAD`) and of its merge base with `origin/main`, each at
  four places, and collects the sources of the inputs. It takes a minute.
- **`send DIR OWNER TITLE LINK`** copies all that to the 9700X, checks it there and starts the timing. That takes the
  lock for one hold after another, each under two minutes, with a pause between them.
- **`report DIR`** fetches the samples and prints the tables, ready for the pull request.
- **`BUSTER_LINKER_ONLY`** names what `build` prepares: inputs for their two links (`hello_pie,raddbg`), `daemon` for all
  relinks, or single rows (`hello_pie-one`, `letter-synth_o`). **`BUSTER_LINKER_BASE`** is another base.
- **`BUSTER_LINKER_SPIN`** plants a delay in the head, to see what the comparison makes of it: `6000` for that many
  nanoseconds at the start of each link, or `daemon:6000` in the daemon, for each request.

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
constant, and a string that grows, with `--incremental`. An edit goes there and back again. For both directions the report
says whether the daemon patched the output or linked it in full, and whether the result is a fresh link's, byte for byte.

**Leave the relinks out only if the change can't touch them.** The report then says that they weren't timed, and the pull
request has to say why. A change to the daemon, to patching, the writer, memory or threads may not leave them out.

The 9700X's clang compiles the inputs in the first holds, for its C library. They stay in
`~/buster-fast-bench/linker-inputs` for later comparisons, about 2 GB for each version of the sources, the commands,
clang or glibc. Old ones can be deleted.

## How it times

**A round has both builds twice:** main, the head, and both again. For a link each is there at four places of its code. The
round's ratio is that of the geometric means, and a build's second run is its control. For a relink a round starts four
fresh daemons, two of each build, and a daemon's time is the middle of its five relinks'.

The inputs are those of [the last linker record][record]. The comparisons before this command went wrong in eight ways, and
it is built around them:

| What went wrong | What it does |
| --- | --- |
| One place of the code read up to 3.8% ([#5955](https://github.com/buster14a/buster/issues/5955)) | It links each build at four 16-byte places in the 64-byte line, of its code and of its constants |
| Main ran twice in a round and the head once. A build that runs twice is faster, so the smallest program read [1.3% slower than it was][sampling] ([#6385](https://github.com/buster14a/buster/pull/6385)). Two equal builds don't show that | Both run twice |
| An output file of its own favours a build by up to 6% ([#5841](https://github.com/buster14a/buster/issues/5841)) | The files are dealt by the order of the round, which is new each time |
| Two copies of one executable read up to 1.5% apart ([#5789](https://github.com/buster14a/buster/issues/5789)) | Every ten rounds run from fresh copies, which trade places in memory |
| The waiting harness shared a CPU with a link on one lane ([#5897](https://github.com/buster14a/buster/issues/5897)) | It waits on another core |
| Two holds of one row were 5% apart | Each row has two holds at least, and the table shows each |
| A daemon has a speed of its own for as long as it lives, and 80 relinks of four daemons counted as 80 samples ([#6385](https://github.com/buster14a/buster/pull/6385)) | A daemon is one sample, and lives for one round |
| Before a relink the harness slept. The idle cores' clock then made two daemons of one build [differ by 16%][sampling] | It keeps asking the daemon whether it's there |

**Only whole samples count.** The last line of a cell's samples is its receipt. It names the comparison, what was linked
and the count of the rounds, and each of them has to be there once, for every build at every place, or for each daemon.
Anything else is timed again, and a comparison without it isn't finished.

- **What is linked** is hashed in each hold: the objects, the link lines, the system's objects in them, and the C and
  C++ libraries. If that changes after the first hold that times, the comparison ends and has to start over.
- **The sources** are checked against their hashes before an input is made of them.
- **The CPUs** are checked too. A hold that may not use all of the machine, or that can't take CPU 2, times nothing.

**The places have to differ in fact.** `build` ends if one of the linker's hot functions
(`tools/wavefront/wf_hot_functions.h`) has the same place in its line in two of the four. By hand, for any linked
executables of `buster-ld`:

```sh
build/wf_bench --check-placements --linker --line-places 4 P0 P1 P2 P3
```

The first padding in front of the code moved only the functions of the start order. That order ends with functions of
the C library that are aligned to 64 bytes, and everything behind them stayed where it was. So there is a second padding
behind them.

## Reading the report

- **A row is within 1%** if the upper end of its 95% interval is at most 1.01, and *over* it if the lower end isn't.
  Any other row is *open*. It gets up to six more holds. One that is open after eight is *undecided*.
- **Undecided is no pass.** The command then fails and names the rows. More exactness, a smaller change or the owner's
  decision about that pull request can settle it, not another run of the same.
- **Links and relinks have the same limit,** and the report has a verdict for each of the two.
- **Main again / main** and **head again / head** are each build against itself. If one isn't level, the row is open whatever
  the head reads: then the machine wasn't quiet enough to say anything.
- **Output** says whether both builds wrote the same file. If they didn't, the programs are run, and a program that then
  behaves differently is a wrong one. One hold that says so is enough.
- **Path** says what the daemons did for the edit there, and for the one back where that differs. **The row is at fault** if not
  all daemons of both builds did the same in each direction: then the times are of different work, even if both builds patched
  equally often. It is at fault too if a result isn't a fresh link's, or if no object in the input is treated as the edit wants
  it. More holds don't change that.

## How exact it is

A row's number is the mean of its rounds without the lowest and the highest fifth, and its 95% interval comes from their
winsorized variance. **The head is compared with each of main's two runs in a round,** and its number is the mean of
both. Its ratio to main's mean would be unfair: link times have a long tail, of which one run has more than the mean of
two. In some rows two equal builds then read 0.3% apart.

[Two equal builds][equal] on all ten inputs say how far a row can be trusted:

| | Default lanes | One lane |
| --- | --- | --- |
| Half the width of a row's interval | 0.4% to 0.7% | 0.1% to 0.5% |
| Swing from hold to hold | 0.45% | 0.09% |
| Error inside one hold | 0.44% | 0.20% |

**Holds can be pooled,** since they swing no more than the rounds inside one explain. So the samples of that comparison
also tell how often a change passes. Each line is 4,000 comparisons drawn from them, in which both builds are equal but
for what the line says, and each is judged hold by hold as the tool does it:

| Slower by | One row alone is slower: the gate passes | All 20 rows are slower: the gate passes |
| ---: | --- | ---: |
| 0 | in 99.7% | in 99.7% |
| 0.5% | in 77% to 99.7%, by the row, on average 96% | in 45% |
| 0.75% | in 35% to 99.7%, on average 75% | in 0.1% |
| 1% | in 7% to 9% | never |
| 1.25% | in 1.2% at most | never |
| 1.5% | in 0.1% at most | never |
| 2% | never | never |

- **A row that is 1% slower among 19 equal ones** gets through in 7% to 9%, not in the 2.5% that one look at a 95%
  interval would give. A row is looked at after each hold from the second to the eighth, and the first look that is good
  enough ends it.
- **An interval in the table is one row's.** When a row is decided, it has the truth in 94% to 96% of the cases. All 20
  have it at once in 38%. So a single row that reads 0.995 [0.991, 0.999] is no finding. The gate asks each row one
  question, whether it is at most 1% slower, and equal builds were never called slower.
- **The relinks are less exact.** A patched one takes 0.3 ms, and one daemon stands for each build at each place, so
  their intervals reach up to 15% to either side.

## Limits

- **One machine and one clang.** The inputs are compiled there, so an update of the 9700X's clang or glibc makes new
  ones, and times from before it can't be compared.
- **No other linkers.** `benchmark-link` and `benchmark-foreign --linkers` compare with those
  ([guide](link-benchmark.md)).

[equal]: https://github.com/buster14a/buster-performance/tree/main/docs/measurements/linker-comparison-equal-builds-6269-2026-12-24
[sampling]: https://github.com/buster14a/buster-performance/tree/main/docs/measurements/linker-sampling-6269-2026-12-25
[record]: https://github.com/buster14a/buster-performance/tree/main/docs/measurements/linker-merge-default-5841-2026-12-23
