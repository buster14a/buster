# Macros at half the price: what is built, what it is worth, what was rejected

Base B is `18aed4fd`. Counts are the kit's: exact instructions, and its model of cycles (0.17 an instruction, 26 a misprediction, 8 an L1I
miss). "all" is a whole compile over B's, "pp" the `wf_pp_` functions over B's.

## Steps

| step | what | Lua batch all / pp | radbin | lnk | raddbg | sqlite3 | shell | c-testsuite |
|---|---|---|---|---|---|---|---|---|
| 1 | a macro's text is read 64 bytes at a time | 0.983 / 0.938 | 0.984 / 0.927 | 0.991 / 0.941 | 0.995 / 0.957 | 0.996 / 0.957 | 0.998 / 0.958 | 0.994 / 0.983 |
| 2 | calls through an argument stay in the plan | 0.945 / 0.802 | 0.968 / 0.874 | 0.980 / 0.889 | 0.991 / 0.931 | 0.998 / 0.967 | 0.999 / 0.971 | 0.994 / 0.985 |
| 3 | short definitions, one path for plain calls | 0.943 / 0.787 | 0.958 / 0.801 | 0.966 / 0.800 | 0.985 / 0.888 | 0.990 / 0.906 | 0.993 / 0.909 | 0.992 / 0.966 |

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

## Rejected

| what | Lua batch | radbin | sqlite3 | shell | why |
|---|---|---|---|---|---|
| up to eight macros for one token replaced at once, with gathers and an expand, instead of one by one | 0.943 | 0.964 | 0.988 | 0.994 | 10,000 mispredictions fewer on sqlite3, but 0.95 M instructions more; one by one gave 0.938, 0.957, 0.989 and 0.992 |

## Tools

`macros/mfuzz.c` compares two builds on random programs, `macros/hook.py` makes a build that prints each token behind expansion, and
`macros/judge.py` asks clang about a difference. hook.py puts B's mistakes above right, so that they aren't found again and again.
`macros/classify.py` sorts a run's differences, and `macros/red.py` and `macros/redb.py` make a program or a batch small.
