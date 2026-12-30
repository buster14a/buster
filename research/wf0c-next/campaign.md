# The last campaign: every generator against main

On 29 December, with new seeds, twice each: the shipped build, and one with `-DBUSTER_WF_CHECK_TABLES=1`, whose tables are small, move often and
have garbage behind them. First ccbe460a against main 8ecc33ec, then, half as long, 186dcd3e against main 3204fc70. Main had the repaired search for
an error's line (a23d6ab5) in both, and from the second half of the first run on also the fixes of its faults A, B and D below, which would hide others.

About 466,000 programs with each build, of which 170,000 are valid, and 135,000 `#if` conditions, 2,250 files of directives and 3,450 batches.

| generators | programs with each build | valid | what was found |
|---|---|---|---|
| `constfuzz` (new) | 30,000 | 11,700 | fault 1 |
| `declfuzz`, also in batches | 38,550 | 7,100 | fault 2; main's faults A to D |
| `callfuzz`, `exprfuzz` | 60,000 | 34,500 | faults 3 and 4 |
| `breakfuzz`: files, headers, batches | 8,700 | 1,300 | fault 6 |
| `breakfuzz` with `PUNCT=1` (new), and 58,500 more | 8,800 | 790 | faults 4 and 7 |
| `batchfuzz` | 900 batches, 6,500 more with the checks | all | fault 5 |
| `replayfuzz` | 3,750 | 3,500 | main's fault E |
| `crfuzz` | 6,840 | 3,600 | main's fault F |
| `ovfuzz`, `ovbatch`, `initfuzz`, `asmnamefuzz`, `namefuzz`, `bigfuzz`, `deffuzz` | 153,000 | 40,400 | nothing |
| `latefuzz`, `mistakes`, `redefbatch`, `itemfuzz`, `keptcalls`, `statefuzz`, `errbatch`, `tablefuzz`, `zerofuzz`, `shuffle`, `chains`, `cutfuzz` | 127,000 | 53,500, and an unknown number of the 22,500 of `mistakes` | nothing but known classes |
| `iffuzz`, `conditions`, `condfuzz2`, `condfuzz3`, `condbatch`, `directives` | 30,000, and the conditions above | 14,100 | nothing; main takes one `> =` that clang refuses |

## Ours, all fixed

1. **A valid program didn't link** (57cb709d): `if ((unsigned long)5000000000)` kept its dead arm, since the short way for casts didn't say that the
   value is known.
2. **A hang**, main's as well (45bcba20): `long g[][0] = { 1 };`.
3. **A message that names the next token** (6829d0c4): `int w[sizeof(T])];` with a typedef `T`.
4. **Invalid calls compiled** (d868e747): `h(q->m, a]);`. A mask over four tokens' kinds took `]` for `)` and `}` for `,`.
5. **Wrong values in batches** (0db86309): a file's own macros used up the room that the tables keep for a header's waiting ones. With 300 waiting
   macros and 980 to 1,250 own ones, 14 of 289 programs were wrong and 2 were refused.
6. **An address kept while its table moved** (0db86309), in the evaluator of `#if`. Only the check build crashed.
7. **Invalid operands compiled**, in main, too (5941733a): `sizeof(a])`.

Each has a fixture that fails without its fix, but for 6, which only the check build shows. `int long x = 1;` in a block also had other code than main's,
as right as that; f64bc2bf gives it main's again.

## Main's, and right here

- A. A structure that contains itself, in an initializer: main hangs (f2c0f355).
- B. `T *p = {0};` reads the alignment of a structure whose number is other bits of the type (2f72e5d0): one frame was aligned to 38.
- C. `char a[1] = {2, 2};` leaves its excess value for the next file of the batch, whose zeros aren't zero then (e8ae8fe7).
- D. A structure that nobody uses is read when an inner one takes its name, so main finds a mistake in it by accident. Without the inner one both
  take it, though clang doesn't.
- E. `__LINE__` in macros that build declarations: 36 of 7,500, both builds together, and here it is clang's number.
- F. With `\r` among the line ends main loses a line at some places. For `\<LF><CR>` both count one line, and clang and gcc two.

## Known classes, unchanged

- A call that a macro's text opens goes on behind the macro, as in clang. In broken programs the first message is another one then, at clang's line.
- Main names no line, or one far away, for a macro call that is never closed.
- `cutfuzz`: programs that clang refuses and that are read differently by tile size, or that main takes.
- A type that an earlier parameter's name hides (`int f(u32 u32, u32 *x)`) is taken by both, unless the function is declared again.

# The second round, before the freeze

On 29 December, from ed805d24 (one planner for all plans, and the rule for elements that take no value) to cb2eaef9, against main 3204fc70 with the
repaired error search. About 363,000 programs with the shipped build and 481,000 with the table checks, 16,000 and 33,000 batches of `roomfuzz.py`,
and 6,700 and 14,300 other batches. Each fix was followed by new seeds, so not every program ran on the last commit: that had 35,000 of them, after
169,000 on the commit before the last fault.

