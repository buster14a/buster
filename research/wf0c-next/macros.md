# Macros at half the price: what is built, what it is worth, what was rejected

Base B is `18aed4fd`. Counts are the kit's: exact instructions, and its model of cycles (0.17 an instruction, 26 a misprediction, 8 an L1I
miss). "all" is a whole compile over B's, "pp" the `wf_pp_` functions over B's.

## Steps

| step | what | Lua batch all / pp | radbin | lnk | raddbg | sqlite3 | shell | c-testsuite |
|---|---|---|---|---|---|---|---|---|
| 1 | a macro's text is read 64 bytes at a time | 0.983 / 0.938 | 0.984 / 0.927 | 0.991 / 0.941 | 0.995 / 0.957 | 0.996 / 0.957 | 0.998 / 0.958 | 0.994 / 0.983 |

### 1. The reader of macro texts

`wf_pp_read_body` classifies 64 bytes with the lexer's tables, cuts tokens by masks, compares the words with all parameters eight at a time and
interns the rest. What a vector can't cut or value (literals, comments, numbers of several words, digraphs, stray bytes) is an event for
`wf_pp_body_event`, one token at a time. A splice counts as a gap when the bytes beside it can't belong to one token, so nearly all spliced
macros (28% of radbin's) are read where they are. Before, they were copied and their places put right afterwards.

It also ends some mistakes of B's: in a spliced macro, B looked a number's spelling up at an offset of its copy, and spelled `1.` as `1.5` if
that stood there, or `017` as `15` in a batch; it spelled `%:` as `#`; and a `\` that a splice leaves at the end of a line was lost.
clang agrees with the new results.

## Tools

`macros/mfuzz.c` compares two builds on random programs, `macros/hook.py` makes a build that prints each token behind expansion, and
`macros/judge.py` asks clang about a difference. hook.py puts B's mistakes above right, so that they aren't found again and again.
