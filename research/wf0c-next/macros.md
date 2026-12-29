# Macros at half the price: what is built, what it is worth, what was rejected

Base B is `18aed4fd`. Counts are the kit's: exact instructions, and its model of cycles (0.17 an instruction, 26 a misprediction, 8 an L1I
miss). "all" is a whole compile over B's, "pp" the `wf_pp_` functions over B's.

## Steps

| step | what | Lua batch all / pp | radbin | lnk | raddbg | sqlite3 | shell | c-testsuite |
|---|---|---|---|---|---|---|---|---|
| 1 | a macro's text is read 64 bytes at a time | 0.983 / 0.938 | 0.984 / 0.927 | 0.991 / 0.941 | 0.995 / 0.957 | 0.996 / 0.957 | 0.998 / 0.958 | 0.994 / 0.983 |
| 2 | calls through an argument stay in the plan | 0.945 / 0.802 | 0.968 / 0.874 | 0.980 / 0.889 | 0.991 / 0.931 | 0.998 / 0.967 | 0.999 / 0.971 | 0.994 / 0.985 |
| 3 | short definitions, one path for plain calls | 0.943 / 0.787 | 0.958 / 0.801 | 0.966 / 0.800 | 0.985 / 0.888 | 0.990 / 0.906 | 0.993 / 0.909 | 0.992 / 0.966 |
| 4 | plans are written once, from left to right; no batch copies of them | 0.892 / 0.614 | 0.946 / 0.765 | 0.960 / 0.765 | 0.978 / 0.859 | 0.983 / 0.857 | 0.986 / 0.877 | 0.979 / 0.926 |
| 5 | arguments by one vector, `NOTMIN(x)` 64 tokens at a time, a batch keeps texts and plans where they are | 0.872 / 0.560 | 0.941 / 0.747 | 0.957 / 0.750 | 0.967 / 0.776 | 0.980 / 0.847 | 0.983 / 0.864 | 0.986 / 0.909 |

### 1. The reader of macro texts

