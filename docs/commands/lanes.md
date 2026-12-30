# lanes

Run commands and resolve source paths from the repository root. Follow the
[shared agent rules](../../AGENTS.md), including the 9700X lock and `cores`
requirements. [Command index](README.md).

## Module overview

- `src/buster/lane.{h,c}` is the lane base layer that every phase of the
  linker runs on: groups of threads that run the same code, their barrier and
  broadcast, and `lane_range`. `arena.{h,c}` has the arenas below it, and
  `exit_helper.{h,c}` gives a process's memory back after its end. What only
  their own files and tests use stands in `NAME_internal.h`. Until Mod 4
  `arena_state.c` and `lane_state.c` have the variables that `main.c`'s units
  share ([modules](../modules.md#programs-that-are-still-one-file)).
- `tests/arena.c`, `tests/lane.c` and `tests/exit_helper.c` have their tests,
  and `lane_benchmark.c` provides `benchmark-lanes`.

## Lane tests

`./build/compiler test-lanes` runs the tests of these three modules, and those of
`build/compiler` itself (`tests/app/main.c`: the state that its units share, its
start page, and unwinding). It takes the names of tests, `--list`, `--seed N` and
`--rounds N`. A test that crashes costs that test alone, since they run in a
process of their own; `--here` keeps them in this one, for a debugger. `module-tests` builds each module's tests as a program of their own,
linked with nothing but what the module may use
([how](../modules.md#their-tests)):

```sh
clang -O2 -o build/module-tests src/buster/tools/ci/module-tests.c
mkdir -p build/modules-out
build/module-tests build/modules-out -- -march=native                      # all, or the names of some modules in front of --
build/module-tests build/modules-out lane -- -march=native -fsanitize=thread
```

`test-lanes` checks the lane base layer. The arena checks run
on the calling thread, and the collective checks run on groups of 1, 2, 3 and
8 lanes and compare what the lanes produce with a sequential reference:

- arenas: pushes at every power-of-two alignment up to 2 MB, invalid
  alignments, a push one byte past the capacity (it fails and leaves the arena
  as it was), sizes and counts whose arithmetic overflows, the page sizes
  asked for, read back from `/proc/self/smaps`, both where 2 MB or more of base
  pages are mapped `MAP_STACK` and where they are advised (#1444: an arena's,
  a busy host's and an arena of tables', the advice splitting the reservation
  and `MAP_STACK` not) and the kernel releases that decide which, a measuring arena's
  (`arena_measure`) random pushes, which must take what a reserved arena's do,
  and, in children of an unsanitized build, 2 TiB of tables, which must commit
  uncharged where commit charge isn't bounded, and commits refused under a
  small `RLIMIT_DATA`, which mustn't switch the thread to compact reservations
  (#1521, `docs/arena-memory.md`), and, under an `RLIMIT_AS` of 256 MiB past
  the child's mapping, a 64 GiB reservation that grows in its own slot past its
  share, its base fixed, through a copy that grew it first, refused past the
  limit as a reservation without changing, and its slot freed by its release
  (#1118), and, in a child with the limits fixed as a command has them,
  reservations taken together (#2873, `arena_reservation_map`): two next to
  each other in the stretch's upper half, zero-filled where they push and
  advised huge pages from their reservation; an arena of base pages and one
  of tables in the lower half; a small arena's release leaving it mapped and
  a large one's unmapping it, until 32 have been kept; a pool giving an arena
  back; an arena's base pages committed at once and then four times what is
  committed where commit isn't charged, 64 KB and within twice where it is;
  and a full half, compact reservations and limits that aren't fixed each
  leaving a reservation a mapping of its own; and, in a child, a pool's
  releases (#3070, `arena_pool_writable`): an arena's writable prefix its
  commit, its written pages freed and the arena taken again zero, a copy's
  commit past it found, its page freed and read zero again, and without
  `PROCMAP_QUERY` the whole mapping's pages freed; and, each case in a child
  of its own, warm arenas (#2850, `arena_reserve_warm`,
  [arena memory](../arena-memory.md#warm-arenas-2850)): in a file of a tmpfs
  (`/dev/shm`, or `$XDG_RUNTIME_DIR`; skipped with a line where neither can be
  written), the claimed file held and closed to others, a warm arena from a
  huge page's boundary and never untouched, the ordinary arenas a taken slot,
  a slot past the last and a capacity of base pages get, a commit of whole
  huge pages allocated in the file, a long clear in place, a discard that
  unmaps nothing (no fault to read the pages again), a rewind, a slot's next
  arena finding its last one's bytes, a refused allocation after which the
  arena goes on in the process's own memory with its bytes kept and the
  file's unwritten, a file that can't be mapped leaving an ordinary arena, a
  forked process taking none of its parent's file and claiming the next for
  itself, the unlocked file free with the claim standing, the claim's end
  doing nothing under a reserved arena and then closing the file, and the
  process beginning again by other flags; a
  directory that isn't there, a file open to others, a directory of no tmpfs
  and, without the tests' flag, one of a tmpfs's base pages (and as root
  another user's file), each leaving ordinary arenas and ending so that the
  process can begin again; and the fill, a commit a quarter past what is
  committed, each commit's bytes the
  pattern once, whichever copy of the arena commits;
- `lane_range` and `lane_range_by_cost` for every count from 0 to 1,000, with
  seven cost patterns: the parts must cover the items in lane order, and each
  item must go to the lane whose share of the total cost holds its midpoint;
  and the same of `range_part` and `range_part_by_cost` with 64, 512 and 1,001
  parts;
- 10,000 rounds of a sync and a broadcast, with a lane arriving late every
  1,000 rounds, by turns so late that the others sleep on the futex and only
  so late that they wait in `mwaitx`, then as many broadcasts back to back,
  and narrow tasks spread by `lane_from_task_index`;
- a lane that makes itself a group of one and rejoins, and the scratch arenas;
- `lane_advance` (#777's board): the lanes but lane 0 each advance one word
  20,000 times, pausing together now and then, while lane 0 waits on it with
  `lane_wait` for every advance, sleeping on its futex with more than one lane:
  each value it sees even and larger than the last, and no advance lost;
- groups that share CPUs (#824): `lane_group_shares_cpus` against this thread's
  affinity mask — a group of exactly the process's CPUs doesn't share them, one
  of more does unless every lane is pinned, and one lane never does — and a
  group of two lanes on one CPU, which the test cuts this thread's mask to: both
  lanes must read their group as sharing it, and the lane that waited for lane
  0's stall must have slept, its group's wait leaving `mwaitx` and the spin that
  takes its place without it at once, since either holds the CPU the late lane
  needs; two lanes on the process's own CPUs, where it has more than one, read
  theirs as not sharing them;
- the exit helper's look at the executable's pages and the probe that
  decides it (#2873, `lane_exit_look`, `lane_exit_probe`): the segments it
  takes from program headers (the read-only ones a multiple of 2 MB from
  their place in the file, by their whole 2 MB ranges), the pages it counts
  of a scan's regions by range and the ranges a huge page maps, the ranges
  it asks for by their pages, the placed code past a probe's range, the
  processes that look whatever their probe says (about one in 64 of IDs in
  a row, of every other and of every fourth), and the look on a mapped file
  of the test's, 80 pages read in its first range and one in its second:
  a whole look within a refusal's hold (#4388) changes nothing two scans
  around it can see; then the second stays as mapped, and the first is
  mapped by a huge page afterwards where the kernel collapsed it; the second
  range, asked for as placed code past a probe in the first, likewise; then
  the probe's two questions of a page no read touched: the kernel's answer
  says it is mapped where a huge page maps its range and only there, and a
  read of it takes fewer ticks than a fault can where it is mapped, the
  least of eight pages' reads, and no fewer where it faults, as the read of
  the file's last page, past its ranges, always does (the test says what
  the kernel did and the ticks: one before 6.7, one without huge pages for
  a file's pages, or a process with them off refuses);
- the exit helper's memory of a refusal for want of memory (#4388,
  `lane_exit_refusal_recent`, `lane_exit_refusal_note`): the refusals'
  file's name for the least, a middle and the greatest user number; a file
  that doesn't exist holds no look off; a noted one holds the looks off from
  its change to 60 seconds later and not after, nor before it (a clock set
  back); a note of a file changed an hour ago changes it to now; and a note
  through a link changes neither the link nor its target;
- the executable's compact writable startup state (#2886), where the static
  lld link places it: the small arena and exit-helper globals share one 4 KB
  page, each object begins on a cache line, the page stays within the linker's
  `.bss` bounds, and the existing base-page advice covers it;
- thread counts, which the teams and sessions checks compare: a thread in
  `/proc/self/task` counts unless its stat's flags say it has begun to exit
  (`PF_EXITING`), as a thread just joined may still be listed there. The
  flags are read from stat texts whose command holds spaces and parentheses,
  and from none that stop short of them; this thread reads as live; and 512
  threads are started and joined, the count after each join the count before
  them;
- command-owned teams: stable worker identities across repeated operations
  and changing active counts, exact participation, shared-write visibility,
  per-operation worker scratch cleanup (or with `lane_team_keep_scratch` the
  same arenas, emptied, from one operation to the next, and unmapped when the
  team stops), caller context restoration, one-lane operation, invalid/nested
  dispatch and startup failure cleanup;
- sessions (#905): sessions of 1, 2, 3 and 8 lanes, and lazy ones of 1, 3 and
  8, each lane running the flow once, lane 0 the calling thread, with
  capacity − 1 threads created (`LaneProcess.threads_created`, and the
  process's threads) and joined after, none for one lane; in the flow, the created lanes' asynchronous signals blocked
  and the synchronous ones not, a signal sent to the process handled on lane
  0, parked broadcasts, narrowings to 1, 2, 3, every lane and more, nested,
  each narrowed group syncing, broadcasting and taking parts, a flow of rounds
  (`LaneFlow`) of 1, 3, every lane and more, of two kinds, lane 0 running its
  part itself and the others theirs by kind, a nested run in a round refused,
  a run, a team, a
  cold group and a session of several refused where they would create a
  thread, and a child forked from lane 0, which forgets the session; then
  sessions whose third lane fails to start (`LaneProcess.fail_at`), eagerly
  and lazily, and a lazy
  one whose second does, the lanes created joined and the flow on lane 0
  alone; on-demand sessions (`BUSTER_LANE_SESSION_ON_DEMAND`, #1444) of 3 and
  8 lanes, lane 0 on the capacity with no thread created until it starts them
  (`lane_session_start`, which a second call and one after the settle
  ignore): started, the flow's rounds on every lane; settled first, no thread,
  the rounds on lane 0 alone, one lane asked for; and with lane 1 or the third
  lane failing as they start, the lanes created joined; sessions of a lane per
  core (`BUSTER_LANE_SESSION_PER_CORE`), eager, lazy, lazy with a flow of
  rounds begun before lane 0 settles and on demand, started in such a flow, of
  2 and 8 lanes, on test topologies of the process's CPUs (`LaneProcess.topology`) in
  pairs, in fours and all one core, as many lanes as the capacity and the cores allow,
  each round on them and each lane's `lane_session_asked` as many, a lazy
  session's lane 1 created though it runs alone on one core; and in a
  child, a session that leaves its lanes parked at its end;
- cores (#905): `lane_cores` on a test topology of SMT siblings n and n + 8,
  adjacent pairs, single threads, CPUs without a list, lists that don't parse,
  leave their CPU out or overrun the read's buffer, a newline, a CPU whose
  sibling's bad list must be skipped, siblings past the mask's words and an
  empty mask, against counts worked out by hand; and `lane_core_count` against
  `/proc/cpuinfo`'s cores of the process's CPUs, then on a core's two siblings
  (one) and CPUs of two cores (two). That oracle (`lane_test_cpuinfo`, which
  test-foreign and test-parallel share) reads only the
  `processor`, `physical id` and `core id` lines, each value one bounded
  decimal; its reader is checked first on texts of `/proc/cpuinfo`'s shape:
  four processors' blocks whose flags lines hold 1,024 names with digits,
  values at and past their bounds and past 64 bits, malformed values and keys
  that only start like those three;
- the design's exchange (rule 4 in "Lanes"): records counted per hash
  partition, placed, filled and resolved by partition, byte-identical to the
  reference for every lane count;
- parts (rules 1 and 3): 13 inputs cut by `lane_parts_by_cost`, whose parts the
  lanes take with `lane_take`, then count, place and fill by part, with a late
  lane in every loop. The output must be byte-identical to the reference,
  every part must be taken once, and every lane must get the same order: the
  costliest part first, then the others costliest first to within a factor of
  two (one input's costs grow within one factor of two, so that its costliest
  part isn't its first). `parts_by_cost`, the same cut by one thread for a phase
  cut before its lanes start, must give the group's boundaries and order for its
  lane count, and for 1, 2, 3, 5, 8, 64, 256 and 257 lanes as many parts as such
  a group cuts (of 256 lanes, the most a group has, for 257),
  `range_part_by_cost`'s boundaries and every part once in that order.

A watchdog ends the run with status 1 if a group doesn't finish within 60 s,
which is how a lost wake-up would show. `--rounds N` and `--seed N` change the
rounds and the random inputs.

The command deliberately starts without a team or a session so it can test
cold `lane_run`, explicit `lane_team_start`/`lane_team_stop` lifetimes and
sessions. Do not wrap the main command dispatcher in a team or a session:
`main.c`'s units share one thread context, but the benchmarks' units, which the
dispatcher also runs, have contexts of their own. `link-foreign` (and the C
driver, until #5156 deleted it) owns a session (#905, `lane_session_run`): its
lanes, started once after the command's options and before it reads any
input, the calling thread lane 0, as many as the command may take, none for
one lane, which run the command's flow together until it ends. Their sessions
are lazy (`BUSTER_LANE_SESSION_LAZY`): lane 0 creates lane 1 alone and starts
the command, while lane 1 creates the others and says how their start went,
which lane 0 learns (`lane_session_settle`) before it first meets them. A
session can be on demand too (`BUSTER_LANE_SESSION_ON_DEMAND`, #1444, the C
driver's for one source file): lane 0 creates no thread until it calls
`lane_session_start`, and a session that lane 0 settles or asks first stays on
lane 0 alone. By
default a session asks for no more lanes than the cores of the CPUs the process
may run on (`BUSTER_LANE_SESSION_PER_CORE`): lane 1 counts them from sysfs'
sibling lists first (`lane_core_count`), a read per core (9.4 µs for the 9700X's
8, 19 to 55 µs as a process's first count), off lane 0's path,
and says how many lanes the session asks for (`lane_session_asked`), on a core's
two siblings one, itself then joined. Under a session
nothing creates a thread: a command's wide parts are rounds of its flow
(`LaneFlow`), `lane_run` runs on a lane alone, and a team, a cold group of
several or a second session is refused. A session whose lanes can't start runs on one lane,
never retrying. A terminal command's lanes stay parked for the process's exit
(but in sanitizer builds), a test's are joined; a `link-foreign` or `buster-ld`
run that started none leaves its address space's teardown to a helper process as
it exits (`lane_exit_helper_start`, [Memory and the process's exit](../foreign-driver.md#memory-and-the-processs-exit)). Other parallel commands (the
benchmarks', the tests') own their team in the code that runs their
operations. An operation's phases stay direct calls within its whole-operation
lane entry.

## Lane benchmark

`./build/compiler benchmark-lanes [--lanes N] [--cpus LIST] [--rounds N]` pins
lane i of groups of 1 to 8 lanes to the i-th CPU of `--cpus` (by default the
allowed CPUs in order: 0 to 7 on the 9700X, one per core) and reports
21-pass medians of a sync and a broadcast when every lane arrives at once, of
`pthread_barrier_wait` (the RAD Debugger's barrier on Linux) in the same loop,
of waking lanes that wait in `mwaitx` and that sleep on the futex, and of
starting a group. Its `start` measure remains a cold `lane_run` outside a
command-owned team, including thread creation and joining. Then, on the
largest group, how much slower lanes run after
waiting 0.2 to 5 ms for a lane that works alone, and how well rule 1's parts
and the static ranges balance three phases, with every lane at full speed and
with half of them at half speed. Then what an arena's reservation and first
touches cost. Run it under the 9700X's lock
without `taskset`, since it pins its lanes itself.
`docs/object-writer-and-linker.md` ("Lanes") has the numbers. The default 9700X
job runs it after the tests; like the others, its measurements are
informational.