New are `roomfuzz.py` (a header's waiting macros and many own ones that call each other, with `#`, `##` and `__VA_OPT__`),
`sigfuzz.py` (many signatures), `elidefuzz.py` (lists without inner braces) and, for batches, `declfuzz.py` with `BATCH=8`.
`roomfuzz.py` finds the fault it was written for: on ccbe460a 72 of 1,500 batches differ, and 1,187 with the checks.

## Ours, all fixed

1. **A valid table was refused** (246b1452) when a row had as many tokens as a tile.
2. **Two small valid files were refused, and others had wrong code** (202a6e3d): one place took a signature's row without asking for room. 26 of
   4,000 programs of `sigfuzz.py`.
3. **An address kept while its table moved**, twice (492076c7, e1bbdce5): the macro of `LIST(X)` while its argument is expanded, and the names'
   table over a call's arguments. Only the check build showed them, so they have no fixture. 1 and 2 have one.

## Main's

- G. **Wrong code, fixed here** (582e4baa): a function's typedefs take the `vector_size` of the typedef before them, or of the declaration behind
  the function. `sizeof(T)` is 16 for `typedef int T;` then. It has a fixture.
- H. `D1 ## 009` in an `#if` is refused, since main reads `009` as a number before it is joined. Right here, as in clang and gcc.
- I. `weak` on a structure's member makes a function weak that returns the structure. Both do; in one of 90,000 programs only main does. Left alone.
- `vector_size` on a variable or a member still does nothing (#5573).

No other valid program differs from main, and no invalid one compiles here and not there.

# The third round: room that is asked for too early, and the newest main

In the night to 30 December, on 8f66cc4d and 8ab103f8, against main 3520153a and e5cb1f1a with the known fixes and the repaired error search.

## The hunt

A function asks whether a table has room, something in between takes a row of the same table, and then it writes. Fault 2 of the second round was
one. Two ways to find the others:

- `everyrow.py` makes a compiler whose tables start with 3 rows, grow by exactly what is asked for, or by a random surplus, and free their old
  places, with ASan at the end of each column. All 877 files of src/samples/compiler, also at -O2, c-testsuite, Lua, musl and sqlite3.c, one process
  a file, and the generators: about 125,000 programs after the last fix. `everymove.py` does this for the macros' tables.
- Every call that makes a table grow, read from the question to the write.

What they found, all fixed:

1. **Wrong objects for small valid files** (85738b07): the encoder didn't ask for room for branches and relocations behind 16 micro-ops of which one
   addresses `rsp`. Ten calls with seven arguments, six of them strings, were enough. Main has it, too: 700 conditional calls in a function give an
   object that doesn't link there, and 1,000 crash it. `values/stack_args_dense.c`.
2. A declaration's return type was read in the names' old place (85738b07), and a macro's row was used after the chain of names that it starts
   (74a71f84). The results were right.

After that nobody writes behind a column or in an old place any more. What still reads behind one are whole vectors that mask it.

## The newest main

`structfuzz.py` is new: structures in a file's own text, between up to 24 includes, and in its headers, with old-style definitions and `[*]`: 12,100 sets
of three files with the shipped build and 9,000 with the checks. With each build 45,000 programs and 2,100 batches of `declfuzz.py`, 30,700 broken real
files, 19,300 of them made from src/samples/compiler, 62,800 programs of the others and 3,000 batches. The last fix (89298005) came after these.

- No valid program is refused here that main takes. Where valid ones differ, the branch has clang's values: five sample files (#6635), and files
  of macros that call each other, which main refuses ("macro hide-set pool exhausted").
- Invalid files that compile here and not in main are those of main's case D above, and `has_include.c`, which clang takes, too.
- **A lost message, fixed** (89298005): behind the first error the search leaves out lines that share a word with the statement that it took away, but
  not for "unexpected 'x' after 'y'". The new "expected an expression after" wasn't excepted.
- Left alone: `int` counts as such a shared word. Without the keywords the search would find 118 more of clang's errors in 2,100 broken files, and
  21 at lines that clang doesn't name.
- Left alone, in both: a value that is longer than a tile once its macros are expanded is refused. And in one of the 45,000 programs of `declfuzz.py` main names line 1
  for a broken list where we name none.

## Scopes of statements

On 163dccaa with main b697bdf1, whose tags and enumerators end with the statement that declares them (#6970). `scopefuzz.py` is new: it declares a few
names again and again, with other sizes and values, in the headers of statements, in what these control, in blocks, lists and declarations, by every
operand that can hold a type. The programs run and compare what each name meant with clang. With each build 14,000 programs and 3,500 batches of
four, and 12,000 programs of `declfuzz.py` with 14,000 others; `everyrow.py` once more over all samples and corpora.

- Branch and main agree in all of them, but for one more message in three broken programs.
- **A hang, main's as well, fixed** (565805d1): an array whose bytes don't fit has the size 0 behind the error, so a structure with 2^31 elements
  looked small enough for registers, and the walk for its class visited each: 21 seconds for one line.
- Left alone, in both: what the step of a `for` declares isn't seen in its body, since the step is lowered behind it. gcc and clang agree that it is.
