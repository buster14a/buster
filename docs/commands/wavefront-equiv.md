# Wavefront: the machine code against clang's (`wf_equiv`, #6249)

Whether our compilers' machine code does what clang's does, for every input. Part of [the wavefront guide](wavefront.md), which has the
tools, the builds and the gates. [The checks guide](wavefront-checks.md) has the other checkers. `wf_equiv pair` and `wf_equiv layer`, which compare
two versions of a vector kernel, have [a guide of their own](wavefront-kernels.md).

`wf_equiv` compares our machine code for each function of a C file with clang's at `-O0`, for every input: the same result,
the same calls with the same arguments, the same memory, and no byte read or written that clang's code leaves alone. Nothing
runs, so any C file is a test. The idea is that of Rui Ueyama's [sail-x86](https://arxiv.org/abs/2611.40606), which proves
that a rewritten block of instructions does what the original does. Here the original is clang's code. The tool is written
from scratch and needs clang and `llvm-objdump`, but no solver.

```sh
clang -std=c17 -O2 -march=x86-64-v3 -maes -Isrc -fno-strict-aliasing -Wall -Wextra -Werror -Wno-unused-function \
    src/tests/compiler/equiv.c -lm -o build/wf_equiv
./build/wf_equiv --cc build/buster-cc --opt build/buster-opt --all a.c -- -Iinclude -DNAME=1
./build/wf_equiv --cc build/buster-cc --function f a.c   # why f's codes differ, and the code of both
./build/wf_equiv --self-test                                # the test of the checker
```

