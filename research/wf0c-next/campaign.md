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
