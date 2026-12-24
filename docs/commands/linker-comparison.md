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
build/wf_bench --linker report build/linker-6269                 # 0 within 1%, 1 not, 3 not finished
```

- **`build DIR INPUTS [REV]`** builds `buster-ld` of `REV` (`HEAD`) and of its merge base with `origin/main`, each at
  four places, and collects the sources of the inputs. It takes a minute.
- **`send DIR OWNER TITLE LINK`** copies all that to the 9700X, checks it there and starts the timing. That takes the
  lock for one hold after another, each under two minutes, with a pause between them.
- **`report DIR`** fetches the samples and prints the tables, ready for the pull request.
- **`BUSTER_LINKER_ONLY`** names some of the inputs for `build`, and `daemon` for the relinks. **`BUSTER_LINKER_BASE`**
  is another base.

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
constant, and a string that grows, with `--incremental`. For each it also says whether the daemon patched the output or
linked it in full, and whether the result is a fresh link's, byte for byte.

The 9700X's clang compiles the inputs in the first holds, for its C library. They stay in
`~/buster-fast-bench/linker-inputs` for later comparisons, about 2 GB for each version of the sources, the commands,
clang or glibc. Old ones can be deleted.

## How it times

The inputs and the method are those of [the last linker record][record] and the ones before it. Those went wrong in five
ways, and the command is built around them:

| What went wrong | What it does |
| --- | --- |
| One place of the code read up to 3.8% ([#5955](https://github.com/buster14a/buster/issues/5955)) | It links each build at four 16-byte places in the 64-byte line, of its code and of its constants. A round's ratio is that of their geometric means, the head's to both of main's runs |
| An output file of its own favours a build by up to 6% ([#5841](https://github.com/buster14a/buster/issues/5841)) | The files are dealt by the order of the round, which is new each time |
| Two copies of one executable read up to 1.5% apart ([#5789](https://github.com/buster14a/buster/issues/5789)) | Every ten rounds run from fresh copies, which trade places in memory. *Main again* is copies of main's executables |
| The waiting harness shared a CPU with a link on one lane ([#5897](https://github.com/buster14a/buster/issues/5897)) | It waits on another core |
| Two holds of one row were 5% apart | Each row has two holds at least, and the table shows each |

**Only whole samples count.** The last line of a cell's samples is its receipt. It names the comparison, what was linked
and the count of the rounds, and each of them has to be there once, for every build at every place. For the relinks it
is every edit of every input. Anything else is timed again, and a comparison without it isn't finished.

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
  Any other row is *open*. It gets up to six more holds, and one that is still open then counts against the change.
- **A row whose *main again* isn't level with main is open too,** whatever the head reads: then the machine wasn't quiet
  enough to say anything.
- **Output** says whether both builds wrote the same file. If they didn't, the programs are run, and a program that then
  behaves differently is a wrong one. One hold that says so is enough.
- **An edit counts against the change** if its path is another one than main's, if its result isn't a fresh link's, if a
  hold found no object for it that should be there, or if its lower end is above 1.01 and above what main has against
  itself. The times of patched edits vary by several percent, so a small loss there needs a look at `--time`.

## How exact it is

A row's number is the mean of its rounds without the lowest and the highest fifth, and its 95% interval comes from their
winsorized variance. [Two equal builds][equal] on all ten inputs say how far that can be trusted:

| | Default lanes | One lane |
| --- | --- | --- |
| Half the width of a row's interval | 0.4% to 0.7% | 0.1% to 0.5% |
| Swing from hold to hold | 0.47% | 0.08% |
| Error inside one hold | 0.45% | 0.20% |

**Holds can be pooled,** since they swing no more than the rounds inside one explain. So the samples of that comparison
also tell, drawn anew 400 times for each line, how often a change passes:

| Every row is slower by | A row passes | All 20 rows pass |
| --- | --- | --- |
| 0 | Always | Always |
| 0.5% | In 48% to 100% | In 33% |
| 1% | In 0% to 88% | Never |
| 1.5% | In 0% to 15% | Never |
| 2% | Never | Never |

- **A change that slows one input alone** is sure to be found from 2% on. At 1% it is at the gate's limit, and the noisy
  rows let it pass more often than not.
- **The relinks are less exact.** A patched one takes 0.3 ms, and one daemon stands for each build at each place, so
  their intervals reach up to 15% to either side.

## Limits

- **One machine and one clang.** The inputs are compiled there, so an update of the 9700X's clang or glibc makes new
  ones, and times from before it can't be compared.
- **No other linkers.** `benchmark-link` and `benchmark-foreign --linkers` compare with those
  ([guide](link-benchmark.md)).

[equal]: https://github.com/buster14a/buster-performance/tree/main/docs/measurements/linker-comparison-equal-builds-6269-2026-12-24
[record]: https://github.com/buster14a/buster-performance/tree/main/docs/measurements/linker-merge-default-5841-2026-12-23