`wf_pp_read_body` classifies 64 bytes with the lexer's tables, cuts tokens by masks, compares the words with all parameters eight at a time and
interns the rest. What a vector can't cut or value (literals, comments, numbers of several words, digraphs, stray bytes) is an event for
`wf_pp_body_event`, one token at a time. A splice counts as a gap when the bytes beside it can't belong to one token, so nearly all spliced
macros (28% of radbin's) are read where they are. Before, they were copied and their places put right afterwards.

It also ends some mistakes of B's: in a spliced macro, B looked a number's spelling up at an offset of its copy, and spelled `1.` as `1.5` if
that stood there, or `017` as `15` in a batch; it spelled `%:` as `#`; and a `\` that a splice leaves at the end of a line was lost.
clang agrees with the new results.

### 2. Calls through an argument

`op_arith(L, l_addi, luai_numadd)` has `iop(L, i1, i2)` in its body: the argument names the macro. Such a plan ended when it ran, and the general
expander did the call, at 87,571 instructions each in Lua (26 calls) and 22,794 in radbin (`ROUND`, 80 calls). Now the executor marks the name in the
plan's output and expands just these calls there (`wf_pp_plan_run_calls`), if the two plans have no macro in common, F takes its arguments with their
macros replaced, and its text divides no argument (`wf_pp_plan_calls_argument`). `ROUND`'s plans ended for another reason: a function-like name at the end
of an *argument* was taken for the end of the text that is read so far.

The general expander did some things right that plans did not, so plans do them now, too: a `__LINE__` in an argument has its own line (clang and gcc
agree; B gave it the call's), and `#x ## y` keeps its string (B lost it). A `__LINE__` that no placed token is near took the file's first line, since the output's
end was looked up in a stale count.

### 3. Definitions, and the calls that need no thought

A `#define` line is searched once for `#`, `%` and `_L` (`wf_pp_define_full_cold`). Nearly all have none and don't start with a digit, so what is left is to
find the name's number and to write 64 bytes. Before, each definition went through three searches and a general install.

`wf_pp_call_plain` runs each plan that has only tokens and parameters. It takes the call as one vector of 64 tokens: a prefix sum over
the parentheses gives its end and the commas at depth 1, and a compress the places of the arguments. A macro in an argument that stands for one token
is replaced on the way. The four kinds of fast entries that end in "copy a run of tokens" share one path, and a plan that was made
before an unrelated `#define` is renewed in the loop (`wf_pp_plan_renew`), not in the cold path.

Plans also lost things that a call reads before it drops them. `#define H(p) D(p) x` with an empty `D` has to replace the macros in `p`, for their
mistakes and for a `)` that they bring; B forgets that, and `H(R z )` with `R` as `)` gave `x` for clang's `z) x`. Step 2 had made that
gap wider: a call `p()` in such an argument, a comma that a macro has left between the arguments of `p(...)`, and a `(` that a macro has left behind `p`. Each
of these now ends the plan or is noted in it, and step 2 alone is not to be used.

### 4. How plans are made

The old compiler replaced the names of a macro's text in passes over all of its tokens, 4.1 passes on average in Lua, each with a hide
set for each token: 4,826 instructions and 40 mispredictions a plan. `wf_pp_plan_make` writes the plan's tokens once. Where a name stands it copies the
finished plan of that macro, which it makes first if there is none, so a plan that several macros use is made once. A call in the text is read
as one vector of 64 tokens like a call in the tile, and each argument is written, its own macros replaced, right where the callee's plan has the
parameter. No hide sets are needed: a name that is reached again while its plan is being made ends the attempt. A `##` keeps the list of the macros that its
text is out of. The old compiler still gets what is rare (about 30 macros a unit instead of 500): calls of a parameter with macros around
them, macros that use each other, and `...` that a plan has to know the number of.

A batch kept copies of the plans of a unit for the next ones, with their dependencies. Making them is cheaper now: without the copies the Lua batch went
from 0.899 to 0.887 and c-testsuite from 0.999 to 0.992, and 900 lines are gone. The list of the macros in a plan, which only the recording of headers
read, is the plan's list of dependencies now. The copies of macro *texts* still pay (0.596 against 0.614 for `wf_pp_` on the Lua batch).

B took the line of the next token, or line 1, for a macro that leads to a `__LINE__` and was seen for the first time (`#define T fail(__LINE__)`, `T` alone on a
line). `wf_pp_name_place_cold` looks the name up in the source there.

### 5. Arguments, pairs, and what a batch keeps

`wf_pp_collect_args_soa` takes the arguments of a call of up to 64 tokens from one prefix sum and one compress, 16 bounds at a time
(`wf_pp_collect_args_long` has the rest). It is called for each row of a list of `X(...)` too.

Zydis writes 60,000 calls of `ZYDIS_NOTMIN(x)` for `, x`, with `ZYAN_FALSE` between them. `wf_pp_call_pairs` replaces all of those among 64 tokens at
once: 2.7 M instructions in raddbg where the old burst of four calls took 11.4 M.

Identifiers keep their numbers through a batch, so the pools of texts, plans, dependencies and bytecode are now left alone between its units, as long as they are
small. `WfPpKept` has a header's macro as it was read, by its name and its definition's hash, and its plan with the hashes of all definitions
that it depends on. A unit that defines them alike takes both; nothing is copied or probed for. It replaces the cache of texts (`pmac`), and
in the Lua batch 971 of 2,096 texts and 847 of 1,859 plans are taken.

## Rejected

| what | Lua batch | radbin | sqlite3 | shell | why |
|---|---|---|---|---|---|
| up to eight macros for one token replaced at once, with gathers and an expand, instead of one by one | 0.943 | 0.964 | 0.988 | 0.994 | 10,000 mispredictions fewer on sqlite3, but 0.95 M instructions more; one by one gave 0.938, 0.957, 0.989 and 0.992 |
| blocks of 2,048 tokens whose macros are all looked up first, 16 at a time, and merged into the text with expands; then only the longer ones are visited (four variants) | 0.893 | 0.957 | 0.986 | - | 30% fewer mispredictions in the loop, but about 130 more instructions for each 64 tokens; without it 0.892, 0.946 and 0.983. raddbg gained from the pairs only, which are kept (step 5) |
| one comparison for a fast entry's kind and version, instead of two branches | 0.893 | 0.946 | 0.983 | - | the mispredictions only move to the next branch |

## Tools

`macros/mfuzz.c` compares two builds on random programs, `macros/hook.py` makes a build that prints each token behind expansion, and
`macros/judge.py` asks clang about a difference. hook.py puts B's mistakes above right, so that they aren't found again and again.
`macros/classify.py` sorts a run's differences, and `macros/red.py` and `macros/redb.py` make a program or a batch small.
