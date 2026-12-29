# Whole builds in one process: Buster as CMake's Ninja

This is a design. Ninja starts a shell and a compiler for every file. Here one Buster process reads `build.ninja`, decides
what is out of date, and compiles, archives and links on its own threads. [#6702](https://github.com/buster14a/buster/issues/6702)
tracks the work.

**Status.** Nothing is built yet. [Step 0](#step-0-the-experiment) has been measured: one process is 13 times as fast as Ninja for
musl, but 19% slower than eight processes with fixed shares. The work stays a design for now, until the compiler is more mature.
[What step 4 can make faster](#what-step-4-can-make-faster) is noted for then. The owner has accepted
[what a lane may remember](#what-a-lane-may-remember) and [the guard and the locks](#children-their-guard-and-one-build-at-a-time).
The review of this document has cleared [what an interruption may cost](#what-an-interruption-may-cost). Steps 3 to 5 wait for the
owner's decision on it.

**What is measured and what is planned.** Times are the Ryzen 7 9700X's, from the records under [Evidence](#evidence). What
Ninja does is read from the source of 1.13.2, and what CMake does from 3.25.3, 3.28.3 and 4.4.3. Each estimate says that it is
one.

## In brief

- **The build tool decides how many processes there are,** so Buster has to be the build tool. CMake calls whatever
  `CMAKE_MAKE_PROGRAM` names, and Buster takes Ninja's place there.
- **One call is one process,** for one artifact or many, for clean builds and for edits. Only commands that aren't
  Buster's, such as generators, are processes of their own.
- **Buster decides about threads and units:** one lane for each core, each with its own engine.
- **It behaves as Ninja does,** and writes Ninja's logs, so the two can work in one tree in turn.
- **The main risk is correctness, not speed.** Under Ninja every command is a fresh process, and one that dies takes nothing
  with it. Here compiler state outlives a command, and a crash can interrupt other work.

| Kind of build | What happens |
| --- | --- |
| Clean | Units with the same options, directories and first includes follow each other on a lane, so they share that work |
| After an edit | Ninja's rules and logs decide what is out of date. After an edit of one file, one process compiles it and links |
| Unity | CMake's `UNITY_BUILD` files are ordinary units. Buster never merges units itself, because names at file scope would clash |
| Without CMake | `buster-cc a.c b.c -o app` compiles and links in one process |

## Decisions

The owner's, of December 28, 2026:

| Question | Decision |
| --- | --- |
| One executable | Now, not only as a study: one `buster` file that acts as compiler, archiver, linker and Ninja by its name |
| `-fPIC` and shared libraries | Not at first |
| [What a lane may remember](#what-a-lane-may-remember) | Accepted. There is no exception for new directories |
| [The guard and the locks](#children-their-guard-and-one-build-at-a-time) | Accepted |
| [Step 0](#step-0-the-experiment) | The candidate with depfiles and a new engine for each new directory decides. Other variants are only measured |
| [Interruptions](#what-an-interruption-may-cost) | Not decided. The review of this document has cleared the design |
| [Step 0's result](#the-result) | Design only for now. The compiler will be much more mature later, so [the optimizations](#what-step-4-can-make-faster) are notes for step 4, not work to start |

## One file, several names

- **`buster` acts by the name it's called with:** `buster-cc`, `buster-opt`, `buster-ld`, `buster-ar`, `buster-ninja`.
- **It is linked from today's one-file objects,** each with its own flags, and a small start object. That object alone owns
  the entry, the saved stack and `main`. In [an earlier trial with two engines](hosts.md#one-file-with-two-programs) a
  message from one of them started glibc, which called the other's `main`.
- **`buster-cc` still starts before glibc.** Each engine keeps its own AVX-512 `memcpy` as a `static` function, and the linker
  keeps glibc's.
- **If the full file costs `buster-cc` more than 1%,** `bin/buster-cc` becomes a small file of its own for direct use.
  `lib/buster/buster-cc` is then a link to the full file, and that is the compiler that `buster.cmake` names. If a tree names
  another `buster-cc`, its commands run as processes, and `buster-ninja` says so once.

## Ninja's behaviour

- **It follows Ninja 1.13.2** in what is out of date, in what order commands may run, and in which files stay. Its logs have
  that version's format.
- **Three differences are intended.** Two builds in one directory [run one after the other](#one-build-at-a-time). A command
  that failed or was cut off always runs again. Ctrl-C waits for all processes of the running commands.
- **`restat`:** a command leaves the plan only if all its inputs except order-only ones are clean, and each of its outputs
  passes the whole check again. Nothing else shortens a build.
- **No file operation is skipped.** Depfiles are written, read, parsed, and removed or kept, by the same code inside as
  outside. Response files are written, read by the tool, and removed. If a log can't be written, the build stops, as in Ninja.
- **`dyndep` is refused by name** until step 8.

## What runs inside

A command runs inside only if **all of it** passes these checks before anything starts. Otherwise the original text goes to
`/bin/sh -c`, as in Ninja.

1. **Shape:** exactly one Buster command, with `: &&` before it and `&& :` behind it if CMake put them there.
2. **Words:** letters, digits and `_ + - . / = : , @ %`, `\x`, `'…'`, and `"…"` in which `$` and backticks are escaped and a
   backslash stands only before `\`, `"`, `$` or a backtick. That is how CMake and Ninja quote. Anything else isn't ours.
3. **Program:** the running file itself, called `buster-cc`, `buster-ar` or `buster-ld`. It is found and allowed as the shell
   would do it, and compared by device and inode. Never another `ar`, never `cmake`, and never `buster-ninja`: CMake's `clean`
   target calls `ninja -t clean`.
4. **Options:** that program's own parser accepts them. What reads standard input or prints to standard output runs as a
   process, and so does a compile with a response file.
5. **Files:** each source, output and depfile is a free name or leads to an ordinary file. Devices and pipes are for processes.
6. **Limits:** none is set that would hit the whole build instead of one command: address space, data, CPU time, file size.
7. **Not in the `console` pool.**

**The choice of compiler is the program's own.** `buster-cc -O2` has the `-O0` engine inside, as it has outside.
`buster-cc --wf-opt` and `buster-opt` choose the optimizer, and run as processes until step 7.

**`--spawn` runs every command as a process.** It is the reference for all tests.

## What a lane may remember

**A lane's engine is either as the last unit with the same options and files left it, or like new.** Nothing in between. It
keeps descriptors and listings of directories, header text, where names were found or not found, recorded headers and first
includes, and predefined macros. All of that depends on the files, on the options, or on both.

**Files.** Every change gets a number, and a unit may only use a cache that is newer than all changes it depends on:

- **A command gets its number when it has ended,** its outputs are closed, and Buster has removed its response file and
  depfile. Only then can its dependents start.
- **A directory gets one when Buster creates it,** or first finds it after the lanes have started. Before they start, Buster
  looks for all directories that the build writes into. Directories are made when a command starts, as in Ninja.
- **A unit needs the highest number among its prerequisites and the directories it writes into.** Prerequisites count through
  declared, recorded, phony and order-only edges. If the lane's cache is older, the engine starts like new. What a unit doesn't
  depend on leaves the cache alone.
- **There is no exception for directories.** An empty directory can complete a path that failed before, through a link or a
  `..`, also one that nobody has asked for yet. So a lane takes whole directories where it can. Otherwise every lane would
  start anew for every new directory. An exception may come later, if it passes criterion A.
- **After the commands that make `build.ninja` itself,** all engines start like new.

**Options:**

- **`wf_engine_configure` becomes the only way for options into an engine.** Today a second `wf_cli_apply` on one engine reads
  `-Ib` through `-Ia`'s descriptor and loses the system directories, because `pp_sys_dirs_inited` stays set.
- It closes descriptors, drops everything that depends on options, and copies the option strings. At first it makes a new
  engine. A faster way has to pass the same criteria.

**Failures.** A unit that fails in a used engine is compiled once more in one like new. So no error comes from an old cache.
After a failed unit the engine starts like new.

**The log's time** of a compile is when its cache was born, not when the unit started. So a header that you save during a build
is newer than the log says, and the next build compiles its users. That needs a later time than the cache's birth: an edit in
the same tick of the file system's clock goes unnoticed, as in Ninja.

## Lanes and links

- **One lane for each physical core,** with an engine of its own. Compiles are grouped by options, by new directories and by
  first includes. Large units go first. Processes need no lane. `-j` limits both together.
- **A lane that gets no memory for its engine stays out.** If none gets any, compiles run as processes.
- **All lanes share one descriptor table,** because a link on several lanes hands its output's descriptor to all of them. The
  table is enlarged once, before the lanes start.
- **Buster raises its own descriptor limit.** An `open` that fails for lack of descriptors or memory fails the unit. Today the
  header search takes it for "not there" (`wf_pp_ensure_dir_fd_cold`).
- **Each lane has a stack of 64 MiB and a margin,** and its room for nesting comes from the limits that the process started
  with, by the standalone compiler's formula (`wf_stack_room_cold`).
- **An engine's memory stays with its lane.** Threads share their memory, so the kernel interrupts every core that runs a lane
  whenever it replaces or removes a page. A new engine therefore gets the old one's memory, with every page that was written
  zeroed. An engine also writes to its tables before it reads them, because the kernel shows a page of zeroes at the first read
  and replaces it at the first write. In [step 0](#the-result) the two halved the time.
- **Files under a limit are read, not mapped,** because unmapping interrupts all cores. The limit is 64 KiB today. Step 0 found no
  difference between 16 KiB, 64 KiB and never, but only one of its files is that large.
- **One link at a time,** on one lane while other work goes on, on all lanes when nothing else runs. Several at once come in
  step 6. Archives have no such limit, since `buster-ar` is new and shares nothing.
- **The umask is read once, before there are threads.** Today the linker sets it to 0 for a moment to read it, which is right
  only as long as no other thread creates files.

## Children, their guard, and one build at a time

### The guard

**A build that starts other programs gets one more process, the guard.** It is the same file under another name, starts before
glibc, has one thread and compiles nothing. A C project without commands of its own needs none and stays one process.

- **Only the guard starts children,** collects their output and waits for them. It closes every descriptor that isn't its own,
  and puts back the limits that Buster was started with. So a child inherits what Ninja would give it, and never holds a
  freshly linked program open.
- **If Buster dies, the guard ends everything that this build started.** It sees a closed pipe. Orphans become its own children
  (`PR_SET_CHILD_SUBREAPER`), so it kills until it has none left, waits for what it can't kill, and ends.
- **If the guard dies,** the processes that it started itself die with it (`PR_SET_PDEATHSIG`). Buster ends the rest in the same
  way and stops with an error.
- **If Buster crashes,** its signal handler makes sure that no command counts as finished any more, waits for the guard, and
  dies. After `kill -9` it can't.
- **After an orderly end** background processes live on, as with Ninja.

### One build at a time

**A directory has one build at a time.** That rests on locks in `.buster_lock`, in the directory that Buster works in. The file
also names the build's Buster and guard. The kernel gives a lock back when its process can't write any more, whatever ended it.
Nothing else is asked about the old build: a pending signal, for one, doesn't show every way to die.

- **Buster holds the first lock** from before it reads anything until it has ended. The next build waits for it, and so do the
  `-t` tools that write.
- **Every guard and every nested run hold the second lock.** They share it. The next build also waits until nobody has it. So
  it waits for a suspended guard, too.
- **A nested run is let in without waiting.** That is a Buster which one of the build's commands started, directly or not: the
  build's guard is among its ancestors. Examples are CMake's `-t restat` during a regeneration and `cmake --build .` in a custom
  command. These are exactly the processes that the guard ends when Buster dies.
- **A third lock shows who waits.** A nested run may also want the directory of a separate build. Then it waits like everybody
  else, unless that closes a circle: somebody in that build waits for a directory of its own build, directly or through others.
  In a circle the run with the largest process number stops with an error that names both builds. Its build fails, and the
  other one goes on. Every waiting run keeps looking, so it doesn't matter who came first.
- **Whoever waits says for which process.** Each process has a byte of its own in these locks, so everybody can see who holds
  and who waits. The file stays, so nobody can wait at a deleted one.

**Tried in memory,** with `F_OFD_SETLK` on a `memfd` (Linux 6.18):

| Trial | Result |
| --- | --- |
| How long a process keeps its lock after `kill -9` | 1.6 ms with 64 MiB of memory, 30 ms with 1.5 GiB |
| `SIGKILL` sent to one thread | `/proc/PID/status` showed no pending signal, and the lock still came only when the process was gone, 14.6 ms later |
| Two runs that wait for each other's directory from the same moment on, 1,500 times | One stopped and the other got through, every time |

## What an interruption may cost

**This section isn't decided yet.** The reviews found ways to lose the evidence of an interruption. The last one has cleared [the
answers below](#what-the-reviews-found) as a design. The owner decides whether steps 3 to 5 start.

**The promise: the next build is right, or it stops with an error that names a file. It never takes something half written, or
written by a survivor, for finished.**

- **For Buster** it holds at once, because the next build waits for the first and the second lock.
- **For stock Ninja 1.13.2** it holds when nothing of the interrupted build runs any more, and as long as [the
  marks](#the-evidence) last. After a failure, Ctrl-C or a crash that is when Buster has ended. After `kill -9`, also of a
  nested build, it is when every guard has ended too. `buster-ninja -t settle` waits for that, by the same locks.

### The evidence

Before a command may write anything, each of its outputs is noted twice. If one of the notes can't be written, the command
doesn't start.

- **A mark in Ninja's log, for stock Ninja.** It is a line with the command's hash inverted, the smallest time there is,
  `INT64_MIN`, and 1 and 0 as start and end. Ninja then takes the output for out of date. No finished command has such a start
  and end, and Ninja's tools copy them.
- **An entry in a list in `.buster_lock`, for Buster.** There is one for each command, with all its outputs. It depends neither on
  where the log is nor on what other tools do with it. A lane notes its next few units together.

When the command has succeeded, all its outputs are closed and its dependencies are recorded, the log gets a real line for each
output. Only then does the list say that the command has finished. After a failure nothing is put back: stock Ninja can take what a
failed command left for finished, and after Buster it won't.

**Only two things end an entry:**

1. **Buster has run the command, and it succeeded.** The line that says so comes after the last real line in the log. It names the
   entry by its number and holds for all outputs of the command.
2. **`buster-ninja -t restat FILE...` has named all its outputs, outside of a build,** in one call or several. If one is missing,
   the entry stays. This is a statement of whoever calls it, not a proof: Buster takes these files for right because it is told
   so. CMake says it, if it is set up for Buster: with all outputs of the command that makes `build.ninja`, after the last file
   is in its place, and not when it fails.

**Nothing in Ninja's log ends one, and no time is compared.** A real line can be older than the entry, or come from another
log. Ninja's times don't order commands of different builds, least of all with `restat`, where an output keeps its time. And
the log doesn't show whether CMake called `-t restat` or somebody who wanted something else. So where Buster can't know that a
command has finished, it runs the command again. This costs:

- after `kill -9` or a crash, the commands that were running, and up to 16 finished units a lane whose end wasn't noted yet
- the same commands once more if stock Ninja has built them in between
- one more run of CMake if somebody has repaired an interrupted regeneration with `cmake`, set up for stock Ninja

**An entry stays as long as nobody needs its output.** If a build needs the file and no command makes it any more, Buster stops with
an error that names it.

If somebody deletes `.buster_lock`, Buster still honours the marks in the log. A line is a mark by its start and end, so a
`-t restat` doesn't end it.

| What happens after an interruption | The next Buster | Stock Ninja |
| --- | --- | --- |
| The command had finished, but the list doesn't say so yet. Its output may have kept its time (`restat`) | runs the command again | right: the log has its real line, or still the mark |
| It has several outputs, and only some have their real line | runs it again, for all of them | runs it again, for all of them |
| It failed, and the log has a real line from an earlier build | runs it again | runs it again: the mark is the later line |
| Somebody calls stock `-t restat`, with the output's name or without names | runs it again | takes the output of a `generator` command for finished, because only the time counts there |
| The same for `build.ninja`, half written or not | runs CMake again. Without a command for it, stops with an error that names the file | takes it for whole |
| CMake finishes a generation by hand and calls stock `-t restat` with its outputs | the same. The log looks as in the row above | right |
| CMake finishes one and calls `buster-ninja -t restat` with all outputs of that command | right, without another run | right |
| Somebody calls `buster-ninja -t restat` with only some of the outputs | runs it again, or the error stays | as with stock `-t restat` |
| A new `build.ninja` moves the log (`builddir`) | runs it again | takes it for finished, if the command is a `generator` or an older log still has a line for it |
| Somebody deletes the log | runs it again | takes the output of a `generator` command for finished |
| The log is lost, and stock Ninja makes a new one while it builds something else | runs it again | takes the output of a `generator` command for finished |

**A `generator` command runs alone,** and the log is closed before it and opened again after it, because the `-t restat` that
CMake calls may replace the file. Buster's own `-t restat` does the same as Ninja's, but appends. Only the holder of the first
lock compacts a log.

### Files that are read before the log

| File | How it is written | After an interruption |
| --- | --- | --- |
| `.ninja_log`, `.ninja_deps` | Whole lines and records are appended. A compacted log is renamed into place | Right. Both tools drop a cut-off end, and Buster closes a cut-off line before it appends |
| A depfile that stays, whoever writes it | The compiler's own way, inside as outside | Buster is right, because it looks at its list first. Stock Ninja is right, or stops with an error that names the file |
| `build.ninja` and the files that it includes, by CMake | Each one is renamed into place, so each is always whole. Every mix of old and new ones has the command that makes `build.ninja` | Right, or an error until `cmake` has run again |
| The same without that command: a generator that writes in place was cut off, or a change turns CMake's regeneration off (`CMAKE_SUPPRESS_REGENERATION`, with several configurations) | | Buster stops with an error that names the file. Stock Ninja takes it for whole |

**Buster's error** is the one from above: `build.ninja` or a file that it includes is still in the list, and no command makes it.
It ends with the entry. If CMake is set up for Buster, one run of `cmake` does that. After any other generator, or with CMake set up
for stock Ninja, it takes `buster-ninja -t restat` as well, with all outputs of the command. For Ninja Multi-Config these are
`build.ninja` and two files for each configuration. The message lists all of them, in a command that can be copied.

### Ctrl-C

It stops handing out work, lets running units finish, and passes the signal to the process groups of running commands, as Ninja
does. Unlike Ninja, Buster then waits until these groups are empty, and only then removes their changed outputs. A shell lets a
background job ignore the signal, so such a job could write after the next build has finished. A second Ctrl-C kills what is left.

**`console` commands,** such as CMake's regeneration, share Buster's own group and get the signal from the terminal, as under
Ninja. For them the guard waits for the command and for each of its own descendants in that group. A second Ctrl-C kills those
one by one. Buster and the guard aren't among them.

### What the promise doesn't cover

**For both tools:**

- Buster and its guard killed at the same moment, if a command had started processes of its own. The lock file then shows that
  nobody cleaned up, and the next Buster says so.
- A process that a command left behind before the build ended in order: after a failure, or after Ctrl-C if it had left the
  command's process group. As with Ninja.
- A nested run in the same directory, which works at the same time as its parent. As with Ninja.
- A directory where such locks don't work, as on some network drives. Buster says so.
- A power cut, as with Ninja.

**For stock Ninja also:**

- Every case where the two tables above say that it takes something for finished or whole.
- A `generator` command that has no inputs but order-only ones, as in `build out: regen || stamp`, or whose newest input is
  dated to the smallest time itself, in the year 1677. Ninja ignores the hash there, and the time doesn't help.
- A command that isn't a `generator` and has stock Ninja replace the open log, with `-t restat` or `-t recompact`.

**For Buster also:**

- A `build.ninja` that was cut off inside the command that makes it.
- A file that somebody names in `buster-ninja -t restat FILE` although it isn't whole.
- A cut-off output of a `generator` command, if somebody deletes both the log and `.buster_lock`.

### What the reviews found

The last two reviews of the plan for this document found the first four. Each was reproduced with Ninja 1.13.2 and CMake 4.4.3. The
last two come from the document's own first review.

| Finding | Answer here |
| --- | --- |
| Changing `builddir` loses the marks | Buster's list doesn't depend on the log's place. For stock Ninja a log that stays in its place is a condition |
| A `build.ninja` that `cmake` has repaired was still rejected, if CMake was set up for stock Ninja | If it has a command, Buster runs that once more and goes on. Without one it can't tell the repaired file from a half written one, so the error stays until `buster-ninja -t restat` has named all outputs of its command |
| The exception for `-t restat` was too narrow | For stock Ninja it covers every `-t restat` that includes the output, by name or not. For Buster no `-t restat` in the log counts |
| An interrupted build loses its log, then stock Ninja makes a new one at the same place while it builds an unrelated target, and the partial output of a `generator` command is accepted | The list again: the new log has no line for that output, so its entry stays and the command runs again |
| An entry ended when the log had a "newer" line, but Ninja's times don't say which of two builds came first | No line in the log ends an entry. Buster notes the end of its own commands itself |
| An entry for `build.ninja` ended with any `-t restat` in the log, also for a file that was still half written | It only ends when Buster itself is called with the names of all outputs |

## CMake, and which trees gain what

- **`buster.cmake`,** used as `cmake -G Ninja -C buster.cmake`, names compiler, archiver and build tool. They have to be in the
  cache, because CMake's own test builds take the build tool from there. The file also says who the compiler is, since from
  `__GNUC__ 4.2.1` alone CMake takes it for an old GCC and refuses `C_STANDARD 11`.
- **Static libraries become one `buster-ar` command** through `CMAKE_C_CREATE_STATIC_LIBRARY`. It always writes a new archive,
  never into an old one. CMake's default is three commands in one line.
- **`buster-cc` has to link.** It only knows `-c`, so CMake's first check fails today. The linker's `runtime_discover` already
  finds the start files.
- **`@FILE`** stays a [manifest](commands/wavefront.md#batch-manifest-5307) if it begins like one, and is a response file
  otherwise.

| Tree | Runs inside | Its own tests in |
| --- | --- | --- |
| CMake with `buster.cmake` | compiles, archives, links | steps 4 and 5 |
| CMake set up for `buster-cc` by hand | compiles, links | step 5 |
| Any tree for another compiler | nothing, it is plain Ninja | step 3 |
| Meson, then GN | no claim yet, also not for how they publish `build.ninja` | step 8, one after the other |

## Acceptance criteria

| | What must hold | How it is shown |
| --- | --- | --- |
| **A** Caches | No unit uses a file or a listing older than its prerequisites, or than the directories it writes into | On one lane, a unit misses `gen/x.h` until the listing is kept, then a command writes it, while `fallback/x.h` exists. The dependent unit has to take `gen/x.h` and record it. The writer is in turn a shell command, an archive, a link, a compile and an undeclared by-product, in a new directory and in a renamed one. [Directories](#criterion-a-directories). A header saved during a build, with a later time than the cache, recompiles exactly its users next time. No unit fails where a fresh process would succeed |
| **B** Options | No option reaches another command | `-Ia`, `-Ib`, `-Ia` on one lane with different `x.h`, and a system header each time. The same for `-D`, `-U`, `-std`, `-nostdinc`, `-include`, every kind of directory, and a reused string address |
| **C** Ninja | The same commands run, plus those that failed or were cut off before. The same files stay, besides `.buster_lock`, also after `-j1 -k1` meets a failure | Ninja 1.13.2 is the judge, over random graphs and edits. After one tool's build the other finds nothing to do. With `restat`, a changed command, another changed input and a missing output each still run the dependent. An edit of `CMakeLists.txt` regenerates and builds on with CMake 3.25, 3.28 and 4.4.3, with Buster and with stock Ninja as the tool that CMake calls. A nested build gets through, also from a daemon and by way of a second directory. Two separate builds run one after the other. Of two that call into each other's directory, exactly one stops with an error and the other ends right: also with a third in between, and when both start to wait at the same moment |
| **D** Commands | Only what we fully understand runs inside | Every shell feature outside the rules goes to the shell, with nothing run before. On random texts our words are `/bin/sh`'s. Two Buster commands in one line, `buster-ninja -t clean`, or a program of the same name in another file, are a process |
| **E** Inside equals outside | Files, permissions, messages and exit statuses | Against `--spawn`, for every accepted option, each `-O` level, 1 to 8 lanes, random order and after failed units. Nesting that is just allowed and just refused, under several stack limits. A depfile that can be written but not read (mode 0200, as an ordinary user), that stays, has another name, is a link, or can't be made in its directory. Each limit under [what runs inside](#what-runs-inside). An archive whose member goes away |
| **F** Children and descriptors | A child can't tell Buster from Ninja, but for its parent and that it dies with it. No descriptor is mistaken | A child prints its whole state under both. A program is linked and started 10,000 times while children start. A link on all lanes writes without the mapping, while each lane has other files open. With few descriptors a build fails or is right, never wrong |
| **G** Interruptions, not decided | [The promise](#what-an-interruption-may-cost) | [Its table](#criterion-g-interruptions). The kills come at every write of every kind of file, logs, list and depfiles included |

**A, B, E and G also run at random:** graphs with generators, fallback headers, links, changing options, failing units and kills.
Every object and every dependency list has to equal a fresh process's. ASan and TSan run on all of it.

### Criterion A: directories

A directory `obj` that appears during the build changes what these find. It is created by the unit's own start, by another
unit's, and by an unrelated program:

- `inc/x.h`, a link to `../obj/../real.h`, and a link in the middle of a path
- an include directory behind a link
- `obj/../x.h`
- `<../x.h>` with `-Iinc/obj -Ifallback/obj`. The first unit finds `<seed.h>` in the fallback, while `inc/obj` doesn't exist. The
  second one's start creates `inc/obj`. Then it includes `<../x.h>`, which exists as `inc/x.h` and as `fallback/x.h`, and has to
  take `inc/x.h`.

### Criterion G: interruptions

| Interrupted by | The next build | Must be |
| --- | --- | --- |
| A link that fails half way after its program was deleted, a crash of a compile meanwhile, Ctrl-C with a background job that ignores it | Buster and stock Ninja, once Buster has ended | right |
| Ctrl-C in a terminal, once and twice, during CMake's regeneration, with a `try_compile` under way and a background job that ignores it | Buster and stock Ninja, once Buster has ended | right, and Buster does end |
| `kill -9` of Buster or of one of its threads, with a generator that waits and then writes, also one that put itself in the background | Buster at once, also while the old one still gives back 1 GiB of memory, and while the guard is suspended | right, compared after the old generator would have ended |
| | stock Ninja after `-t settle` | the same |
| `kill -9` of a nested build while its guard is suspended | Buster once the outer build has ended, stock Ninja after `-t settle` | right |
| `kill -9` of the guard | Buster and stock Ninja, once Buster has stopped with its error | right |
| An end of CMake's regeneration before and after each rename, with a target that is new, gone or has other flags, for Ninja and Ninja Multi-Config | Buster and stock Ninja | right, or an error that names a file, and right after one run of `cmake` |
| The same with `CMAKE_SUPPRESS_REGENERATION` turned on, after `common.ninja` and before `impl-Debug.ninja` | Buster | an error that names a file. Set up for Buster, it's right after one run of `cmake`. Set up for stock Ninja, the error stays after `cmake`, and it stays when `buster-ninja -t restat` names only `build.ninja`, and it's right once it has named all outputs |
| The same half-written tree, with the command and without, and then stock `-t restat`, with the names and without | Buster | with the command it regenerates. Without it, the error stays |
| An end of a generator that writes `build.ninja` in place, before `builddir` and before its own command | Buster | an error that names the file |
| `kill -9` of Buster at every write around the end of a command: a `restat` one whose output keeps its time, one that failed and has a real line from before, and one with two outputs, also between their two lines | Buster and stock Ninja | what a clean build gives. Buster runs a command again unless its list says that it has finished, and then it doesn't |
| The same, and stock Ninja builds before Buster does | Buster | what a clean build gives. Each unfinished command runs once more, and never a third time |
| An end of a `generator` command whose input is dated before 1970 | Buster and stock Ninja | it runs again |
| An end of a `generator` command, and then stock `-t restat` with its name or without, a regeneration that moves the log, a deleted log, or a lost log that stock Ninja makes anew while it builds an unrelated target | Buster | it runs again |

## Performance

Measured on the 9700X with musl's 1,336 files:

| | | What it shows |
| --- | ---: | --- |
| Ninja `-j8` with a stub compiler | 97.5 ms | What Ninja and its shells cost |
| Eight `buster-cc` processes with fixed shares, without depfiles | 8.5 ms | What one process has to compete with |
| Their CPU time a core | 6.35 ms | |
| Their elapsed time beyond that | 2.24 ms | Processes starting and ending, and uneven shares. With even shares it was still 1.7 ms |

**The budget is 10 ms** for musl to `libc.a`: 1.0 to read the build, 0.5 to start threads, 6.4 to compile, 1.5 for the archive,
0.6 for logs and the end. It leaves 1.1 ms of the 2.24, **which is an assumption.** It has no room for depfiles and fresh starts.
There is no forecast of a factor. Edits and unity builds will gain little, because the compile itself decides. **Step 0 has shown
that this budget doesn't hold:** with depfiles, the compiles alone take 11.6 ms, and eight processes take 9.9.

### Step 0, the experiment

#### The result

Measured on December 28, 2026, in three holds of the 9700X
([record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/one-process-step0-6703-2026-12-28)):

| Milliseconds, median, fresh tree | musl | Lua |
| --- | ---: | ---: |
| **1** Stock Ninja `-j8` with `buster-cc` | 151.6 | 10.8 |
| **2** Ninja with the stub | 98.8 | 3.7 |
| **3** Eight processes with fixed shares | 9.9 | 4.9 |
| **4** The candidate, with every rule | 11.7 | 5.6 |
| The candidate, from its start to the last object | 11.5 | 5.5 |
| The candidate, from its start to its end | 11.6 | 5.5 |

- **It isn't competitive as defined:** 19% slower than the processes for musl, 14% for Lua, and between 10% and 20% in every
  single hold. It misses both budgets, which the eight processes miss as well.
- **Against Ninja it's 13 times as fast** for musl and 1.9 times for Lua.
- **In a rebuild it's level** with the processes for musl, 9.6 against 9.7 ms.
- **The rule on new directories costs 1.8 ms.** Lanes start anew 48 times instead of 8. A fresh start that only forgets what
  depends on files brings that down to 0.6 ms. It would have to pass criterion A first.
- **The rest** is mostly the start of threads and engines, uneven ends and depfiles. Nobody has tried to shorten these.
  [What step 4 can make faster](#what-step-4-can-make-faster) has the numbers.
- **It's right:** the same objects in every run. Stock Ninja then finds nothing to do and lists the same dependencies.
- **What isn't in its time:** reading `build.ninja`, the archive and the guard.

The first version took 24 ms, since it unmapped the old engine for each new one and read tables before it wrote them. The point on
[an engine's memory](#lanes-and-links) comes from that.

For step 3: Ninja 1.13.2 stops reading `.ninja_deps` at a path that has two ids. A source can be another file's header, as musl's
`malloc/calloc.c`, so both need one table.

#### The plan

All four compile the same files with the same options to the same objects, and write every depfile. 1, 2 and 4 also read and
remove it and record it in Ninja's logs. They run in turn, for musl with its own output directories and for Lua, in a fresh tree
and in a rebuild:

| | Arm | CPUs |
| --- | --- | --- |
| **1** | Stock Ninja 1.13.2 `-j8` with `buster-cc` and `deps = gcc`: the real baseline | Ninja and its children may use 0 to 7 |
| **2** | The same with a stub that replays objects and depfiles captured from `buster-cc`. What its reading and writing takes is measured alone | the same |
| **3** | Eight `buster-cc` processes with fixed shares, each with its manifest. Their starter makes the directories | one each, as in the old record, and once more all of 0 to 7 |
| **4** | The candidate: one engine a thread, fed from a prepared list, with depfiles, the marks, the list and the lines in the log, and a new engine whenever a directory is newer than the lane's cache | all of 0 to 7, and once more one for each lane |

- **CPUs are proven first.** 0 to 7 are one a core, and the timer runs on another. Before anything counts, every arm's processes
  show their mask, Ninja's children among them. In every timed run, cycles for each CPU show that all eight worked and no other
  did.
- **The candidate as described decides,** in the fresh tree. Its order may be by list, by first includes or by whole directories a
  lane. The best one counts.
- **Competitive:** it is no slower than 3.
- **Within the budget:** at most 6.9 ms from the start of the process to its last object, and 7.5 ms to its end.
- **Expected before the run: it misses 6.9 ms, for a known reason.** An engine's start takes about 0.17 ms, going by an empty
  file. With whole directories a lane needs about 6 of them for musl, so 1 ms. With all lanes going through the list together
  it can be 43.
- **Measured next to it, without deciding:** a tree whose directories already exist, which shows what any exception could save. A
  fresh start that forgets only what depends on files. No depfiles. The mapping limit, small and huge pages, and musl with 40
  option sets.
- **The result counts only if it's right:** equal objects in all arms, and after the candidate stock `ninja -n` finds nothing to do
  and `ninja -t deps` lists the same dependencies.
- **If it's competitive but over the budget,** the budget is restated before step 4. If it's slower than 3, the owner decides.

### What step 4 can make faster

These are notes for step 4, not work to start now. In step 0 a lane spent its 11.7 ms for musl on these, besides compiling. The
times overlap, so they can't be added up.

| Where | ms | What the design can do about it | What it must not break |
| --- | ---: | --- | --- |
| 40 fresh starts for new directories | 1.8 | A start that forgets only what depends on files | Criterion A |
| Until every lane has its first unit | 1.8 | Start the lanes' engines while the first lane reads `build.ninja` | A build with nothing to do stays as fast as Ninja's |
| Depfiles: writing, reading, removing, recording | 0.8 | Record several units in one write | The order of [the evidence](#the-evidence) |
| Between the first lane's end and the last one's | 0.8 | Take single units at the end, the largest first | |

- **The cheaper fresh start** gives 10.5 instead of 11.7 ms. The engine closes its descriptors and forgets listings, header text,
  recorded headers and first includes. It keeps its memory and what depends on options alone, such as predefined macros. One
  function has to name everything that depends on files, so that a new cache can't be forgotten there. Until the random runs of
  criterion A show that such an engine can't be told from a new one, a new one it is. After a failed unit it's always a new one.
- **The start:** an engine's memory and tables don't depend on options, so a lane can prepare them before anybody knows what to
  compile. Then it waits for its first unit only as long as the reading takes. If the reading finds nothing to do, that work is
  lost. So step 6's timing of a build without changes decides when the lanes may start.
- **Depfiles:** the rule stays that [no file operation is skipped](#ninjas-behaviour). A lane can write its records for its next
  few units together, as it does for the list of unfinished outputs. After a kill, those units run again. The eight processes
  only write their depfiles, so a part of the 0.8 ms isn't a loss against them but a job that they don't do.
- **The end:** in step 0 a lane took work from another one only as long as four units were left there.

**Not measured yet, so measure first:**

- **What the lanes do twice.** Each engine reads and records the same headers for itself. Eight lanes against one, in
  instructions, show how much that is. Sharing it is the only point here that could make one process clearly faster than eight,
  and the hardest, because an engine's numbers for names are its own.
- **More lanes than cores.** The 9700X runs two threads on a core. Both sides would have to be measured with them.

**What stays, whatever is optimized:** [an engine's memory](#lanes-and-links) isn't given back while lanes run, its tables are
written before they are read, and the table of descriptors is large before the first lane starts. Huge pages made it slower,
14.7 ms.

**Before step 4 starts, step 0 is measured again,** with the compiler as it is then. Its numbers belong to `main` at `d343670e`,
and a faster or larger compiler moves all of them. The record has the scripts. `make_probe.py` changes lines of the engine by
their text, so it will have to be adapted. **Proposed as the gate:** no slower than eight processes of the same compiler, in
place of the 6.9 and 7.5 ms.

## The steps

| Step | Needs | Delivers | Done when |
| --- | --- | --- | --- |
| **0** Experiment ([#6703](https://github.com/buster14a/buster/issues/6703)) | | The four measurements | Done. [The result](#the-result) |
| **1** One `buster` file ([#6704](https://github.com/buster14a/buster/issues/6704)) | [#6660](https://github.com/buster14a/buster/pull/6660), agreed with [#6269](https://github.com/buster14a/buster/issues/6269) | The start object, the names, the way out | The engines' code is the same by [`same-code`](commands/same-code.md), all timings stay within 1%, a message from each engine returns to its own compile |
| **2** CMake's compiler ([#6705](https://github.com/buster14a/buster/issues/6705)) | 1 | `buster-cc` links, `buster-ar`, `buster.cmake` | CMake 3.25, 3.28 and 4.4.3 with stock Ninja configure, build and run a C project. Archives have `llvm-ar`'s bytes |
| **3** The Ninja reader | 1, and the owner's OK for [interruptions](#what-an-interruption-may-cost) | Graph, logs, the guard, the locks, the `-t` tools. Every command is a process | **C**, and **F** and **G** for processes |
| **4** Compiles inside | 3, a more mature compiler, and [step 0 measured again](#what-step-4-can-make-faster) with it | `wf_engine_configure`, the lanes, the numbers | **A to G** for compiles, and the gate that is set then |
| **5** Archives and links inside | 2, 4 | One link at a time | **A to G**. `strace -f` shows no second process for a C project without commands of its own. The whole budget against the real baseline |
| **6** Edits and many programs | 5 | Timings of no change, one file and one header. Several links at once if they pay | Never slower than Ninja. Links at once: the same files and messages as one by one, TSan |
| **7** The optimizer inside | 4 | Its two globals, `wf_opt_cg` and `sink_ctx`, move into the lane | **B, E and G** for `-O1` and up |
| **8** Beyond CMake | 5 | Meson, then GN, each with its own tests. `dyndep`, make's job server. zlib, libpng and PCRE2 through CMake | Their own test suites pass |

**Later, if measurements ask for it:** lanes that share header work, a second lane for a unity unit (`--wf-pipe` exists), `-fPIC`.

## Where the code goes

- **New:** the start object, `start.c` beside the programs in `app/`. `ninja/`, an area of its own with `manifest`, `graph`, `log`, `command`, `guard`,
  `lock`, `run`, `archive` and `tools`. `compiler/service.{h,c}`, the only way from the scheduler to an engine. Tests in
  `src/tests/ninja/`, samples in `src/samples/ninja/`. The area can't be called `build`, which `.gitignore` hides everywhere.
- **Changed:** options go through `wf_engine_configure` (`compiler/cli.c`, `pp.c`), and the depfile's buffers, static today, go to
  the lane. A lack of descriptors or memory becomes an error in the header search. The mapping limit (`unit.c`), the stack's room
  (`lower.c`) and size (`lane.c`), the linker's umask, response arguments and messages (`linker/`), and the four programs in
  `app/`.
- **Reused:** `wf_compile_unit_pooled_ex` and the grouping in `wf_batch_preread_cold`, `wf_cli_take`, `wf_cli_write_depfile_ex`,
  `foreign_driver_link`, `runtime_discover`, `LaneSession` and `LaneFlow`, `import_archive` to check archives, and the Ninja fixture
  `wf_dr_ninja`.

[Modules](modules.md) gets a line for each new one when it comes.

## Limits

- **Shared libraries fail** as they do today. C++ files, generators and `cmake -E` commands stay processes.
- **A second build in the same directory waits for the first,** also while that one only runs a server for `buster-ninja run`.
  Ninja lets both go on.
- **A crash of the compiler ends the whole build,** not just one file. So does the kernel when it runs out of memory.
- **A build file that leaves out a dependency** can behave differently than under stock Ninja, as it can with another `-j`. A header
  that somebody adds by hand during a build, and that hides another, goes unnoticed, as in Ninja for units that are already
  compiled.
- **What a command lets another service do** (`docker`, `systemd-run`, another machine) is outside the guard's reach. If such a
  service, or a sandbox with its own process numbers, builds in the same directory, the two wait for each other. Buster names the
  process that it waits for.
- **Builds with stock Ninja or make gain nothing,** except that `buster-cc` can link.
- **Licenses:** the rules come from Ninja's manual and its Apache-2.0 source, read and not copied. The log's hash, rapidhash, is
  BSD-2-Clause and needs an entry in [the notices](../THIRD_PARTY_NOTICES.md).

## Evidence

- [Step 0](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/one-process-step0-6703-2026-12-28): the
  four arms, the diagnostics and the candidate's source.
- [The census of warm compiles](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/wavefront-5249-5280-5281-warm-census-2026-12-17):
  Ninja with a stub, processes and warm engines on one and eight cores, and one-file edits.
- [Eight workers](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/wavefront-5268-eight-workers-2026-12-21):
  where the time of eight processes goes.
- [One queue for eight forked workers](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/wavefront-5268-queue-go-no-go-2026-12-22):
  the 8.5, 6.35, 2.24 and 1.7 ms. It was a no-go for forks. Threads weren't tried.
- [The batch manifest](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/wavefront-5307-manifest-2026-12-19).
- An engine's start: the 0.17 ms are [an empty file's](cxx-rust-frontends.md#x1-what-it-built).
