# buster-ld beside other linkers

`wf_bench --linker peers` times `buster-ld` beside other linkers on the links of
[mold's benchmark suite](https://github.com/rui314/mold#benchmark)
([#6363](https://github.com/buster14a/buster/issues/6363), [design](../linker-suite.md)). A change to `buster-ld` is
timed against its base by [`wf_bench --linker`](linker-comparison.md) instead.

Run commands from the repository root. Follow the [shared agent rules](../../AGENTS.md), including the 9700X's lock.
[Command index](README.md).

## Use

On the machine that times, with the links that [`fetch-suite`](fetch-suite.md) unpacked, in a directory with a file
`peers.conf`:

```text
suite /home/david/buster-fast-bench/6363-claude/suite
room /dev/shm/peers
peer buster /home/david/linkers/buster-ld
peer mold /home/david/linkers/mold
peer wild /home/david/linkers/wild
peer lld /home/david/linkers/ld.lld
peer bald /home/david/linkers/bald --no-incremental --cache=0
peer auld /home/david/linkers/auld
link clang-release d 6 both buster,mold,lld
link clang-release pf 6 both buster,mold,lld
link chrome-debug-x86_64 d 6 both
```

```sh
clang -O2 tools/wavefront/wf_bench.c -o build/wf_bench -lm
build/wf_bench --linker peers run DIR      # takes the lock, one hold after another, until every turn is done
build/wf_bench --linker peers report DIR   # the tables: 0 finished, 3 not yet
```

- **`peer NAME PATH [OPTION...]`** is a linker. The first one is what the others are compared with. All get the same
  command, `@rsp -o OUTPUT`, in the link's folder and with the same small environment, then their own options.
- **`link NAME MODES ROUNDS both|fresh [PEER,...]`** is a link of the suite. `d` is the default number of lanes, `p` one
  lane pinned to CPU 2, and `f` one lane on any CPU. `both` links twice in a turn, first with no output there and then over
  the first link's, and `fresh` only once.
- **The peers named last** are those whose output of this link was checked, with `test-foreign-corpus --suite`, and that do
  what the line asks. Only they are ranked. The others are shown with that said.
- **`run`** goes on where a stopped one ended. A changed `peers.conf`, or a changed linker, starts over.

## How it times

- **Two times for each link:** until the process that was started ends, when its caller goes on, and until the last process
  is gone that it left behind. The first one ranks, as in the records of
  [#5841](https://github.com/buster14a/buster/issues/5841). A rank that the second one changes gets a mark.
- **Nothing runs beside a link.** The tool adopts the processes that a linker leaves behind, waits for them, and then until
  the CPUs are quiet.
- **Inputs are in memory.** They are read before the first link of a hold that needs them. The kernel counts what each
  process reads from storage, and a link that read anything is timed again. After three such tries the row says that its
  inputs don't stay in memory.
- **A round** has each linker once, in an order of its own, and all write the same path.
- **A row** is the median over its rounds of the ratio to the first linker in the same round, with the smallest and largest.
  For six independent rounds those two hold the true median in 97 of 100 cases, if you look once. Three rounds are only
  a range, and the table says so.
- **A hold** ends in time to stay under two minutes. A link that takes over 100 s is stopped and listed as not run.
