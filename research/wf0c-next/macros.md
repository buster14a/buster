# Macros at half the price: what is built, what it is worth, what was rejected

Base B is `18aed4fd`. Counts are the kit's: exact instructions, and its model of cycles (0.17 an instruction, 26 a misprediction, 8 an L1I
miss). "all" is a whole compile over B's, "pp" the `wf_pp_` functions over B's.

## Steps

| step | what | Lua batch all / pp | radbin | lnk | raddbg | sqlite3 | shell | c-testsuite |
|---|---|---|---|---|---|---|---|---|
| 1 | a macro's text is read 64 bytes at a time | 0.983 / 0.938 | 0.984 / 0.927 | 0.991 / 0.941 | 0.995 / 0.957 | 0.996 / 0.957 | 0.998 / 0.958 | 0.994 / 0.983 |
| 2 | calls through an argument stay in the plan | 0.945 / 0.802 | 0.968 / 0.874 | 0.980 / 0.889 | 0.991 / 0.931 | 0.998 / 0.967 | 0.999 / 0.971 | 0.994 / 0.985 |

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

## Tools

`macros/mfuzz.c` compares two builds on random programs, `macros/hook.py` makes a build that prints each token behind expansion, and
`macros/judge.py` asks clang about a difference. hook.py puts B's mistakes above right, so that they aren't found again and again.
