# Wavefront: checkers, generators and diagnostics

What finds a wrong object or a missing diagnostic: `wf_objcheck`, `wf_equiv`, `wf_number_test`, `wf_gen`, `wf_calls`, `wf_sema`, `wf_fuzz`, the fixture
suites and the diagnostic pairs. Part of [the wavefront guide](wavefront.md), which has the tools, the builds and the gates.

## The object checker (`wf_objcheck`, #5837)

`wf_objcheck` reads an x86-64 object and nothing else, whichever path or compiler wrote it, and says whether it is well
formed. It is layer 2 of [the correctness architecture](../correctness-architecture.md). It shares no table and no code
with the compiler: `llvm-objdump` decodes, through `wf_opt_objsem.c`, the same decoder as [the encoder
corpus](wavefront-optimizer.md#the-encoder-corpus-5525)'s. No compile runs it.

```sh
clang -std=c17 -O2 -march=x86-64-v3 -fno-strict-aliasing -Wall -Wextra -Werror -Wno-unused-function \
    tools/wavefront/wf_objcheck.c -o build/wf_objcheck
./build/wf_objcheck a.o b.o                                         # exit status 1 if one fails
./build/wf_objcheck --jobs 4 --mode O2 --producer build/buster-wf-opt --record out.jsonl @objects.list
./build/wf_objcheck --faults shapes.o                               # the test of the checker
```

The first failure is an object's verdict. In the order they are checked:

| Rule | What it wants |
| --- | --- |
| `file`, `section` | A relocatable x86-64 ELF file; sections inside it that share no byte; whole table entries; one `.text`, executable and not writable; a `.note.GNU-stack` |
| `symbol` | Names, sections and sizes inside what they refer to; local symbols first; one global symbol a name; thread-local ones in thread-local sections; no undefined object that no relocation names (#6318) |
| `relocation` | A known type, an existing symbol, a field inside its section that no other one shares; a thread-local type for a thread-local symbol |
| `function`, `decode` | Functions that don't overlap and hold whole instructions; every byte of `.text` in an instruction or a jump table; only filler between functions |
| `reloc-field` | A relocation on an operand's field of its width, relative to `%rip` or not as its type says |
| `reloc-target`, `branch-target`, `jump-table` | A jump to an instruction of its function or to the start of one; a call to the start of one; a taken address or a table's entry at an instruction |
| `unwind-cover` | One `.eh_frame` entry for each function, of its length |
| `fall-through` | No path past a function's last instruction, unless that is a call |
| `stack-join`, `stack-return` | One stack depth where paths meet; at a return, the depth at entry |
| `call-alignment` | A stack pointer that is a multiple of 16 at each call |
| `frame-bounds`, `return-address` | No access below the stack pointer (128 bytes below it in a function without calls), and no store over the return address |
| `callee-saved` | `%rbx`, `%rbp` and `%r12` to `%r15` as at entry |
| `unwind-row` | At each call, `.eh_frame`'s row gives the caller's stack pointer, return address and callee-saved registers where the code has them |

- **Relocated fields.** Each one in `.text` gets a number of its own before the decoding. The operand must then show that
  number, so that LLVM and not a table here says where the fields are.
- **The flow.** From `stack-join` on, the rules follow every path of a function with what each general register and each
  saved slot holds, as a distance from the stack pointer at entry (`wf_objcheck_flow.c`). A realigned frame (#5571) is
  followed through its second frame record.
- **What it can't see:** a wrong value, a wrong register in a well-formed instruction, a missing statement. It takes for
  granted that a store through a pointer it doesn't know, or with an index, stays in its object. It doesn't look at the
  symbols' types beyond functions, nor at debug information.
- **Not followed.** A function whose flow it can't follow, such as one that loads another stack pointer, passes every
  other rule and is counted with the reason (`fallbacks`). Functions in other sections than `.text` are too.

**The gate.** `wf_gates --only objcheck` compiles [the eight corpora](#the-corpora), Lua's `luac.c` and the value fixtures
with `buster-wf-cc` and with `buster-wf-opt -O2`, and Lua and c-testsuite with clang `-O0`: 1,816 objects a path. The
inventory is exact (`wf_oc_reconcile`): the corpora's units, and every C file of `tests/wavefront/values` but the
harnesses and `unity.c`'s three parts, each fixture that the `values` suite lists among them.
The gate also checks that a missing or doubled unit is rejected. What doesn't pass must be `tests/wavefront/objcheck/expected.tsv`'s lines, each with its rule,
function and reason: another failure fails the gate, and so does a line that no longer happens. It took 13 s in a 4-CPU
container, 5 s of them in the checker ([record](https://github.com/buster14a/buster-performance/tree/29d2c0bbff/docs/measurements/wavefront-objcheck-5837-2026-12-22)).

**Two revisions.** `--parent-cc PATH --parent-opt PATH` name another revision's `buster-wf-cc` and `buster-wf-opt`, for a
change that must leave every object alone (#6269). They compile the same units with the same options, and each unit must
have one object from either side with the same bytes, at `-O0` and at `-O2`. The gate also checks that it finds a changed
bit in each corpus, a missing object and one too many. It adds 4 s. It says what it compared: each corpus with its hash,
this tree's commit and tree, the other revision's, and the hash of each driver, which `same-code` prints too.
[`same-code`](same-code.md) leaves the drivers of a base behind:

```sh
build/same-code revisions build/same
build/wf_gates --only build,objcheck --parent-cc build/same/base.out/buster-wf-cc --parent-opt build/same/base.out/buster-wf-opt
```

**The clock is fixed.** RAD's linker prints when it was compiled, so two of its objects would differ by the second. This gate,
`equiv` and `number` give every unit the same `__TIME__` and `__DATE__`. The timings leave that out: asking for the time is a part
of what they time.

### The corpora

`tools/wavefront/wf_corpora.h` says what the eight corpora are, for the timings and for this gate: `sqlite3`, `shell`,
`lua33`, `musl1336`, `ctest220`, `raddbg`, `radbin` and `lnk` (#6269). Each has its files, the directory that the compiler
runs in, its defines, include paths and other flags, and a hash of all of that and of every file in the directories that its
units come from and include from. An empty directory counts as none. A link in there, or what can't be read, is refused, since
a hash of files can't cover it.

- **`wf_bench --corpora`, `--sweep` and this gate compare the hash first,** so none of them can lose a file, take another
  one or drop a flag. The gate checks that: a changed byte in a unit or in a header, another file in a unit's place, a link, a
  directory that can't be read, and each flag changed or gone.
- **`build/wf_bench --corpora check`** prints what a machine has, and fails if it differs. A corpus or a flag that changes on
  purpose gets its new hash from there.
- **An equal hash means the same corpus, not the same compilation.** The headers of the system and of the RAD Debugger's
  libraries belong to the machine. `--corpora check` and the comparison of two revisions print them apart, as clang lists them
  (`-H`): how many a corpus reads, and a hash of their names and bytes. Objects of two machines are comparable only if these
  agree too. That is clang's view. It doesn't prove that Buster's own search finds the same files, but on one machine it finds
  the same ones for both sides of a comparison.
- **`equiv` and `number` take the units from here too.** `equiv` leaves out `radbin` and `lnk`, and keeps SQLite's loader of
  extensions, whose functions its list counts.

**Faults.** `--faults` seeds 39 faults, at least one for each rule, at up to four places each in the bytes of an object
that passes, and each must be rejected by its rule. `tests/wavefront/objcheck/shapes.c` has a place for every one, and a
fault without a place fails too.

**Other compilers.** clang's objects pass at `-O0` and `-O2` but for these, none of which is a fault of the object:

| Rule | Where |
| --- | --- |
| `unwind-cover` | An object compiled without `-fasynchronous-unwind-tables`, which `-ffreestanding` turns off |
| `reloc-target` | A `switch` whose impossible cases lead to the function's end (musl's `execvp.c` at `-O0`, Lua's `lgc.c` at `-O2`) |
| `unwind-row` | Inline assembly that pushes registers and calls (`callee_save_main.c`, `nested_regs_main.c`) |
| `stack-join`, `call-alignment` | gcc `-O2`: loops that probe the stack 4,096 bytes at a time, and calls of a local function that needs no alignment |

**The record.** `--record F` writes one line of JSON for each object (`wf_objrecord.h`):

| Field | Content |
| --- | --- |
| `format` | `buster-object-check/1` |
| `object_sha256`, `object` | The object's hash, on which records are joined, and its path |
| `producer`, `producer_sha256`, `mode` | `--producer`'s path and hash, and `--mode`'s text: `O0`, `O2`, or `O2-strict` with `--opt-strict`; null when not given |
| `tool`, `tool_sha256`, `rules` | `wf_objcheck`, its hash and the version of its rules |
| `verdict`, `first_failure` | `pass` or `fail`; null, or the rule, the function, the offset (in `.text`, or in the file for a rule about the file) and what is wrong |
| `functions`, `checked`, `fallbacks` | How many functions, how many were followed, and for each reason why not how many and the first |

- **For the project matrix ([#5630](https://github.com/buster14a/buster/issues/5630)):** a record is one more stage of the
  row with that `object_sha256`. A missing record is a missing stage, and a `pass` is never an execution that was verified.
- **For the linkers:** they can take the same hashes, in the order of their inputs. A pass on clang's objects says nothing
  about Wavefront's, and the reverse.
- **`fallbacks` are the tool's own.** An object doesn't say which functions `buster-wf-opt` left to `-O0`'s code, so
  `wf_objcheck`'s record can't either; the compiler's own does:

**The compiler's record (#6014).** `buster-wf-opt --opt-verify=FILE` does what [`--opt-verify`](wavefront-optimizer.md#optimized-code-buster-wf-opt--o1-and-up-5829)
does and writes the same line for each object it writes, a batch's in order (`wf_opt_record.c`). Join the two on
`object_sha256`:

- `tool` is `buster-wf-opt --opt-verify`, `producer` and both hashes are the running compiler's, and `rules` is
  `BUSTER_WF_OPT_VERIFY_RULES`, for the IR verifier and [B2's checker](wavefront-optimizer.md#b2s-checker-5834) together. `mode` is the level, with
  `-strict` under `--opt-strict`.
- `functions` counts what the unit's source defines and the object has, `checked` those that both checkers accepted. The others
  have `-O0`'s code: `fallbacks` has `--opt-report`'s reasons, or says that `--bisect-fn` left the function out.
- The hash is of the file, read back after it was written, so an output that isn't a regular file fails the unit.
- The verdict is always `pass`. A rejection fails the unit, which leaves no object to have a record. The file is emptied before
  the first unit is compiled, so it has no older run's records, and a batch that fails has those of the units before.
- An error of the command line changes no file, so an older record stays, as an older object does. `-O0` with a file is one, and
  so is a `FILE` that is also an input, an `-include` file, an object or a depfile of the compile, by whatever name. A header
  that the source includes isn't known yet, and isn't looked for.
- Hashing `sqlite3.c`'s object and the compiler takes about 25 ms; no other compile runs any of this.

`wf_gates --only objcheck` compiles its `-O2` objects so, and reads the two lists of records side by side in the units' order:
each object has its own record in both, with the same hash and count of functions, each of them checked or with a reason.

## The machine code against clang's (`wf_equiv`, #6249)

`wf_equiv` compares our machine code for each function of a C file with clang's at `-O0`, for every input: the same result,
the same calls with the same arguments, the same memory, and no byte read or written that clang's code leaves alone. Nothing
runs, so any C file is a test. The idea is that of Rui Ueyama's [sail-x86](https://arxiv.org/abs/2611.40606), which proves
that a rewritten block of instructions does what the original does. Here the original is clang's code. The tool is written
from scratch and needs clang and `llvm-objdump`, but no solver.

```sh
clang -std=c17 -O2 -march=x86-64-v3 -fno-strict-aliasing -Wall -Wextra -Werror -Wno-unused-function \
    tools/wavefront/wf_equiv.c -lm -o build/wf_equiv
./build/wf_equiv --cc build/buster-wf-cc --opt build/buster-wf-opt --all a.c -- -Iinclude -DNAME=1
./build/wf_equiv --cc build/buster-wf-cc --function f a.c   # why f's codes differ, and the code of both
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
| `undecided` | With the reason, such as `long double` or too many paths |
| `unreadable` | An object, clang's IR or its report of the frames is missing or broken. Never expected |

- **One text.** clang preprocesses the file with our compilers' values for the macros that differ, and compiles the result at
  `-O0` without builtins, jump tables and fused operations. Our compilers read the same text, so an error of our preprocessor
  only shows with `--own-preprocessor`. A file that clang refuses as our compilers see it gets a second try with clang's own
  macros, but not with `--own-preprocessor`. The summary names these units and counts their proofs, since our compilers would
  make another text of the file.
- **Paths.** Registers, memory and what each call leaves are unknown numbers. `wf_equiv` follows clang's code down one path
  after another, and at the end of each our code along every path that is possible there. Any two pointers may be equal. A
  function of the file that our code inlined is followed on clang's side too.
- **Loops.** One whose number of turns is fixed runs in full, up to 40 turns that are alike and up to 12 that aren't. Any other
  is cut after 3, and a path after 255 calls or 20,000 instructions. What it does up to its last call is compared, too, so a wrong
  call in a loop that never ends shows.
- **Values.** Equal values mostly have one form. Where they don't, their bits are compared as decision diagrams. A product, a
  quotient or a floating-point result is a function of its operands, with a few exact rules.
- **Differences** need an example: numbers for the registers and for memory with which the two codes really differ. A
  difference without one is `undecided`.
- **Order of evaluation.** In `x + f()` or `a[i] = f()`, C leaves open whether `x` or `i` is read before the call. Our code
  may then read it at another time than clang's, and the proof says `with reads in another order that C leaves open`. clang's
  line table gives the place of each instruction in the text, and the operator that joins two places orders them or doesn't
  (C17 6.5p3). Open are the arguments of a call and its function, the two sides of an assignment, the operands of an operator
  other than `&&`, `||`, `?:` and the comma, and `p` and `f()` in `p[f()]`. A read must also keep its side of every other read
  that C orders before or after it, and nothing comes between the two halves of `n++`. The body of a function that ours has
  written out counts as one thing, which comes before or after the read as a whole. What a write leaves counts by its value: a
  wrong one that is only there for a while is a write that C doesn't have. Where there is a doubt, or C orders only wholes, as
  the elements of an initializer, two things count as ordered. That gives an `order` at worst, never a wrong proof.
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
  Our locals must have the alignment that their types ask for, and the stack the callee's at each call.
  Where ours has written out a function, the places of its locals may serve again from the next call on, once clang's code has
  returned from it. Until then a write to them counts.
- **Static objects** must have the same first value, down to what their pointers lead to. What clang puts into a constant section
  is constant in our code, too, wherever we put it.
- **Symbols.** Both objects must define the same for other files, each symbol of one kind. Ours may leave out a static function,
  but not if it still needs it. Its code may not name what clang's object doesn't, as a call that never runs would (#6319). The
  name of a function that it doesn't need, as after `!f`, may stay in our symbol table (#6423).
- **What it can't see:** what clang gets wrong too, more turns of a loop than above, a read of a `volatile` object that is missing,
  a second return of `setjmp`, other threads, `.eh_frame`, functions outside `.text`, and everything `undecided`. Run-time
  functions such as `__divti3` count as functions of their operands. A proof takes the functions that are called as equal; each
  has a verdict of its own.

**The gate.** `wf_gates --only equiv` compares both compilers with clang on the `objcheck` gate's units and SQLite's shell.
Of 20,000 functions, 79% are proved for `buster-wf-cc` and 7% more to 3 turns; 11% are undecided. It takes 29 s on the 9700X and
127 s in a 4-CPU container, and runs in the merge queue and in full runs, on the item `m1`. What it may find is in
`tests/wavefront/equiv/known.tsv`: each difference and `order` with its reason, the units that clang refuses, and how many
functions of each group must be proved for every input (`at least`) and to 3 turns (`at least to 3 turns`), where one that our
object leaves out counts as proved. Anything else fails: a line that no longer happens, too, and an object or a report of
clang's that can't be read (`unreadable`). When it fails:

- **A new line** has the file's form. If our code is wrong, fix it or file it. If C allows it, add the line with the reason.
  A new fixture may need some. A name that ends in `*` and a number, `update_or_b_*12`, is that many functions that begin so.
  An `order` needs the reason in C's terms: which two operands, elements or objects. The failed run's directory `TMP` has what
  shows why (RAD's paths start in its `build/`):

  ```sh
  grep -P '^lua/lcode\t' TMP/equiv.1.tsv > one.tsv
  TMP/wf_equiv --cc TMP/buster-wf-cc --list one.tsv --function stringK
  ```

  In that output, mode 0 compares strictly. Modes 1 to 5 let reads come at any time that C allows, and print which ones do, or
  what keeps them from it. 6 and 7 take calls, or calls and stores, to leave alone what is read around them.

- **A line that doesn't happen** any more has to go.
- **Too few proved functions,** also when code has moved behind more turns of a loop (`proved in part`): compare `--all`'s output
  with the one before the change. Lower the number only with a reason in the pull request.

A budget of steps, not of time, ends a function (`--steps`), so every machine gives the same verdicts.

**The self-test** checks every rule for values against numbers in random worlds, about 260 pairs of functions or static
objects of which most must be refused, the rule for order on about 200 pairs of places in an expression, clang's report of a
frame, pairs of symbol tables, what the tool says of each form of instruction against the processor, and that a run fails for
each fault planted in its results and its input files. With C files, it tests all forms of their code, too. A change to a rule
needs a pair that only the old or the new rule gets wrong.

## Floating constants (`wf_number_test`, #6274)

`c_wavefront_number.c` computes the engine's floating constants in integer code, so that every host writes the same object
([the rules](../c-types-and-constants.md#what-the-target-and-the-host-decide)). `wf_number_test` compares it with the
processor, libgcc and glibc:

```sh
clang -O2 -Wall -Wextra -Werror -Isrc tools/wavefront/wf_number_test.c -lm -o build/wf_number_test
./build/wf_number_test           # 21 million results in 5 s; --print shows their hash
```

- **What it compares, bit for bit:** `+ - * /`, fused multiply-add, comparisons, conversions between the four formats and with
  integers of 8 to 128 bits, literals and where they end, the spelling of a `long double`, complex `*` and `/`, and an object's
  bytes. The inputs come from a fixed seed: each edge of a format with every other, random values close enough to cancel or to
  tie, and the exact decimal digits of the middle between two values.
- **NaNs** follow the design's rules, since x86's own are negative.
- **The environment doesn't count:** the integer code gives the same results in the other rounding modes, with FTZ and DAZ,
  and with x87 at 53 bits. Each environment first has to show in the host's own arithmetic.
- **On another host** nothing there computes x87's format, so the results only need the frozen hash. A change to it is a
  change of what the compiler writes.
- **glibc isn't always right:** 2.39's `strtof("0x1.000001p-150")` is 0, where clang and gcc have the least `float`.

**The gate.** `wf_gates --only number` runs it as it is, and once under UBSan. Then it builds
both drivers with a `long double` of 64 bits, and checks that their objects ask for none of libgcc's routines for
the wide formats, and that no driver's object has an instruction that loads MXCSR or x87's control word. They have to write the
same objects as the drivers do for the `objcheck` gate's units, SQLite's shell and the RAD Debugger's five programs, all compiled
with one fixed `__DATE__` and `__TIME__`. Every unit's two objects must be there and be equal, and the gate then changes one
object and removes it, which the comparison has to notice. It takes 11 s in a 4-CPU container beside the builds, and runs in the
merge queue and in full runs, on the item `t1`.

The interpreters' `long double`, which is x87's at run time with x87's NaNs, is compared with the processor by
`wf_opt_test --ir`. What clang folds is the value fixtures' part: `float_once.c`, `complex_fold.c`, `nan_fold.c`.

## Generated expressions and initializers (`wf_gen`, #5638)

`tools/wavefront/wf_gen.c` draws small C programs in the lowerer's own problem areas and compares `buster-wf-cc`, or any other
compiler, with clang and gcc at `-O0`.

```sh
clang -O2 -Wall -Wextra -Werror tools/wavefront/wf_gen.c -o build/wf_gen -lm
build/wf_gen run --mode init --cases 1..2000 --known tests/wavefront/gen/known.tsv    # build/buster-wf-cc unless --wf-cc names another
build/wf_gen run --mode expr --cases 6001..12000                                      # new cases: every failure is shrunk
build/wf_gen run --mode expr --cases 1..2000 --wf-cc build/buster-wf-opt --wf-arg --wf-opt --wf-arg -O2
build/wf_gen replay init:01213007011                                                  # one program, and the verdict
build/wf_gen self-test
```

- **`init`** draws a type (scalars, arrays, nested and anonymous structs and unions, bit-fields, `packed`) and an initializer for
  it (inner braces left out, designators with paths, ranges, overrides, strings, address constants), for an object at file scope, a
  static local or an automatic one, and compares the object's bytes.
- **`expr`** draws an expression: every binary and unary operator, casts, calls, `&&`, `||`, `?:`, comma, assignments, `++` and
  `--` over eleven types and two bit-field types, operands in seven storage forms, up to twelve pending operands, in six contexts.
  It compares the value and that of each variable that was assigned. The generator evaluates each node as it draws it and never
  keeps an undefined one, and clang and gcc must both give its value (`model` is the verdict when they don't).
- **Tape.** A program follows from a list of small choices, 0 being the simplest. A case's number seeds the list, and a token holds
  it. Shrinking edits the list and generates again, up to 200 candidates in a unit, so it takes seconds, and each candidate is a valid
  program. Equal shrunk programs are printed once.
- **Unspecified bytes** aren't compared: the stack holds another value before each case for each compiler, so the padding of an
  automatic object differs between clang and gcc.
- **A failure is judged again alone**, since one wrong case can damage its neighbours. One that is right alone is `beside`: it fails the
  run too, and its report has the unit's `--cases` range and what was wrong there. A program under test that answers every case and
  then doesn't end with 0 fails its last case, or, where that case fails already, the run itself, which no list can allow; a reference
  program that does stops the run.
- **`--known FILE`** has `MODE TAB CASE TAB RESULT TAB #ISSUE`, and `-` for the issue of each case that clang and gcc leave out (`invalid`,
  `disagree`), so with a list a case that stops being compared fails the run. A failure that isn't listed fails it, and so does a listed one that is
  right, fails in another way or isn't in the run. A fix removes its lines; `replay` or a run without `--known` shows a case's
  program. A change to what the generator draws needs a new list.
- **The last lines** count the cases that each compiler completed. Without a list, a run that compares fewer than half of its cases fails.

`self-test` plants a wrong constant, a wrong operator, a crash, refusals, a wrong constant only in units of several cases and a wrong
exit status in clang, and a refusal in gcc. The run must find each and fail. **The `gen` gate** (`wf_gates --only gen`) runs it and then the cases of `known.tsv`: 2,000 initializers and 6,000
expressions. It runs only when named. **The merge queue** names it beside
`csmith` in the `t1` item, so a fix of a listed failure removes its lines from `known.tsv` in the same pull request, or its candidate
fails. Pull requests don't run it: run it before queueing. **The nightly snapshot's run** names it on the 9700X, after the wavefront
block's measurements are kept (`9700x.yml`), so a failure fails that run without losing them. The list was checked with gcc 13, 15 and 16. gcc before 15 zeroes the
rest of a union, which C leaves unspecified, so a failure that only they show can be that. Not covered: `__int128`, `long double` and
vectors in expressions, variable length arrays and flexible array members.

## Generated calls (`wf_calls`, #6284)

A caller and a callee from one compiler can share a mistake. `tools/wavefront/wf_calls.c` draws signatures, compiles a caller and a
callee for each in two units with `buster-wf-cc`, `buster-wf-opt`, clang and gcc, and links and runs every pairing.

```sh
clang -O2 -Wall -Wextra -Werror tools/wavefront/wf_calls.c -o build/wf_calls
build/wf_calls run --config base --cases 1..1500 --known tests/wavefront/calls/known.tsv  # build/buster-wf-cc and build/buster-wf-opt unless --cc and --opt name others
build/wf_calls run --config v3 --cases 601..3000                                          # new cases: every failure is shrunk
build/wf_calls run --config aarch64 --cases 1..500                                        # clang and gcc for AArch64
build/wf_calls replay base:0400000003000100430001000h                                     # one case, and what each pairing makes of it
build/wf_calls self-test
```

- **Signatures** have results and up to 30 arguments of 23 scalar types (`_Bool`, `__int128`, binary128 and complex ones among them),
  vectors of 8 to 64 bytes, and structs and unions: equal members, arrays, nested, empty, packed and overaligned ones, bit-fields. Runs
  of `long` and `double` use the registers up. Some arguments are variable. Calls are direct, through a pointer or without a prototype, and some
  callees pass their arguments, or their `va_list`, on to the caller's unit.
- **Each value has bytes that name its argument,** so a report says whose a wrong one is. Padding isn't compared. The program around the
  cases also checks narrow values extended by their reader, sizes and alignments, the addresses of parameters, the stack's alignment and
  the caller's variables after the call. It makes each call at four stack alignments, and runs each case in a process of its own.
- **Configurations:** `base` compares `buster-wf-cc` and `buster-wf-opt -O2`. `v3` and `v4` have `-march=x86-64-v3` and `-v4`, and
  `buster-wf-opt` at `-O0` and `-O2`. `aarch64` has only clang and gcc until buster has that target (`--cc` and `--opt` add a driver), and needs
  `gcc-aarch64-linux-gnu` and, elsewhere than on Arm, `qemu-user`. No gate runs it yet.
- **Results** name what is wrong: `cc>gcc` is `buster-wf-cc`'s caller with gcc's callee, `->opt` a callee that `buster-wf-opt` refuses, and
  `opt>~` a caller that it leaves to `-O0`'s code.
- **[`known.tsv`](../../tests/wavefront/calls/known.tsv)** lists known failures by issue: refusals by their words and count, and wrong pairings
  by case. Where clang and gcc differ, the case names a split, a rule that the list defines with both answers, and its line
  has all pairings that may go wrong, since that varies with their versions. One that buster gets wrong with both needs an issue too. A new failure fails the run, and so does a listed one that passes or changes.
- **A failure shrinks** as `wf_gen`'s do. Read the reasons below the shrunk program: a mistake in one place shifts what comes after it.

`self-test` puts faulty compilers in `cc`'s place, clang with a change: a convention that caller and callee share (each pairing with
another compiler finds it, the one with itself doesn't), narrow arguments that nobody extends, a wrong result, a crash and refusals. It also checks that a case whose
result is left out, repeated or unexpected stops the run. **The `calls`
gate** (`wf_gates --only calls`) runs it, then 1,500 cases of `base` and 600 each of `v3` and `v4`, on every pull request.

Not covered: `_Float16`, which buster doesn't have, types whose `typedef` changes an alignment, and the hidden result's address in `rax`, which
`opt_exec/abi.c` checks.

## Fixture suites (#5992)

`wf_gates --fixture SUITE BUSTER_WF_CC [CLANG [EXTRA]]`, from the repository's root, runs one suite of
`tests/wavefront` alone: `pragma`, `cond`, `attributes` (EXTRA: a `buster-ld`), `diag` (EXTRA: the pairs' report),
`required`, `pptok`, `sema` (EXTRA: the driver's level), `values`, `errors`, `names` or `references` (EXTRA: a `buster-wf-opt`), `outside` (EXTRA: the driver's level), or `preamble`, `options` or `driver`
(EXTRA: a `buster-wf`). They are in C, in `tools/wavefront/wf_gates_fixtures.c`, `wf_gates_errors.c` and `wf_gates_driver.c` ([#5992](https://github.com/buster14a/buster/issues/5992)); the `self` gate starts each as a process of its own. A suite
reads symbols and sections from the ELF files itself, takes a crash or a timeout as a failure, never as a refusal, and goes on
after a failed step, so that one run reports every failure. A one-line unit is an entry in the suite's table there.
`values` is in `wf_gates_values.c`: a new unit is `NAME.c` and `NAME_main.c` in `tests/wavefront/values` and a line of
`wf_vl_units`, which `wf_objcheck`'s inventory reads too, and a refusal is a row of its table.

### Errors, names and references from both drivers (#6089)

`buster-wf-cc` and `buster-wf-opt` read a function's body with readers of their own, which share their walks and some checks
([one front end](../wavefront-one-front-end.md)). Three suites in `tools/wavefront/wf_gates_errors.c` hold them to the same
errors. They take about 7 s together:

```sh
clang -O2 -Wall -Wextra -Werror tools/wavefront/wf_gates.c -o build/wf_gates
build/wf_gates --fixture errors build/buster-wf-cc clang build/buster-wf-opt
build/wf_gates --fixture names build/buster-wf-cc clang build/buster-wf-opt
build/wf_gates --fixture references build/buster-wf-cc clang build/buster-wf-opt
```

- **`errors`:** both drivers refuse the same units with the same message, exit 1 and no object. The units are those that the
  `diag`, `attributes`, `pragma` and `values` suites have `buster-wf-cc` refuse, and `tests/wavefront/diag/errors.txt`. The valid
  units beside them must compile. They reach 295 of the 810 places where `buster-wf-cc` raises an error. Of the others, most aren't
  in bodies or are capacities.
- **Errors beside refusals:** `diag/error-bodies.txt` has 38 bodies, one for each place in `-O0`'s lowering of a body whose
  error `buster-wf-opt` lost when nothing but B1 read it. Each goes into eight functions (`wf_er_functions`): alone, held back until
  something names it, and in six that B1, K-Emit or the last step refuse. The error comes first, with `--opt-strict` too. A valid
  body in each shows that the function is still refused, for the reason that its row gives.
- **`names`:** `names/names.txt` has units that need a name, a size or a member that only comes after the function (C17
  6.2.1p7, #6172), and programs that a later or an inner declaration must not change.
- **`references`:** `references/references.txt` has a held-back function with an error in it, and 26 ways to name it or not to.
  `references/dead_code.txt` has 133 programs with code that can't run (#6319). They name functions that don't exist there, so they
  link only if the code left no reference, and end with a status that shows what did run: also what a `goto` or a `case` can get
  to. `wf_er_pairs` compares the length of objects with and without such code, which would show data, strings and local symbols.

A line of these files is `NAME|EXPECTED|KNOWN|UNIT`. What a driver gets wrong today is in its `KNOWN` column, with the issue,
such as `cc accepts, opt accepts, #5564`. The suite fails when that changes, so a fix deletes it there.

`varies` is for a unit that a driver accepts in one run and crashes on in the next, by address randomisation. No unit has it now.
Such a unit isn't qualified: the suite prints what each run did, and the `self` gate repeats it. It still fails if a driver
refuses one or runs out of time. The judge (`wf_er_verdict`) has a test of its own, which every run does first.

**Qualifiers** are in `wf_opt_b1_test`'s `[qualifiers]` suite: 115 accesses to `volatile` and `_Atomic` objects, by the width,
`volatile` and memory order that B1 gives them. 18 rows say what it makes instead today (#6229).

## C17 fuzzer (`tools/wavefront/wf_fuzz.c`)

`tools/wavefront/wf_fuzz.c` is the Wavefront C17 in-process libFuzzer target. It includes the engine as one
translation unit, initializes one `WfEngine` on `BUSTER_WF_SLAB_BYTES`, sets `pp_nostdinc` with empty include
directories and the synthetic source path `/nonexistent-buster-wf-fuzz/unit.c`, resets the warm state between inputs,
and compiles each input through `wf_load_source_buf_into_slab` and `wf_compile_memory(&eng, false)` into memory. It reads
and writes no files on disk. A malformed input is a normal compile failure; a crash or sanitizer report is a failure.
Its stack soft limit is raised to 32 MiB, as the compiler driver does, so valid 255-level input nesting compiles under
ASan.

Build it for the explicit vector target with the host flags:

```sh
mapfile -d '' -t host_flags < <(./build.sh print-host-flags)
clang -O0 -g "${host_flags[@]}" -fno-strict-aliasing -fsanitize=fuzzer,address,undefined \
    -fno-omit-frame-pointer -DBUSTER_WF_CHECK_LABELS=1 -Wall -Wextra -Werror -Isrc \
    tools/wavefront/wf_fuzz.c -o /tmp/wf_fuzz -lm
mkdir -p /tmp/wf-corpus /tmp/wf-artifacts
for f in $(find tests/wavefront -type f \( -name '*.c' -o -name '*.h' \) | sort); do
    cp "$f" "/tmp/wf-corpus/$(printf '%s' "$f" | sha256sum | cut -d' ' -f1)"
done
/tmp/wf_fuzz -seed=133 -runs=10000 -max_len=8192 -timeout=5 -rss_limit_mb=4096 \
    -artifact_prefix=/tmp/wf-artifacts/ /tmp/wf-corpus
```

Scheduled and manual CI runs use `-runs=100000`. The corpus is every `.c` and `.h` fixture under `tests/wavefront/`.
`BUSTER_WF_CHECK_LABELS=1` makes a branch to an unplaced label fail the compile, so the fuzzer exercises the same
label check as `wf_gates`' sanitizer driver. Setting `BUSTER_WF_FUZZ_PROBE=1` enables the planted abort on the exact
input `BUSTER_FUZZ_ENTRY_PROBE` that the CI proof uses to verify crash-artifact preservation and exact-input replay.

## Label check (`BUSTER_WF_CHECK_LABELS`)

Built with `-DBUSTER_WF_CHECK_LABELS=1`, the engine fails a compile whose code branches to a label that is never placed, naming the function and the branch's offset in it (`wf_flush_and_patch_tile`). Without the check such a branch reads the offset its label number last had in an earlier tile or unit: the unit compiles to different bytes alone and in a batch, and jumps into unrelated code. `wf_gates` builds its ASan+UBSan driver with the check, so the sanitizer sweep also proves every branch of its corpora reaches a placed label; `tools/wavefront/wf_fuzz.c` builds with it for the CI `fw1` libFuzzer item. Production builds compile it out.

Found this way (#4961): a signed exponent without a `.` (`1e-3f`, musl's `0x1p-120f`) is lexed as three tokens that the intern stage merges into one literal; the two it leaves behind ended the expression, so `c ? 2 - 0x1p-120f : 0` lost its `:` arm.

## Required diagnostics (#5564)

C17 5.1.1.3 requires a diagnostic for every violated syntax rule or constraint. The lowerer used to step over what it
did not recognise and treat a lookup that missed as a usable value, so most invalid units compiled to an arbitrary
object. These now stop the compile with exit 1, a message and no object:

- **Static assertions** (`wf_static_assert_cold`, C17 6.7.10): `_Static_assert` and `<assert.h>`'s `static_assert`
  at file scope, in a struct or union body and in a block. The condition goes through `wf_eval_const_expr_cold`; a
  zero condition fails with `static assertion failed: MESSAGE` (the message's pieces joined as spelled, no quotes),
  and so does a non-constant name, which evaluates to zero. A condition the evaluator does not consume up to the `,`
  fails as not an integer constant expression; a false condition with a floating operand fails as unsupported. The
  message may be left out, as clang allows. A failing assertion in a `static inline` function that is never emitted
  is not seen, since its body is not lowered.
- **Undeclared names** (`wf_fail_undeclared_cold`): an identifier or a called function with no binding and no symbol
  (`use of undeclared identifier 'y'`, `call of undeclared function 'foo'`), at every lookup that already fell back to
  `wf_func_name_bind_cold`. An undeclared name of a builtin family (`__builtin_`, `__sync_`, `__atomic_`, `__c11_`) that
  nothing lowers fails as `unknown builtin 'NAME' is not supported` (`wf_check_unknown_builtin_cold`, #5565, #5611). In a static initializer the object being declared may name itself
  (`T nil = { &nil };`, `wf_init_ident_bind_cold` finds the name among the declaration's tokens).
- **Members**: a member a complete struct or union does not have, in an expression, a designator or `offsetof`
  (`wf_fail_no_member_cold`, on the member table's miss paths).
- **Statements**: `break` outside a loop or switch and `continue` outside a loop (`wf_fail_break_cont_cold`); a
  `goto` or `&&` naming a label the function never places, checked once per function that names labels
  (`fn_pad0 & 2`, `wf_check_goto_labels_cold`), and a label placed twice (`BUSTER_WF_GOTO_LABEL_PLACED`); two case
  labels with the same value after conversion, or overlapping GNU ranges (`wf_switch_dup_check_cold` when the
  switch closes: one pass confirms cases listed rising, as most switches list them; values within 16,384 of each
  other set a bit each; the rest are compared eight lanes at a time); `return` with a non-void value in a void
  function, or without one in a function that returns a value (`return f();` of a void `f` stays accepted, as in
  clang).
- **Structure**: a unit whose last tile ends inside a `(` or `{` (`wf_fail_unclosed_cold`, from the tile's carried
  depths), and a file-scope declaration that starts `name name` or `name *` where the first name is no type
  (`unknown type name`).
- **Directives**: an active directive whose name C17 does not define (`invalid preprocessing directive '#bogus'`,
  `wf_pp_unknown_directive_cold`, after a splice in the name is rewritten). `#warning`, `#ident`, `#sccs`, `#assert`
  and `#unassert` stay ignored; skipped groups are not looked at.

B1 raises them too while it reads a body, and what more it checks itself (`wf_b1_invalid`). Then `-O0`'s copy of the reader
reads that function again and words the error, or finds none and makes the function's code (`wf_opt_codegen_word_error`). Two
miscompiles the checks exposed are fixed: a parenthesized object declarator
(`static const char *(azHelp[]) = {...}` in SQLite's `shell.c`) was skipped to its `;` and never laid out, and a member
named like a typedef after `int`, `signed` or `unsigned` (`typedef int s; struct A { int a; int s; };`) was dropped
from its struct (`wf_int_spec_before_cold`, asked only once a typedef name follows other specifiers). Objects are
otherwise unchanged on SQLite, Lua, musl, the RAD Debugger and c-testsuite (1,781 units). On the 9700X the checks cost
0.22% of `sqlite3.c`'s user instructions and 0.18% to 0.35% of five Lua units'; wall time at four `.text`
placements read 0.999 to 1.003 on SQLite and 0.999 to 1.005 on `lvm.c`.

- **Operands and conversions** (step 4): a struct or union value as a binary operator's operand, and a floating
  operand of `%`, a shift or a bitwise operator (`wf_binop_operands_invalid_cold`, on the path that already takes
  float and struct operands); unary `*` of a local variable whose type is no pointer, and a call through a name bound
  to a non-pointer (both trust only a variable's own type: an element of an array of function pointers is not typed
  as a pointer); unary `&` of a bit-field; a conversion to a scalar type from a struct or union value, from a void
  expression, or between a floating value and a pointer (`wf_cast_invalid_cold` in `wf_emit_cast_cold`).
- **Argument counts** (`wf_call_count_check_cold`): a direct call whose argument count its prototype refuses. A
  compact signature (GP-register parameters, never variadic) carries its count in the binding and is checked on the
  inlined direct-call path and the multi-argument path; a full signature (floating, struct or variadic parameters)
  on the signature call path. `f()` and `f(void)` declarations carry no count and are not checked, nor are old-style
  definitions or a variadic call's missing fixed arguments on its own path.
- **Statements and types**: an expression statement or a local initializer whose expression ends before its `;`
  (`wf_fail_expected_semi_cold`); a block-scope object of a struct or union type with no body; `sizeof` or
  `_Alignof` of one (`wf_sizeof_struct_cold`); a function definition at block scope, prototype or old-style
  (`wf_local_fn_def_check_cold`, #5858): GNU C's nested functions aren't supported.
- **Incomplete types** (`wf_ty_is_incomplete`, C17 6.2.5p22): a struct or union without a body can't be the type of a
  member, an element, an object, a value that is copied, passed or returned, or of a definition's parameter or result,
  and nothing steps over it, asks for its size or takes a member of it. `void` can't be the type of an object, a
  member, an element or a parameter, but alone it says that there are none, also through a typedef. `buster-wf-cc`
  compiles functions in batches, so a type that gets its body in the same batch counts as complete (#6172). An object
  at file scope may get its type later: it has its place at the unit's end (`wf_place_late_objects_cold`, 6.9.2p2),
  and an array that never gets a size has one element. Not refused yet: an incomplete `enum`, a call that returns an
  incomplete type, and an array without a size in `sizeof`, as an element, or as a member that isn't last, since its
  type is the same as `int a[0]`'s.

The `;` check exposed #5794: a cast to a pointer to a function returning a function pointer (SQLite's `unixDlSym`)
was not parsed, and the assignment stored an uninitialized register (`main`'s compiler segfaulted at `.load`).
`wf_gates`' SQLite gate now builds its `cli14` shell with loadable extensions on, loads a clang-built extension that
registers `wf_answer()` and calls it, comparing the output with clang's build. `wf_parse_abstract_declarator_cold` takes
nested declarators, which `wf_parse_decl_item_cold` reads level by level, without recursion (#6041).

Not yet diagnosed: duplicate locals and conflicting file-scope redeclarations, negative array sizes, assignment to a
`const` object or to an rvalue, `sizeof(void)` and `sizeof` of a bit-field, arithmetic and assignment on void values
outside initializers, and argument counts of `f()`/`f(void)` declarations.

- **Fixtures**: `wf_gates --fixture required BUSTER_WF_CC [CLANG]`, which the diagnostic pairs' suite runs
  after the pairs (`wf_gates`' `self` gate; `--fixture errors` has `buster-wf-opt` say the same): each unit with a message
  (one per rule above) must be refused by clang and by `buster-wf-cc` with that message and no object; each unit without,
  a valid neighbour (true assertions with `offsetof` and `sizeof`, a self-referencing initializer, `__func__`, a member
  named like a typedef, a parenthesized declarator, `continue` in a switch in a loop, labels, distinct promoted case
  values, `#bogus` in a skipped group and `#warning`, `return g();` of a void `g`), must compile under both.

## Tokens that no reader consumes (#5836)

The lowerer has many readers, and one that met a token it did not expect used to step over it: `return 0 1;`,
`int a[2] = { 1 2 };`, `int float x;` and `if (a;)` compiled, and so did valid code that a reader could not read, with a
part missing. Counting the arms that step (the C3 census) can't finish, because each new reader can add one. Three checks
hold whichever reader it is. Each fails the compile with a message such as `line 3: unexpected '1' after '0'`: the line
is the unit's own, that of the wrong token, and is left out where a header, a macro or a directive comes between it and
the punctuator before it (#6190).

- **Pairs** (`c_wavefront_token_pairs.c`). `wf_structure_tile` reads every token of the unit, 64 at a time, before any
  reader does. There it refuses two neighbours that no C program holds (a constant after a constant, a `;` after a `*`,
  `float` after `int`), and `name name` after a token that starts no declaration (`int a b`). A token has one of 32
  classes as the left neighbour and one of 27 as the right; `BUSTER_WF_PAIR_LEFTS` lists, by left class, the right ones
  that never follow, and one `vpermi2b` looks the two up together. So the body of a function that is never emitted is
  held to them too. The table must accept every valid program, GNU extensions included. A pair that is valid anywhere
  is not in it, except for an attribute's list, whose empty items `wf_pair_loose_cold` lets pass.
- **Ends.** Each reader's end is checked by the one that called it: an expression slice is read to its end, an operand
  exists, a statement ends at its `;`, an item of a declarator, member or enumerator list starts after a `,`
  (`wf_expect_item`), an initializer's element after a `,`, a `{` or its designator (`wf_expect_init_item`), and a
  file-scope declaration after the last one's `;` or `}`. C3's 16 `refuse` arms now fail.
- **Bodies.** A function's body is read to its `}`, every block closes at its own `}` (`wf_expect_block_end`), and after
  the readers outside the body's loop the next statement must be able to start (`wf_stmt_can_start`). The trace build asks
  that before every statement. `buster-wf --test` plants a silent `p += 1` there, before each statement and `}` of a unit
  in turn, and each of the 45 compiles must fail (`wf_test_seed_skip`).

Refusing what a reader could not read showed valid programs that had been compiled wrongly. They now compile:
parenthesized declarators of members, locals and typedefs ([#5835](https://github.com/buster14a/buster/issues/5835):
musl's `typedef ssize_t (cookie_read_function_t)(void *, char *, size_t);` made `size_t` signed), a typedef of an array of
function pointers, and `sizeof (int){ 1 }`. `_Float16` and `__bf16`, whose vectors clang's `<emmintrin.h>` names, are
bound to an unsigned integer of their size by the header's typedefs; the type itself isn't supported
([#6028](https://github.com/buster14a/buster/issues/6028)).

What is never read is held to the pairs alone: the body of a struct that nothing lays out, the parameter list of a
`static inline` function that nothing calls, and the expression of an association that `_Generic` doesn't select.
Items past the end of a braced initializer are stepped over, as clang discards them, and an attribute's own arguments
are read only for the attributes that change the object.

- **Fixtures:** `tests/wavefront/diag/tokens-bad.txt` has 288 invalid one-line units, each refused by clang and gcc, and
  `tokens-ok.txt` 108 valid neighbours. `wf_gates --fixture diag` runs both. `paren_declarators.c` compares the declarators'
  values with clang's.
- **Cost** on the 9700X against `47ced26bf`: 0.49% more user instructions on `sqlite3.c`, 0.39% on `shell.c`, 0.53% on
  Lua, 0.61% on musl and 0.09% on a hello. Mispredicts are level, but for 0.7% more on Lua. Wall time by `wf_bench
  --pair --copies 4` over the standard eight pads averages 1.003 on `sqlite3.c` and `shell.c` and 1.004 on Lua and
  musl; at the shipping layout it is 1.007, 1.003, 1.003 and 1.002. One cell of the 32 is over 1%, musl's at pad 1056:
  1.011, and 1.014 to 1.015 with three times the rounds. Base is 0.65% faster there than its own mean, and head is at
  its own
  ([record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/wavefront-5836-skipped-tokens-2026-12-22)).
- **Kept out of the hot functions.** `wf_eval_expr` has no refusal of its own: a call there, which valid code never
  makes, costs 0.08-0.25% in register allocation, so a token that starts no operand goes to the rare atom's reader.
  Asking before every statement in the production build would cost another 0.28% of `sqlite3.c`'s instructions.

## Types and constant expressions (`wf_sema`, #4961)

One rule about C's types or constants has several copies in the engine: a reader of declarators or specifiers for each kind
of place, an evaluator for each kind of constant, a walk for each kind of initializer. A fix in one leaves the others.
`wf_sema` therefore crosses forms with places, 22,828 cells in 21 matrices, and judges each cell for itself. A cell is a
unit of its own, and its answer is the refusal, the value of its `s`, or what the program prints. A number is an `int`'s
unless its size stands behind it, as in `5 (8 bytes)`: an object of the wrong size is wrong even if its value is right.

- **Run:** `wf_gates --fixture sema BUSTER_WF_CC [CLANG]`, or with `-O2` behind it for `buster-wf-opt`. The `self` gate runs
  both. They take 11 and 23 seconds on four CPUs. clang links the 664 programs, and compiles only `convert.c` for them.
- **The files** are in `tests/wavefront/sema/`:

| File | Holds | Written by |
| --- | --- | --- |
| `expected.tsv` | clang's and gcc's answers, `CLANG \|\| GCC` where they differ | `wf_sema --refresh` |
| `picks.tsv` | whose answer counts where they differ, and why: clang's, unless C17 settles it or GNU C defines the extension | hand |
| `known.tsv` | the cells that `buster-wf-cc` gets wrong, by issue and by the slice of work that owns the fix (T1 to O2, which the design for shared types and constants defines), with its wrong answer | hand, from `--list` |
| `known-opt.tsv` | only where `buster-wf-opt -O2` differs from that | hand, from `--list` |

- **The check counts five kinds of failure apart:** a wrong value, a missing refusal, a false refusal, an abnormal end, and a
  driver that breaks: a crash, a hang, a refusal without a message, or one that leaves an object. A broken cell always fails.
  So does a wrong cell that isn't listed, and a listed one that is right or wrong in another way.
- **Conversions at run time** (#6089) are the matrices `convert` and `into`. A cell is a program for one form of expression in
  one place, which converts it from each of 15 arithmetic types, or of 7 bit-fields, to each destination. The operands with
  their ten values and the other side of every call are in `tests/wavefront/sema/convert.c`, so the driver sees no value to
  fold and no callee of its own. The answer has a checksum for each source, then one for each destination, so a wrong pair shows
  in both halves. `convert.c`'s first comment says how to print the values behind them.
- **After a fix,** delete the lines of the cells that are right now. `wf_sema --list DRIVER EXPECTED PICKS KNOWN CLANG` prints them
  with `right` for an answer, and new wrong cells with `?` for the issue and the slice.
- **A new wrong cell** needs a fix, or an issue and a line. No fix may turn an accepted, right cell into a refusal without one.
- **`wf_sema --unit MATRIX ROW PLACE [OTHER_ROW]`** prints a cell's unit, with the names that a report gives.
- **To add a form or a place,** edit the tables in `wf_sema_cells.c` and run
  `wf_sema --refresh clang gcc tests/wavefront/sema/expected.tsv tests/wavefront/sema/picks.tsv`, which takes about four and a half minutes. It
  fails on a difference between the compilers that no line of `picks.tsv` decides. For the programs it also needs both to agree
  at `-O0` and `-O2` and with `-fsanitize=undefined`. Leave out units whose behaviour is undefined.
- **Every program runs twice,** with its stack in another place the second time. If the answers differ, as an address does or
  what was left in memory, the answer is `unsteady`, also where the first one was right. `--refresh` runs the compilers'
  programs twice too, and freezes no such answer.

## Constant values (`wf_opt_test --const`, #6202)

`wf_sema` asks whether a driver gives a form's value in a place. `tools/wavefront/wf_const_test.c`, a part of `wf_opt_test`,
asks the functions of `c_wavefront_constant.c` themselves, without a reader of C in front of them. What they compute floating
values with has [a test of its own](#floating-constants-wf_number_test-6274).

- **`wf_opt_test --const tests/wavefront/constants`** takes a tenth of a second. The `opt` gate runs it, and the `san` gate runs
  its sanitizer build:
  - `operators.tsv` has a checksum of clang's results, their type and every bit, for each operator, left type and right type:
    6,962 cells, each over all pairs of up to 11 values: 0, 1, -1 and the extremes, a count out of range, the least subnormal
    value, infinity, and NaNs of either sign with a payload. The 21 types are `_Bool` to `unsigned __int128`, the four floating and the three
    complex ones. `--const-row CLANG OP LEFT RIGHT` prints a cell's pairs with both answers, and `--const-refresh CLANG DIR`
    writes the file again (6 s).
  - `forms.tsv` has 101 forms with the three facts that [the design](../c-types-and-constants.md#three-facts-about-a-constant)
    gives them, beside clang's and gcc's answers, from its
    [record](https://github.com/buster14a/buster-performance/tree/a3784fd26373068cbdfa66bbdc15c5c215d80855/docs/measurements/wavefront-type-constant-contracts-2026-12-23).
  - Addresses: which subobject one designates after steps, members and casts, weak symbols, and label differences.
- **`wf_opt_test --const-random CLANG COUNT SEED`** makes random expressions and asks clang whether each has a value, is accepted
  and is ISO C, and for its value and type. The `opt` gate runs 10,000. It doesn't compare what C17 decides against clang, and
  fails if clang gives one answer to everything.

## C17 diagnostic pairs (#5636)

C17 5.1.1.3 requires a diagnostic for every syntax-rule or constraint violation. `tests/wavefront/diag/` checks
that requirement in reviewed shards of pairs: each id has a `-bad` unit with one violation and a minimally changed
`-ok` control. The first shard, `c17-diag-01`, covers six ids. All six break constraints:

| Id | Clause | `-bad` | `-ok` |
| --- | --- | --- | --- |
| `assert-file` | 6.7.10p2, p3 | file-scope `_Static_assert(sizeof(char) == 2, ...)` | `== 1`, same message |
| `assert-block` | 6.7.10p2, p3 | block-scope `_Static_assert(-7 / 2 == -4, ...)` | `== -3`, same message |
| `call-count` | 6.5.2.2p2 | `add(1)` against `int add(int a, int b)` | `add(1, 2)` |
| `break-context` | 6.8.6.3p1 | `break` in an `if` body | the `if` made a `while` |
| `continue-context` | 6.8.6.2p1 | `continue` in an `if` body | the `if` made a `while` |
| `case-value` | 6.8.4.2p3 | `case 0xffffffffu:` and `case -1:` in a `switch` on `unsigned int` (the same value after conversion) | `case -2:` |

`manifest.tsv` freezes each unit's SHA-256, the clause and diagnostic class, the violation's line, a token and
what each driver promises. A token is the assertion's message (6.7.10p3 requires its text in the diagnostic),
`argument`, `break`, `continue` or `case`. Clang promises `refuse-object`, a nonzero exit and no object (it writes
the depfile anyway). `buster-wf-cc` promises `refuse-all`, which also allows no depfile. Both promise `compile` for a
control: exit 0 with a fresh object and depfile.

- **Run:** `wf_gates --fixture diag BUSTER_WF_CC [CLANG [REPORT]]`, run by `wf_gates`' `self` gate (report
  `self-diag.tsv` in its temporary directory, kept by `--keep-tmp`). It builds `check_pairs.c` and compiles each unit alone, compile-only,
  with `CLANG -std=c17 -pedantic-errors` and with `BUSTER_WF_CC -std=c17`, both with `-MD -MF`. The object and the
  depfile are pre-seeded with a stale marker, so leftovers and outputs that were not rewritten show. Nothing is
  linked or run. REPORT is a TSV with one row per run: argv, exit, verdicts, outputs, location, severity, message
  and the whole of standard error.
- **Judgement:** The checker answers separate questions:
  - **Diagnostic:** does a diagnostic (a line with `error:` or `warning:`) name the token in its message? The
    message is what follows the first label. Its path words (any word holding a `/`) and the unit's file name are
    blanked first, so a token in a file or directory name does not count. The answer is `pass`, `missing`, `wrong` (diagnostics, none naming it: a wrong-stage failure) or `crash`.
  - **Promise:** did the driver keep its promise?
  - **Location and wording:** the reported line against the manifest's, and the severity and message. These are
    recorded, not judged.

  A pair passes when its `-bad` half passes diagnostic and promise and its control passes promise without
  reporting the token. Rejecting both halves fails the pair. The summary reports the six diagnostics and the six
  controls separately: `c17-diag-01 buster-wf-cc: diagnostics D/6, refusals R/6, controls C/6, pairs P/6, location
  parity L/6`.
- **Required:** the digests, Clang passing all six pairs at the manifest's lines and the checker's self-test. The
  self-test judges a missing diagnostic, a rejected control, a control that reports the token, a wrong diagnostic, a
  token that appears only in a file or directory name or before the label, a stale object and a leftover depfile
  after a refusal, a warning without a refusal and a crash, and each must fail. It also checks pairs that reject both halves. Then `true` runs as the
  candidate, and it must miss all six diagnostics and fail all six controls.
- **Advisory:** `buster-wf-cc`'s results print after the gate's PASS line and do not fail it while any pair fails.
  At `e5323c4` it compiled all twelve units with exit 0 and no output: diagnostics 0/6, refusals 0/6, controls 6/6.
  The engine fixes belong to [#5564](https://github.com/buster14a/buster/issues/5564). Once all six pairs pass, the
  candidate's pairs become required.
- **Scope:** the shards grow in reviewed clause groups toward 200 distinct required diagnostics with controls.
  GNU-profile checks, optional warnings and invalid programs without a diagnostic obligation stay outside that count.
  The subset cannot certify C17 conformance.
