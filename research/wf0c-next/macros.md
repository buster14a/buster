# Macros at half the price: what is built, what it is worth, what was rejected

Steps 1 to 14 are on `18aed4fd`, the base of that time; "On main" below has the merged code against `36f4fd39`. Counts are the kit's: exact instructions, and its model of cycles (0.17 an instruction, 26 a misprediction, 8 an L1I
miss). "all" is a whole compile over B's, "pp" the `wf_pp_` functions over B's.

## Steps

| step | what | Lua batch all / pp | radbin | lnk | raddbg | sqlite3 | shell | c-testsuite |
|---|---|---|---|---|---|---|---|---|
| 1 | a macro's text is read 64 bytes at a time | 0.983 / 0.938 | 0.984 / 0.927 | 0.991 / 0.941 | 0.995 / 0.957 | 0.996 / 0.957 | 0.998 / 0.958 | 0.994 / 0.983 |
| 2 | calls through an argument stay in the plan | 0.945 / 0.802 | 0.968 / 0.874 | 0.980 / 0.889 | 0.991 / 0.931 | 0.998 / 0.967 | 0.999 / 0.971 | 0.994 / 0.985 |
| 3 | short definitions, one path for plain calls | 0.943 / 0.787 | 0.958 / 0.801 | 0.966 / 0.800 | 0.985 / 0.888 | 0.990 / 0.906 | 0.993 / 0.909 | 0.992 / 0.966 |
| 4 | plans are written once, from left to right; no batch copies of them | 0.892 / 0.614 | 0.946 / 0.765 | 0.960 / 0.765 | 0.978 / 0.859 | 0.983 / 0.857 | 0.986 / 0.877 | 0.979 / 0.926 |
| 5 | arguments by one vector, `NOTMIN(x)` 64 tokens at a time, a batch keeps texts and plans where they are | 0.872 / 0.560 | 0.941 / 0.747 | 0.957 / 0.750 | 0.967 / 0.776 | 0.980 / 0.847 | 0.983 / 0.864 | 0.986 / 0.909 |
| 6 | a first use goes back to the loop; two faults put right | 0.868 / 0.544 | 0.940 / 0.740 | - | 0.967 / 0.773 | 0.976 / 0.820 | - | - |
| 7 | the own name is found while the text is read | 0.867 / 0.541 | 0.940 / 0.737 | 0.956 / 0.742 | 0.967 / 0.771 | 0.979 / 0.819 | 0.982 / 0.853 | 0.981 / 0.905 |
| 8, 9 | three more faults put right, one of them serious | 0.869 / 0.544 | 0.942 / 0.740 | 0.958 / 0.745 | 0.970 / 0.774 | 0.979 / 0.822 | 0.984 / 0.856 | 0.983 / 0.904 |
| 10 | the loop ends when the table of names grows | 0.869 / 0.542 | 0.943 / 0.742 | 0.958 / 0.748 | 0.971 / 0.778 | 0.980 / 0.828 | 0.983 / 0.855 | 0.982 / 0.904 |
| 11, 12 | three more faults of steps 2 and 4 | 0.872 / 0.551 | 0.944 / 0.748 | 0.960 / 0.754 | 0.972 / 0.783 | 0.980 / 0.836 | 0.985 / 0.863 | 0.983 / 0.907 |
| 13 | a crash of step 3, and three looks behind a plan's end | 0.870 / 0.550 | 0.943 / 0.747 | 0.957 / 0.751 | 0.970 / 0.780 | 0.979 / 0.832 | 0.982 / 0.862 | 0.982 / 0.907 |

musl, 24 files with a process each: 0.992 / 0.916 after step 13. Its batch is too long for Pin's command line. Steps 8 and 9 add no instructions
that these counts show, and steps 10 to 13 add 0.1%.

**The aim is not reached.** It was 0.5 for `wf_pp_` on the Lua batch, radbin, lnk and raddbg, and 0.667 on sqlite3, shell, c-testsuite and
musl. The Lua batch is close, the others are not. No corpus is slower by the model; c-testsuite executes 0.03% more instructions. Nothing here has been timed on the 9700X.

What is left of `wf_pp_`, in points of B's: the loop itself (3 in Lua, 8 in radbin, 12 in raddbg, 23 in sqlite3), nearly one misprediction for
each macro that it stops at; reading texts (5 to 8); plain calls (3 to 10); making plans (10 in Lua, 9 in radbin); and 6 to 15 for includes, `#if` and
opening files, which weren't part of this. The last experiments gave less than half a point each.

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

### 6. First uses, and two faults

The loop sent the first use of a macro to the general executor, which made the plan and then ran it. `wf_pp_first_use` only makes the plan, and the loop
looks at the macro again, which has a fast entry now.

