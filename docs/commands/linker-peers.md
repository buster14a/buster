# buster-ld beside other linkers

`wf_bench --linker peers` times `buster-ld` beside other linkers on the links of
[mold's benchmark suite](https://github.com/rui314/mold#benchmark)
([#6363](https://github.com/buster14a/buster/issues/6363), [design](../linker-suite.md)). A change to `buster-ld` is
timed against its base by [`wf_bench --linker`](linker-comparison.md) instead.

Run commands from the repository root. Follow the [shared agent rules](../../AGENTS.md), including the 9700X's lock.
[Command index](README.md).

## Use

On the machine that times, with the links that [`fetch-suite`](fetch-suite.md) unpacked, in a directory with a file
`peers.conf` and a copy of `tools/wavefront/contain.sh`:

```text
suite /home/david/buster-fast-bench/6363-claude/suite
room /dev/shm/peers tmpfs
checker /home/david/linkers/check-linked check /home/david/linked
peer buster /home/david/linkers/buster-ld
peer mold /home/david/linkers/mold
peer wild /home/david/linkers/wild
peer lld /home/david/linkers/ld.lld
peer bald /home/david/linkers/bald --no-incremental --cache=0
peer auld /home/david/linkers/auld
link clang-release d 6 both
link clang-release pf 6 both
link tensorflow-debug d 6 fresh
```

```sh
clang -O2 tools/wavefront/wf_bench.c -o build/wf_bench -lm
build/wf_bench --linker peers validate DIR   # takes the lock, one hold after another, until every output is checked
build/wf_bench --linker peers run DIR        # the same, until every turn is timed
build/wf_bench --linker peers stages DIR     # the first linker's stages, by its --time, five links of each
build/wf_bench --linker peers report DIR     # the tables: 0 finished, 3 not yet
```

- **`peer NAME PATH [OPTION...]`** is a linker. The first one is what the others are compared with. All get the same
  command, `@rsp -o OUTPUT`, in the link's folder and with the same small environment, then their own options.
- **`link NAME MODES ROUNDS both|fresh`** is a link of the suite. `d` is the default number of lanes, `p` one lane pinned
  to CPU 2, and `f` one lane on any CPU. `both` links twice in a turn, first with no output there and then over the first
  link's, and `fresh` only once. TensorFlow debug is `fresh` on tmpfs, as 64 GB don't hold two of its outputs.
- **`room FOLDER TYPE`** is where the outputs go. A hold ends if the folder isn't on a file system of that type, and an
  output has to be on the same one.
- **`disk NAME GIGABYTES`** limits what is written to a disk of `/sys/block` during all holds together, by anyone. A turn
  starts only if both of its outputs and 50 GB more still fit.
- **`memory GIBIBYTES`** is what the machine has to keep, 4 without it. A link that leaves less is stopped.
- **`run`, `validate` and `stages`** go on where they were stopped.
- **`stages`** links with `--time` on the default lanes, for the links that have the mode `d`. Its times aren't in the other
  tables, as a report costs a little time itself.

## Which outputs rank

**`validate` makes each output as `run` does:** the same command, name, options, environment and lanes, once with no output
there and once over it. It gives each to `checker COMMAND`, which gets the link's folder, the output, and the linker with its
options, and ends with 0 if the output is right. For mold's suite that is `check-linked` in `tools/ci`. What it said is a line in `raw/receipts`, with the output's hash.

**`run` hashes every output,** after the link's time. A linker ranks in a row only if each of its outputs there has a receipt
for the same bytes, linker, libraries, options, inputs, lanes, state and file system. The others are shown, with what is
missing: a wrong output, one that wasn't checked, or other bytes than those that were.

**Samples count only for what made them.** Each carries a hash over every linker's executable, the shared libraries it loads
and its options, all of the link's inputs, the file system and `wf_bench` itself. Before each turn the files are looked at
again. If one of them has changed, the link starts over.

## How it times

- **Two times for each link:** until the process that was started ends, when its caller goes on, and until the last process
  is gone that it left behind. The first one ranks, as in the records of
  [#5841](https://github.com/buster14a/buster/issues/5841). If the second gives another winner, the table says so.
- **Nothing runs beside a link.** The tool adopts the processes that a linker leaves behind, waits for them, and then until
  the CPUs are quiet. On a file system on a disk it also waits until the last turn's data is written or gone.
- **Inputs are in memory.** They are read before the first link of a hold that needs them. The kernel counts what each
  process reads from storage, and a link that read anything is timed again. After three such tries the row says that its
  inputs don't stay in memory.
- **A round** has each linker once, in an order of its own, and all write the same path.
- **A row** is the median over its rounds of the ratio to the first linker in the same round, with the smallest and largest,
  and each hold's median beside them. For six independent rounds the smallest and largest hold the true median in 97 of
  100 cases, if you look once. Fewer rounds are only a range, and the table says so.
- **The fastest** is named only if every other linker that ranks took longer than it in each of at least six rounds.
  Otherwise the table names those that can't be told apart.

## A hold's end

A hold may take two minutes with all that it does, 15 s of them for the lock's script, which lets the machine settle. It
links and reads inputs for 95 s at most, and then only cleans up.

- **A link that is still running then** is stopped, with every process that came of it. If it was the hold's first, it gets
  one more hold for itself, and is listed as not run if it doesn't fit there either. If only the second link of a turn
  doesn't fit, the first one's times stand alone.
- **`contain.sh`** gives the hold a control group of its own and 100 s. It returns once the kernel says that the group is
  empty, whatever session or user the processes have. Only then does the lock go. It needs a systemd of the user's.
