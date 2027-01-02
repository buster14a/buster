# ci

Run commands and resolve source paths from the repository root. Follow the
[shared agent rules](../../AGENTS.md), including the 9700X lock and `cores`
requirements. [Command index](README.md).

## Every main revision

Every change reaches `main` through the merge queue (#1430). The queue's
candidate runs the complete hosted contract on its exact commit before it
merges: every row and sanitizer, the vector pool, the Wavefront gates' items,
the performance readers' job, the two fuzz items, the Clang Static Analyzer
and the auxiliary workflows its change touches. Documentation-only changes run
it too.
A push to `main` runs no checks (the owner's decision on 2026-11-10). Each
candidate takes its own run-id concurrency group. PRs still cancel only their
own superseded runs, and the hardware lock still serializes the 9700X.

Do not add a push trigger or a candidate path filter. Do not treat a
successful PR run or Measurement storage as a candidate's own hosted rows, and
don't let native-evidence reuse suppress them. `changes --self-test` checks the
triggers, concurrency and hosted-scope policy with counterexamples, a restored
push trigger among them. `src/tests/tools/ci/evidence-fixtures.c` nightly checks the candidates' evidence
and coverage. Before the queue, every push ran its own hosted rows (#1271):
the plain rows in the nightly mode (#2057), and the full matrix before it.

## Early hosted feedback and reproductions (#1427)

The early step, which ran a fixed C driver corpus at the start of each plain
item before its suite, and the advisory affected-test plan went with the C
compile path (#5156). The records
and their reproduction remain.

`src/buster/tools/ci/feedback.c` records each item's build and suite. Each record holds:

- the log and the exact inventory and runner arguments (`command.sh`,
  `selected.tests`);
- the revision, configuration and flags;
- the CPU (`cpu.txt`) and the draw's probe answers (`probe.txt`);
- the tool pins and the apt manifest;
- retained failing cases;
- `result.tsv`, which tells a product failure from an infrastructure failure
  and an incomplete run (a cancellation or a timeout, which never passes). A
  shard that the costs' deal gave none of a non-empty inventory's commands
  passes: shard 1's time outside the suite (`first-shard`) can exceed a short
  inventory's share, as it did on three rows when #5156 left 25 headings. A
  runner that read no command at all stays incomplete. `src/tests/tools/ci/feedback.c`
  (a glue fixture) checks each classification with a stand-in compiler.

The item uploads the records as `feedback-ROW-SANITIZER-O3-shardK-ATTEMPT`.
To replay one, check out its `revision` clean and run `bash
/path/to/artifact/reproduce.sh` on Ubuntu 26.04:

- The CPU must pass the vector probe (`src/buster/tools/ci/vector-probe.c`). A `native`
  record needs the recorded CPU model too.
- It uses the original run's prepared offline inputs through `gh` while
  they're retained. Otherwise it acquires them again and refuses an apt closure
  that differs from the record.
- It then runs the item's setup and build steps in order, and the recorded
  command.

A full rerun on GitHub is `9700x.yml`'s `full` dispatch. Locally,
`feedback run DIR full` runs the whole inventory through `parallel` with
the same records:

```sh
clang -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing src/buster/tools/ci/feedback.c -o /tmp/feedback && BUSTER_COMPILER=build/compiler /tmp/feedback run build/feedback full --jobs 4
```

## Opt-in GCC torture classification

`.github/workflows/gcc-torture.yml` is an optional GitHub-hosted Ubuntu 26.04
job for the pinned GCC 13.2.0 `execute` slice ([#5637](https://github.com/buster14a/buster/issues/5637)).
It runs only on `workflow_dispatch` or when the `gcc-torture` label is added to
a pull request; it has no push, schedule or merge-queue trigger and is not in
the required aggregate or `correctness.tests`. It restores the pinned hosted
tools, builds `buster-cc` and `buster-opt` for the AVX2 (`v3`) host, fetches
the archive by its pinned SHA-256, runs `src/buster/tools/ci/gcc-torture.c`'s
self-test, classifies all 1,680 programs with both drivers and the Clang/GCC
references, verifies the result table, and uploads the summary and TSV. The
[gcc-torture guide](gcc-torture.md) has the pin, commands, directives, patch
actions and result columns.

## Opt-in Bend pinned C execution

`.github/workflows/bend-exec.yml` is an optional GitHub-hosted Ubuntu 26.04 job
for [Bend](https://github.com/bendlang/bend)'s pinned C workloads
([#7183](https://github.com/buster14a/buster/issues/7183)). It runs only on
`workflow_dispatch` or when the `bend-exec` label is added to a pull request;
it has no push, schedule or merge-queue trigger and is not in the required
aggregate or `correctness.tests`. It restores the pinned hosted tools, runs
`src/buster/tools/ci/bend-exec.c`'s self-test, builds `buster-cc` and
`buster-opt` for the AVX2 (`v3`) host, fetches and verifies the pinned external
Bend checkout (`6dda2093ab084e21529e1906b3d0e55b8b5ebe50`), runs the
hand-written C and Bend-generated C groups in separate steps against Clang and
both Wavefront drivers (starting with the lexer by default, with `all`
available for the full 17-program group), verifies both TSV tables, and uploads
the tables, summaries, self-test log and license notices. The
[bend-exec guide](bend-exec.md) has the manifest, classification rules and
commands.

## The merge queue

`9700x.yml` runs on `merge_group` (`checks_requested`, main, no path filter),
the merge queue's candidates (#1430). Main's ruleset requires the queue with no
bypass, and the checking workflows have no `push` trigger: a push to main runs
no checks, since the queue tested it before it landed. One that changes a file
which decides a hosted cache's key seeds the new entry
(`prepare-hosted-tools.yml`; [CI guide](../ci.md#the-merge-queue)).

- **What a candidate runs.** The full hosted contract on its exact commit,
  documentation alone included:
  - the vector pool, one item per configuration (#5464; it replaced the
    `native` plain row, and the `x86-64` rows are gone with the scalar host,
    #2924);
  - the Wavefront gates' items `w1` to `w3`, `m1` and `t1` in the drawn `wavefront`
    row (#5466, #5467, #5966; a pull request runs `w1` to `w3` alone, without
    the `calls` gate and without `w1`'s comparison with the AVX2 version);
  - the same gates for the AVX2 version, `v3-1` to `v3-4` and `v3-6` in `hosts.yml`, and
    `fw1`'s campaign, `v3-5` (#6270; [not on a pull
    request](../ci.md#queue-only-checks));
  - the performance readers' one job and the CI glue fixtures (#5464);
  - two fuzz items in one drawn job, `fl1` (the expanded linker libFuzzer entry,
    override and crash/replay proof) and `fw1` (the Wavefront C17 libFuzzer
    target and its crash/replay proof), drawn in parallel (#4616, #5468);
  - the Clang Static Analyzer job, which also analyzes `buster-ld` and the
    Wavefront drivers and gates `wf_cc.o`'s glibc references (#5465).

  It takes its own run-id concurrency group. Like a pull request's run, it
  stops at its first failure (the owner's choice on 2026-11-12):
  - its tests, fuzz items and Wavefront gates wait for the selector, the
    policy and verified tool preparation. All three start with the run. The
    preparation used to follow the selector, and the gates of a candidate and
    of a pull request began about 22 s later for it (30 runs each, December
    2026);
  - its rows, shards, vector draws, Wavefront draws and fuzz items' draws fail
    fast, each within its own matrix, and a fuzz item stops at its first failed
    step;
  - each shard stops at its first failing command (`parallel --fail-fast`,
    #2703), as a pull request's does;
  - once its test rows, fuzz items or Wavefront gates have failed,
    `stop-tests`, `stop-fuzz` or `stop-wavefront` cancels its run, and
    `stop-analyze` does so for a failed analyzer job (#2703, #5466); its
    aggregate then fails at once rather than after the other matrixes.
  It never uses the 9700X (`hardware=skip`, reason `merge-group`).
- **Selector.** `changes --event merge_group --files LIST --base-root BASE
  --workflow .github/workflows/9700x.yml` is its profile: `code`,
  `measure=all` and `performance`, whatever it changes. LIST is the
  candidate's own change, `HEAD^1..HEAD`, which picks its `auxiliary`
  workflows. BASE holds `HEAD^1`'s version of each changed file it has.
- **Auxiliary workflows.** The candidate calls `build.yml` (job
  `auxiliary-NAME`) where its change touches a path in that workflow's
  `pull_request` list; `build-pgo.yml`, `selfhost.yml` and `tier1-problem.yml`
  went with the C compile path (#5156). The selector
  reads the list from the workflow. A CMake file whose change is to comments
  alone touches none (`changes_comment_only`; [the CI guide](../ci.md)). A
  pull request runs them from their own triggers.
- **Invalidated candidates.** The `stale` job (`bash src/buster/tools/ci/nightly-worker.c stale
  DIR`, decided by `nightly stale --run RUN < CANDIDATES`) and
  `.github/workflows/cancel-destroyed-queue.yml` (on `merge_group: [destroyed]`)
  cancel unfinished candidate runs whose branch GitHub deleted or moved and whose
  commit isn't on main. Neither gates, and a failed read cancels nothing.
- **Aggregate.** The required aggregate passes a candidate only through its
  coverage step, `bash src/buster/tools/ci/nightly-worker.c coverage DIR`. That step reads the
  run's jobs and runs `nightly coverage --run RUN < FACTS`, which needs:
  - the performance readers' job, `First-party performance readers` (#5464;
    a native plain verdict, which it needed until then, counts for nothing);
  - the vector verdict;
  - the Wavefront gates' verdict, `Wavefront gates / Vector row verdict
    (wavefront)` (#5466, #5467);
  - the fuzz items' verdict (`fl1` and `fw1`, drawn on AVX-512 runners through
    `drawn.yml`, #2924, #5468);
  - every job of each auxiliary workflow the selector named
    (`--auxiliary "$AUXILIARY"`), but its draws' skipped ones, and its drawn
    job's one verdict; and none of the others;

  all completed and successful. `qualification.c` reads the step's outcome
  (`COVERAGE_RESULT`); no other event runs the step.
  The collector checks the complete declared job count across every API page
  before emitting facts. Truncated or malformed pages and inconsistent totals
  are incomplete evidence, retried within the existing bound before failing;
  successful row verdicts cannot compensate for an omitted auxiliary job.
- **Record and credit.** The coverage record has purpose `queue`, and its
  `pr_head` is the merge's second parent. The nightly's evidence glue, run
  listing and harvest accept the candidate's runs of the same commit. Once
  one is credited, the report lists the states without a passing candidate run
  as coverage gaps.
- **Hotfix entry.** Label a pull request `hotfix` to queue it without waiting for its own rows. `hotfix.yml`
  reports `Integration qualification` passed when the label is added, and `9700x.yml` skips the aggregate on the
  pull request's later pushes. Its candidate still runs everything. Use it for fixes that must land fast: a
  hotfix that fails does so in the queue, where it costs the entries behind it a rebuild.
- **Accounting.** `ci-timings.yml` reports outcomes separately from candidate
  fate (merged, live, confirmed invalidated, unknown), all collected attempts'
  runner-minutes, feedback/completion-proxy latency and hosted job queue waits
  (`timings --accounting`, #2034). Failed reads do not prove invalidation.
  Phases come from step-name prefixes: name a check `Check`, `Test`, `Keep`,
  `Qualify`, `Audit`, `Exercise`…, and an artifact step `Keep the`, `Upload`
  or `Publish`. `src/tests/tools/ci/timings.c` fails if a step of the policy job (the
  first useful feedback) is not correctness, and lists every workflow step
  name `timings --classify` leaves unclassified (#5151).
- **Policy pins.** `changes --self-test` pins the trigger, the concurrency
  group, the selector's routing, the auxiliary calls and the aggregate's
  coverage step. Its mutants include a path filter, another branch or type, a
  shared slot, a skipped selector or coverage step, an auxiliary workflow never
  called or not awaited, and its list unchecked.
- **Campaign shell resolution.** The hosted policy job builds
  `src/buster/tools/ci/campaign-step.c` into `$RUNNER_TEMP/campaign-step-bin`, appends that
  directory to `$GITHUB_PATH`, and invokes a step through
  `shell: campaign-step {0}`. The preparation and measurement jobs install and
  use the same shell from PATH, which the runner resolves before launching a
  step.

- **One return per function.** The policy job's `Check one return per
  function` builds `src/buster/tools/ci/single_return.c` with `clang` and runs `check`
  over every tracked C file under `src/` (#5182), but for the samples and the
  programs in `src/tests/tools/ci/`. It lexes each
  file, skipping comments, literals and directives; each `#elif`/`#else` arm
  starts from its `#if`'s state, and `#endif` resumes from the first arm's end.
  A function body with more than one `return`, or one before its end, fails
  the check, which prints each with its line; `list` prints them as
  `path function`. From the repository root:
  ```sh
  clang -std=c17 -O2 -Wall -Wextra -Werror -o build/single_return src/buster/tools/ci/single_return.c
  git ls-files -z -- 'src/*.[ch]' ':!src/samples' ':!src/tests/tools/ci' | build/single_return check
  ```
  The path list is NUL-separated on standard input; a terminal or empty input
  fails promptly with that piped command instead of waiting or passing an
  empty scan.

- **Layout rules.** The policy job's `Check the coding style's layout rules`
  builds `src/buster/tools/ci/style.c` with `clang`, runs its samples (`style self-test`) and
  then `style check src/buster/tools/ci/style-allowed.txt` over every tracked path
  (#5338, part of #5337). In C files under `src/`, with the same two exceptions, it checks
  `braces` (a block for every `if`, `else`, `for`, `while`, `switch` and `do`),
  `brace-line` (the opening brace of a function, statement or type body starts
  its line; `else` gets a line of its own), `statements` (nothing after a
  statement's `;` on its line, bar the `break;` that ends a one-line `case`
  arm), `fields` (one field a declaration, one enumerator a line), `tabs`,
  `goto` and `macros` (the `BUSTER_` prefix; a fallback `#define NAME` under its
  own `#ifndef NAME` and a lower-case name, which renames an identifier as
  `#define main tool_main` does, aside). `paths` fails a repository path
  with a file extension that those files' comments or a Markdown file name and
  Git doesn't track, also one without its `src/buster/` or `src/` in front (`linker/gc.c`, `tests/lane.c`); a path inside a longer one (a URL, another repository's)
  or with a component in capitals (`NAME.c`) is not read as one. Macro bodies
  and string literals aren't checked.
  The allowlist's lines are `rule path count`: the most breaks of the rule the
  file may have. A file with more, or with breaks and no line, fails, as does
  a line whose file passes its rule, so the list only shrinks; a line higher
  than its file needs is only reported. `style show` prints every break as
  `path:line: rule: what`, and `style list` the counts in the allowlist's
  format. After fixing a file, lower or remove its lines in the same change.
  `style lines PATH` prints clang-format's `--lines=N:N` arguments for PATH's
  breaks of `braces`, `brace-line` and `statements`, so that
  `clang-format --style=file:src/buster/tools/ci/style.clang-format $(git ls-files -z | build/style lines PATH) -i PATH`
  lays out those lines and no others (#5353 did the wavefront engine so, its
  machine code unchanged); run it again until it prints nothing.
  From the repository root, the local invocation is:
  ```sh
  clang -std=c17 -O2 -Wall -Wextra -Werror -o build/style src/buster/tools/ci/style.c
  git ls-files -z | build/style check src/buster/tools/ci/style-allowed.txt
  ```
  A terminal or empty input is refused promptly with the full piped command
  instead of waiting or treating an empty scan as a pass; `style self-test`
  does not read standard input. `src/tests/tools/ci/source-checks.c` checks terminal
  stdin (a PTY), `/dev/null`, an empty pipe and valid piped input for both
  checks in the `glue` job; run it locally with
  `clang -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing src/tests/tools/ci/source-checks.c -o
  build/source-checks` and `build/source-checks build/style build/single_return`.

[The merge queue](../ci.md#the-merge-queue) has the details and the ruleset's
settings.

### Will a queued change conflict with mine?

`queue-conflicts` says so before the change lands (#6513). Run it when you
follow up on a claim, before a long 9700X sweep, and before you queue:

```sh
clang -std=c17 -O2 -Wall -Wextra -Werror -o build/queue-conflicts src/buster/tools/ci/queue-conflicts.c
build/queue-conflicts --local       # committed HEAD against origin's main and the visible queue before opening a PR
build/queue-conflicts PR            # --quiet PR prints only a conflict, once for each head and queued change
build/queue-conflicts --at MAIN HEAD PEER...   # offline: commits that this checkout has, the queued heads in order
```

- **Before publication**, `--local` checks the committed tip of a full checkout.
  It reads the remote refs and fetches into the temporary repository. It needs
  no PR number, pushes nothing and ignores uncommitted changes. A shallow or
  partial checkout can give an unknown result. Once queued, use the PR number
  so the check can stop at your own candidate.
- **Its answer** names each queued change ahead of yours that conflicts, its
  place, the paths, and which comparisons of your head the resolved source may
  need again. A conflict with `main` hides the others. Exit status: 0 none, 1 a
  conflict, 2 a wrong command, 3 unknown.
- **Git's merge engine decides,** in a temporary bare repository without a work
  tree, hooks or your configuration. A file in both changes is no conflict, and
  nothing of a pull request is checked out or run.
- **It holds for one head, `main` and queue,** which it prints. If one of them
  moves while it works, it starts again, and after three tries says unknown.
- **It sees the queue by its candidates' branches,** so a change that waits
  without a candidate is missing. A stacked pull request counts with what it is
  stacked on.
- **It is advice.** It takes nothing out of the queue and changes no branch. A
  clean answer doesn't replace the queue's candidate, and a conflict can go away
  when the change ahead fails.

### Would a refresh change what lands?

For an open PR against `main`, compare its published head and your proposed
commit against the same fetched base. Use the actual PR number in place of
`123`. The two commits must be available locally.

```sh
git fetch origin main
git fetch origin refs/pull/123/head
build/queue-conflicts --compare origin/main FETCH_HEAD HEAD
```

The tool resolves the three commits, prints their IDs and merges each head
into the base in its temporary repository. Exit 0 means the two clean merges
give the same Git tree, including file names, modes and contents. Exit 4 means
the trees differ, 1 means a conflict, 2 means bad arguments and 3 means the
answer is unknown. A shallow checkout can lack the required history.

This compares committed content only. It cannot see uncommitted changes,
queued peers, required history or reviews. Recheck if the refs move. A matching
tree helps avoid a [refresh-only push](agent-sessions.md#pr-updates).
It gives no credit for another revision's CI or measurements.

### Which pull request goes next?

**The merge queue has a manager: Dot,** an automatic task of the owner's on ChatGPT. It reviews pull requests and adds what qualifies to the queue.
`queue-plan` tells it which one goes next, and why each other one doesn't (#6978):

```sh
clang -std=c17 -O2 -Wall -Wextra -Werror -o build/queue-plan src/buster/tools/ci/queue-plan.c
build/queue-plan plan FACTS RECORD                # FACTS: what was observed, `-` for standard input. RECORD: what the owner has directed
build/queue-plan plan --now TIME FACTS RECORD     # a replay
build/queue-plan record RECORD                    # checks a record and says which lines apply
```

Exit status: 0 a plan, also one that admits nobody; 2 a wrong command; 3 no plan, since one of the files can't be relied on.

- **It only reads the two files.** It starts no program and opens no connection. So it queues nothing, takes nothing out, merges nothing and sets no
  label. Whoever follows the plan does that.
- **It qualifies nobody.** It asks for the same evidence as before and has no way around it. Priority orders what qualifies.
- **The queue stays as it is.** Its entries keep their order, and an admission is for its tail. It still tests every candidate, with every gate.
- **The same facts give the same plan,** in any order, also if one was delivered twice.

#### What has to be shown

All of it for the exact head, and the plan names it in the `evidence` line of each admission:

| What | Refused as |
| --- | --- |
| The pull request is open, no draft, and goes into `main` | `state` |
| Both required checks succeeded in the last attempt of their last run: by GitHub Actions, of `9700x.yml`, on a merge of this head. An earlier success doesn't stand in for a last one that tested something else. `hotfix.yml`'s report is no test and doesn't count | `ci` |
| The last independent verdict is **REVIEW CLEAR**, and no BLOCKED is open, on this head or an older one. Only its own reviewer's later CLEAR ends one, or somebody else than the author who has seen the finding resolved | `review` |
| For each timed program that this head changes, and for the build times if it changes the build or the files' structure: [one whole comparison](#profiles) on the 9700X in which every row is within its limit. Or it changes none of them, and that is said | `9700x` |
| It merges into `main` as `main` is now | `main` |
| If it needs [a receipt](receipt.md#when-its-needed): [its measured base and tree](../ci.md#the-merge-queue) are `main` now and the merge's tree | `measured-base` |
| If candidates of this head have failed: for each one, somebody has shown since what that very run failed over, and that it wasn't this pull request. The facts have as many exits as GitHub counts | `candidate` |

<a id="profiles"></a>**A comparison counts whole or not at all.** It is one run of `wf_bench --sweep`, `--linker` or `--build-times`, or for `runtime` one set of
paired runs, with one manifest: finished, at every placement, with every copy, with each cell that was over timed again, and with one result for each of its
rows. Two halves of two comparisons are none. The profile says which rows it needs:

| Program | Profile | Rows | For |
| --- | --- | --- | --- |
| `buster-cc`, `buster-opt` | `full` | all eight corpora | big units, or a change that can touch everything |
| | `text` | `sqlite3,shell,lua33,musl1336,ctest220` | the lexer, the preprocessor, a large change |
| | `default` | `sqlite3,shell` | [any other](wavefront-timing.md#when) |
| `buster-cxx` | `full` | `headers` | |
| `buster-ld` | `full` | 20 links, 15 relinks and the mean of the noisy rows | |
| | `links` | the 20 links | only [what can't touch the relinks](linker-comparison.md) |
| `builds` | `full` | seven builds, each by wall and CPU time: `release-wall`, `release-cpu` and so on for `develop`, `base`, `system`, `arena`, `import` and `lower` | [the build or the files' structure](build.md#comparing-build-times) |
| `runtime` | `full` | `speedtest1`, `radbin`, and Lua's scripts `lua-arithmetic`, `lua-calls`, `lua-closures`, `lua-strings` and `lua-tables` | what `buster-opt` generates ([#5520](https://github.com/buster14a/buster/issues/5520)) |
| | `same-objects` | none | a change of `buster-opt` that compiles these programs to the same objects |

A profile other than `full` needs its reason. A program that changes without a profile is refused, and so are two profiles for one and a name that isn't here. A
change of code that both drivers compile needs both. A change of `buster-ldc` is one of `buster-ld`, whose relinks time it. A row that the program doesn't have
spoils the comparison.

**What `buster-opt` generates is a class of its own, too.** Each change of `buster-opt` needs a `runtime` profile beside its sweep. `same-objects` needs the report that
shows it.

**Build times are a class of their own.** They're needed for a change of `build.sh`, CMake or the flags, of where files and definitions are, or of which
headers the units share. Such a change can leave every program as it is and still make each build slower, so equal code says nothing
about them, and neither do the lines `Measured-Base` and `Measured-Tree`. Each statement of what a head changes says it for the builds too. For a change
that needs [a receipt](receipt.md#when-its-needed) they're always needed. All fourteen results have to be within 1% by the upper end of their interval. Only the
wall time of the two clean builds may be `open`, once the comparison is finished. A comparison counts for the head that it built and for no other.

**The 1% gate is the timing tools' own:** 1% for each corpus and row, and 2% for the linker's 18 noisy rows, which together have 1%. Without that mean a
noisy row has 1% too, and a mean that isn't of all 18 is none. Lua's scripts have 2% each by #5520, since placement alone moves some of them by more
than 1%. The planner knows the rows and the limits, the facts can't bring others, and the self-test compares them with those of `wf_bench`, and the scripts with
those of `wf_opt_bench`. A second comparison doesn't hide a first one that was over. One that is claimed for two heads or bases counts for neither.

**The candidate's own run comes after all that.** Each admission says `candidate=still-to-run`.

#### The order

1. What the owner has prioritized, in the order in which the owner did.
2. `breakage`: a run shows that `main` or CI is broken, and this repairs it.
3. `first`: a correctness regression that a run, an issue or a review shows, or two or more open pull requests wait for this one.
4. `next`: performance that a record shows, or compatibility that an issue, a record or a review shows.
5. `ordinary`: the rest.

- **In a class, whoever was ready first goes first,** and at the same time the lower number. Ready is when the last of the evidence came. A new head
  begins anew.
- **Nobody starves.** Every four hours of being ready lift a pull request by one class, up to `first`. After eight hours, only a breakage and the
  owner's word pass it, and whatever is ready even longer.
- **An author's word lifts nothing,** and neither do a predicted speedup, a model's name or many comments. The plan notes what an author claims.
- **One that doesn't qualify keeps nobody,** however urgent it is.
- **Two that conflict, or do the same, go one after the other:** the better one now, and the other one once that has landed. Git has to have merged a
  candidate with everything that goes before it. If nobody has tried, it waits as `unmerged`. If something that does the same has landed, somebody has
  to say whether this one is still needed.
- **A pull request that needs another one** waits until that has landed and its own head has it. So the evidence is for both together.
- **No more than eight** are in the queue by the plan. It builds as many at once, and further back a more urgent one couldn't pass.

#### Collecting the facts

`queue-facts` writes the file, in a checkout of the repository with `gh` signed in (#6984). It takes about 50 s for 46 open pull requests:

```sh
clang -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing -o build/queue-facts src/buster/tools/ci/queue-facts.c -lm
build/queue-facts collect --with SAID --record RECORD > build/facts.tsv    # both options can be left out
build/queue-plan plan build/facts.tsv RECORD
build/queue-facts changed origin/main HEAD                                 # for an author: what a change needs timed, by its paths
```

Exit status: 0 the facts; 2 a wrong command; 3 no facts, since something couldn't be read, or `main` or the queue kept moving while it read. Then it
prints none.

- **It only reads:** `gh api PATH`, which is always a GET, and Git, whose fetches go into a temporary repository. No file of a pull request is checked out or run.
- **It guesses nothing.** What is unclear is left out, and a line with `#` at the top says so. The planner then refuses. A pull request that has no history in
  common with `main` is left out whole, so that nobody can stop the reading with one.
- **It decides nothing.** Whoever admits looks again at the head, `main` and the queue right before, as [below](#what-the-manager-does-with-a-plan).

**A CLEAR on GitHub lets nobody in by itself.** All agents write there by one account, and what a comment says of its session proves nothing. It counts if the
manager's own file has a `review` line for it, with the comment, the commit and the time. The collector then checks that the comment still says so.
It lists the CLEARs of today's heads that nobody has confirmed, as lines to copy for those whose reviewer the manager knows. A BLOCKED or INCOMPLETE counts at once.

**A check belongs to its own attempt.** That attempt's log says which merge it checked out, and GitHub's commit has to have the same two parents. The job has to have
the check's number and name, and this head. A success without all that counts for nobody.

**What a head changes** it finds by paths: a program changes if a file that its unit includes, on either side, differs. Of the last 45 merges
on December 29, 2026, it finds such a program in 32, and in 28 of these people had timed just the programs that it names, C++ aside. From there it names the
[profiles](#profiles) that need no judgement:

| Profile | If |
| --- | --- |
| `buster-cc` and `buster-opt` with `full` | `drivers.flags` or `build.sh` changes |
| the same with `text` or `default` | up to 1,000 lines of the drivers' sources change, with the lexer or the preprocessor or without. Above that it names none, and the manager decides between `text` and `full` |
| `buster-cxx`, `buster-ld` and `runtime` with `full` | always, if the program changes, and `buster-opt` for `runtime` |
| `builds` with `full` | `build.sh`, CMake or `drivers.flags` changes, the change [needs a receipt](receipt.md#when-its-needed), a source is gone or has moved, or a header outside of `compiler/` is included differently |

- **It can't see** that a definition has moved between two files that stay, that a change leaves the machine code or the compiled programs as they were, or that
  the relinks can't be touched. That is for the manager's own file.

**A comparison counts only with its evidence.** The collector looks into the records that the pull request's text links to, on `main` of buster-performance, and reads the
reports of `wf_bench` there. For one that would let something in, the record needs:

- **its `manifest`,** whose hash is the comparison's identity: both commits, the corpora, the driver's flag, and one program of each side at each placement;
- **its samples,** in `raw/` beside the manifest, in an archive (`.tgz`, `.tar.gz`, `.tar.xz`), or taken off `main` by `archive.sh`, whose `ARCHIVED.tsv` has their blobs;
- **its file `machine`** beside the manifest, or in the archive with the samples: it has to name the Ryzen 7 9700X.

`wf_bench report` leaves all of them in its directory. **The collector then lets `wf_bench`'s own code read the samples again.** What that prints has to be in the report
letter for letter, the report may have no result beyond it, and the facts are taken from there. So a lost sample, one of another comparison, an omitted retest and a
changed or added number show. If the record has two recordings of one comparison that differ, as from two machines, it counts for neither. The collector names
the report and what is wrong at the top. One that failed counts against the head in any case, but the owner's exception for it needs the same evidence. For the date it asks for the last change of the
report up to the commit that it read, which the fact names.

**How a pull request left the queue** isn't in GitHub's REST API. A person's removal is `MANUAL`. The queue's own is `CI_FAILURE` or `CI_TIMEOUT` if the last candidate's run
says so, and otherwise unknown, which holds it.

**`--with` is what only the manager can say:** a file of its own that nobody else can write (`chmod 600`), with facts in the form below. It takes `review` with a
CLEAR, `resolved`, `changed`, `measure`, `same`, `depends`, `alternative`, `retry` and `task`, and nothing else. For the `runtime` of what `buster-opt` compiles, which `wf_bench` has no report
for, it takes `comparison` and `result`, too. Each `changed` or `measure` replaces the collector's own line for that head. Most kinds name the head,
so an old line does nothing once there is a new one.

#### FACTS

One fact a line, its fields separated by tabs. Times are GitHub's (`2026-12-29T17:39:07Z`), commits have all 40 digits, and `#` begins a comment. A line
that isn't one of these, in exactly this form, voids the plan. So does an observation that is partial or older than 15 minutes, a time to
come, a queue with a gap, one that lists what has left it since, and a wrong count at the end.

| Line | Fields | Read from |
| --- | --- | --- |
| `observed` | `1`, when the reading began, `buster14a/buster`, `main`'s commit, `complete` or `partial` | *complete* only if every request succeeded, to its last page |
| `pr` | number, head, merge base with `main`, target, `open`, `draft` or `closed`, `map` if merging it into `main` needs [a receipt](receipt.md#when-its-needed), `-` if not, `unknown` while it has a conflict, its author's session, how often it left the queue | `pulls/N`, `pulls/N/files`, `git merge-base`, and the count of all `removed_from_merge_queue` in `issues/N/timeline` |
| `check` | number, head, check, its workflow's path, its app's number (`15368` is GitHub Actions), conclusion or `pending`, its end or else its start, `RUN.ATTEMPT`, the check's own number, and the two parents of the merge that it tested: `main`'s commit and the head | `commits/HEAD/check-runs?filter=all`, `actions/jobs/CHECK` for run and attempt, `actions/runs/RUN` for the path. The parents are in the log of a job that checks out: `HEAD is now at ... Merge HEAD into MAIN`. The run's own `pull_requests` has today's |
| `review` | number, the commit that the verdict names, verdict, time, reviewer, comment | the comments, on all heads. A CLEAR only if the manager knows who has looked: the footer says it, and all agents post as the owner's account |
| `resolved` | number, the comment with BLOCKED, who has seen it resolved, time, where | a reviewer's or the manager's own look at the finding. The author's word is none |
| `changed` | number, head, the timed programs whose code changes, with commas, or `-`, then `builds` if it changes the build or the files' structure or else `-`, then `paths` or `same-code`, what shows it | the files that differ, or for the programs a `same-code` report |
| `measure` | number, head, program, `builds` or `runtime`, [profile](#profiles), why a narrow one is enough or `-` | [the rules](wavefront-timing.md#when), by what the head changes |
| `comparison` | its identity, program, `builds` or `runtime`, head, base, `finished`, `unfinished` or `void`, placements, copies of each build, retests as `DONE/ALL`, its rows, its end, the record. For `builds` it's `1`, `2` and `0/0`, and for `runtime` `3`, the `25` pairs and `0/0` | the report and the manifest, from the record on `main` of buster-performance. *finished* only with `evidence end` and no `evidence void` |
| `result` | the comparison, row, `within`, `over`, `slower`, `undecided`, `open` or `fault`, ratio | the report's lines `evidence result speed`. For a build the table: `slower` if the interval begins above 1%, `within` if it ends at 1% or below, and that upper end as the ratio (`+0.87` is `1.0087`). For `runtime` the slowest placement's ratio of the medians |
| `same` | number, head, program, the comparison, SHA-256 of base and head program now, and of the two that it timed | builds of both heads. The comparison counts for this head if both pairs are equal, and for `buster-opt` its `runtime` too. For `buster-ld` it is the hash of `buster-ld` and `buster-ldc`, one behind the other |
| `merge` | number, head, `main`'s commit, `clean` or `conflict` | `git merge-tree` |
| `pair` | number, head, number, head, `clean` or `conflict` | `git merge-tree` of the two heads, for all that are cleared or queued |
| `depends`, `alternative` | number, the other's number, source | `stack` (Git's history), `review`, `issue`, or `author` |
| `contains` | number, head, a commit that the head has | `git merge-base --is-ancestor`, for the landed head of each predecessor |
| `measured` | number, head, `Measured-Base`, `Measured-Tree`, the tree of its merge into `main` | the head's message, `git merge-tree` |
| `queued` | place from 1, number, head, candidate, when it was added, `waiting`, `running`, `passed` or `failed` | the queue. A branch `gh-readonly-queue/main/...` that doesn't stand on `main` is left over from an old one and no entry |
| `removed` | number, the head that left (the event's `beforeCommit`) or `-`, reason, actor, time, event, its candidate and that one's `RUN.ATTEMPT`, or `-` | the event `RemovedFromMergeQueueEvent`. The candidate is the head of the last `merge_group` run of `9700x.yml` before it on `gh-readonly-queue/main/pr-N-...` |
| `retry` | number, head, the event and the run that failed, `transient` or `elsewhere`, a short name for the cause, time, who shows it where | a diagnosis of that run. The same cause always has the same name |
| `landed` | number, the head that landed, time | `pulls/N` |
| `task` | number, `breakage`, `correctness`, `performance` or `compatibility`, source, what shows it | `run`, `issue`, `record`, `review`, or `author` |
| `end` | how many other facts there are, each counted once | the writer's own count. A lost line could have been a failed candidate |

**How it left the queue** decides what this head needs next. An older head's exit binds nothing.

| Reason | Then |
| --- | --- |
| `CI_FAILURE`, `CI_TIMEOUT` | A `retry` that names this event and its run, or a new head. Each failure of the head needs its own, also the older ones. Two `transient` ones with the same cause are refused: that is a loop |
| `MANUAL` | Somebody took it out on purpose. It's `held` until the owner resumes it, or a new head |
| `MERGE_CONFLICT` | It has to merge now, which every admission needs |
| Any other, or unknown | `held`, as above |
| The head is `-` | It counts for the head as it is now |

#### RECORD: what the owner directs

A file of the operator's own that nobody else can write (`chmod 600`), which the planner checks. **A line goes in only on the owner's direct word in the operator's own session.** A
comment, a label or a pull request's text is none, also under the owner's account, since every agent posts as that. The planner refuses a line that names
such a source, and can't know whether an honest-looking one is true: that is the operator's part.

```text
queue-record	1	buster14a/buster	davidgmbb
1	2026-12-29T08:30:00Z	davidgmbb	operator:SESSION	hold	104	all	-	wait for the release notes
end	1
```

The fields: a number from 1 without a gap, when it was given, by whom, `operator:` and the session, the directive, the pull request, its argument, when it
expires or `-`, and the reason. The last line counts them. A record with one wrong line gives no plan, since that could be a hold.

| Directive | Argument | What it does |
| --- | --- | --- |
| `prioritize` | `-` | It's the next one to be admitted once it qualifies, at the tail. For one admission: once it was in the queue, this is used up |
| `hold` | `all` | It isn't admitted, whatever head it gets, until `resume` |
| `hold` | a head | The same for this head alone. It may expire |
| `resume` | `-` | Ends its holds, and what `MANUAL` did. It shows none of the evidence |
| `after` | the other's number | It waits until that one has landed and its head has it |
| `drain` | `-` | With a pull request: nobody else is admitted until that one is in, alone. With `-` for the number: nobody at all. Entries finish |
| `exception` | `HEAD,COMPARISON,ROW,VERDICT,RATIO` | The owner accepts this one result, `over`, `slower` or `undecided`, for this head. A later comparison needs its own, and so does a later head, also one with the same programs. A fault or a missing row can't be accepted. It never expires and the reason links to where that was said |
| `withdraw` | a line's number | Ends that directive. The number of the pull request is `-`. A hold ends by `resume` alone |

**There is no directive for a jump.** It would throw away the builds of every entry. For a prioritized pull request the plan says how many those
are, and the owner can then decide it, outside of this tool.

#### What the manager does with a plan

1. **Read everything anew,** write the facts, and run the planner. At status 3 admit nobody, and read again.
2. **Follow the `admit` lines in their order.** Before each one, look again: the pull request's head, `main` and the queue have to be those of the plan. Then
   add it at the tail, with the plan's head as the expected one. If anything has changed, begin again.
3. **Say why the others wait,** on the pull request, once for each reason. Its agent then knows that somebody has acted on it
   ([the fallback](agent-sessions.md#queueing) is for silence).
4. **The plan says nothing about what to do with an entry.** A `keep` line has what is seen: `healthy`, `failed` (GitHub takes it out), `superseded` (the pull request has
   another head) or `held` (the owner's hold came after it was queued). To take one out for such a hold is the manager's own decision, by what the owner has
   authorized it to do and for that one entry. A plan neither asks for that nor allows it.

#### An example

[The facts](../../src/tests/tools/ci/queue-plan/facts.tsv) and [the record](../../src/tests/tools/ci/queue-plan/record.tsv) of eight pull requests and one entry give this plan at
12:00. Its first line, left out here, has the time, `main` and the hashes of both files:

<!-- queue-plan/plan.tsv -->
```text
keep	1	101	1011011011011011011011011011011011011011	healthy	its candidate is running
admit	1	103	1031031031031031031031031031031031031031	breakage	2026-12-29T11:45:00Z	breakage, by run 9100
evidence	103	1031031031031031031031031031031031031031	ci=9103.1/91031@1001001001 policy=9103.1/91032@1001001001 review=comment-103 programs=none(paths: ci-tools) builds=none merge=1001001001 candidate=still-to-run
admit	2	102	1021021021021021021021021021021021021021	ordinary	2026-12-29T09:00:00Z	oldest first
evidence	102	1021021021021021021021021021021021021021	ci=9102.1/91021@1001001001 policy=9102.1/91022@1001001001 review=comment-102 programs=none(paths: documentation) builds=none merge=1001001001 candidate=still-to-run
held	104	1041041041041041041041041041041041041041	hold	by the owner's directive 1, for every head: wait for the release notes
refused	105	1051051051051051051051051051051051051051	9700x	buster-cc shell is over with 1.0130 in 5a15a15a15a15a15, and the limit is 1%
wait	106	1061061061061061061061061061061061061061	conflict	with #103, which goes first
wait	107	1071071071071071071071071071071071071071	after	#102 hasn't landed (stack)
refused	108	1081081081081081081081081081081081081081	ci	Integration qualification: no run of the tests for this head (1 of other heads, workflows or apps)
refused	108	1081081081081081081081081081081081081081	ci	Measurement storage policy: no run of the tests for this head (1 of other heads, workflows or apps)
note	108	a jump isn't planned: it would throw away every build of the queue (1), and only the owner decides that, knowing this
refused	109	1091091091091091091091091091091091091091	9700x	builds import-wall is undecided with 1.0137 in 9b19b19b19b19b19, and the limit is 1%
end	queued 1	admit 2	wait 2	held 1	refused 3
```

- **#103** repairs `main` and goes first, though it was ready last. **#102** is ready since 09:00.
- **#104** is ready longer than both, and the owner holds it.
- **#105** corrects wrong code, and one corpus is 1.3% slower. It needs a fix, or the owner's exception for this result.
- **#106** changes the same lines as #103, and **#107** stands on #102. Both wait for that one to land.
- **#108** has the owner's priority, and its green checks are for the head before.
- **#109** leaves all programs as they are, and one of the seven builds takes longer. The open wall time of the clean one is no reason.

`queue-plan --self-test` runs in the merge queue and on pull requests that change the CI tools. It has 3,300 checks: each kind of evidence taken away or
given to another head, comparisons that aren't whole, each directive, each way out of the queue, and 1,500 drawn scenarios. Every plan is made again from shuffled facts.

`queue-facts --self-test .` runs beside it, with 458 checks on a small repository, records and GitHub answers of its own, whose comparisons `wf_bench`'s own test code writes. The program that stands for `gh` there knows `api PATH` alone and fails
for anything else, so a write would show. It also compares the texts that it looks for with the sources of `wf_bench`.

## The inventory

[`src/tests/inventory.txt`](../../src/tests/inventory.txt) names every test, gate and
check, with what it proves, who runs it and how. Issues and designs use these
names ([why](../structure.md#the-inventory)). The policy job's `Check the
inventory of tests and checks` holds the file to what there is.

- **When you add** a row to `correctness.tests`, a gate or a fixture suite to
  `wf_gates`, a fixture to the glue job, or a step that runs a command to a
  workflow or an action, add an entry, or another `today` line to the entry
  whose property it proves. The file's first lines have the format.
- **A step that checks nothing** goes into the list at the file's end instead.
  Its name doesn't decide that, you do. Steps that only use an action to get,
  keep or set up something need neither (`action_prepares` in `inventory.c`
  has these actions).
- **A step is its workflow, its job's id and its name,** so the same step in
  another job is another line. A step without a name, two of one name in a job,
  and a form of YAML that the tool can't read fail.
- **When you rename, replace or delete** one of them, change its line. The
  entry's name stays.

```sh
clang -std=c17 -O2 -Wall -Wextra -Werror -o build/inventory src/buster/tools/ci/inventory.c
build/inventory check
```

It also fails on what stands there unrun: a file in `src/tests/tools/ci`, a test command
of `build/compiler`, and a workflow that is only called. For the first two it
reads the commands of the steps, the fixtures and the rows, and the sources of
the programs that these run. There a command counts, an `#include`, and a path
in a call that compiles or opens it (`reach_literal` has the functions). A
comment, a message or a longer name doesn't. A program that puts the path
together needs a line of its own, `PROGRAM: FILE`. So does a tool that nothing
runs but a person, `TOOL: OPTION FILE`.

**It reads texts and traces nothing.** A step whose condition never holds, or a
call that is never made, looks to it like any other. The results of a run are
`qualification.c`'s part.

## Buster linked by buster (#5848)

The inventory's last heading, "Link the compiler and buster-ld with buster's own
linker and run their checks", builds the `own-linker` target
([build](build.md)) and runs every `Test ...` heading of the inventory again on
the two executables it links, but the resources' program, which tests neither.
It fails if the start's code order isn't in the link, or if the two `buster-ld`s
write different bytes. It is an inventory heading rather than a step of the
build regressions, since `build.yml` runs only where the build's files change
and a linker change must run it. The plain rows run it; a sanitizer row, whose links
are dynamic, and the 9700X's prebuilt bundle, which has no objects, report it
as skipped. It took 53 s on a 4-CPU container, alone on the runner because the
headings it repeats write the same files. A new `Test ...` heading joins it by
itself.

## Clang Static Analyzer

Pull requests and merge-queue candidates each run a separate `Clang Static Analyzer`
job on GitHub-hosted Ubuntu 26.04. It checks the triggering merge revision,
including documentation-only changes. The job uses the pinned CI Clang and
the ordinary vector Release build's translation units and flags from
`build.sh print-sources` and `build.sh print-compile-flags`, plus `buster-ld`'s
unit (`src/buster/app/ld.c`, the same flags) and the wavefront
engine's drivers (`src/buster/app/cc.c` and `tests/compiler/driver.c`, with the compile flags
of `src/buster/app/drivers.flags`, #5465, #5964). It uses one
analyzer process per available CPU. Static analysis does not execute the
compiler or need an AVX-512 runner.

Each analyzer finding is a Clang error. The job finishes the sweep, fails
qualification and retains the diagnostic paths as an artifact. A candidate's
analyzer failure also stops the rest of that candidate's run. An optional
build configuration such as libFuzzer needs its own analysis invocation.
[Hosted timing evidence](https://github.com/buster14a/buster-performance/tree/4087a9e563960f17e9e1fc2729f7904e12343270/docs/measurements/merge-queue-clang-analyzer-2026-11-18).

The same job then compiles and links the wavefront drivers (`buster-wf`,
`buster-cc` and `wf_gates`, #4961) with the pinned Clang and `src/buster/app/drivers.flags`
([the wavefront guide](wavefront.md#build-commands-zen-5--benchpress)), even when
the analysis failed. They are no `build.sh` units. It builds them with the
Zen 5 version's flags and does not run them; the `wavefront` job runs them, built with
the same flags, on a drawn AVX-512 runner ([CI guide](../ci.md#wavefront-gates-on-hosted-runners), #5466).
The step also builds the data-movement tracer's harness (`src/buster/tools/dev/memtrace.c`, #5687), runs its
`--self-test` (plain C on a made-up trace, without Pin) and checks its stage-marked driver
(`src/buster/tools/dev/memtrace_cc.c`) with `-fsyntax-only`, since nothing else builds them.

## Sharing the 9700X

Correctness CI runs on GitHub-hosted Ubuntu 26.04 with the official stable
Clang/LLVM 23.1.4 release, in native host builds (the baseline `x86-64` rows
are gone, #2924). A native build needs a CPU with `isa.h`'s complete
vector feature set, so the native row was drawn on qualifying runners too,
until #5464 dropped it as a duplicate of the vector row's plain configuration.
The matrix is the vector row (#2033): the
explicit vector target (`BUSTER_HOST_ARCH=vector`, `isa.h`'s predicate),
whose plain configuration's item (`n1`, one since #5464; 4 shards before) each draw's collector
assigns, by rank, to the hosted runners whose probe found their CPU qualifies
(`src/buster/tools/ci/vector-draw.c`, tested by `src/tests/tools/ci/vector-draw.c`), drawn in
up to 4 levels, with no emulation; an item no qualifying CPU held fails it as
incomplete ([The vector row](../ci.md#the-vector-row)). Where the sanitizer rows
run, the vector row runs the plain and the three sanitizer
configurations, 4 items in one pool of draws, the costliest first. Each
configuration's item 1 builds its compiler; with more items it would publish it
for the others to install (`src/buster/tools/ci/hosted-product.c`, #2032), a publish that
`BUSTER_VECTOR_SHARDS` 1 skips (#5464). Its race fixture is
`.github/workflows/vector-claim-race.yml`.
Artifact rendezvous uses the job-scoped Results service through
`.github/actions/vector-runtime`, with no REST fallback (#2309). Fresh PR
vector rows have a 16-request REST ceiling, including quota observations;
reruns use bounded identity reads and refuse unknown state. The verdict
reports request ledgers and shared-quota headers; see [Vector REST
budget](../ci.md#vector-rest-budget-2309). After changes, run the shell
fixture above and `node src/tests/tools/ci/vector-runtime.cjs`; both run in the PR's
`CI glue fixtures` job, which a pull request runs when it changes the glue's
inputs (`glue`, `BUSTER_CHANGES_GLUE_PATHS`; every candidate runs it, #5464).
The draw also times three fixed amounts of work on each qualified CPU
(`vector-probe --speed`, #2658). It puts candidates with a median greater than
twice this draw's fastest median after normal candidates, and unavailable
measurements last; each group keeps the established CPU-model and candidate
order. Timing is bounded and advisory: it changes neither ISA qualification
nor the number of items or draws. The probe record retains the samples and
checksum, and the assignment records its baseline and classifications. The
no-argument probe used by product installation remains feature-only. The
same shell fixture runs the deterministic C probe tests and covers malformed
measurements, the exact threshold, timeouts, old artifacts and duplicate
records. See [The vector row](../ci.md#the-vector-row) for the format and limits.
Each row (`.github/workflows/hosted-correctness.yml`, which the test job calls
per row) runs its inventory as its own number of shards, a runner each:
`parallel --shard K/N --costs src/buster/tools/ci/costs/ROW.costs` deals the commands by
the row's hosted costs, the same deal on every shard's runner, so the shards run
each command once ([Shard costs](#shard-costs)). Each vector configuration
builds its compiler once, on a qualifying CPU, and its items verify and run that
product (`src/buster/tools/ci/hosted-product.c`; [Shared row
products](../ci.md#shared-row-products), #2032); the `native` plain row's items,
drawn on qualifying CPUs as the vector row's are (#2924), each built their own
(a native build must run on the CPU it was built for), which is why the
`native` sanitizer rows went (#2032) and the plain one in #5464. Run
`src/tests/tools/ci/hosted-product.c` after changing the product's packing, identity
or checks. A plain row's test step took 14.6 minutes on one 4-CPU runner; its
4 shards took about 4 to 6; after #5396's deletions the inventory is 15 linker
commands, and each configuration runs it as one item (#5464). The constrained
arena checks run in the vector plain item; the performance readers run once in
their own job (`performance`), on `ubuntu-26.04` with no draw, where the
selector's `performance` names it (always on a candidate).
On merge-queue candidates and the daily and dispatched runs, the nightly
snapshot's daily run among them (not on pull requests, which they would hold up
for over an hour; before the queue, on pushes before the nightly mode), the
vector row's configurations also run the inventory under
`BUSTER_SANITIZER=address|thread|memory` (the `native` sanitizer rows went in
#2032, the `x86-64` rows in #2924 and its plain row in #5464). ASan combines UBSan, bounds,
leak and stack-lifetime checks; TSan and MSan use separate builds.
Standalone `BUSTER_SANITIZER=undefined` remains available for manual diagnosis,
but no longer repeats the full suite on every candidate. Diagnostic
builds default to `-O3`, frames and line information, with fatal symbolized detector
proofs and child-report auditing. `BUSTER_FUZZ_AVAILABLE=1` adds in-process
coverage and the `--fuzz` driver override. `BUSTER_FUZZ_ENTRY=FILE.c` selects
the file defining its byte-input callback. Switching entries compiles only
that file and relinks (#4616). The default entry,
`fuzz.c`, dispatches by magic into ELF imports, shared libraries, archives,
linker scripts and compressed debug streams (#5386, #5468). Hosted `fl1`
builds the compiler once for the explicit vector target and runs its expanded
default-entry campaign, a 100-input `tests/fuzz_entry_override.c` campaign and the
`tests/fuzz_entry_probe.c` crash/replay proof in that tree; `fw1` builds
`src/tests/compiler/fuzz.c` with clang and the explicit vector flags,
ASan+UBSan+libFuzzer and `BUSTER_WF_CHECK_LABELS=1`, seeds it from
`src/samples/compiler/` and runs its own planted crash/replay proof. The two items
draw in parallel, each has 10,000 inputs on merge-queue candidates and 100,000
on scheduled/manual runs, and only a failed run uploads its executables. The
drawn matrix's compiler builds run at `-O3` throughout; the standalone
Wavefront fuzzer builds with clang at `-O0 -g`, and at `-O1 -g` for AVX2 (`v3-5`).
`BUSTER_SANITIZER_OPTIMIZATION=1|2|3` remains available for explicit diagnostic builds.
See `docs/ci.md` for usage and the precise coverage boundaries.
After all the hosted variants and fuzz jobs a run has pass on the same triggering revision, Benchpress
requires the complete vector feature set and runs native correctness before
benchmarks, reusing one build and the existing shared lock. Pull requests never
run it (#2055, the owner's choice on 2026-11-10): hosted correctness qualifies a
pull request, and native correctness and measurements run on its merged
first-parent state in the nightly window. The required aggregate passes a pull
request on its hosted rows and says so. Hosted rows and full native runs share `src/buster/tools/ci/correctness.tests`.
A backlog state reusing its exact merge-queue candidate's successful full vector
contract runs `src/buster/tools/ci/znver5-smoke.tests` on the measured binary. Snapshot and
manual full runs exercise the complete native inventory. Benchmark preparation
stages the pinned Wavefront corpora in the campaign directory and runs the full
`wf_gates --inputs` suite natively before any block; the `wavefront` block reads
the same staged inputs to track `wf_bench` on the pinned SQLite, Lua 33-unit,
musl 1,336-unit, c-testsuite 220-unit and RAD corpora with CPU pinning and the
harness's SMT-sibling check. Native preparation and the Zen 5 bundle build
`buster-ld`, `buster-wf`, `buster-cc`, `wf_gates` and `wf_bench` alongside
`build/compiler`. The `wavefront` benchmark in `changes_benchmarks` selects
those recipes for Wavefront-only changes; linker-only changes skip it. Failed, cancelled or
skipped hosted tests cannot queue the hardware job; failed native tests cannot
start benchmarks. A pull request's run stops at its first failure: its test rows
and Wavefront gates fail fast, each shard stops at its first failing command
(`parallel --fail-fast`, #2703), and its tests don't start when a check of the
policy job fails. A merge-queue candidate's run does too, its fuzz items
fail fast as well, and its first failed test, Wavefront or fuzz matrix cancels
the run. Pushes to main, the daily and dispatched runs report every row. The
existing required check name is retained by a hosted aggregation job that fails
when either stage fails.
The analyzer job (`Clang Static Analyzer`) runs on every pull request and
merge-queue candidate; the other hosted jobs run wherever their selectors and
event rules say (see [the CI guide](../ci.md#clang-static-analyzer)).
Draft and ready PRs alike get hosted feedback and never queue hardware.
Ready/draft transitions start a new run and cancel the superseded run in the
same PR group. The required aggregate passes a code-changing draft on its hosted
rows as it does a ready PR, and the selector's legitimate no-code exemption
still passes. Its C predicate in
`src/buster/tools/ci/qualification.c` exhaustively tests the allowed outcomes, including
missing/invalid/skipped results and event/selector consistency.
See [the CI guide](../../docs/ci.md) for tool and frozen-input setup.

Agent sessions and CI share the 9700X: the buster14a org's self-hosted runner
runs on the same machine. Its timings only mean something when one thing runs
there at a time, so everything takes one lock:

- Run every build, test, benchmark and perf run there through
  `EXCLUSIVE_OWNER=<name> ~/buster-fast-bench/exclusive.sh COMMAND...`.
  Also set `EXCLUSIVE_TITLE` to the session's title and `EXCLUSIVE_LINK` to
  its link (its claude.ai page, or else the PR or issue it works on): whoever
  waits sees them in `/var/lib/buster-9700x/owner`.
- The runner's job hooks take the same lock for every CI job. Sessions and CI
  jobs wait for it alike, but [`wf_bench`'s comparisons](wavefront-timing.md#line) let a waiting job go first. A CI job's owner lines give its
  workflow, job, PR number and title (or a push's first line), the run's link
  and the PR's.
- Hold the lock per run, never around a series of runs: a CI job waits for it
  and times out after 10 minutes. One paired comparison of at most about 2
  minutes counts as one run ([benchpress](benchpress.md#working-there)).
- No pull request runs a 9700X job (#2055, the owner's decision on
  2026-11-10): its merged first-parent state is measured in the nightly window,
  where each job queues behind the others, so keep the job short. A state's
  backlog run decides as a pull request's run did, on the state's change against
  its first parent. It runs a benchmark's plain run
  where that change touches what the benchmark
  measures (the `changes` job's `measure`): a file that the benchmark's
  translation unit includes, for one built as a unit of its own (the build's
  `*_benchmark.c`), or one that its entry in `changes_benchmarks` names, for one
  in `main.c`'s units (the files that define the functions it calls); or the
  benchmark's own step. A change to the build's description (`build.sh`,
  `CMakeLists.txt`, `cmake/`) runs every one. Pushes to main ran every one
  before the nightly mode (below), then what their first-parent change
  selected; since the merge queue (#1430) they run nothing, and the nightly
  backlog measures every state. A new benchmark's
  step gets an entry in `changes_benchmarks` and an `if:` on `MEASURE`, as the
  others have. Its isolated and after-scalar samples (`--only`, `--after-scalar`,
  repeated processes), which cost about 200 ms before each of 21 samples per
  case, go in a step of their own that runs where the `changes` job's output
  for the module isn't `false`: on the daily scheduled run, dispatched runs and
  pull requests that change the module's sources (its `changes_modules` entry,
  which no `*_test.c` matches: tests don't change what the samples measure).
  Keep the pattern to what the samples measure: a module's own decision
  campaign has a module of its own, and samples of different code split by
  what changes each. The daily and dispatched runs time them all. A step gated so also runs on
  the pull request that changes it.
  The same holds for the linkers' baselines and floors, mold's and wild's
  foreign phases and the first-party performance readers' qualification (`src/buster/tools/dev/performance`,
  `docs/performance`,
  `web/perf`, their pin; a change to `docs/performance` alone runs the job for
  it). A push
  to main runs none of them before the nightly mode: its pull request's run
  measured what it changes, and the full set took the job past its 10 minutes.
  The daily and dispatched runs, and the nightly snapshot's, have 25 minutes;
  a nightly backlog run has a pull request's 20.
- The `changes` job's selector is `src/buster/tools/ci/changes.c`, with those tables:
  the job builds it with the hosted runner's `clang`, then `--self-test` checks it
  before it decides, and fails the job (so that `test` runs everything) when
  its tables and the workflow disagree: an output a step reads that it doesn't
  write, a `MEASURE` name that isn't a benchmark or a benchmark no step runs, a
  step that doesn't start its `MEASURE` name's `./build/compiler
  benchmark-NAME` (or `measure-NAME`, or `./build/wf_bench` for `wavefront`) on a line of its `run:` script, after
  only the line's indentation, a `run:` and a `taskset -c CPUS` (the selector
  finds a step's benchmarks by those lines alone, not in other keys' values,
  folded blocks, quotes, comments, joined lines, here-documents' bodies or
  parentheses earlier lines left open (an array's elements, and a subshell's
  too), or after a `case` pattern's unmatched `)`, though it doesn't read the shell's control flow; mutants of a benchmark's
  step that hide its command in each must fail), a gated step that doesn't run when changed alone, a pattern alternative or a
  unit that names no source; or when a fixture's decision changes (docs alone,
  `docs/performance`, `web/perf`, tests alone, `zen5`'s digit, closures through includes, the build's description, pushes).
  It also fails when the hosted rows' shards disagree
  (`changes_shard_policy`, on `hosted-correctness.yml` and its caller): the
  row workflow's required number input `shards` must be N throughout, its
  matrix's lookup `fromJSON('[[], [1], [1, 2], ...]')[inputs.shards]` must give
  1 to N for every N it has, the job's name and the run step's
  `--shard "${{ matrix.shard }}/${{ inputs.shards }}"` must take the same
  input, and every number the test job's `shards:` passes must be one the
  lookup has, since a list and an N that disagree would leave a shard's
  commands unrun with every job green; and when the row workflow weakens its shared products
  (`changes_row_policy`: native rows build their own, a vector configuration's
  product is built once and verified by its items, for the triggering revision,
  with the ownership check on the build's tree, the items' wait for the build, its
  SHA-256 and their verified install, nothing from a cache or another run); and
  when the vector row's probe, `isa.h`'s predicate and the build's vector
  flags fall out of step, or its records and products stop being per attempt
  and non-overwriting, or its candidates take items without their collector's
  assignment, or a draw lacks its collector (`changes_vector_policy`); and
  when the vector row's items aren't each configuration's shards 1 to N, or its
  first draw's candidates and its collector's count aren't 3 per item, on a
  pull request and for the pool alike (`changes_shard_policy`), or its items
  stop installing their configuration's one product (`changes_row_policy`). The
  selector doesn't read the row workflow's steps: a change to that file runs
  the steps it gates on `performance`. Run it
  locally with `clang -std=c17 -O2 -Wall -Wextra -Werror -o /tmp/changes
  src/buster/tools/ci/changes.c && /tmp/changes --self-test` after changing a gate, a
  benchmark's step, the tables, the rows or the shards. Its hosted policy pins the 9700X
  preparation job's `needs` (`[changes, evidence, test, fuzz, prepare-zen5]`),
  its `if:` (the `evidence` job's success and admission, hosted rows skipped only by evidenced reuse on a
  dispatch, fuzzing only in the plain scope) and the native correctness step's
  skip on pull requests and verified resumed preparations, with
  counterexamples for each.
- `~/buster-fast-bench/README-9700x.md` on the host describes the setup and how
  to undo it.

## Hosted inputs

Each run's `prepare-hosted-tools` job acquires every external input its hosted
jobs read, once, and hands it to them. The jobs set up from that handoff alone.
Their setup reaches only GitHub's checkout, cache and artifact services, so an
Ubuntu mirror, DNS or release-host outage can't fail a shard (#2275).

- **Release inputs:** LLVM, CMake, Ninja, mold and wild, pinned by
  `src/buster/tools/ci/hosted-tools.lock` (`src/buster/tools/ci/hosted-release.c`). They come from
  the `hosted-inputs-v1-…` cache, else the run's artifact `ARTIFACT-NAME`,
  which preparation publishes only when that cache didn't verify for it
  (#2372). It and the offline bundle below are kept 1 day. A job that installs
  none of LLVM's static libraries tries the smaller `hosted-tools-v1-…` cache
  first ([Reduced inputs](../hosted-toolchain.md#reduced-inputs-5967)).
- **Offline inputs:** `src/buster/tools/ci/hosted-offline.c`'s bundle, the run's
  companion artifact `ARTIFACT-NAME-offline`. It holds:
  - the apt closure of `setup-hosted.c`'s packages, resolved on the
    preparation's runner image, with a manifest of every package and version;
    it carries the image's packages that it pins exactly (#2974), and those it
    needs at least at a version above the release's (floors, #4650).

  The corpus, Lua's archive and the c-testsuite and SQLite mirrors it also held,
  and their cache, went with the C compile path's tests (#5156).
- **Wavefront inputs** (#5466): a second bundle, `wavefront-inputs-RUN-ATTEMPT`,
  which `prepare-hosted-tools.yml`'s `prepare-wavefront` job makes beside the
  main one when its caller passes `wavefront: true` (`hosted-offline.c` with
  `BUSTER_HOSTED_SET=wavefront`). Its apt closure adds the RAD Debugger's build
  packages, `qemu-user` (`qemu-x86_64` for the start check on CPUs without
  AVX-512) and Csmith to `setup-hosted.c`'s, and its `ci` directory holds
  `src/buster/tools/ci/fetch-pinned.c`'s corpora (the frozen corpus, c-testsuite, Lua
  5.4.8, the RAD Debugger, zlib, libpng and PCRE2, each through its pin) as `BUSTER_CI_CACHE` lays
  them out. Two caches keep it (`apt-key`, and `ci-key` from the pinning
  scripts), seeded by main's own runs. Only the wavefront item reads it: the
  hosted-tools action's `wavefront-inputs` input installs and verifies it in
  place of the companion artifact, and sets `BUSTER_CI_CACHE` and
  `BUSTER_CI_OFFLINE=1`, under which the fetch scripts and
  `cached-download.c` read the bundle alone or fail. [CI
  guide](../ci.md#wavefront-gates-on-hosted-runners).

  The preparation keeps the closure in a cache keyed by the package list and
  the image (`ImageOS`, `ImageVersion`; `hosted-offline.c keys`). On a hit it
  contacts no external host. On a miss it fetches the closure once, with
  retries, and checks it as the jobs read it.
- **Consumers:** the `.github/actions/hosted-tools` action downloads the
  companion artifact and checks its manifest (`hosted-offline.c verify`). It
  then sets `BUSTER_HOSTED_OFFLINE`, so `setup-hosted.c` installs with
  `apt-get --no-download` and no package lists. A missing file or a bad hash
  fails the step; nothing is fetched again.
- **Summaries:** each job's step summary lists the installed package versions,
  and the preparation's lists every input's source.
- **Image rollouts:** a shard on another image installs the same `.deb`s and
  warns where the image's own packages differ. A package the bundle pins
  exactly moves to the bundle's version, up or down. A floor lifts an older
  image's package, and a package the image has newer stays where the bundle
  accepts it. Before these, an exactly pinned image package that had moved
  (#2974), or an older image's `libdrm2` below mesa's floor (#4650), failed
  the job. In the merge queue, that dropped the candidate.

Run `src/tests/tools/ci/hosted-offline.c` after changing any of these scripts. It
is network-free, and the preparation job runs it. `hosted-inputs-drill.yml`
runs a shard's setup, and a warm preparation, with those hosts down. Details,
failure handling and recovery: [Offline inputs](../hosted-toolchain.md#offline-inputs-2275).

## Shard costs

Each hosted row deals its inventory to its shards by a table of its own,
`src/buster/tools/ci/costs/ARCH-SANITIZER-O3.costs` (#2031): the `native` and `vector`
rows (#2033), each sanitizer (the `x86-64` rows' tables went with them, #2924). Each table is
`src/buster/tools/ci/costs.c`'s output alone, never edited by hand. Its first line says
so, and `costs --self-test --root .`, which the selector's job runs on every
pull request, fails a table that differs in any byte from what `costs refresh`
would write. In particular it fails a table that lacks an inventory heading or
names one the inventory doesn't have:

```sh
cc -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing -Isrc src/buster/tools/ci/costs.c -o build/costs
build/costs --self-test --root .
```

The tables were recollected again on 18 December 2026 (#5464) from the 160
suite logs of eight passing merge candidates after #5396, 50354197623 to
50364031655 (the `costs-worker` command below, over LOGS and RUN...), eight samples per heading
and row, and their `#: first-shard` lines dropped: those offsets measured the
performance readers and the arena checks in item 1, and the readers left the
row while every configuration became one item, where item 1 is the whole row.
The suite's 15 commands cost 226 (plain), 365 (ASan), 427 (TSan) and 380 (MSan)
CPU-seconds by 8370C time, 288, 589, 740 and 492 in the old tables. `costs
plan` predicts one item's suite at 64, 97, 113 and 98 s; a second item would
save at most 31 to 51 s, less than its own setup (27 to 48 s), build (6 to
25 s) and wait for item 1's product (up to 35 s) on PR run 50361712826 and
queue run 50361559557, so each configuration runs as one item.

The five active tables were recollected on 14 December 2026 (#4618) from all
140 suite logs of the seven passing merge candidates from 49279099569 to
49324264206. Every heading has seven samples in each row. The 30 November
tables' costs had gone stale: `test-checker-asm` under ASan still cost 863.5 s,
though it took 16.9 to 20.9 s in every one of the seven runs. The deal gave it
`a2` alone, which ran that one command, while `a3` ran 852 to 1,034 s. The
tables' seconds are now an 8370C's, the slowest CPU drawn. `costs refresh`
then dropped the four headings #5001 deleted (the static and dynamic
executables, the runtime snapshot, binding). The longest shard with 4 shards,
the 30 November tables' deal against the new tables' deal, both timed by the
new costs:

| Row | Old deal | New deal |
| --- | ---: | ---: |
| `vector` plain | 661.9 | 420.1 |
| `vector` ASan | 1,339.0 | 853.6 |
| `vector` TSan | 1,869.8 | 1,176.4 |
| `vector` MSan | 1,258.2 | 895.3 |
| `native` plain | 801.0 | 634.5 |

These are schedule predictions, not a candidate's measured time. The tables'
90th percentiles read about a sixth longer than the runs: TSan's old deal
predicted 1,167 s on a 9V45 (0.65 of an 8370C) before that refresh, and its
longest shard measured 924 to 1,076 s. The shard counts stayed 4. Each configuration's shards 2 to 4
wait for item 1's product, so an item more costs 4 to 8 runner-minutes for the
wait and its setup. With the new deal, MSan, whose suites start 413 to 564 s in,
should end the sanitizer rows within about 100 s of the others. A fifth plain
item would take 55 to 65 s off a pull request, the 420.1 s plan falling to
337.8 s, for about 5 runner-minutes more, an eighth of its 45. The
[record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/ci-costs-4618-2026-12-14)
has the logs, every row's plans for 2 to 8 shards, and each item's timeline.
The 30 November collect is in
[its own record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/ci-costs-2658-2026-11-30).

- **What a cost is.** A command's time times the CPUs it held (its heading's
  `[N CPUs]`, at most the runner's 4), in seconds: `parallel`'s unit. A
  measured cost is the 90th percentile (nearest rank) of the command's samples
  in that row. Each sample is first scaled to the slowest CPU's time.
- **CPU speeds.** Hosted runners draw EPYC 7763, 9V74 and 9V45 and Xeon 8370C,
  8573C and 6973P-C, and a deal can't choose one. The scale is each CPU's
  speed against the reference CPU's (the one most jobs drew): the median, over
  the commands both ran in one row, of the ratio of their median times. On
  11 November the 9V45 and the 6973P-C took 0.64 of the 7763's time, the 9V74
  0.79, the 8573C 0.80 and the 8370C 0.89. A CPU that shares fewer than five
  commands with the reference keeps its samples as they are (`-`).
- **Commands without a good sample.** A command whose samples all failed costs
  its longest failure, a lower bound (`#: lower-bound`). One without any sample
  costs the row's median per CPU times its CPUs (`#: unmeasured`).
- **Shard 1's once-only steps.** `#: first-shard SECONDS` is how much longer a
  row's shard 1 runs than its other shards besides their commands: the median
  of shard 1's time outside the test step, less the others' median, each scaled
  to the slowest CPU as samples are. For drawn jobs the interval starts at the
  vector-kernel check, after the compiler is built or installed, and ends at
  the successful suite record, after the once-only steps. This excludes the
  collector and the product build or wait. Older undrawn jobs use their whole
  job's duration. Only jobs whose commands all passed or skipped count, and
  the line requires a sample from shard 1 and from another shard.
- **Peak memory (#2031).** `#: peak MIB TITLE` is a command's largest peak
  memory over the row's samples, failed ones included (a command that ran out of
  memory peaked where it failed), from the runner's `, N MiB peak`. `#:
  runner-memory MIB` is the smallest MemTotal any log's runner reported (the
  sanitizer rows' host report, `memory: N kB`); every hosted row draws the same
  runners, so each table takes it. `parallel` holds the commands running at once
  to 90% of the runner's memory by their peaks, and the deal simulates the same
  ([parallel](parallel.md#the-parallel-runner)). The first peaks came from three
  queue candidates after #2651 (43481775079, 43486864508, 43487074169), 159 logs
  over every row. The largest were 7,813 MiB (Tier 0's inlining test under TSan
  and in the vector draws) and 4.5–5.1 GiB (`main.c`'s comparison with clang, the
  parser and the per-file jobs on the repository's units). The runners had
  15,982 MiB. Without the bound, one vector draw's four largest commands would
  have needed 15,922 MiB at once.
- **Provenance.** The `#:` lines record the row, the runner's CPUs, the
  revisions measured and the CPUs drawn, each with its jobs.
- **Collect.** After a full run (the nightly snapshot's, or a dispatched
  `full` run), `clang -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing src/buster/tools/ci/costs-worker.c -o /tmp/costs-worker && /tmp/costs-worker LOGS_DIRECTORY RUN...`
  fetches the given runs' shard logs (`gh api repos/buster14a/buster/actions/jobs/ID/logs`, each
  shard whose test step ran) and runs `costs collect --tests
  src/buster/tools/ci/correctness.tests --output src/buster/tools/ci/costs LOG...`, then `costs
  check`. Give it full runs together with recent main pushes, for more plain
  samples. `collect` writes each row the logs have. A log is data. One that
  lacks the job's name, its CPU, its checkout, or the runner's shard line and
  summary is rejected, and so is the same job twice. A vector row's draw
  (`Vector draw L, candidate C`) takes its row from its take's line, `Vector
  item ITEM: SANITIZER, shard K of N`, one of its caller's configurations (or,
  without the line, from its caller's one configuration), and its shard from its
  report, which must be the item's; a candidate that took no item has no
  report, and `costs-worker` skips it.
- **Peaks.** `clang -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing src/buster/tools/ci/costs-worker.c -o /tmp/costs-worker && /tmp/costs-worker --peaks LOGS_DIRECTORY RUN...`
  fetches the runs' logs as a collect does and runs `costs peaks --tests
  src/buster/tools/ci/correctness.tests --costs src/buster/tools/ci/costs LOG...`. It writes each row's
  peaks and the runners' memory into the existing tables and keeps their costs,
  for logs from runs since #2651, whose headings carry `MiB peak`. A command the
  logs don't sample keeps its peak. A later collect over such logs writes the
  peaks itself.
- **Seed.** A row without logs yet takes another row's measurements: `build/costs
  seed --tests src/buster/tools/ci/correctness.tests --costs src/buster/tools/ci/costs --row
  vector-address-O3 --from native-address-O3`. Its `#: seeded ROW` line, first
  among the provenance lines, says whose they are; a collect over the row's own
  logs replaces the table, and a seeded table seeds no other. The vector
  sanitizer rows (#2033) ran their first full run (43027989712) on the native
  rows' seeded tables, and their tables are that run's draws' logs since.
- **Refresh.** A pull request that adds, renames or removes a heading runs
  `build/costs refresh --tests src/buster/tools/ci/correctness.tests --costs
  src/buster/tools/ci/costs`. It keeps every measurement, estimates the new commands and
  drops the removed ones; no logs are needed.
- **Split.** A pull request that splits a heading into several, finer parts
  for the deal (#2658), runs `build/costs split --tests
  src/buster/tools/ci/correctness.tests --costs src/buster/tools/ci/costs --map FILE` instead. FILE's
  lines are `HEADING<TAB>NEW<TAB>WEIGHT`, one per new heading, and a heading
  may keep its title for one of them (or change `[N CPUs]` reservation, which
  rescales cost by `new_held / old_held` when `new_held < old_held` or vice
  versa). In every row's table, each new heading
  takes its weight's share of its heading's cost, and its heading's peak,
  marked `#: derived`. Refresh keeps a derived cost as it is, and the row's
  median leaves it out. The next collect over logs that have the new heading
  measures it. Without the split, refresh would give a new part the row's median
  per CPU, a few seconds, and the deal would put a heading's parts on one shard.
  An unmeasured heading's parts stay estimates.
- **Efficiency.** `build/costs efficiency --tests src/buster/tools/ci/correctness.tests
  LOG...` reports measured CPU utilization (`cpu / (wall * held)`) for every
  multi-CPU `[N CPUs]` heading across shard logs, flagging over-reserved or
  overcommitted reservations.
- **Plan.** `build/costs plan --tests src/buster/tools/ci/correctness.tests --costs
  src/buster/tools/ci/costs/ROW.costs --shards 2-8 [--setup S] [--first S] [--deal
  FILE]` predicts the runner's deal and schedule for each shard count, adding
  the table's `#: first-shard` to shard 1 unless `--first` gives another. For
  each N it prints the longest shard, the mean, the imbalance, the floor (the
  longest command alone) and the runner-minutes. A single N lists each
  command's start and end. `--deal` deals by another file, such as an older
  table, and times the deal by `--costs`.
- **Report.** `build/costs report LOG...` gives a run's rows as they ran: each
  row's longest shard, mean, imbalance, span, runner-minutes and the CPUs drawn.

The tables name their runner's CPUs (`#: runner-cpus 4`). With that line,
`parallel` deals as `test_deal_scheduled` (`tests/deal.h`) does: the costliest
command first, each to the shard that, run on 4 CPUs as the runner runs it,
would end the earliest with it. A deal by costs alone couldn't see that the
shard holding a row's longest command also started its 8-CPU commands first,
which hold every CPU. With the 11 November tables, that deal predicted 389 s for
the plain `x86-64` row's longest shard against 321 s by schedule, and 527 s
against 454 s for the plain `native` row. The runner then runs each shard's
commands in the run order (`test_deal_run_order`, #2658): the widest first,
then the costliest; the deal simulates the same order. `plan` shares the
functions, so its deal and its schedule are the runner's; with `--deal FILE`,
the order follows FILE's costs, as the runner's follows the costs it's given.

The test job in `9700x.yml` gives each row its count (`shards`):

| Row | Shards | Why |
| --- | ---: | --- |
| `native` plain | — | out of the matrix since #5464 (4 items, drawn as the vector row's, #2924, before); its table stays for the row workflow's `native` capability |
| `vector`, each configuration | 1 | its item, `BUSTER_VECTOR_ITEMS: 'm1 t1 a1 n1'` (#5464; 4 before), which its draws are sized for: after #5396 an item's setup, build and product wait outweighed its share of the 15-command suite |
| others | 4 | already shorter than the run's longest row |

No deal beats a row's longest command; finer parts (#2030) lower it. A row's once-only steps run on its shard 1 besides its part of
the deal, and the deal sees them: shard 1's simulated schedule ends its table's
`#: first-shard` later, so the commands go to the other shards until they end as
late.

## Setup failures re-run once

A run of `9700x.yml` ("Tests and Zen 5 benchmarks", the only workflow that
calls `hosted-correctness.yml`) whose first attempt failed only because jobs
stopped in setup, before any test ran, has its failed jobs re-run once,
automatically (#2276). `.github/workflows/rerun.yml` runs when the run
completes (`workflow_run`). `src/buster/tools/ci/rerun.c` decides from the attempt's jobs
and steps and its cancelled jobs' annotations, and its `run` mode fetches them
and asks for `rerun-failed-jobs`. The re-run runs tests that never ran,
never ones that failed, so green keeps meaning the tests passed.

- **Which runs.** A failed first attempt (`run_attempt == 1`) of a push or a
  pull request from this repository, checked again just before the request.
  A second attempt is never re-run automatically, whatever stopped it. Forks'
  pull requests and the nightly dispatches are left alone: the coordinator
  plans the dispatches' 9700X work.
- **Where a job stopped.** At its first step that didn't pass: one that failed,
  or one that was cancelled or left running (a lost runner leaves its step
  running). A job that passed or was skipped didn't stop.
- **Re-run** when at least one job stopped in setup and every stopped job did
  one of these:
  - stopped in a setup step of the allowlist below, whether the step failed or
    was interrupted (fail-fast, its timeout, a lost runner), or failed before
    any step ran (its provisioning);
  - stopped in a step that fails because a setup failure stopped another job.
    "Require this row's compiler product" counts when the row's build job
    ("Build the compiler once for the row's shards") stopped in setup itself.
    The vector row's verdict ("Require one passing qualified execution of each
    vector item") counts when a job of its row did, and the required aggregate
    ("Require hosted and native correctness before successful qualification")
    when any job did;
  - was cancelled by fail-fast after another job failed, wherever it was, by
    its annotation ("The strategy configuration was canceled because ..."), or
    was cancelled before any step ran or after every step it ran passed. The
    other job's failure decides.
- **Never re-run** a run with any of these:
  - a failure in any other step: a test step ("Run correctness tests within the
    hosted CPU budget" and every check), the build ("Build the compiler"), a
    probe, a report, an artifact's upload or download;
  - a job interrupted outside setup by anything but fail-fast: a lost runner,
    or its `timeout-minutes`. The jobs API reports a timeout exactly as it
    reports a fail-fast cancellation, the job and its step `cancelled`; only
    the annotation "The job has exceeded the maximum execution time" tells them
    apart. A test command's own timeout (`parallel --timeout`) fails its step;
  - a self-hosted job (the 9700X's), a job that didn't complete, or a failed
    job none of whose steps failed.
- **The allowlist** (`rerun_steps`), by step name, for every GitHub-hosted job
  of the run:

  | Steps | What they do |
  | --- | --- |
  | `Set up job` | GitHub's own: the runner, the actions' downloads |
  | `Check out triggering commit`, `Check out the triggering commit and its parents`, `Check out the run's commit and its first parent`, `Check out the exact caller revision`, `Check out the qualification policy`, `Check out reviewed first-party performance fixtures and acceptance harnesses`, `Fetch the vector draw's script from this commit` | the checkouts |
  | `Restore verified hosted release inputs` | `.github/actions/hosted-tools` |
  | `Acquire missing inputs once and verify the complete set`, `Acquire missing offline inputs once and check each as the jobs read it`, `Acquire missing wavefront inputs once and check each as the item reads it` | `prepare-hosted-tools.yml`'s acquisitions |
  | `Read the wavefront corpora from the offline bundle` | the wavefront item's read of its bundle (#5466) |
  | `Install official Clang 23.1.4 and test tools`, `Install official Clang, sanitizer and libFuzzer runtimes` (the fuzz items' before #2924) | `src/buster/tools/ci/setup-hosted.c` |
  | `Fetch generic baseline startup objects and runtime for emulation` (historical: the scalar host's, gone with #2924) | the scalar host's baseline runtime script, removed |

  The corpus, c-testsuite and SQLite fetches it also listed went with the C
  compile path (#5156).

- **Notes.** The workflow's run summary lists every stopped job by the step
  it stopped at and why, re-run or not. After a re-run, the same list goes in
  a comment on the pull request, or on the commit of a push, so that repeated
  infrastructure failures stay visible.
- **API calls.** Every run's jobs share the Actions token's hourly API
  quota, which the vector draws' calls exhausted on 2026-11-11 (their "Take
  the vector item the draw assigns, or end as a redraw" failed with "API
  rate limit exceeded for installation"). So the glue asks for the jobs'
  pages, then only the annotations that could change the decision
  (`rerun annotations`: a cancelled job interrupted outside setup, in a run
  that a setup failure and such jobs alone keep), and, before a re-run, the
  run's state once. Of the 2026-11-05 to 11-11 failed first attempts, none
  needed an annotation.
- **Checks.** `rerun --self-test --root .` runs in `changes` and in the
  workflow before it decides. It tests the rule on synthetic runs and the
  allowlist against the workflow files: each name it holds is a step of the
  watched workflows or of the reusable workflows they call, the row's build
  job and test step keep their names, and `rerun.yml` watches exactly the
  workflows that call `hosted-correctness.yml` and re-runs only failed first
  attempts. A renamed setup step fails it until the list follows.
  It reads the files as text, so `changes` first parses every YAML file under
  `.github` with the runner's `yq`: `rerun.yml` didn't parse from 2026-12-19 to
  12-22, and GitHub ran none of its `workflow_run` triggers (#5962).
  `src/tests/tools/ci/rerun.c`, in the `CI glue fixtures` job, also runs
  the cases recorded from the API in `src/samples/tools/ci/rerun/cases.tsv` against their
  reports and Markdown: the 2026-11-11 outage's push and pull request, test,
  build, timeout, fail-fast, lost-runner and self-hosted failures. It checks
  workflow mutants that the policy must refuse, and the glue against a fake
  `gh`. Record a new case with `build/rerun-test --record RUN ATTEMPT NAME
  [PER_PAGE]`, list it in `cases.tsv`, then run `build/rerun-test
  --update` and read the difference.

```sh
clang -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing src/buster/tools/ci/rerun.c -o build/rerun
build/rerun --self-test --root .
clang -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing src/tests/tools/ci/rerun.c -o build/rerun-test
build/rerun-test
```

## Reuse and the nightly backlog

`src/buster/tools/ci/nightly.c` makes the decisions, `src/buster/tools/ci/nightly-worker.c` is their API and
Git glue, and [the CI guide](../../docs/ci.md#nightly-main-measurements) has
the policy. In short:

- Every `9700x.yml` run has an `evidence` job, which must succeed. A
  merge-queue candidate is never admitted. Main is fast-forwarded to its
  commit, so its plain rows are that state's (#1430). A push to main runs
  nothing; before the queue it was admitted (deferred in the nightly mode)
  and reused nothing from its pull request (#1272).
  A nightly dispatch's `evidence` job checks that the commit is a first-parent state of
  main, may reuse the commit's own earlier plain hosted rows (a push's, a
  dispatch's or a merge-queue candidate's), and enforces
  02:00-08:00 Europe/Madrid. The 9700X job checks the window again after it
  takes the lock, right after the host's OS and CPU-model check. That is
  before the host identity's package queries and hashing, and before any
  setup.
- Every run's `record` job writes the `coverage-record-ATTEMPT` artifact. The
  coordinator, `.github/workflows/nightly-backfill.yml`, harvests those
  records into its ledger. It pins the cycle's snapshot, prepares hosted
  qualifications before the window, and dispatches `9700x.yml` on
  `nightly/SHA` branches with `purpose` `backlog` or `snapshot`. It runs one
  9700X run at a time, and only work that fits before 08:00, unless a manual
  `mode: run` gives an `override` reason. The snapshot's comprehensive run is
  required every cycle. States start at the epoch (the merge that added
  `src/buster/tools/ci/nightly.c`); earlier ones predate the worker and are reported as
  out of scope. A state whose branch GitHub refuses to create is skipped for
  the rest of the job and reported ([docs/ci.md](../ci.md#the-coordinator-githubworkflowsnightly-backfillyml), "Refused branches").
- The coordinator reads each state's immutable `nightly.c` declarations (its
  window, whether it measures probes and its campaign's blocks)
  with `nightly worker-window`, cached by source blob and rebuilt for every
  job. A campaign run is judged by its own commit's blocks
  ([docs/ci.md](../ci.md#the-coordinator-githubworkflowsnightly-backfillyml), "Historical campaign blocks"). Historical 04:00-07:00 workers run only in that interval; later
  02:00-08:00 workers can use the added hours. The planner skips temporarily
  ineligible workers, waits for future openings when needed, and reserves a
  waiting snapshot's own deadline. Unknown declarations are reported and stay
  pending. Every admission must fit both the worker and current windows; the
  worker's own lock-time check still applies.
- The planner's optional `--pending FILE` is the coordinator's ephemeral
  dispatch handoff, not a dispatch history. After validating every input and
  option, `plan` atomically compacts it to requests not yet visible in the run
  facts and still within the 600-second API visibility grace. The 64-request
  limit applies to that active set; expired or observed requests do not end
  a long night's work. Malformed input or too many active requests fails
  without replacing the file. This local housekeeping also occurs in dry-run
  mode; it never dispatches anything.
- `vars.BUSTER_NIGHTLY` set to `on` is the switch. Before it, the coordinator
  only harvests, plans and reports, and pushes work as before. With it, pushes
  run hosted rows alone and keep off the 9700X, and the coordinator measures
  each state (native correctness, then its targeted measurements) in the
  02:00-08:00 window. `9700x.yml` has no daily schedule since 2026-11-05: the
  snapshot's comprehensive run is the daily run.
- Tests: `clang -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing src/tests/tools/ci/evidence-fixtures.c -o /tmp/evidence-fixtures && /tmp/evidence-fixtures nightly` (the self-test, also under ASan
  and UBSan, and the glue against a fake `gh` and a merge history) and
  `clang -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing src/tests/tools/ci/evidence-fixtures.c -o /tmp/evidence-fixtures && /tmp/evidence-fixtures caches` (the 9700X's caches). Pull
  requests and merge-queue candidates run both in the `glue` job (`CI glue fixtures`),
  beside the rows, which don't wait for them, and the required aggregate
  requires them (#2658); `changes` runs
  `nightly --self-test`, which also fails if the build or the inventory ever
  calls `git`. Where the suite's time goes, and how its glue calls share one
  build of the tool: [fixture latency](../ci-evidence-fixtures.md#nightly-fixture-time).

### Failed nightly attempts, and what a cooldown would defer

`nightly-incident` groups a time's failed attempts by their first failing step,
with their inputs, machine, spans and links, and replays a cooldown on them
(#6510). **It is a shadow:** no workflow runs it, and the coordinator knows of no
cooldown. Whether it gets one is the owner's decision.

```sh
clang -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing -o build/nightly-incident src/buster/tools/ci/nightly-incident.c
build/nightly-incident collect --ledger L --since EPOCH --until EPOCH --evidence E          # reads GitHub and Git
build/nightly-incident report --ledger L --states S --evidence E --since EPOCH --until EPOCH > report.md   # offline
```

`L` is `ledger.tsv` from a `nightly-ledger-window` artifact. `S` is the
`states.tsv` that `nightly-worker coordinate DIRECTORY --phase prepare --mode
dry-run` leaves in its directory.

- **It includes `nightly.c`,** so the replay asks the planner that dispatches,
  on the ledger as it was at each retry. The report says how many of the real
  dispatches that reproduces.
- **Only a proven failure starts a cooldown:** the exact recipe, source and step
  in `incident_proofs`, which a person proved from the files. The log's line is
  shown as advice. An unknown failure, one without evidence, a verdict on native
  correctness, another base, machine or toolchain, and an owner's request keep
  today's schedule. So does the snapshot, even where its own state is cooling.
- **It exits with 1** if a deferred retry in fact gave a result, or a snapshot's
  admission would have changed.
- **A cooldown holds for one pair on one machine:** a state that cools against
  one base stays open against another. The planner can only leave out a whole
  state, so where a cooling state is wanted against two bases, the replay says
  that the next work is unknown.
- **It can't show** how the work in the freed time would have ended. For each
  deferral it says what the planner would admit and how that pair itself did.
- **The report's incidents are those of `--since` to `--until`.** Older evidence
  in the file is the replay's history alone.

## Observe closed nightly calendar cycles

`nightly observe` assesses every expected closed Madrid date from
**2026-11-07**, independently of the coordinator's success. Its read-only
collector is `src/buster/tools/ci/nightly-observe.c`; its independent hosted workflow is
`.github/workflows/nightly-observe.yml`, scheduled for 10:17, 14:17 and 20:17
Europe/Madrid. It reads the existing ledger and exact coverage/run/attempt
evidence, dispatches no work and creates no second ledger.

The hardware deadline remains 08:00 Madrid, or the historical worker's earlier
deadline. Publication/reporting has a separate two-hour grace until 10:00.
Missing dates, failures and interruptions remain visible; targeted work cannot
satisfy a full snapshot, and stale or unavailable evidence cannot pass. The
report retains the original pin, a substitute's measured SHA, native
qualification, coverage and prior attempts, with hosted preparation diagnostics
separate. Read [the verdict, freshness, retention and recovery
rules](../ci.md#independent-calendar-observer-3627) before interpreting results.

Collect and assess the live sources on a hosted machine with read access to
the repository and Actions artifacts, using a new output directory for each
capture:

```sh
mkdir -p build
clang -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing src/buster/tools/ci/nightly-observe.c -o build/nightly-observe
GITHUB_REPOSITORY=buster14a/buster build/nightly-observe build/nightly-observation
```

It reads newest cycles first and reuses the settled runs that the last observer
on `main` sealed, so a bounded budget reaches the latest cycle before history;
the report opens with that cycle's verdict and lists each collection failure
with the cycles it affects.

To replay retained inputs without a network call, build the same C tool and
pass the observation's recorded epoch. This example uses 12:00 UTC on
2026-11-26; use the time that belongs to the retained inputs:

```sh
mkdir -p build
cc -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing src/buster/tools/ci/nightly.c -o build/nightly
build/nightly observe --since 2026-11-07 --now 1795694400 \
    --ledger build/nightly-observation/ledger.tsv \
    --observations build/nightly-observation/observations.tsv \
    --attempts build/nightly-observation/attempts \
    --records build/nightly-observation/records \
    --report build/nightly-observation/replayed.md
```

A manual `--since` subrange is explicitly partial; scheduled runs retain the
fixed start. The 1,024-cycle bound and expired evidence produce unavailable
observations rather than dropping old dates. Replaying an old collection
describes its historical observation, not current freshness. Preserve inputs
needed beyond the workflow artifacts' 90 days in `buster-performance`.

Run the offline observer and existing nightly regressions:

```sh
clang -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing src/tests/tools/ci/nightly-observe.c -o /tmp/nightly-observe-fixtures && /tmp/nightly-observe-fixtures
clang -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing src/tests/tools/ci/evidence-fixtures.c -o /tmp/evidence-fixtures && /tmp/evidence-fixtures nightly
```

Fixtures cover whole-date loss, early failure, interruption, late records,
substitution, later targeted success, reruns, source failures and both Madrid
DST transitions, and a 46-cycle history with an exhausted budget, sealed
evidence, reruns, changed listings and lost records. Passing them verifies implementation; production completion
and report delivery must be observed separately.

## Queue and execution timing

The hosted-only `CI latency report` workflow runs at 08:37 Europe/Madrid and
on manual dispatch. `src/buster/tools/ci/timings-worker.c` collects bounded API snapshots and
`src/buster/tools/ci/timings.c --accounting` reports all outcomes/collected attempts,
first feedback and completion-proxy p50/p95, runner-minutes, reconciled phases,
CPU classes, queue fate and finite-capacity limits. PR setup/build uses actual
step spans and remains measurable without native tests. `Compare` and `Time`
belong to measurement; missing timestamps remain unknown. Lock hold is an
overlay, not an extra additive phase.

The default sample is 10 runs per workflow/event; a UTC split queries separate
before/after windows. Dispatch inputs set the creation bounds, request/time
budgets and workflows; expansion takes each cohort's newest run in turn, so a
spent budget leaves every cohort partly read (#5150). Collection uses bounded retries and records incomplete
reads instead of dropping available evidence. Raw JSON, normalized facts,
request/run receipts and the report are retained as workflow artifacts.
`CI_TIMINGS_REPLAY=INPUT_DIRECTORY` regenerates a report in a different output
directory without network calls. Actual account concurrency defaults to
unknown and needs a dated administrative source; the report changes no
scheduling or coverage policy. Backlog age links and quotes the existing
#1439 nightly report rather than creating another ledger.

Read [the metric definitions, configuration and replay recipe](../ci.md#ci-latency-baseline)
before interpreting results. Run `clang -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing src/tests/tools/ci/timings.c -o /tmp/timings-test && /tmp/timings-test` for the
network-free regressions. Store raw live evidence in `buster-performance`, not this
repository's retired `docs/measurements` path.

## Campaigns and requested benchmarks

Native campaigns now use the [bounded, resumable block protocol](../ci-campaigns.md)
(#2036). Its guide documents the `campaign` C command, fixed case inventory,
immutable preparation, budgets, cancellation, artifacts and offline replay.
The hardware preparation runs native correctness once; separate measurement
jobs release the existing runner-hook lock between complete blocks. The
optional `campaign_request` dispatch input resumes an unchanged request.
Failed-job reruns retain accepted blocks and their original observations.

PR comments have a separate optional request path: exact commands, code
trust, immutable identities, bounded native blocks and hosted reporting are in
[Requested PR benchmarks](../ci.md#requested-pr-benchmarks). Its controller is
`src/buster/tools/ci/bench.c`; its API glue is `bench-request-worker.c`; `bench-run.c` extracts the
existing native recipes and replays their `time-runs` evidence, and also parses
Wavefront recipes' paired `wf_bench` samples into the same metric/report shape
(one metric object per group, with the corpora's medians summed in milliseconds);
`bench-run-worker.c` is the native worker and receipt glue and runs the
`wavefront` group as one paired `wf_bench` invocation per corpus.

The [disabled integration-canary study](../performance/integration-canary.md)
(#2042) adds an offline `paired canary` evaluator for frozen whole-suite
calibration trials. Its result is informational only; it requests no hardware
and changes no required check or nightly obligation. The native study of
December 2026 ran 251 three-sentinel trials on the 9700X, about 37 s of lock
each: no false alert and every 3% runtime slowdown detected, but an hour
without huge pages on the shared host left its statistical targets unmet.

## Hosted measurement bundle qualification

`zen5-bundle.yml` prepares explicit Zen 5 products and verifies their relocation
on hosted runners without executing target code. `9700x.yml`'s optional
`measurement_bundle=qualify` dispatch waits for that preparation before
requesting the measurement runner, then captures compatibility under the
existing lock and compares it in a hosted job. Merge qualification and nightly
correctness retain their existing admission and coverage rules.
`measurement_bundle=bundle` exercises the measurement consumer.
`BUSTER_ZEN5_BUNDLES=on` enables it for eligible nightly and requested campaigns
after the runner-hook review. Missing, corrupt or mismatched bundles and
incomplete captures fail the selected path.

The capture runs inside `benchmark-prepare`, against the campaign's saved
source and host-built binaries. Resuming that preparation still captures the
current bundle attempt; its original preparation duration is reported as
unknown when no build runs. The capture artifact stays in the preparation
job's temporary directory, and `zen5-bundle-report` consumes that job's digest.

The product keeps both source revisions, placements, runtime resources and
their content identities. The binaries first run on a qualified CPU, which is
reported separately. Cross-host equivalence and actual lock savings remain a
reviewed rollout gate. See [the complete bundle contract](../ci-builds.md#immutable-hosted-zen-5-bundles-2035)
for the artifact layout, verification, capabilities and qualification fixtures.