The value fixtures `splice_digraph` and `pp_tmpl` found two faults of the steps before, which 38,000 random programs had not. `%:%:` with a splice in
its middle is one `##`, and since step 1 it was read as two `#`. And since step 4, a plan pasted a function-like name out of an argument although
the parameter behind it could be its parentheses, as in `CAT(P_, ONE seq)`. The generator makes both shapes now.

### 7. The macro's own name

`wf_pp_plan_make` compares each name with the macro's own anyway. `wf_pp_plan_install` read the plan again to find it, and does so only
if there is a `##` now.

### 8 and 9. Three more faults

**Steps 4 to 7 are not to be used without this one.** `#define M(x) #x x` behind two other macros (`G(x)` is `U(x)`, `U(g)` is `M(g)`) lost
the second `x` or got other tokens for it: `wf_pp_plan_call` noted a string as a place where the argument had been written, and copied from there. All gates
passed with it, and so did the comparison of all objects. The generator had shown it, but `classify.py` excused each program that had an
invalid `##` anywhere, and `mfuzz.c` kept three differing programs of a job only.

The second fault is one of B's in a file alone, but not in a batch: a name behind that of a function-like macro, on a later line, took that macro's line
for its `__LINE__`. `pp_tmpl` has both cases now.

Step 9: `a## ##b`, which clang refuses and gcc and B take, wrote tokens out of memory that nothing had set, since step 4. `wf_pp_plan_make` leaves two
`##` in a row to the old compiler.

lnk's object has the time of day in it (`__TIME__`), so it can differ by a second from one run to the next, B's from B's too.

### 10. A loop without an end

**Steps 6 to 9 are not to be used without this one.** The loop of `wf_pp_expand_raw_to_tile` kept a pointer to the table of fast entries, which moves when
the table of names is full. Until step 6 that only cost time. Since then a macro's first use goes back to the loop, and if the names in its text had filled
the table, the loop read the old one for ever: 7 of PCRE2's 31 files didn't end, and a file of 300 macros is enough. The loop reads the pointer again
now, and `wf_pp_first_use` says yes only for an entry that the loop takes. No corpus, no gate of the list and no random program had shown it; the
gate `libraries` did. `pp_grow` is the fixture, and 495 files of 40 to 14,000 macros give B's objects.

### 11. Names that an argument's own paste makes, and the order of `__COUNTER__`

**Steps 4 to 10 are not to be used without this one.** With `J(a, b)` as `JJ(a, b)` and `JJ(a, b)` as `a ## b`, the argument `V_ ## s` of `J(W, V_ ## s)` is a
paste of its own: if it makes a macro's name, that is replaced before `W` is put in front. `wf_pp_plan_paste` joined `W` and `V_` at once, since both
are known when the plan is made. The gate `cxx` showed it in 223 of 1,000 units; it isn't in the list for this work, but `pp.c` is C++'s, too. 23,000 more units
of its generator show nothing that B has right. mfuzz writes such families of macros now, and finds the fault in 96 of 4,000 programs.

`__COUNTER__` in two arguments of one call is counted where the macro's text has the parameters first (clang, gcc). B and this branch did it in the
order of the arguments, but B was right by chance if another argument was a function-like macro's name alone. Such a call goes to the general
expander now, so `F(__COUNTER__, __COUNTER__)` with `b a` as its text differs from B, and is as clang's.

### 12. A mistake in a plan that is made ahead

Since step 4 the plan of a macro is made when another one's plan needs it, which may be for nothing: `m` is `D(T(_),)`, `D(x, y)` is `m`, and `T(b)` is
`@ ## b`. Here `D`'s plan was made while `m`'s was, and its paste of a stray `@` was reported, though the argument is dropped wherever `m` is
used. The old compiler leaves such a plan now without a word, as it did for C++ already, and the general expander reports the
paste if it is ever made. One in 100,000 programs showed it, by its exit code.

### 13. What the sanitizers find

Since step 3 a macro whose text begins with `##` could crash the compiler. A lone carriage return in front hides the `##` from the check at the `#define`, and B
takes the program. The old compiler's mask of all special tokens was taken for the one of the parameters.

One of 200,000 programs crashed. `macros/sanitize.sh` finds such things every time: it runs the generator on drivers with AddressSanitizer and
MemorySanitizer, and both find the known faults of steps 3 and 4 at once. MemorySanitizer showed three places where a vector's look at the token behind
the next one went past the plan's end. What stood there could refuse a plan or send it a slower way, never with other tokens. Then
the generator's programs were clean with both.

mfuzz keeps every program that differs now, and three of four batches have only files that B takes (one bad file made a batch fail, and then
only messages were compared: 95% of them). `classify.py` asks clang about the first token that differs, and `redc.py` makes a batch small
while clang agrees with B. `whole.py` is the strictest: it compares the whole token streams with clang's and gcc's.