| Verdict | Meaning |
| --- | --- |
| `proved` | Equal for every input |
| `proved to 3 turns` | Equal for every input that goes round each loop at most 3 times, and these inputs reach all of its code |
| `proved in part` | The same, but for fewer turns, where the steps didn't suffice, or without code that takes more turns to get to. The reason says how many instructions nothing was compared for |
| `wide` | Proved, or to so many turns as the reason says, but the code also reads what is in a bit-field's unit beside the bytes that clang's code takes, and writes it back. That is allowed for padding and for fields of the same run, but not for other members, which it doesn't tell apart (`bitfield_neighbours.c` does, #6255) |
| `order` | Equal, as far as the comparison gets, if calls, or calls and stores, leave alone what is read around them, and `wf_equiv` can't tell that C leaves that open. Where a sequence point decides it, `order` is a bug |
| `undefined` | Every path of clang's code ends in undefined behaviour |
| `differs` | There are inputs that show it. The report says what differs |
| `undecided` | With the reason: too many paths or steps, or something that has no model yet. That is `long double` (#6467) and arrays of variable length (#6470) |
| `unreadable` | An object, clang's IR or its report of the frames is missing or broken. Never expected |

## What it compares

- **One text.** clang preprocesses the file with our compilers' values for the macros that differ, and compiles the result at
  `-O0` without builtins, jump tables and fused operations. Our compilers read the same text, so an error of our preprocessor
  only shows with `--own-preprocessor`. A file that clang refuses as our compilers see it gets a second try with clang's own
  macros, but not with `--own-preprocessor`. The summary names these units and counts their proofs, since our compilers would
  make another text of the file.
- **Paths.** Registers, memory and what each call leaves are unknown numbers. `wf_equiv` follows clang's code down one path
  after another, and at the end of each our code along every path that is possible there. Any two pointers may be equal. A
  function of the file that our code inlined is followed on clang's side too. For a computed goto, the checker can use
  clang's list of destinations when it can match the only indirect jump to that goto and recover all its labels. Otherwise
  the path must rule out any other destination. An indirect jump that might leave the function makes the result undecided.
- **Loops.** One whose number of turns is fixed runs in full, up to 40 turns that are alike and up to 12 that aren't. Any other
  is cut after 3, and a path after 255 calls or 20,000 instructions. What it does up to its last call is compared, too, so a wrong
  call in a loop that never ends shows.
- **Constants without a name** (string literals, vectors, tables for `?:`) are one if all their bytes are the same. How many they have says
  clang's label, which `-Wa,-L` keeps, or an entry's size in a section that the linker folds. A zero ends only what stands among strings. One
  of ours that is none of clang's is another one, also if both start alike.
- **Values.** Equal values mostly have one form. Where they don't, their bits are compared as decision diagrams. A product, a
  quotient or a floating-point result is a function of its operands, with a few exact rules.
- **Floating point.** Results are compared, in the environment that C gives without `#pragma STDC FENV_ACCESS ON`: rounding to
  nearest and no trap for any exception. `comiss`/`comisd` (`vcomiss`/`vcomisd`) also track `FE_INVALID` (`MXCSR.IE`) where a
  function observes it through `<fenv.h>` (`fetestexcept`, `fegetexceptflag`, `fegetenv`, `feholdexcept`, `feupdateenv`) or
  `stmxcsr`/`vstmxcsr`, so signalling and quiet comparisons are told apart there; other exception flags and traps are not compared.
- **Differences** need an example: numbers for the registers and for memory with which the two codes really differ. C leaves
  the sign and the fraction of a NaN that an operation gives open, so these bits show none. Infinity in its place shows one if
  the whole number is compared. If only a part is, as where code stores a number in halves, its bits don't say which of the two it
  is. A difference without an example is `undecided`. So is one that may only be there because a function that our code inlined isn't followed on clang's side: when
  48 are followed already, or when the steps run out before the next look (#6455).
- **Order of evaluation.** In `x + f()` or `a[i] = f()`, C leaves open whether `x` or `i` is read before the call. Our code
  may then read it at another time than clang's, and the proof says `with reads in another order that C leaves open`. clang's
  line table gives the place of each instruction in the text, and the operator that joins two places orders them or doesn't
  (C17 6.5p3). Open are the arguments of a call and its function, the two sides of an assignment, the operands of an operator
  other than `&&`, `||`, `?:` and the comma, and `p` and `f()` in `p[f()]`. A read must also keep its side of every other read
  that C orders before or after it, and nothing comes between the two halves of `n++`. The body of a function that ours has
  written out counts as one thing, which comes before or after the read as a whole. What a write leaves counts by its value: a
  wrong one that is only there for a while is a write that C doesn't have. Where there is a doubt, or C orders only wholes, as
  the elements of an initializer, two things count as ordered. That gives an `order` at worst, never a wrong proof.
- **Conditional moves.** Where clang's code has branched, the path says which way a `cmov` of ours goes, and it's a plain move then (`eq_way_of`, #7020). So an address of a
  local that it chooses stays one of the frame, and a division of what it chooses is the division that clang's code has.
- **Divisions by constants.** A product with a constant, shifted right, is taken for the quotient that it is
  (`src/tests/compiler/equiv_divide.c`, #7019). The divisor comes from the constant and the shift, and the error has to stay small enough for
  every number that the other factor can be. So a multiplier that is wrong for one input isn't one.
- **Undefined behaviour** ends a path where clang's sanitizers trap: signed overflow, shift counts, division by zero, `bool`,
  array bounds, conversions of floating point, `__builtin_unreachable`. Alignment, null pointers and pointer overflow aren't
  among them, since programs rely on them. No sanitizer checks that an `_Atomic _Bool` is 0 or 1. clang's IR shows where one is
  loaded, by the name `loadedv`. There `wf_equiv` adds a call that is given the byte, and clang compiles that IR. That this name
  stands for a `_Bool`, and for nothing else, is an assumption about clang. The self-test checks it with the clang at hand: such
  a byte is 0 or 1, and an ordinary one beside it, or in a variable of that name, can have any value.
- **Uninitialized memory:** where clang's value comes from it, ours may be whatever clang's could be. The reverse is a
  difference.
- **The frame.** The ABI promises a multiple of 16 for the stack and nothing more. Where code rounds an address in its frame,
  for a local aligned to 64 bytes, say, the functions are compared with the frame at every place that matters, up to a page.
  Our locals must have the alignment that their types ask for, and the stack the callee's at each call. clang's report of its frame
  doesn't name the locals. They are the slots whose sizes follow each other as the locals do in clang's IR (`eq_settle_slots`).
  Where that fits at several places and it matters, the function is `undecided`.
  clang aligns every array of 16 bytes or more to 16, so its IR doesn't tell `_Alignas(16) char a[16]` from `char a[16]`. Its debug
  information does (`eq_settle_locals`). The IR has that if the unit's text has the word `align`, which about doubles the IR's size.
  If it's missing then, or doesn't have the array, both are possible.
  Where ours has written out a function, the places of its locals may serve again from the next call on, once clang's code has
  returned from it. Until then a write to them counts.
- **Static objects** must have the same first value, down to what their pointers lead to. What clang puts into a constant section
  is constant in our code, too, wherever we put it.
- **Symbols.** Both objects must define the same for other files, each symbol of one kind. Ours may leave out a static function,
  but not if it still needs it. Its code may not name what clang's object doesn't, as a call that never runs would (#6319). A
  name that stays open without a use is for `wf_objcheck` to refuse (#6318, #6423).
- **What it can't see:** what clang gets wrong too, more turns of a loop than above, a read of a `volatile` object that is missing,
  a second return of `setjmp`, other threads, `.eh_frame`, functions outside `.text`, and everything `undecided`. Run-time
  functions such as `__divti3` count as functions of their operands. A proof takes the functions that are called as equal; each
  has a verdict of its own.

## The gate

`wf_gates --only equiv` compares both compilers with clang on the `objcheck` gate's [corpora](wavefront-checks.md#the-corpora) and
fixtures, but for two of the RAD Debugger's programs.
Of 20,000 functions, 79% are proved for `buster-cc` and 7% more to 3 turns; 11% are undecided. It takes
117 s in a 4-CPU container, with both versions' drivers, and runs in the merge queue and in full runs, on the item `m1`. What it may find is in
`src/samples/compiler/equiv/known.tsv`: each difference and `order` with its reason, the units that clang refuses, and how
many functions of each group must be proved for every input (`at least`) and to 3 turns (`at least to 3 turns`), where one
that our object leaves out counts as proved. Anything else fails: a line that no longer happens, too, and an object or a
report of
clang's that can't be read (`unreadable`). When it fails:

- **A new line** has the file's form. If our code is wrong, fix it or file it. If C allows it, add the line with the reason.
  A new fixture may need some. A name that ends in `*` and a number, `update_or_b_*12`, is that many functions that begin so.
  An `order` needs the reason in C's terms: which two operands, elements or objects. The failed run's directory `TMP` has what
  shows why (RAD's paths start in its `build/`):

  ```sh
  grep -P '^lua/lcode\t' TMP/equiv.tsv > one.tsv
  TMP/wf_equiv --cc TMP/buster-cc --list one.tsv --function stringK
  ```

  In that output, mode 0 compares strictly. Modes 1 to 5 let reads come at any time that C allows, and print which ones do, or
  what keeps them from it. 6 and 7 take calls, or calls and stores, to leave alone what is read around them.

- **A line that doesn't happen** any more has to go.
- **Too few proved functions,** also when code has moved behind more turns of a loop (`proved in part`): compare `--all`'s output
  with the one before the change. Lower the number only with a reason in the pull request.

A budget of steps, not of time, ends a function (`--steps`), so every machine gives the same verdicts.

**Both host versions** are judged at once with `--other-arch v3`, as on `m1` ([#6507](https://github.com/buster14a/buster/issues/6507)). The gate then also builds the AVX2 version's
`buster-cc` and `buster-opt`, and `wf_equiv` runs them (`--other-cc`, `--other-opt`) on each text that it compiles. Each has to write the object that is judged, byte for byte, or
refuse the unit with the same message. A refusal is an exit status of 1 and an error; anything else is `failed`, which no line of `known.tsv` can expect. A line `UNIT, compiler, -, other build` says what differs: compile the unit with both, and look at the first function whose code isn't the same.

## The self-test

It checks every rule for values against numbers in random worlds, about 300 pairs of functions or static objects of which
most must be refused, that no equal pair is called different with fewer steps, the rule for order on about 200 pairs of
places in an expression, clang's report of a frame, pairs of symbol tables, what the tool says of each form of instruction
against the processor, and that a run fails for each fault planted in its results and its input files. With C files, it tests
all forms of their code, too. A change to a rule needs a pair that only the old or the new rule gets wrong.
