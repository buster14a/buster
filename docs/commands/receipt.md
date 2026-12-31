# receipt

Whether everything that a change which only moves code has to show was shown, for one base and one tree, and with a good
result. [The design](../structure.md#the-move) says what that is. Mod 2, 4, 5 and 8 need it.

Run commands from the repository root. Follow the [shared agent rules](../../AGENTS.md). [Command index](README.md).

## Use

```sh
clang -O2 -o build/receipt src/buster/tools/ci/receipt.c
build/receipt make RECORD BASE RENAMED names.patch HEAD       # writes RECORD/receipt.txt for its *.report files
build/receipt make RECORD BASE HEAD                           # the same for a change that renames no program
build/receipt check RECORD --base-commit COMMIT --base-tree TREE --tree TREE
```

- **A record** is a directory of `buster-performance/docs/measurements/`, with a report from each command
  [below](#the-reports). `make` hashes them and names the revisions.
- **BASE** is the commit of `main` that the candidate starts from. **RENAMED** is the same commit with `names.patch`, the
  few lines of shipped files that hold a program's name, and nothing else. Mod 4 renames no program, so there is no such
  commit: the receipt says `renamed nothing`, and the machine code is compared with BASE itself.
- **HEAD** is the candidate. Its tree counts and not its commit, since the commit's message names the receipt.
- **Then the candidate's last commit gets three lines,** and is pushed:

```text
Measured-Base: COMMIT
Measured-Tree: TREE
Measured-Receipt: COMMIT-OF-BUSTER-PERFORMANCE docs/measurements/RECORD
```

**The merge queue checks all of it.** Its job `changes` refuses another base or tree, and a receipt that isn't on `main` of
`buster-performance` or that `check` refuses. The job that qualifies the candidate then holds its steps to the inventory
([below](#the-queues-part)). If `main` moves first, both parents are made anew and everything is shown again.

## When it's needed

`receipt need COMMIT` says whether the working tree needs one against the commit that it starts from, and why. Both jobs of
the queue ask the same function (`src/buster/tools/ci/moves.h`), and so does [`queue-facts`](ci.md#collecting-the-facts).
All of them ask about `main` as it is and what merging your branch into it gives, since `main` can have other names by now
than the commit that your branch started from:

| The change | A receipt |
| --- | --- |
| `restructure.map` | Needed |
| A list of names, `restructure*.names`, comes into force: it is new without the line `staged`, or loses that line | Needed, even if nothing else changes |
| A list in force changes, or goes, also out of force | Needed, but for the next two rows |
| Only its comments and empty lines | Not needed |
| It only says where more names go, and no source of the base has a word that fits one | Not needed. `restructure check` asks for such a line whenever a file that a move has divided gets a new kind of definition |
| A list that isn't in force: new, changed or deleted | Not needed |
| A list can't be read, in the base or in the candidate, or has other characters in its name than letters, digits, `.`, `_` and `-` | Needed |

## What has to be there

The list is the tool's own, from its tables, the corpora's one definition, the hot functions of each program and the
candidate's tree. It doesn't come from the reports. Nothing that the base has may be missing there: no entry of the
inventory, no C++ fixture, no hot function and no corpus. So the list can't shrink with the candidate.

| Evidence | Each exactly once | Compared with |
| --- | --- | --- |
| `move` | Nothing is left to move, and a second run changes nothing | |
| `code` | The machine code of five programs | the *renamed* parent, or the unchanged one if there is none |
| `hot` | Each hot function of each program, with its address in both | the *unchanged* parent |
| `objects` | Eight corpora at `-O0` and at `-O2`, with as many units as they have | the unchanged parent |
| `linked` | Ten inputs, linked by `buster-ld`, by `buster-ldc` that has only the daemon, and by its fallback | the unchanged parent |
| `cxx` | Tokens and declarations of each C++ fixture, and what is said of those that are refused | the unchanged parent |
| `times` | Two clean builds and five edits | the unchanged parent |
| `speed` | The full comparison of a program, if one of its hot functions isn't shown to stay where it is | the unchanged parent |
| `test` | Each check that is run by hand and that no timing shows | |

**The pairs matter.** If the renamed parent and the candidate both lie 64 bytes away from the unchanged parent, their code is
the same, and still nobody has timed it. So `hot` takes the unchanged parent, and a function that has moved asks for the
timings.

**It refuses** what is missing, there twice or not on the list. Also a report that has changed or was cut short, one of
another base or tree, a program or corpus whose hash differs between two reports, and a result that isn't good: other
code, a row that is over or undecided, a slower build.

**The renamed parent has other names and nothing else.** `names.patch` has to make exactly its tree. In each line that it
changes, all the programs' old names become the new ones, and every other byte stays. It adds and deletes no file and
changes no mode.

**Each result speaks for itself.** Its own report has to name the programs with their hashes, the files of the C corpus or
what the linker linked, and for code, objects and build times the toolchain. Another report's word doesn't count.

**Only one thing may stay open:** the wall time of the two clean builds, whose CPU time then decides
([why](build.md#comparing-build-times)). The check counts them as *open*.

**An exception by the owner** is a line in `receipt.txt` with a link to the comment that accepts it, for a row of `speed` or
`times` alone. `check` prints it as *not good*:

```text
exception speed buster-ld letter-synth_o https://github.com/buster14a/buster/pull/NUMBER#issuecomment-ID
```

**What it can't show** is that the reports are genuine. Whoever reviews the pull request looks at that, and at changes to
`receipt.c` itself, since the queue runs the candidate's.

## The reports

Each tool ends its report with lines that begin with `evidence`: the revisions, the programs and corpora with their hashes,
and the results. The rest is for people.

**The check reads neither exit statuses nor other text,** so whatever makes a tool fail has to be in its evidence. A result
says it by its verdict. If a tool's own control has failed, its report ends with `evidence void REASON` instead of
`evidence end`, and the check refuses it with all its results.

| Report | Command |
| --- | --- |
| `code` | `same-code --strict revisions DIR RENAMED HEAD` ([guide](same-code.md)). With `--strict` it says whether the code is the same |
| `hot` | `same-code revisions BUILT BASE HEAD`. Without `--strict` it says where the hot functions are. The next three read `BUILT` |
| `objects` | `wf_gates --only build,objcheck --parent-cc BUILT/base.out/buster-cc --parent-opt BUILT/base.out/buster-opt --candidate-cc BUILT/head.out/buster-cc --candidate-opt BUILT/head.out/buster-opt` ([guide](wavefront-checks.md#the-object-checker-wf_objcheck-5837)) |
| `linked` | `wf_bench --linker outputs BUILT COMPARISON` ([guide](linker-comparison.md)) |
| `cxx` | `wf_cxx_check --same BUILT src/samples/compiler/cxx` ([guide](cxx.md)) |
| `times` | `wf_bench --build-times report DIR` ([guide](build.md#comparing-build-times)) |
| `speed` | `wf_bench --linker report DIR` for the linker, `wf_bench --sweep report DIR` for a driver ([guide](wavefront-timing.md)) |
| `move`, `test` | `receipt run REPORT KIND ITEM COMMAND...`, for any command whose exit status says it |

Use both pairs of drivers from the `hot` run for `objects`. `same-code` builds without debug information or the
line-based layout of `buster-cc`, so a fresh build by `wf_gates` can have different hashes even on the same tree.

## The queue's part

Most checks run in the merge queue, so no report can hold them. `receipt queue STEPS.tsv` reads the list of the run's steps
and compares it with [the inventory](ci.md#the-inventory). Each entry has one category:

| Category | Entries | What shows it |
| --- | --- | --- |
| In the queue | Those with a step of the queue's run | One of its steps succeeded, and none failed. A job that succeeded and skipped the step shows nothing |
| Before | Tools that are run by hand | A report, or the timings |
| Only under a condition | The 9700X's jobs, and workflows that the queue doesn't start | The reason, which the tool names. That the 9700X's jobs didn't run is checked too |

- **An entry without a category is refused.** A new way to run a check needs a line in the table `ways`, unless its workflow
  is one that the queue never starts.
- **`ci/qualification`, `ci/coverage` and `ci/receipt`** are the job that asks. Its success can't be asked for while it runs.
- **Every candidate gets the list.** Only one that [needs a receipt](#when-its-needed) is refused by it.

## Tests

`build/receipt --self-test` makes a small repository and a good record, and then one fault after another: each has to be
refused in its own words. Taking any single refusal out of the tool makes the self-test fail. CI runs it with the glue's
fixtures in `9700x.yml`.