On step 13, 100,000 new programs (80,000 files and 20,000 batches of six) were compared with B; 719 differ, all with B's exit code. In 168 this
build has the whole token stream right and B has not; in 242 both are right (mostly B leaves out a place in a batch, or clang and gcc don't agree); in 8
neither is, or the compilers' output can't be read back; in none B alone is right. The other 301 have no right answer: both builds refuse 144, and 157
have an invalid `##`. A third of the files and a quarter of the batches are refused by both, so their messages are compared, and their tokens up
to the mistake. 40,000 more programs are clean with AddressSanitizer and with MemorySanitizer.

All groups of `wf_gates` pass on step 13, and `msan`. So do 9,999 of 10,000 units of `wf_cxx_check --generate`; the other one is wrong in B, too.
`check-call-graph` fails, as it does on B, for the cycle of `wf_hdr_cont_advance_cold`, which has two functions of `demand.c` in it now. Step 14 adds
the recursion of `wf_pp_plan_make` to its list, with its bound.

## On main

### 15. The merge

`97ec4cca`. Batch copies of texts and plans are gone, the redefinition checks of #6618 and #6795 are whole, and the loop has a turn for each place
of a growing tile. A reader of `pp_plan_dep_used` that came with the merge asked for this unit's plans, but the field counts the whole batch's here, so
each header of a batch went the slow way (step 16). A field whose meaning changes should get another name.

### 16. What a batch and a small process lost

On the 9700X the merge gained 11.8% on the Lua batch and lost 2.4% on musl's, 1.5% on c-testsuite and 0.8% on musl one file at a time. The causes:

- musl's `syscall()` family has no plan of its own, only one for each number of arguments, and both were found again in each file. They are kept
  now: that there is no plan needs no check, and a plan for a number of arguments is compared with the names it rests on at its first use in a unit.
- `wf_dm_apply_macs`, as above.
- `cc.order` and `cc.layout` named none of the new functions. They lay 850 KB behind the loop, in windows that a small process faulted in for them
  alone. After `wf_layout`: 38.0 faults for a c-testsuite file and not 42.1, 18.6 for a musl file and not 24.8, 24.9 for a Lua file and not 31.7 (in a
  container). **Run `wf_layout` before timing code with new functions.**

### 17. Messages as B has them

The plan writer looks at macros that a call may never come to, so a mistake that it meets counts for nothing: it gives up, and the old compiler
works on the called macro as before and reports what it meets. For a macro in another one's plan it stays silent, too, and leaves no trace.

Of 70,000 random programs, half of them with `-std=c17 -pedantic-errors`, both builds refuse 53,000. 319 had other messages before this step, and 302 have
them still, since B's tokens are wrong there. Against a B with only those mistakes put right (`hook.py` without its first part), 5 are left: other
`__LINE__`s in a message's words, or two and more mistakes in one call. The smallest:

```c
#define F(b) __VA_OPT__
#define M() F(1V
M(k)    // B: __VA_OPT__ can only appear in a variadic macro; here and clang: too many arguments
```

No exit code differs. An expansion that is too big for its buffer and has a wrong argument count, too, ends with "macro expansion capacity exceeded"
in the stream version of the memory plan, where main names the argument count.

### 18. Two needless runs of the old compiler

A macro that gives its `...` to one without a plan has none either, and the string of a parameter that an empty macro is given for is `""` (glibc's
`__ASMNAME`, in each process that includes its headers). Modelled cycles: a c-testsuite file 0.9945, a musl file 0.9966, a Lua file 0.9970.

### Counts

The whole tree with the lead's parts, against main at `36f4fd39`, at 0.19 cycles an instruction and 43 a misprediction:

| row | instructions | mispredictions | cycles | `wf_pp_` cycles |
|---|---|---|---|---|
| shell | 0.927 | 0.864 | 0.895 | 0.817 |
| sqlite3 | 0.920 | 0.862 | 0.889 | 0.829 |
| radbin | 0.876 | 0.836 | 0.860 | 0.726 |
| lnk | 0.871 | 0.837 | 0.856 | 0.725 |
| raddbg | 0.903 | 0.868 | 0.891 | 0.785 |
| Lua batch | 0.790 | 0.771 | 0.780 | 0.555 |
| c-testsuite batch | 0.925 | 0.896 | 0.911 | 0.912 |
| musl batch, every 4th file | 0.925 | 0.842 | 0.883 | - |
| Lua, a process a file | 0.936 | 0.833 | 0.871 | 0.704 |
| musl, a process a file | 0.866 | 0.817 | 0.836 | 0.899 |
| c-testsuite, a process a file | 1.011 | 0.934 | 0.958 | 0.889 |

### Checks on `2d35430e`

Objects, messages and exit codes of the eight corpora, in batches, one process a file and in 90 random batches. All groups of `wf_gates` and `msan` (`opt` with
its test repaired, which called a function that another branch had renamed). 138,000 random programs, half of them strict: no exit code differs, and nowhere is B alone
right; where one `__LINE__` in a call over several lines differs, clang and gcc do, too. 24,000 programs under ASan with UBSan and under MSan. PCRE2's 31
units and 495 sizes of the growth sweep. Not timed here.

### 19. A call that a macro's text opens

`#define J K(` and then `J 5 )` is valid C, and main refuses it: what the general expander got of the line ended at the first token that is no macro and
no parenthesis. It says now when its tokens end inside a call that they open, and gets them up to the `)` that closes it. `values/pp_open_call.c` has
the cases. `macros/open-call-for-main.patch.xz` is the same commit on main at `0ec2b18b` (`xzcat FILE | git am`). In a program whose call is never
closed, which clang refuses, the tokens behind it can differ from main's.

### 20. A macro's row moves when its table grows

Reading a text interns its names, and that can take waiting `#define`s into the macro table, which then grows and moves. The reader wrote a macro's row to
where it had been before, and so did the plans' functions. In lvm.c that happened at the real sizes. The row in use stayed "not read yet", so its text was
read a second time, and no output was wrong. Each function takes the row's address again now after anything that can read a text.

`macros/growth.py` finds such things: it lets one table at a time start small, sweeps that size entry by entry, and says when a column that a growth has left is
written to. After the change: 32 tables, 38,000 compiles of 14 files with headers, no write and no other object. The columns that are left are still read,
which the memory plan allows as long as it never uses that memory again.

### 21. A review of the lead's lexer parts on `d789d96b`

- `wf_dir_word` took a directive's name of 34 to 38 letters in a skipped group for its first letters, since `bzhi` reads eight bits of its index. Reported.
- 37,165 random conditions agree with clang (`macros/conditions.py`); 14,000 files of directives, comments, line ends and headers without tokens had no other
  difference (`macros/directives.py`), nor had some 500 cases of waiting `#define`s with odd names, pragmas, computed includes and up to 140,000 macros.

### 22. Calls in the stream take the callee's plan

`00200.c` of the c-testsuite nests `TEST4` in `TEST3` in `TEST2` in `TEST1` in `CHECK` in `PTYPE`. The outer ones have no plan, since they make a string of `(X)`
and are too long. So the general expander did all of it token by token, 145 instructions for each that came out. Now a call at its top level is written from
the callee's plan, if nothing that the call leaves is to be looked at again: no argument that is replaced has a macro's name, nor has the plan's
text, and the plan needs no name that is hidden there. Strings are no obstacle, as the stream knows every blank. If a callee's text has macros and no plan yet,
the first such call makes it. What the stream leaves goes to the tile 16 tokens at a time. Together: c-testsuite batch 0.924 of the instructions and 0.954 of
the modelled cycles, others level.

Two mistakes on the way, both found by the fuzzers: `wf_copy_pp_toks_small` writes in front of its target if it gets no tokens, and an argument that an inner
call drops isn't in the plan's text, but its macros must be looked at.

### 23. A mistake that was lost

Since step 17 a plan that is made ahead takes a mistake back. But behind a text that can't be read the old compiler went on, read the same text again, and in
the failed state the reader took it as read. `#define Q '` used through two other macros lost its "missing terminating '": some other message came, or none
from the preprocessor. Behind a mistake no text is read any more. The large generator had not found this in 300,000 programs; `macros/mistakes.py` writes
six small macros, one of them unreadable, and finds it in 1 of 2,000. 50,000 of its programs have main's exit code and message now.

### 24. main at 3ee23462

main keeps the runs of the lexer for C too now (#6934), and finds the place of a macro's name from them (`wf_pp_place_of`). That is the one mechanism here:
`wf_pp_name_place_cold` is gone, and so is the rule that a call is where its `(` is, which was wrong for an object-like macro in front of a `(` on the next
line. In 20,000 random programs main alone is right in none, and in 87 this branch has the line that main misses, since the segment that a call opens ends where
the call does (step 20).

Two faults of the branch outside of the preprocessor showed in this merge. `wf_materialize_plain_proto_cold` bound a late prototype over what the name means in
the open block, and the file's prototype was lost behind the block: the next call passed an int for a double. main's `values/scopes.c` has the case. And three
readers of whole parameter lists didn't refuse two parameters with one name, which main does since #6700.

The merge costs 0.5 to 2.0% of the modelled cycles, where main paid 0.4 to 1.2%. What is over main's in the small processes is mispredictions in functions whose
instructions are the same; `wf_check_stored_protos` is the largest real part.

### 25. The first use of a macro that is the name of another one

In a file with `<stdio.h>` alone, 30 of the 48 macros that are used for the first time have a text that is only the name of another macro (`__DEV_T_TYPE`), and
all 30 are used once. In 44 files of the c-testsuite it is 420 of 729, in 12 of Lua 380 of 1,587, in 24 of musl 1 of 367. Such a macro was read, got a plan
and an entry, and then nobody asked again. Now `wf_pp_first_use` reads the name where the text is and takes the entry of the macro at the end of the way,
for this use alone (`wf_pp_lone_name`). The macro is marked, and its second use makes the plan. The last macro has to be a fixed text, and its plan may not need a
name on the way, since `#define X Y` with `#define Y X + 1` gives `X + 1`. A batch keeps plans for its later units, and so doesn't do this.

At 0.235 cycles an instruction, 29 a misprediction and 10.5 an L1I miss, both sides with a layout of their own: `<stdio.h>` alone 0.979, a file of the
c-testsuite 0.984, one of Lua 0.994, batches and musl level. Taking, reading and planning was 8.7% of the first and is 8.1% of a process that is 2.1% shorter.

`macros/chains.py` makes headers of such macros and files that define them again and call them. Without the check of the names on the way it finds 243 of 8,000
programs, and `values/pp_order.c` fails.

### 26. The second reading: when a macro has no plan

`wf_pp_plan_make_in` writes out what a macro's text becomes. If macros are left in that, which are only complete now, the result is read again as if it were the text (`wf_pp_plan_again`), up
to eight times. Two kinds are left: a name that a `##` made, and a function-like macro's name that has a `(` behind it now, as `NAME_X` in `CALL(I, NAME_X)(3)`.

**Why it is dangerous.** C finds the arguments of a call first and replaces the macros in them after that. A call that is only found in the second reading has its arguments replaced
already. It is the same only if nothing that was replaced between its parentheses, or behind it, can end the call or divide its arguments, and if each name still knows what hides it.
The last silent faults of the planner were of this kind. So the rule is: *if it can't be shown in two sentences, there is no plan*, and the general expander reads the use token
by token. That costs time and is never wrong for this reason.

The macros of the examples: `CAT(a,b) a##b`, `CALL(f,x) f(x)`, `I(x) x`, `D(x)` empty, `NAME_X(x) [x]`, `R )`, `P , 5`.

| no plan, if | example | where |
|---|---|---|
| **what is written in the first reading** | | |
| a macro leaves a comma, or a parenthesis without its partner, and something in the text may be called later: a parameter, a name that a `##` makes, a macro's name or a call that a call leaves (`WfPpPlan.calls`) | `CAT(NAME_,X)(4 P)`, `I(NAME_X)(4 R` | end of `wf_pp_plan_range` |
| a call leaves a parameter in front of a `(` | `I(v)(3)` | `wf_pp_plan_range` |
| an argument has something that is still to be called, and also a name that is hidden or in doubt there | `I(CAT(I,)(1))` | `wf_pp_plan_settle` |
| an operand of `##` has something that is still to be called | `CAT2(I(H)(1),2)` with `CAT2(a,b) CAT(a,b)`, `H(x) h` | `wf_pp_plan_waits` |
| **in the second reading** | | |
| whatever replaces a macro has a comma or a single parenthesis, also outside of a call: `calls` is always set there | `NAME_2(x) x, x` in `CAT(NAME_,2)(3)` | end of `wf_pp_plan_range` |
| the name went through a macro that itself depends on that name, so nobody knows whether it is hidden | `H` in `F(H)(2)` with `F(x) H(1) x` | `BUSTER_WF_PP_PLAN_DOUBT`, `wf_pp_plan_again` |
| the macro's plan, or the macro that it is a word for, needs one that came before: it may be around this place, and then it isn't replaced here | `I(J)(3)` with `J(x) I(x)` | `wf_pp_plan_meets_cold`, `wf_pp_plan_came_before` |
| the called macro has `#` or `##`: they take the argument as it was written, and that is gone | `CAT(NAME_,S)(q)` with `NAME_S(x) #x` | `wf_pp_plan_call` |
| there is a `##`, a `__LINE__` or `__COUNTER__`, or a **called parameter** between the parentheses | `CAT(NAME_,X)(v(1))` | `wf_pp_plan_call` |
| the call **drops an argument that has a macro**: what that leaves could have ended the call | `CALL(D, CAT(R,))` | end of `wf_pp_plan_call` |
| an object-like macro's plan has more than 128 tokens: it would be run with the plan, and that can't be done where something is called | `CAT(LON,G)` | `wf_pp_plan_range` |
| **after the last reading** | | |
| a function-like macro's name is left at the end, or in front of a `(`, a parameter, a `##` or a `__LINE__`: what is behind the use can call it | `CAT(NAME_,X)` | `wf_pp_plan_leaves_call` |

The limits of the first reading hold as well: 1,024 tokens, 254 dependencies, calls of up to 64 tokens and 16 parameters, 12 macros in one another.

**What keeps its plan**, and is worth it (without the second reading the lead measured musl's batch at +3.4%, radbin +1.3%, lnk +0.8% modelled): `CAT(NAME_,X)(3)`, `I(NAME_X)(3)`, a call with macros
that leave no comma and whole pairs of parentheses, and a dropped argument without a macro.

`macros/planrules.py PRINTER COUNTER` checks this table: 32 macros, each with or without a plan as it says and with clang's tokens. Whoever changes a rule should run it, and then the lists that
aren't random: `allcalls.py`, `separators.py` and `tools/macall.py`. Of the last four faults random programs met three, once each in 86,000 to 480,000 programs, and one not at all. The lists have
48 to 288 programs that show them.

### 27. The last checks, on `17d3f34f`

Tokens against `clang -E` read by the same build. "Differ" counts programs that clang takes; main is ba2f255b without corrections (`NOFIX=1`, see `hook.py`).

| list or generator | clang takes | differ | of these, gcc differs from clang too | main |
|---|---|---|---|---|
| `macall.py` p, n, 3, complete | 2,932,742; 5,018,745; 3,530,722 | 0 | - | not run |
| `allcalls.py`, complete | 874,752 | 0 | - | 302 of 22,019 wrong in one part of 40 |
| `separators.py`, complete | 4,048 | 0 | - | 135 wrong |
| `tinymac.py`, 300,000 each: plain, variadic, commas with `-std=c17` | 256,791; 261,564; 262,649 | 0 | - | not run |
| the same, commas | 262,991 | 3 refused | 3 refuse | refuses them |
| the same, separators | 258,083 | 1 refused, 1 not defined by C | 0 | the same two |
| the same, separators and commas | 262,889 | 2 refused | 1 refuses | refuses them |
| the same, one process a file and batches, 20,000 | 17,378 | 0 | - | not run |
| `callfuzz.py`, 600,000 each: plain, wide | 428,703; 486,422 | 0 | - | not run |
| the same, commas; with `-std=c17`; with counters | 477,511; 476,759; 499,942 | 7, 8 and 9 refused | all refuse | not run |
| the same, separators | 492,551 | 351 refused, 38 other tokens | 5 of the 38 | refuses 254, wrong in the other 135 |
| `statefuzz.py`, single and in batches | 5,000 | 0 | - | not run |

- **What is refused and what differs with separators:** calls that begin in a macro's text and end outside of it, as `#define F D(` with `F TWO(1) )`. The arguments of D are replaced though D drops them, and a
  mistake in them is reported. `D(TWO(1))` as people write it is right. 22 of the 38 differ only in the spaces of a `#x`. One of the 38 is fixed behind this commit (`pp_cut_call.c`).
- **Not compared there:** 36 of 3,000 files, about 5,500 programs, that clang refuses even when the programs with its errors are taken out.
- Two buster-cc against each other, main and this: `mistakes.py` 6,000 and `latefuzz.py` 4,000 the same, messages as well.
- All eight corpora in batches, and ctest220, lua33 and musl1336 in one process a file: objects and messages are main's, with buster-cc, and with buster-opt at -O0, -O1 and -O2.
- The other front end generators, half size: the AVX2 build does what the Zen 5 build does in each. buster-opt -O2 against main's: nine invalid programs that main takes are refused now, as by clang and gcc, one on
  which main never ends is refused, and in one valid program main leaves out tokens of a string that are there now, as in clang and gcc. The rest are other messages for programs that both refuse.
- `wf_gates`: build, self, tile, ctest, sqlite, lua, musl, rad, libraries, skip, tokfuzz, objcheck, opt, cxx, calls, gen, san and msan pass. Not run: tsan, csmith, equiv, kernels, versions, number.

## Where the output differs from B's on purpose

clang agrees with the new output in small cases of all but the last. No object of the eight corpora differs.

`values/pp_order.c` has all that matter, where clang, gcc and this build agree, and `diag/clauses.txt` has the wrong number of arguments.

- `__LINE__` in an argument, behind an alias, or in a macro's first use has the line where it stands.
- `L ## #x` and `#x ## y` keep the string. B made the identifier `Labc` of `L ## #x` in C.
- `__COUNTER__` in several arguments of a call is counted in the order of the parameters in the text.
- What a call drops is still expanded, for a wrong number of arguments in it and for a `)` that it brings. B took the first and refused the second.
- A plan of B's that was made at a macro's use outside of another macro is used inside of it, too, where one of its names may not be replaced.
- An invalid paste with a parenthesis of a call, as in `F(a)##x`, can leave other tokens. clang and gcc refuse such a program; B and the new build
  take it, and neither has clang's tokens.
- Messages: see step 17. A batch also has the message of a unit whose wrong tokens B took.

## Rejected

| what | Lua batch | radbin | sqlite3 | shell | why |
|---|---|---|---|---|---|
| up to eight macros for one token replaced at once, with gathers and an expand, instead of one by one | 0.943 | 0.964 | 0.988 | 0.994 | 10,000 mispredictions fewer on sqlite3, but 0.95 M instructions more; one by one gave 0.938, 0.957, 0.989 and 0.992 |
| blocks of 2,048 tokens whose macros are all looked up first, 16 at a time, and merged into the text with expands; then only the longer ones are visited (four variants) | 0.893 | 0.957 | 0.986 | - | 30% fewer mispredictions in the loop, but about 130 more instructions for each 64 tokens; without it 0.892, 0.946 and 0.983. raddbg gained from the pairs only, which are kept (step 5) |
| one comparison for a fast entry's kind and version, instead of two branches | 0.893 | 0.946 | 0.983 | - | the mispredictions only move to the next branch |
| fast entries and plain calls in arguments, too (`wf_pp_expand_range_soa`) | 0.873 | 0.941 | 0.981 | - | 0.8 M instructions fewer, but as many L1I misses more: 0.872, 0.941 and 0.980 without it |
| the general executor's questions skipped for a call whose plan is made | 0.869 | 0.940 | 0.977 | 0.980 | nothing on five corpora |
| the words of a `##` chain put together in one register and interned once | 0.870 | 0.942 | 0.979 | - | 0.4 M instructions more in radbin: chains are short |
| plans for texts that call a parameter with macros around it, instead of the old compiler | 0.870 | 0.940 | 0.978 | - | takes nothing off `wf_pp_`, and is one more rule |

## Tools

`macros/mfuzz.c` compares two builds on random programs, `macros/hook.py` makes a build that prints each token behind expansion, and
`macros/judge.py` asks clang about a difference. hook.py puts B's mistakes above right, so that they aren't found again and again.
Its COUNT is the number of programs of all jobs together. MFUZZ_FLAGS gives both compilers flags. `macros/messages.py` compares the messages of what it
kept, and `macros/shuffle.py` compares batches in random orders with B's: it found a valid file of musl that main refused. With NOFIX=1 hook.py only prints. `macros/classify.py` sorts a run's differences, and `macros/red.py` and `macros/redb.py` make a program or a batch small.

### 21. A review of the plans, of the waiting #defines and of the plain items

By another session, on `6c1b8ccf`. Five faults, each with a fixture case:

- `787cf524`, wrong code, only here: a name that `##` makes while a plan is written was no dependency of the plan, so a later `#define` of it changed nothing.
- `13bca590`, wrong code, only here: a macro's name in the middle of a chain of `##` had the kind that means `__LINE__` and its like in a plan, and became `__FILE__`.
- `06ad5d6c`, in main, too: the last token of a longer operand of `##`, a macro's name that its own replacement has left, was replaced again.
- `f1313c6d`, in main, too: an `#if` that asks for `__LINE__` moved that of the tokens in front of it.
- `30df2ebb`, two of three cases in main, too: a batch took a file that is refused alone, where a header names a tag for the first time in a bound or an attribute.

mfuzz had shown none of them, since its names are rarely what a `##` makes, and never something that changes between two uses. `statefuzz.py` has nine short names that are made of each
other and changes them between the uses, with `push_macro` and headers: 27,000 programs and 13,000 batches against clang. `replayfuzz.py` has headers whose declarations macros make, which
each file defines otherwise: 4,400 batches against the files alone and against main. `plaindiff.c` calls both readers of items on random token streams: 5.8 million items that the masks take.

Left, and main's: `, ## __VA_ARGS__` replaces the macros in its argument first, where clang and gcc take it as written (`#define f(a, ...) f(a, 1, ## __VA_ARGS__)`, `f(x, f(y))` gives `f(x, 1, f(y, 1))`
for `f(x, 1, f(y))`), and drops the comma for `f(a, )`, too, where they keep it. One program in 15,000: the general expander joins the hide sets of the two tokens of a `##` where they
should be intersected (`#define bab b ab`, `#define a bab`, `#define ab a C(ba, a ba)`, `C` as a paste through a second macro: `ab` keeps a `bab`).

### 22. The review goes on: cut calls, and a batch behind an error

On `da5be063`. Two faults, each with a fixture case:

- `f7d18daf`, a second message, only here: a macro that is first asked for behind a mistake has a text that nobody has read, and it was kept as such for the batch's next compile. That is
  the refused file's own second look, which then left the macro's calls as they stand.
- `e8ae8fe7`, in main, too: `int b[] = { 9 * 0 };` left its 9 behind the end of `.data`, and the next file of a batch had it in a gap between two objects. The objects' values were right.

The first commit also doesn't keep the plan for a number of variable arguments that is made behind a mistake. That is a precaution: 816 programs made for it, each as the file's own second
look and in front of another file, were right without it, too.

Calls whose `)` comes from another tile, another file or behind a directive had no fault. `cutfuzz.py`: 10,600 programs, each at eight sizes of a tile. For 36 of the last 9,000, all of which
clang refuses, the build isn't as main or isn't the same at each size: 29 that main takes and the build refuses, one the other way round (`V(L(,,))+` over four headers, where a macro's
text opens a call), and 6 where a call that a macro's text opens never ends, and its name comes twice at one size of a tile. Main has that, too (`#define L F`, `#define G L(G`, `G(2`).
One parenthesis has no partner in each of these files, so a compile refuses them at every size.

No driver goes on behind a file that failed: `buster-cc`, `buster-opt`, `buster-wf` and the manifest all stop there. `errbatch.py` therefore takes a build of `buster-cc` that does, by
one line in `app/cc.c`, and compares each file of a batch with that file alone. Its files share a header with 26 macros, some with a faulty text.
A second build looks at every file of a batch twice, by one line in `wf_compile_unit`, not only at those that need it. The objects of 1,589 files (lua33, ctest220, musl1336) are main's
with it, and 2,500 batches of errbatch.py and 1,500 of zerofuzz.py are right. In 1,500 of replayfuzz.py only 8 files differ from main's, alone, by a `__LINE__` that `f1313c6d` put right.
`zerofuzz.py` has static objects whose values turn out to be zero, against clang's bytes, and against the same file behind another one in a batch.

### 23. One planner

Main's plan compiler (`wf_pp_compile_tmpl_complex_cold`, 1,440 lines, and 34 helpers) was still asked where `wf_pp_plan_make` gave up: for 489 of 25,200 plans over the eight corpora, and for
each number of arguments of a macro that passes its `...` on (1,787 times). Without it and nothing in its place radbin had 7.2% more instructions, raddbg 8.6%, Lua's batch 2.8% and musl by
file 3.7%: a use without a plan is expanded token by token. Six rules in the planner took its place:

| rule | who needs it |
|---|---|
| the text is written out with `...` as that many parameters, in macro 0's name (`wf_pp_plan_here_cold`), also for a variadic macro in a text | musl's `__syscall`, lnk |
| a text may call a parameter, and an argument may, if nothing that is replaced divides the arguments | Lua's `op_arith` |
| the macro's own name may stand in front of a `(`: it stays | musl's `__syscall3` |
| an alias of a function-like macro is called as that one | Lua's `setobj2t` |
| what the text becomes is read again, with the names that a `##` or an argument brought as its macros (`wf_pp_plan_again`) | MD5 in radbin and lnk, musl's `__syscall ## 3` |
| an object-like macro whose plan is long is run with the plan, also in a call's argument | raddbg's `rd_regs_lit_init_top` |

Plans have room for 1,024 tokens now (512 before), and dependencies are listed once if there would be more than 254.

Faults on the way, all of them found by `cutfuzz.py` and `mfuzz.c` and none by the corpora: a name that is read again had lost what hides it (three kinds), a macro that is run with the plan didn't
know what is hidden there (only a macro with a plan of its own may be run now), a hidden name at a plan's end was called by the `(` behind it, and mistakes in the text of a macro
in a call that never ends weren't reported. `values/pp_read_again.c` has the cases, but for the
second one, which only the token printer shows. In 340,000 programs of mfuzz 74 that a compile refuses in any case name another mistake than before;
the ones that were made small have a call that never ends and a second mistake. In 25 other programs the tokens differ, and the new ones are clang's: `f(, )##x` with an empty `x` left a
`##` in main. Three programs in 60,000 batches with an invalid paste (`)##x`), which clang refuses, are refused or taken otherwise than by main.

Price with layouts of their own (instructions, before to after): shell +0.05%, sqlite3 -0.08%, radbin -0.30%, lnk -0.30%, raddbg -0.05%, Lua's batch -0.29%, ctest220's -0.45%; by file Lua 0.00%,
ctest220 -0.08%, musl +1.38%. A musl file with a system call takes about 11,000 instructions more for the plans of `__syscall`, which are made for one use.

Rejected:

| what | lines | price | why |
|---|---|---|---|
| object-like X-lists through `wf_pp_expand_range_soa` instead of `wf_pp_expand_xlist_soa_cold` | 463 | radbin +1.4%, lnk +0.8%, raddbg +0.4% | the special form looks up the called macro once for the whole list |
| function-like X-lists (`wf_pp_exec_xlist1_cold`) left to the general expander | 159 | radbin +7% | |
| the template loop in `wf_pp_exec_mac_soa` left to `wf_pp_exec_tmpl_slow_cold` | 94 | Lua +0.10%, ctest220 +0.11% | just over the limit |
| no plan at a variadic macro's first use for a number of arguments | - | musl by file +0.3% | the general expander costs more than the plan for such a use |
