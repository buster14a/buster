# Coverage model: what the generated tests have checked, and how to tell that they get better

This is a design. None of it is built. It extends [the correctness architecture](correctness-architecture.md), whose
table of generators it replaces, and [#5715](https://github.com/buster14a/buster/issues/5715) tracks the work. Its
numbers come from
[the record of 31 December 2026](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/coverage-model-2026-12-31),
whose protocol was pushed before the first measurement.

The owner decided three things on that day. Unsupported builtins, attributes, flags and optimizations go into generated
tables and are closed from there. A scheduled search may use spare hosted runners. The design came first, and code
follows step by step.

## In brief

- **The tests run nearly all of the compiler, and most defects are in what they run.** The drivers' tests reach 92% of
  the compiler's code regions. What was missing was usually a combination: a type in a certain place, an attribute on a
  certain entity, a limit inside a certain construct.
- **All generators share one model:** tables of forms, types, places, numbers, run states and observers. A pair of rows
  counts as covered only when it was generated, had the expected translation outcome, ran, and was *checked*, by an
  observation that notices a planted wrong answer.
- **A search with new seeds runs every hour.** Today `wf_gen` and `wf_calls` replay the same cases in CI. Three CPU
  hours of new seeds for these two found two defects that `main` still has and that nobody had reported.
- **What is unsupported is a generated table,** with a row for each builtin, intrinsic, attribute, flag, linker option
  and C constraint.
- **A new version of the generators replaces the old one after a comparison** on defects that neither of them knew.

## What was measured

| Question | Result | What follows |
| --- | --- | --- |
| What do the issues hold? | Of 1,129 issues since 17 December, about 420 report a defect (95% interval 358 to 482) and 272 a gap (216 to 328). 37 of 100 checked issues have more than one part | At most about 60% of the tracker is in reach of better tests and tables, and issues have to be moved part by part |
| How old are the defects? | 96 of the 103 compiler defects reported from 24 to 30 December were on `main` by the end of the 23rd. The other seven came in that week and stayed for 9 to 110 hours | A gate on new changes can't find most of them. A search over `main` can |
| Does the code run? | The drivers' tests leave out 8.1% of the regions, 4.1% of the functions and 19.1% of the branches. Of 95 defects that `main` had on 23 December, 62 ran only code that the tests of that day had run (55% to 74%) | Code coverage would have pointed at a third of the defects at most. It doesn't steer the generators |
| What do today's tools find? | In half an hour of CPU time three or four of the 96 defects that `main` had on 23 December. Five seeds together find five. By two readings made apart, no tool can show 83 of 99, since nothing draws the combination or nothing would notice. But two finds are defects that `main` still has and that nobody had reported ([#7199](https://github.com/buster14a/buster/issues/7199), [#7200](https://github.com/buster14a/buster/issues/7200)) | New seeds are worth having at once. More time adds little after that: rows and observers do |
| Is a pair of rows enough? | 30 defects were drawn, and each one's rows put into 500 random contexts. 28 showed in a sixth of them or more. But a third value decided in ten of the 30, and where it was missing, 500 contexts showed nothing | 20 contexts for each pair, and every other choice of a context from the same tables |
| Do our two drivers check each other? | 85 of the 103 compiler defects are in both `buster-cc` and `buster-opt -O2` (74% to 89%) | Comparing them with each other can't show most defects. The reference is clang, gcc or the clause |
| What does a case cost? | 1.9 ms of CPU time for an initializer, 2.4 for an expression, 5.4 to 5.8 with wide types, all in units of 200. A program in a unit of its own takes 122 ms. Our compiler is 2% to 5% of the first two | The budget pays for triples of rows. A third of the cost is linking, which can be made cheaper |
| What happens to generators that sessions write? | 331 scripts in 119 records since 17 December, 22,777 lines, none in CI | An investigation leaves rows in the model, not another script |

## The model

### Tables instead of three generators

`wf_gen`, `wf_calls` and `wf_sema` each have their own types, forms and values. They get one set of tables, by extending
`wf_gen`: its tape, its shrinker, its judge and its predicted values stay. C++, Rust, other targets and debug
information add rows later.

| Table | Rows, for example |
| --- | --- |
| Types | Every scalar, 128-bit and `long double`, complex, vectors, pointers to functions, enums of each size, records by layout and by ABI class, with qualifiers and `_Atomic` |
| Forms | Each operator, conversion, builtin, initializer form, statement, declaration, attribute, pragma and macro form |
| Places | Statement, operand, argument, result, condition, constant expression, static and automatic initializer, array size, case label, the operand of `sizeof`; at file scope, in a block, in a prototype |
| Numbers and limits | Zero, one, the ends of each type and the values beside them; the middle of two floats; each entry of the limit registry right below, at and above its bound |
| Run states | A batch, a replayed header, the tile's end at each token of a construct, one lane or several, both host versions, the FP environment; settings that change between two units, and a function that the optimizer gives back to `-O0`'s code; options and their order; an input that is a pipe, a link or missing |
| Observers | The value, the bytes, the size and type, the order and number of side effects, the message, the symbol, the relocation, the FP flags, a neighbour on a page that can't be written |

A **context** is everything that a pair leaves open: the other operands, how many of them wait, the statements around
it, nesting, and the *spelling*: the width of a number, white space, a macro in place of a token. One defect of the
pilot needs numbers of five digits, or wide gaps between short ones. In 500 contexts whose numbers were short, it never
showed.

### Four states, and only the last counts

For each pair of rows (form and place, form and type, attribute and entity, option and output kind, ...) the ledger
keeps the furthest state:

1. **Generated.** The generator recorded the pair as it drew the program.
2. **Expected translation outcome.** The program compiled, or it was diagnosed or refused, as its relation says. A test
   that claims optimized execution also needs `optimized verified` for the function under test in `--opt-list`. The
   states `optimized`, `O0` and `unused` don't qualify, and a unit that `buster-opt` refuses has no such list.
3. **Exercised.** A trace or a coverage build shows that the path ran.
4. **Checked.** The observation that the relation requires was made, and in the same build the generator's self-test
   noticed that relation's planted wrong answer.

**A pair says nothing about its triples.** A third value decided in ten of the pilot's 30 defects. Three had been
suspected, and 1,500 contexts without them showed none. The other seven came out only afterwards: five times the context
happened to draw the value from a short list, such as a compound literal in place of a variable, and twice it was on no
list, and 500 contexts showed five failures and none. So a template fixes nothing but its pair: a context draws every
other choice from the model's tables too. Each pair gets about 20 contexts, enough for a defect that shows in one of
seven. The rest of the time goes to triples, first along the axes that the misses name. The budget [below](#the-search)
pays for them: at 1.9 to 5.8 ms a case, a version's 43 hours a day are 27 to 84 million cases. A hundred rows on each of
three axes make a million triples. What needs a unit of its own, such as an invalid program or a tile's end, comes to
1.3 million a day.

### What has to be observed

| Relation | Required observation | Planted wrong answer |
| --- | --- | --- |
| Arithmetic, conversion | The predicted value, with inputs for which a plausible wrong rule gives another. C leaves the sign and fraction of a NaN open, so they are left out | Computed in the narrow type |
| Unevaluated operand, `sizeof(x++)` | Type and size, and no side effect | The increment runs |
| Side effects | Their number, and their order where C fixes it | One is left out or repeated |
| Constant expression | Accepted where C needs a constant, and equal to the value at run time in the default FP environment | Folded at another width |
| Initializer, layout | The bytes that C specifies, size and offsets. Padding and other unspecified bytes are left out, as `wf_gen` does today | A value in the neighbour |
| Declaration, scope | Which entity the name means | The outer one |
| Preprocessing | The tokens and their spelling | A lost space |
| Invalid construct ([#5636](https://github.com/buster14a/buster/issues/5636)) | The diagnostic of the clause, each driver's promise, and a valid control that compiles | No message, or both halves refused |
| ABI | Execution with caller and callee from different compilers. Where clang and gcc differ, System V's rule decides | Both sides share a mistake |
| Symbol, relocation, section | A property of the object or of the linked image | A reference that isn't needed |
| Batch, replayed header, other settings before, host version | The same object as alone, in the same mode | State from the unit before |
| Joined or rebuilt engine | At `-O0`, the same bytes as [the reference for that mode](#one-engine-for-all-levels) | One rule of the front end differs |
| Optimization level | The same answer at every level, for a program that doesn't ask for its mode and in which C leaves no choice, such as contraction | A level drops a side effect |
| A question about the mode, such as `__OPTIMIZE__` or `__PIE__` | The value that this mode has to give. clang confirms it, and exceptions are listed | The value of another mode |
| Daemon, `--incremental` | The bytes of a fresh link with the same command line. Where a section was patched at a new size, the same run, symbols and line tables ([guide](commands/driver.md#the-buster-ld-daemon)) | A stale section |
| Limit | Right below it, refused by name above it, bounded growth | A counter that wraps |
| FP environment | The flags raised, under `FENV_ACCESS ON`. Without it, a program that reads them is undefined | A quiet comparison |

**Invalid programs** keep the three kinds of [#5564](https://github.com/buster14a/buster/issues/5564) apart: a message
that C requires, a warning, and an extension that needs a message under `-pedantic`. clang and gcc confirm a pair. They
don't define it.

**Two readers of the same tokens must agree** in sanitizer builds, as `BUSTER_WF_CHECK_DECLARATORS` already demands for
declarators. Production builds don't change.

### Three ledgers

1. **Pairs that aren't checked yet.** This one steers the generators.
2. **Regions of `src/buster/compiler/` that no test runs,** and which tests run the others. It lists untested code. It
   also gives the choice of tests by change ([#6269](https://github.com/buster14a/buster/issues/6269),
   [structure](structure.md#tests)) what the build's dependencies can't say. It would steer the generators too if most
   defects had run new code. A third did.
3. **Faults planted in changed conditions that no test notices.**

The best of the scripts that sessions wrote become rows. From now on an investigation that needs a generator adds rows
or a context to the model. So the next session draws from them, and the merge queue replays them.

## Gaps: two generated tables

**Surface** has a row for every builtin, intrinsic, attribute, flag, predefined macro, linker option and constraint of
C17 and C23. clang and the linkers list most of them in two seconds: 939 builtins, 8,327 names in `<immintrin.h>`, 361
attributes, 4,804 flags, 445 predefined macros, and 293 options of lld. Each row has the observations of
[the compatibility guide](c-compatibility.md) and one state:

| State | Meaning |
| --- | --- |
| Works | Checked, as above |
| Refused by name | The message names it |
| Compatible on purpose | Accepted without an effect, as a reference compiler does or its manual says, which is cited |
| Accepted without its meaning | A defect |
| Not looked at | Nobody has asked yet |

**Quality** has a row for each missed optimization and each reason for a fallback to `-O0`, with its cost against clang
and gcc and its weight in the corpora.

**Issues move into the tables part by part.** 37 of the 100 checked issues have several parts, so a map lists each
issue's parts and their rows, many to many. Every issue is read in full with its comments, and closes only when each
part has a row or another open issue. [#6475](https://github.com/buster14a/buster/issues/6475) is the test case: two of
its four parts were fixed on 31 December, and it stays open for the others. A table improves the tracking. The gap
itself stays until someone fills it.

## The linker

The same tape, states, contract and rules, with tables of its own: option, output kind, input kind, symbol, relocation
and script feature, against GNU ld and lld. A daemon's or an incremental link is held to a fresh one, as
[above](#what-has-to-be-observed).

## The search

- **When.** Two jobs an hour with 4 CPUs for 30 minutes each, on hosted runners, and up to six more while the merge
  queue is empty. That is 96 CPU hours a day, plus up to 288. The queue was busy at 36 of 168 hourly starts in one week,
  never at more than three in a row.
- **Seeds.** Every run has new ones. A frozen list stays in the merge queue. Fixtures replay known defects, and don't
  count as finds.
- **A find** is judged against both references, shrunk, and compared with the known failures *by its message and cause*.
  Today's lists name case numbers, which mean nothing for new cases. Of the pilot's 18,495 finds, 77% were gaps that the
  compiler refuses by name. And each thing that is wrong in a case is compared by itself: one find of a new defect had a
  known refusal beside it. A new one is reported once, on an issue, with its program and the revision. A tenth of the
  budget is for shrinking.
- **What it runs.** `main` at the start of the job. Each unit draws its [mode](#one-engine-for-all-levels): the level,
  `-march`, PIC or PIE, and the host version. The fuzz target gets the optimizer too, and keeps its corpus.
- **What may not stop it.** A reference that crashes, as clang 23.1.8 did on one initializer and two calls, costs one
  case and not the run. And a refusal of what clang and gcc accept is no defect yet: `wf_gen` compiles with `-w`, and
  with it both accept some programs that C17 forbids.

## Comparing two versions

The full rules are in
[the record's protocol](https://github.com/buster14a/buster-performance/blob/6c9644c639/docs/measurements/coverage-model-2026-12-31/PROTOCOL.md),
which the owner reviewed four times. In short:

- **A defect is one root cause** and gets an ID when a report is confirmed, whether or not a fix exists. A failing
  program belongs to the defect whose fix makes it pass. An ID is never used again. Two that share a cause are joined by
  a pointer, and one with two causes is split.
- **Three populations, never added up.** *Stopped*: CI found it before the merge. *Introduced*: it was merged in the
  window. *Older*: it was on `main` before. The first is counted by pull request: the share of defects, among those
  written in pull requests that merged, that CI stopped.
- **Two measures.** The *operational* one is what the service does, by population. It never compares versions, since
  only one can report first. The *comparative* one runs two frozen versions on the same snapshots of `main`, one every
  six hours, with equal CPU time on the same machines, and separate corpora, seeds and known lists.
- **Exposure first.** Each defect's program runs on every snapshot. A defect that no snapshot has is listed apart, never
  as a miss.
- **A cohort is 7 days** in which defects enter, and 7 more to find what came in. One that informed a version never
  judges it.
- **A gain is claimed only when** the lower end of the 95% interval of the paired difference is above zero (Newcombe
  1998, method 10). The four-way table (both, only old, only new, neither) is given in any case.

**What a week can decide.** In the measured week, 96 older compiler defects were reported and seven that had come in
that week. So a cohort of a week gives a table for older defects. The introduced ones are too few to compare two
versions, unless seven cohorts or so are put together: they are listed one by one. They stayed on `main` for 9 to 110
hours, four of them for less than 14. A daily snapshot could miss those four, and one every six hours can't.

## One engine for all levels

[#7187](https://github.com/buster14a/buster/issues/7187) plans one `buster` executable, in which `buster cc` compiles at
every level and `buster-cc` is gone. Its steps wait for the owner. This design holds before and after it:

- **A configuration is a mode, not a program:** the level, `-march`, PIC or PIE, and the host version. A snapshot of
  `main` brings the command for each mode, and the tools take these commands. So a program can be renamed or joined
  within a cohort, and no version changes.
- **Our drivers are no reference for each other.** `wf_tokfuzz` compares only the two of them: which one refuses, with
  what message, and which one crashes. Most defects are in both, and with one front end there is little left to compare.
  So it gets clang, gcc and the clauses as its reference (step 3) before the front ends are joined, which is step 2 of
  #7187.

**The programs of before are a reference for the change itself,** at `-O0`. Neither of them is right in every mode, so
#7187 names one for each. This is its rule of 31 December. Where the two differ, #7187 counts:

| `-O0` with | Reference for the bytes |
| --- | --- |
| None of the options below | The frozen `buster-cc` |
| `-march` or an `-m` option | The frozen `buster-opt -O0` |
| PIE | The one of these two that fits the other options, called without the PIC and PIE options. It gets the four macros by `-D`, in front of the user's own `-D` and `-U` |
| Anything that no frozen command gets right, such as a command with 250 to 253 definitions of the user's own | An expected value that is written down |

So the model's programs can check the change without clang and gcc. At `-O0` our compiler is 2% to 3% of the cost of an
initializer or an expression, and the same CPU time gives an estimated 13 to 22 times as many cases. With wide types it
is 20%, and the estimate is about twice as many.

## When the old gate may go

The queue replays `wf_gen`'s 12,000 cases by number, with both drivers. A change to what the generator draws changes
them all.

- **Frozen:** today's programs as units of 200 cases each, in order, with the hash of each text. New programs get a mode
  with a version in its name.
- **Living:** the expected verdicts. A fix still removes its lines from `known.tsv`.
- **Archived:** the list's expectations at the freeze. On 31 December they are 63 invalid programs and two on which
  clang and gcc disagree. The 44 refusals that it had went with [#6522](https://github.com/buster14a/buster/pull/6522)
  that day.

Both gates run until the new one catches every defect that the old one catches, compared by defect ID, affected revision
and mode, and every planted fault. Finding another defect on the same revision doesn't count. Each archived expectation
needs a successor, or a written disposition that a review has accepted.

## What a fix records

One line for its defect: the program, the affected revision, who found it first and when, the reference that says what
is right, the gap that remains, and why no test found it. The reasons are *no row*, *not generated*, *another
translation outcome than expected*, *not exercised*, *not observed*, *not exposed* and *not enough time*. Counting them
tells which part of the model to extend next.

## The steps

| Step | What it has to show |
| --- | --- |
| 1. Today's tools as version 0, in service, with new seeds and a command for each mode | A planted fault is reported once. The operational measure on the first cohort |
| 2. Version 1: types, forms and places in one set of tables. Then statements, scopes, the preprocessor and batches, then numbers and limits | For each version, the four-way table against the one before, on a cohort that starts after both are frozen |
| 3. Observers, readers that must agree, invalid pairs by clause, and `wf_tokfuzz` against clang and gcc | The same, and each relation's planted wrong answer is caught |
| 4. The new gate beside the old one, and the three ledgers | Its measured time, prevention, and what the section above demands before the old one goes |
| 5. The linker's model | The same as step 2, for links |
| 6. The surface table. 7. The quality table | The map of issues, reviewed one by one, before anything closes |
| 8. Foreign suites by pin (`gcc.dg`, clang's, lld's and mold's tests) as a source of rows | A class for every file |

The order follows from what was missing, by one reading of the 104 compiler defects: a type, form or initializer in 27,
a statement, scope or preprocessor text in 22, a number or limit in 15, an observer in 11, and a constraint in 11. The
rest are options, attributes and run states.

Building goes on while a cohort runs, and steps 5 to 8 don't wait for 2 to 4. After each step the owner gets one table:
both, only old, only new and neither, by population, with the unexposed beside it, every loss explained, the CPU hours,
the queue's seconds, the lines to maintain, and the misses by reason. No single number ends the work. Where each version
finds what the other doesn't, both can stay.

## What it doesn't claim

- **It can't avoid** planned work, trouble in CI, faults that clang and gcc share, races, or a loss of speed on the
  9700X.
- **The measurements are pilots** in a cloud container, on defects that shaped this design. They tested the procedure.
  They don't show that the new model is better: only a cohort that comes later can.
- **Some of it is a reading.** What a defect's tests had lacked, and which defects a tool can reach, are judgements and
  not measurements. The second one was made twice, apart. All seven defects that the pilot found are among the nine that
  both readings call reachable.
