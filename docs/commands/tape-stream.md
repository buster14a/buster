# tape-stream

Run commands and resolve source paths from the repository root. Follow the
[shared agent rules](../../AGENTS.md), including the 9700X lock and `cores`
requirements. [Command index](README.md).

## Module overview

The tape path's stream variant ([#4191](https://github.com/buster14a/buster/issues/4191),
step 3 of [#3817](https://github.com/buster14a/buster/issues/3817)): the
generator's second sink. Where its x86 sink writes an instruction for a
reduction, this one writes an entry of the typed stream Tier 1 reads
(`Tier0Function`, `typed_stream.h`), so that `--tier1` can compile from tape.
The issue has the hand-over list, the plan and the slices; this guide has what
is built and its test.

- `src/buster/compiler/c_tape_stream.c` is the unit: [the tape path's
  files](tape.md#module-overview) compiled a third time, with
  `BUSTER_TAPE_STREAM` set, as `c_tape_g.c` is the path with `-g`. Its entry is
  `c_tape_stream_compile` (`c_tape.h`), which compiles a request's unit as the
  path does and hands over its functions' streams and its symbols
  (`CTapeStreamUnit`) in place of an object; `c_tape_stream_release` frees
  them. As `c_tape_g.c`, it has no copy of the state the first unit's tests
  set (`BUSTER_TAPE_VARIANT`, `c_tape_base.c`): [the call graph's
  check](call-graph.md) fails a command that reaches two copies of a mutable
  `static`.
- `c_tape_stream.h` has the hooks: one macro per place the generator calls the
  sink (an operator pushed, a reduction, a call, an initializer, a statement, a
  return, a parameter, a local, a function's start and end, an attribute's
  name, a refusal; for control flow a statement's record pushed and closed, a
  condition, a loop's top and its continue point, an else, a logical
  operator's first operand, a conditional's `?` and `:`). In `c_tape.c` and `c_tape_g.c` each is `((void)0)`, so the
  units a plain `-c` and a `-g` compile run have none of it ([G2](#g2-the-plain-unit-is-untouched)).
- `c_tape_stream_sink.c` is what the hooks write. It keeps a shadow of the
  generator's value stack: a lazy value (a constant, a local, a global) is a
  leaf written when it is first used, a reduction writes its entry, and a
  conversion is inserted where the lowering's stream has one. Jumps whose
  target isn't written yet are chains patched at the target, and the result
  of `!`, `&&` or `||` waits until its use says whether the lowering writes
  it as branches or as a value. Its header comment has the rules.
- `c_tape_stream_test.c` is `test-tape-stream`, the first reader of the
  hand-over; `tests/tape-stream/` has its fixtures.

**The hand-over.** `CTapeStreamUnit` gives each taken function's columns
(kinds, classes, values), its locals and calls, and each of the unit's symbols
with its name and linkage (`BUSTER_C_TAPE_SYMBOL_*`: defined, internal, hidden,
protected, weak, a function, thread-local). The reader makes the rest: a scalar
signature's ABI rows, how code reaches each symbol (`symbol_access`, from the
linkage and the command's `-fPIC`/`-fpic`), and the flags the command's options
set (`avx` and `avx512f` from the target's features). The sink asks the reader
one question through `CTapeStreamReader`: whether a called function is one the
lowering gives a form of its own (`lowered_call`).

**What the sink takes**: functions whose locals, parameters and result are
integers or pointers. The first slice wrote their straight-line code: local
declarations with initializers, assignments to scalar locals and globals, the
arithmetic, bitwise, shift and comparison operators with C's conversions,
casts between integer classes and pointers, and direct calls with scalar
arguments and results. The second wrote control flow: `if` and `else`,
`while`, `do` and `for`, `break` and `continue`, `goto` and labels, a `return`
anywhere, `!`, `&&` and `||` as conditions and as values, `?:`, and a `switch`
the lowering dispatches by compares. Anything else it **refuses with a
reason**, for the function alone: the function is counted and left to the
lowering, and nothing of it is handed over. The reasons are the next slices'
work lists (members and pointers' objects, `_Bool` and floats, records,
strings, compound assignment, `++`, the comma, calls through pointers,
variadic and `noreturn` functions).

Of control flow the sink refuses what the lowering writes in a form the
generator's one pass can't follow yet:

| refusal | the lowering's form |
| --- | --- |
| a constant condition (an `if`'s, a conditional's, a logical operator's first operand) | folded: the arm not taken is dropped (an `if` with a label in that arm tests the constant). A loop's constant condition is always tested, and the sink writes it |
| a statement after a jump | nothing until the next label or case. The sink drops a `break`, `continue`, `goto` or `return;` there and refuses any other statement, a declaration before a switch's first case included |
| a switch on a constant | folded: the entries of the case the constant selects alone |
| a switch dispatched through a jump table | four cases or more in four runs or more of consecutive values at one entry, a range of 65,536 at most, the cases a tenth of it at least (`tape_stream_switch_table`). The table's labels are symbols the hand-over doesn't carry yet |
| a switch of 128 cases or more without a table | a tree of compares |
| a conversion of a conditional whose arm is itself a join (`a ? (b && c) : 2` as a `long`) | sunk into the arm's own arms |
| `__builtin_expect` and its kin | a call the lowering gives temporaries |

Three refusals are for what the hand-over doesn't carry yet, not for the
stream: a function's static object (the lowering names it `function.name`), a
call of a library function the lowering computes inline or marks
(`abs`, `memcpy`, `setjmp` and their kin: `lowered_call`), and any call after
a unit's declaration of a `returns_twice` function (the generator ignores the
attribute, and the lowering's caller has `calls_returns_twice`).

## `test-tape-stream`

```sh
./build/compiler test-tape-stream -w tests/tape-stream/*.c
./build/compiler test-tape-stream -w -fPIC tests/tape-stream/*.c
./build/compiler test-tape-stream -w --expect-taken 427 tests/tape-stream/*.c
./build/compiler test-tape-stream -w --fault 1 tests/tape-stream/*.c
./build/compiler test-tape-stream -w --refusals file.c
./build/compiler test-tape-stream -w --print NAME file.c
./build/compiler test-tape-stream -w --lowered file.c
```

Each file is compiled twice in the process: by the full pipeline up to the
lowering's typed streams, and by the stream variant through the driver's own
`-c` command (other options are the compile's, as `-c` takes them). For each
function the variant took, the test makes a `Tier0Function` over the
hand-over's columns, which must pass `tier0_validate`, and writes it as text
beside the lowering's function of the same name: every entry, the locals, the
calls, the ABI rows and every scalar field, with symbols by name. **The two
texts must be equal.** A field `Tier0Function` gains is compared only once the
text has it (`tape_stream_print`) and the reader sets it: #4278's `avx512f`
would have differed unseen. After a merge of main, read `typed_stream.h`'s
changes. The last line counts the functions:

```text
test-tape-stream: 9 files: 429 functions taken (427 equal to the lowering's, 0 different, 0 invalid, 2 the lowering didn't select), 53 refused, 0 of the lowering's without a tape function, 0 units left the tape path
  refused 4: a statement after a jump
  ...
```

- *different* and *invalid* fail the command and print both texts or the
  validator's rule. *The lowering didn't select* is a taken function the full
  pipeline writes no code for (an unreferenced `static` function): validated,
  compared with nothing.
- *refused* functions are listed by reason; `--refusals` names each one. *Of
  the lowering's without a tape function* counts the lowering's functions the
  variant gave no record of: those of a *unit that left the tape path* (the
  path's own refusal, `BUSTER_TEST_TAPE_BAILS`'s reason).
- `--expect-taken N` fails where fewer than `N` functions were equal to the
  lowering's, so a run that compares nothing passes nothing. CI pins each
  row's count; a slice that takes more moves the pin up.
- `--fault N` is the negative control: it changes each taken function's
  stream before the comparison (an entry's value, kind or class, by `N` and
  the function's number) and fails unless every changed stream was found.
- `--print NAME` writes both texts of one function; `--lowered` writes the
  lowering's text of every function and compares nothing (what a new
  construct's stream has to be).
- Run with `-w`: a unit the full pipeline would print a warning for leaves the
  tape path first ([Strictness](tape.md#strictness-3820)), and nothing of it
  is compared.

The fixtures, one family a file, each function a case:

| file | what |
| --- | --- |
| `scalars.c` | arithmetic, conversions and stores over every integer class |
| `forms.c` | the lowering's normal forms: constants' classes, late conversions, divisions and remainders by powers of two, shifts, comparisons' results |
| `linkage.c` | how code reaches a symbol: hidden, protected, internal, weak, undefined and aliased functions and objects, under each pic option |
| `expressions.c` | expressions of one-construct probes that were equal |
| `control.c` | `if`, the loops with their continue points, `break`, `continue`, `goto`, returns anywhere, constant loop conditions, loops nothing leaves, dropped jump statements |
| `logic.c` | `!`, `&&` and `||` as conditions and as values, negated first operands, `?:` and its arms' classes, conversions sunk into a join's ways |
| `switches.c` | switches by compares: fallthrough, shared entries, a default anywhere, nested switches and loops, each integer class |
| `outside.c` | one function per refused construct, so that a refusal that starts being taken wrongly shows as a difference |
| `twice.c` | a unit that declares a `returns_twice` function: its callers are refused, its other functions taken |

Beyond the fixtures, the rows a slice is accepted on (CI runs the first):

```sh
./build/compiler test-tape-stream -w --expect-taken 94 PINNED $(sed -n 's|^\([0-9][0-9]*\)$|build/c-testsuite/tests/single-exec/\1.c|p' tests/c-testsuite/subset.txt)
./build/compiler test-tape-stream -w -std=gnu99 -DLUA_COMPAT_5_3 -DLUA_USE_LINUX lua-5.4.8/src/*.c
```

`PINNED` is the pinned corpus's target and headers, as CI's row has them.
c-testsuite's subset: 113 taken, 94 equal, 19 not selected, 0 different; Lua
5.4.8's 34 files: 128 taken, 128 equal, 0 different, 976 refused.

## Adding to the sink

1. Find what the lowering writes: `--lowered` on a small file, one construct a
   function.
2. Open the construct in `c_tape_stream_sink.c` where a refusal names it. A
   new place in the generator takes one hook line there and its macro in
   `c_tape_stream.h` (with the `((void)0)` twin); nothing else changes in the
   shared files. A mutable `static` the shared files gain is this unit's too:
   guard it with `BUSTER_TAPE_VARIANT` or keep it in `TapeCC`, and run
   `./build.sh check-call-graph --config Release`. The sink reads the unit's
   identifiers as the generator does (`Tape.names`, `TapeCompiled.identifiers`):
   this unit repeats `c_tape.c`'s `#pragma GCC poison idents TapeFront
   tape_front_of`, the pipe's contract ([tape](tape.md)).
3. Add the cases to a fixture and its refused neighbours to `outside.c`, run
   the rows above and one-construct probes against the lowering (they found
   what the corpora didn't: the library's inline forms, the returns-twice
   callers), and move the pins.
4. State G2.

## G2: the plain unit is untouched

#3817's G2 for this step is that a plain `-c` doesn't move. The variant is a
unit of its own and every hook is empty elsewhere, so the check is identity,
not a count: build the commit before and the commit after, and compare the two
plain units' code.

```sh
for unit in c_tape c_tape_g; do objdump -d -r --no-show-raw-insn "$(find build/cmake -name $unit.c.o)" | sed 1,2d > $unit.dis; done
```

The disassemblies of the two builds must be the same files (the debug
information's line numbers differ, the code doesn't). A pull request states
that, and `sqlite3.c`'s plain `-c` instructions and cycles on the 9700X by
both builds. The driver's one test of the reader's pointer before the path is
called is the only instruction a plain `-c` gains.
