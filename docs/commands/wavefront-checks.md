# Wavefront: checkers, generators and diagnostics

What finds a wrong object or a missing diagnostic: `wf_objcheck`, `wf_number_test`, `wf_gen`, `wf_calls`, `wf_sema`, `wf_fuzz`, the fixture
suites and the diagnostic pairs. Part of [the wavefront guide](wavefront.md), which has the tools, the builds and the gates. `wf_equiv`,
which compares the machine code with clang's, has [a guide of its own](wavefront-equiv.md).

## The object checker (`wf_objcheck`, #5837)

`wf_objcheck` reads an x86-64 object and nothing else, whichever path or compiler wrote it, and says whether it is well
formed. It is layer 2 of [the correctness architecture](../correctness-architecture.md). It shares no table and no code
with the compiler: `llvm-objdump` decodes, through `tests/compiler/opt/objsem.c`, the same decoder as [the encoder
corpus](wavefront-optimizer.md#the-encoder-corpus-5525)'s. No compile runs it.

```sh
clang -std=c17 -O2 -march=x86-64-v3 -maes -Isrc -fno-strict-aliasing -Wall -Wextra -Werror -Wno-unused-function \
    src/tests/compiler/objcheck.c -o build/wf_objcheck
./build/wf_objcheck a.o b.o                                         # exit status 1 if one fails
./build/wf_objcheck --jobs 4 --mode O2 --producer build/buster-opt --record out.jsonl @objects.list
./build/wf_objcheck --faults shapes.o                               # the test of the checker
```

The first failure is an object's verdict. In the order they are checked:

| Rule | What it wants |
| --- | --- |
| `file`, `section` | A relocatable x86-64 ELF file; sections inside it that share no byte; whole table entries; one `.text`, executable and not writable; a `.note.GNU-stack` |
| `symbol` | Names, sections and sizes inside what they refer to; local symbols first; one global symbol a name; thread-local ones in thread-local sections; no undefined symbol that no relocation names (#6318, #6423) |
| `relocation` | A known type, an existing symbol, a field inside its section that no other one shares; a thread-local type for a thread-local symbol |
| `function`, `decode` | Functions that don't overlap and hold whole instructions; every byte of `.text` in an instruction or a jump table; only filler between functions; no `lea sym(%rip)` with a REX.B, which does nothing and is `wf_mark_null_tests`' mark (#6423) |
| `reloc-field` | A relocation on an operand's field of its width, relative to `%rip` or not as its type says |
| `reloc-target`, `branch-target`, `jump-table` | A jump to an instruction of its function or to the start of one; a call to the start of one; a taken address or a table's entry at an instruction |
| `unwind-cover` | One `.eh_frame` entry for each function, of its length |
| `fall-through` | No path past a function's last instruction, unless that is a call |
| `stack-join`, `stack-return` | One stack depth where paths meet; at a return, the depth at entry |
| `call-alignment` | A stack pointer that is a multiple of 16 at each call |
| `frame-bounds`, `return-address` | No access below the stack pointer (128 bytes below it in a function without calls), and no store over the return address |
| `callee-saved` | `%rbx`, `%rbp` and `%r12` to `%r15` as at entry |
| `unwind-row` | At every reachable instruction (rules version 2, #6568), `.eh_frame`'s row gives the caller's stack pointer, return address and callee-saved registers where the code has them, never reading a saved slot strictly below `rsp`, rejecting `DW_CFA_undefined` for live registers and failing (never falling back) on unreadable CFI ops or expressions |

- **Relocated fields.** Each one in `.text` gets a number of its own before the decoding. The operand must then show that
  number, so that LLVM and not a table here says where the fields are.
- **The flow.** From `stack-join` on, the rules follow every path of a function with what each general register and each
  saved slot holds, as a distance from the stack pointer at entry (`tests/compiler/objcheck_flow.c`). A realigned frame
  (#5571) is followed through its second frame record.
- **What it can't see:** a wrong value, a wrong register in a well-formed instruction, a missing statement. It takes for
  granted that a store through a pointer it doesn't know, or with an index, stays in its object. It doesn't look at the
  symbols' types beyond functions, nor at debug information.
- **Not followed.** A function whose flow it can't follow, such as one that loads another stack pointer (e.g. musl's
  `__unmapself` at `CRTJMP`, whose instructions up to `CRTJMP` are still checked), passes every other rule and is
  counted with the reason (`fallbacks`). Functions in other sections than `.text` are too. Unreadable `.eh_frame` rows
  or expressions never fall back; they fail `unwind-row`.

**The gate.** `wf_gates --only objcheck` compiles [the eight corpora](#the-corpora), Lua's `luac.c` and the value fixtures
with `buster-cc` and with `buster-opt -O2`, and Lua and c-testsuite with clang `-O0`: 1,816 objects a path. The
inventory is exact (`wf_oc_reconcile`): the corpora's units, and every C file of `src/samples/compiler/values` but the
harnesses and `unity.c`'s three parts, each fixture that the `values` suite lists among them.
The gate also checks that a missing or doubled unit is rejected. What doesn't pass must be `src/samples/compiler/objcheck/expected.tsv`'s lines, each with its
rule, function and reason: another failure fails the gate, and so does a line that no longer happens. It took 13 s in a
4-CPU
container, 5 s of them in the checker ([record](https://github.com/buster14a/buster-performance/tree/29d2c0bbff/docs/measurements/wavefront-objcheck-5837-2026-12-22)).

**Two revisions.** `--parent-cc PATH --parent-opt PATH` name another revision's `buster-cc` and `buster-opt`, for a
change that must leave every object alone (#6269). They compile the same units with the same options, and each unit must
have one object from either side with the same bytes, at `-O0` and at `-O2`. The gate also checks that it finds a changed
bit in each corpus, a missing object and one too many. It adds 4 s. It says what it compared: each corpus with its hash,
this tree's commit and tree, the other revision's, and the hash of each driver, which `same-code` prints too.
[`same-code`](same-code.md) leaves the drivers of a base behind:

```sh
build/same-code revisions build/same
build/wf_gates --only build,objcheck --parent-cc build/same/base.out/buster-cc --parent-opt build/same/base.out/buster-opt
```

**The clock is fixed.** RAD's linker prints when it was compiled, so two of its objects would differ by the second. This gate,
`equiv` and `number` give every unit the same `__TIME__` and `__DATE__`. The timings leave that out: asking for the time is a part
of what they time.

### The corpora

`src/buster/tools/dev/corpora.h` says what the eight corpora are, for the timings and for this gate: `sqlite3`, `shell`,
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

**Faults.** `--faults` seeds 52 faults across all 19 rules (including every-instruction `.eh_frame` checks: `DW_CFA_undefined`
for a live register, dropped `ret` CFA/restore transitions, missing `DW_CFA_restore_state` after realigned stubs and
mid-function `ret`s, stale realigned CFA in epilogue/body, dropped `-O0` `DW_CFA_expression` and `-O2` `DW_CFA_register`
borrows, off-by-one prologue advance, and unreadable CFI opcodes), at up to four places each in the bytes of an object
that passes, and each must be rejected by its rule. `src/samples/compiler/objcheck/shapes.c` has a place for every one,
and a fault without a place fails too.

**Other compilers.** clang's objects pass at `-O0` (`wf_gates` passes `--allow-epilogue-below-rsp` for `clang-O0` alone
because clang `-O0` omits `.cfi_restore` after epilogue pops and `leave`) and `-O2` but for these, none of which is a
fault of the object:

| Rule | Where |
| --- | --- |
| `unwind-cover` | An object compiled without `-fasynchronous-unwind-tables`, which `-ffreestanding` turns off |
| `reloc-target` | A `switch` whose impossible cases lead to the function's end (musl's `execvp.c` at `-O0`, Lua's `lgc.c` at `-O2`) |
| `unwind-row` | Inline assembly that pushes registers and calls (`callee_save_main.c`, `nested_regs_main.c`); clang `-O0` without `--allow-epilogue-below-rsp` leaves popped callee-saved slots below `rsp` |
| `stack-join`, `call-alignment` | gcc `-O2`: loops that probe the stack 4,096 bytes at a time, and calls of a local function that needs no alignment |

**The record.** `--record F` writes one line of JSON for each object (`compiler/opt/cli_objrecord.h`):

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
- **`fallbacks` are the tool's own.** An object doesn't say which functions `buster-opt` left to `-O0`'s code, so
  `wf_objcheck`'s record can't either; the compiler's own does:

**The compiler's record (#6014).** `buster-opt --opt-verify=FILE` does what [`--opt-verify`](wavefront-optimizer.md#optimized-code-buster-opt--o1-and-up-5829)
does and writes the same line for each object it writes, a batch's in order (`compiler/opt/cli_record.c`). Join the two
on
`object_sha256`:

- `tool` is `buster-opt --opt-verify`, `producer` and both hashes are the running compiler's, and `rules` is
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

## Floating constants (`wf_number_test`, #6274)

`compiler/number.c` computes the engine's floating constants in integer code, so that every host writes the same object
([the rules](../c-types-and-constants.md#what-the-target-and-the-host-decide)). `wf_number_test` compares it with the
processor, libgcc and glibc:

```sh
clang -O2 -Wall -Wextra -Werror -Isrc src/tests/compiler/number.c -lm -o build/wf_number_test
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

`src/tests/compiler/gen.c` draws small C programs in the lowerer's own problem areas and compares `buster-cc`, or any other
compiler, with clang and gcc at `-O0`.

```sh
clang -O2 -Wall -Wextra -Werror src/tests/compiler/gen.c -o build/wf_gen -lm
build/wf_gen run --mode init --cases 1..2000 --known src/samples/compiler/gen/known.tsv    # build/buster-cc unless --wf-cc names another
build/wf_gen run --mode expr --cases 6001..12000                                      # new cases: every failure is shrunk
build/wf_gen run --mode expr --cases 1..2000 --wf-cc build/buster-opt --wf-arg --wf-opt --wf-arg -O2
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
- **`wide`** draws an expression too, with more: `__int128` and `long double`; `_Atomic`, thread-local, `register` and unaligned
  objects and compound literals; bit, overflow and `_Complex` builtins, statement expressions, `_Generic`, `sizeof`, rotations and `switch`; and
  constant expressions that the compiler must evaluate. A mode of its own keeps the programs of `expr`'s numbers.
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
exit status in clang, and a refusal in gcc. The run must find each and fail. **The `gen` gate** (`wf_gates --only gen`) runs it and then the cases of `known.tsv`, with `buster-cc` and
with `buster-opt -O2`: 2,000 initializers, 6,000 expressions and 4,000 wide ones. It runs only when named. **The merge queue** names it beside
`csmith` in the `t1` item, so a fix of a listed failure removes its lines from `known.tsv` in the same pull request, or its candidate
fails. Pull requests don't run it: run it before queueing. **The nightly snapshot's run** names it on the 9700X, after the wavefront
block's measurements are kept (`9700x.yml`), so a failure fails that run without losing them. The list was checked with gcc 13, 15 and 16. gcc before 15 zeroes the
rest of a union, which C leaves unspecified, so a failure that only they show can be that. Not covered: vectors,
variable length arrays and flexible array members. The six bytes after an automatic `long double`'s value are cleared, not compared: an
optimizer leaves them as they were.

## Generated calls (`wf_calls`, #6284)

A caller and a callee from one compiler can share a mistake. `src/tests/compiler/calls.c` draws signatures, compiles a caller and a
callee for each in two units with `buster-cc`, `buster-opt`, clang and gcc, and links and runs every pairing.

```sh
clang -O2 -Wall -Wextra -Werror src/tests/compiler/calls.c -o build/wf_calls
build/wf_calls run --config base --cases 1..1500 --known src/samples/compiler/calls/known.tsv  # build/buster-cc and build/buster-opt unless --cc and --opt name others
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
- **Configurations:** `base` compares `buster-cc` and `buster-opt -O2`. `v3` and `v4` have `-march=x86-64-v3` and `-v4`, and
  `buster-opt` at `-O0` and `-O2`. `aarch64` has only clang and gcc until buster has that target (`--cc` and `--opt` add a driver), and needs
  `gcc-aarch64-linux-gnu` and, elsewhere than on Arm, `qemu-user`. No gate runs it yet.
- **Results** name what is wrong: `cc>gcc` is `buster-cc`'s caller with gcc's callee, `->opt` a callee that `buster-opt` refuses, and
  `opt>~` a caller that it leaves to `-O0`'s code.
- **[`known.tsv`](../../src/samples/compiler/calls/known.tsv)** lists known failures by issue: refusals by their words and count, and wrong
  pairings
  by case. Where clang and gcc differ, the case names a split, a rule that the list defines with both answers, and its line
  has all pairings that may go wrong, since that varies with their versions. One that buster gets wrong with both needs an issue too. A new failure fails the run, and so does a listed one that passes or changes.
- **A failure shrinks** as `wf_gen`'s do. Read the reasons below the shrunk program: a mistake in one place shifts what comes after it.

`self-test` puts faulty compilers in `cc`'s place, clang with a change: a convention that caller and callee share (each pairing with
another compiler finds it, the one with itself doesn't), narrow arguments that nobody extends, a wrong result, a crash and refusals. It also checks that a case whose
result is left out, repeated or unexpected stops the run. **The `calls`
gate** (`wf_gates --only calls`) runs it, then 1,500 cases of `base` and 600 each of `v3` and `v4`, on every
merge-queue candidate and not [on pull requests](../ci.md#queue-only-checks).

Not covered: `_Float16`, which buster doesn't have, types whose `typedef` changes an alignment, and the hidden result's address in `rax`, which
`opt/exec/abi.c` checks.

## Fixture suites (#5992)

`wf_gates --fixture SUITE BUSTER_WF_CC [CLANG [EXTRA]]`, from the repository's root, runs one suite of
`src/samples/compiler` alone: `pragma`, `cond`, `attributes` (EXTRA: a `buster-ld`, or a level for `linkage.c` alone), `diag` (EXTRA: the pairs'
report),
`required`, `pptok`, `sema` (EXTRA: the driver's level), `values`, `errors`, `names`, `references` or `tables` (EXTRA: a `buster-opt`), `target`, `outside` (EXTRA: the driver's level), or `preamble`, `options` or `driver`
(EXTRA: a `buster-wf`). They are in C, in `src/tests/compiler/gates_fixtures.c`, `tests/compiler/gates_errors.c`, `tests/compiler/gates_tables.c` and `tests/compiler/gates_driver.c` ([#5992](https://github.com/buster14a/buster/issues/5992)); the `self` gate starts
each as a process of its own. A suite reads symbols and sections from the ELF files itself, takes a crash or a timeout as a
failure, never as a refusal, and goes on
after a failed step, so that one run reports every failure. A one-line unit is an entry in the suite's table there.
`target` builds its own driver, with Windows x64's constants ([types](wavefront-language.md#types-the-word-the-code-and-the-rows-6202)).
`values` is in `tests/compiler/gates_values.c`: a new unit is `NAME.c` and `NAME_main.c` in
`src/samples/compiler/values` and a line of
`wf_vl_units`, which `wf_objcheck`'s inventory reads too, and a refusal is a row of its table.

`tables` also has the lists that both drivers share, each program against clang's:

- **Lines** ([#6105](https://github.com/buster14a/buster/issues/6105)): 1,100 and 12,000 places whose line is needed, in four spellings and in as
  many functions. A tile has room for one at each of its tokens.
- **`used`** ([#6580](https://github.com/buster14a/buster/issues/6580)): 16 to 5,000 `used` functions that are held back, marked where they are
  defined or apart from it, beside 1,024 that nothing asks for and that would need a function from elsewhere. `preamble` has such marks
  in a header that a batch restores.
- **Moved objects** ([#6587](https://github.com/buster14a/buster/issues/6587)): objects that get their value or their size in a later declaration
  leave no room behind in `.bss` or `.tbss`. `wf_close_bss_gaps_cold` moves the others down before the optimizer's code refers to
  constants by their place. Forty more units have 60 objects each, of any size and alignment, with aliases, whose declarations
  stand in an order that the unit's number decides.

### Errors, names and references from both drivers (#6089)

`buster-cc` and `buster-opt` read a function's body with readers of their own, which share their walks and some checks
([one front end](../wavefront-one-front-end.md)). Three suites in `src/tests/compiler/gates_errors.c` hold them to the same
errors. They take about 7 s together:

```sh
clang -O2 -Wall -Wextra -Werror src/tests/compiler/gates.c -o build/wf_gates
build/wf_gates --fixture errors build/buster-cc clang build/buster-opt # or names, or references
```

- **`errors`:** both drivers refuse the same units with the same message, exit 1 and no object. The units are those that the
  `diag`, `attributes`, `pragma` and `values` suites have `buster-cc` refuse, and `src/samples/compiler/diag/errors.txt`. The
  valid units beside them must compile. The comparison includes the first error's line (#6533). The required examples
  check the line itself, including a function with a wrong member before another function with a wrong name, a macro in
  an open conditional, and a missing semicolon. `wf_er_recovery` compares the entire diagnostic stream from each
  driver, including the 20-error limit, and checks for stale objects and depfiles. The driver suite checks a refusal
  that completing the input would hide and the report of a failed manifest request with two errors. The next
  request stays unstarted until a new invocation runs it with a separate report.
- **Errors beside refusals:** `diag/error-bodies.txt` has 38 bodies, one for each place in `-O0`'s lowering of a body whose
  error `buster-opt` lost when nothing but B1 read it. Each goes into eight functions (`wf_er_functions`): alone, held back until
  something names it, and in six that B1, K-Emit or the last step refuse. The error comes first, with `--opt-strict` too. A valid
  body in each shows that the function is still refused, for the reason that its row gives.
- **`names`:** `names/names.txt` has units that need a name, a size or a member that only comes after the function (C17
  6.2.1p7, #6172), and programs that a later or an inner declaration must not change.
- **`references`:** `references/references.txt` has a held-back function with an error in it, and 26 ways to name it or not to.
  `references/dead_code.txt` has 133 programs with code that can't run (#6319). They name functions that don't exist there, so they
  link only if the code left no reference, and end with a status that shows what did run: also what a `goto` or a `case` can get
  to. `wf_er_pairs` compares the length of objects with and without such code, which would show data, strings and local symbols.
  `references/named.txt` has 53 programs that name a function or an object without needing its address, as `!f` or `if (f)` do
  (#6423). Thirteen of them still don't link, and their lines say with which driver (#6456). Four have a function that is weak only by
  a declaration after its use. Both drivers know that it may be missing, and clang doesn't, so clang isn't asked.

A line of these files is `NAME|EXPECTED|KNOWN|UNIT`. What a driver gets wrong today is in its `KNOWN` column, with the issue,
such as `cc accepts, opt accepts, #5564`. The suite fails when that changes, so a fix deletes it there.

`varies` is for a unit that a driver accepts in one run and crashes on in the next, by address randomisation. No unit has it now.
Such a unit isn't qualified: the suite prints what each run did, and the `self` gate repeats it. It still fails if a driver
refuses one or runs out of time. The judge (`wf_er_verdict`) has a test of its own, which every run does first.

**Qualifiers** are in `wf_opt_b1_test`'s `[qualifiers]` suite: 148 accesses to `volatile` and `_Atomic` objects, by the width,
`volatile` and memory order that B1 gives them. 17 rows say what it makes instead today (#6229).

## C17 fuzzer (`src/tests/compiler/fuzz.c`)

`src/tests/compiler/fuzz.c` is the Wavefront C17 in-process libFuzzer target. It includes the engine as one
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
    src/tests/compiler/fuzz.c -o /tmp/wf_fuzz -lm
mkdir -p /tmp/wf-corpus /tmp/wf-artifacts
for f in $(find src/samples/compiler -type f \( -name '*.c' -o -name '*.h' \) | sort); do
    cp "$f" "/tmp/wf-corpus/$(printf '%s' "$f" | sha256sum | cut -d' ' -f1)"
done
/tmp/wf_fuzz -seed=133 -runs=10000 -max_len=8192 -timeout=5 -rss_limit_mb=4096 \
    -artifact_prefix=/tmp/wf-artifacts/ /tmp/wf-corpus
```

Scheduled and manual CI runs use `-runs=100000`. The corpus is every `.c` and `.h` fixture under
`src/samples/compiler/`. `BUSTER_WF_CHECK_LABELS=1` makes a branch to an unplaced label fail the compile, so the fuzzer
exercises the same label check as `wf_gates`' sanitizer driver. Setting `BUSTER_WF_FUZZ_PROBE=1` enables the planted
abort on the exact input `BUSTER_FUZZ_ENTRY_PROBE` that the CI proof uses to verify crash-artifact preservation and
exact-input replay.

## Label check (`BUSTER_WF_CHECK_LABELS`)

Built with `-DBUSTER_WF_CHECK_LABELS=1`, the engine fails a compile whose code branches to a label that is never placed, naming the function and the branch's offset in it (`wf_flush_and_patch_tile`). Without the check such a branch reads the offset its label number last had in an earlier tile or unit: the unit compiles to different bytes alone and in a batch, and jumps into unrelated code. `wf_gates` builds its ASan+UBSan driver with the check, so the sanitizer sweep also proves every branch of its corpora reaches a placed label; `src/tests/compiler/fuzz.c` builds with it for the CI `fw1` libFuzzer item. Production builds compile it out.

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
  nothing lowers and that isn't a function of the library ([the language guide](wavefront-language.md#builtins)) fails as `unknown builtin 'NAME' is not supported` (`wf_check_unknown_builtin_cold`, #5565, #5611). In a static initializer the object being declared may name itself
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

- **Operands** ([#6498](https://github.com/buster14a/buster/issues/6498), [#6499](https://github.com/buster14a/buster/issues/6499)): each
  operator asks one function what it takes before it applies. `-O0`'s emitter, B1 and `wf_infer_expr_type_cold`, which types what isn't
  evaluated, ask the same ones, so `sizeof(-p)` is refused as `-p` is, and a new rule goes in there once:

  | Function | What it is about (C17) |
  | --- | --- |
  | `wf_binop_operands_invalid_cold`, `wf_arith` | the binary operators and `op=` (6.5.5 to 6.5.12) |
  | `wf_unary_invalid_cold` | `*`, `+`, `-`, `~` and `!` (6.5.3.2p2, 6.5.3.3p1) |
  | `wf_subscript_invalid_cold` | a pointer and an integer in `a[b]`, in either order (6.5.2.1p1) |
  | `wf_member_base_invalid_cold` | what is left of `.` and `->` (6.5.2.3) |
  | `wf_check_distance_cold` | pointers to compatible types in `p - q` (6.5.6p3) |
  | `wf_type_conditional`, `wf_arms_invalid_cold` | the arms of `?:` (6.5.15p3) |
  | `wf_operand_invalid_cold` | a condition, and the operands of `&&`, `||` and `!` (6.5.13p2, 6.5.14p2, 6.5.15p2, 6.8.4.1p1, 6.8.5p2) |
  | `wf_struct_cast_invalid_cold` | a cast to a struct (6.5.4p2) |

  The common operands never get there: the inlined paths take what they always took, and `.` and `->` fold the test into the one that
  they had. `long*` beside `long long*` and `char*` beside `signed char*` have the same type word, so `p - q` accepts those unless
  the typer reads it. A vector beside something else in `?:` is [#5573](https://github.com/buster14a/buster/issues/5573)'s.
- **Conversions:** `&` of a bit-field; a conversion to a scalar type from a struct or union value, from a void expression, or between a
  floating value and a pointer (`wf_cast_invalid_cold` in `wf_emit_cast_cold`).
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
  member, an element or a parameter, but alone it says that there are none, also through a typedef. `buster-cc`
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
`const` object or to an rvalue, `sizeof(void)` and `sizeof` of a bit-field, assignment of void values, and argument counts of
`f()`/`f(void)` declarations. What clang and gcc only warn about, such as `p == 1`, has no message
([#6493](https://github.com/buster14a/buster/issues/6493)).

- **Fixtures**: `wf_gates --fixture required BUSTER_WF_CC [CLANG]`, which the diagnostic pairs' suite runs
  after the pairs (`wf_gates`' `self` gate; `--fixture errors` has `buster-opt` say the same): each unit with a message
  (one per rule above) must be refused by clang and by `buster-cc` with that message and no object; each unit without,
  a valid neighbour (true assertions with `offsetof` and `sizeof`, a self-referencing initializer, `__func__`, a member
  named like a typedef, a parenthesized declarator, `continue` in a switch in a loop, labels, distinct promoted case
  values, `#bogus` in a skipped group and `#warning`, `return g();` of a void `g`), must compile under both.

## Multiple errors in a C unit (#6533)

For a failed C unit, `buster-cc` and `buster-opt` print e.g. `demo.c:5: error: no member named 'z'`. A token check
can already supply the line (#6190). Otherwise, after discarding the failed unit's outputs, the driver copies its
source and reuses the engine to compile prefixes in memory (`compiler/cli_diagnostic.c`). A binary search over line
ends looks for the shortest prefix that gives the same error. A probe closes open brackets, statements and conditional
groups so the end of the prefix needn't be the end of a function. Cutting a function between a forward jump and its
label can create an undeclared-label error. For that message the probe also has to match at the function's real
closing brace. With no match, the original message stands without a line. A successful compile never enters this search.

The first message stays first. A bad token pair can therefore precede a type error earlier in the file. The drivers
then try to isolate one bad statement at a time in the copy. The scanners recognize digraphs and skip literals,
comments and branches excluded by a literal `#if 0` or `#if 1`. The compiler still reads the actual directives.
Edits preserve line breaks and the surrounding block. They can insert a missing separator, remove an initializer, or replace a
condition while keeping its body. If several statements share a line, a prefix ending at a statement boundary can
distinguish them. A probe's own diagnostic never goes to stderr. Only compiling the entire edited unit can supply
another error, and the driver must locate it before printing it.

The drivers suppress a repeated message on the same line and skip missing names that an earlier edit may have
removed. A removed declaration can also uncover an outer name of another type. They keep a `for` initializer
while trying to clear its condition and increment. If a declaration is lost, they skip possible type and
constant-expression errors on lines that mention its name.

They print at most 20 errors, with at most 40 recovery attempts including suppressed errors. Recovery stops
on success or when the driver cannot isolate the next error. The original compile still fails. A manifest keeps its
first diagnostic in the report and includes the request ID on each line of stderr.

Recovery is best effort. An edit can expose a problem that the original unit did not have, and the name check
can hide a real error. One edit can hide other errors in the same expression. A conditional that depends on a
macro can hide a bracket from the compiler but leave it visible to the scanner. The line counts physical lines of
the main file. For an error in a header this can be the include line. A check deferred until a function is used
can point at the use.

## Tokens that no reader consumes (#5836)

The lowerer has many readers, and one that met a token it did not expect used to step over it: `return 0 1;`,
`int a[2] = { 1 2 };`, `int float x;` and `if (a;)` compiled, and so did valid code that a reader could not read, with a
part missing. Counting the arms that step (the C3 census) can't finish, because each new reader can add one. Three checks
hold whichever reader it is. Each fails the compile with a message such as `unexpected '1' after '0'`. The engine
supplies the line of the wrong token where it can trace it back to the unit's own text (#6190). The drivers can
also find a line across a macro or directive by the search above.

- **Pairs** (`compiler/lower_token_pairs.c`). `wf_structure_tile` reads every token of the unit, 64 at a time, before
  any reader does. There it refuses two neighbours that no C program holds (a constant after a constant, a `;` after a
  `*`, `float` after `int`), and `name name` after a token that starts no declaration (`int a b`). A token has one of 32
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

- **Fixtures:** `src/samples/compiler/diag/tokens-bad.txt` has 288 invalid one-line units, each refused by clang and
  gcc, and `tokens-ok.txt` 108 valid neighbours. `wf_gates --fixture diag` runs both. `paren_declarators.c` compares the
  declarators'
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

The rules about C's types have one copy each, but not yet their readers: of declarators and specifiers for each kind of
place, of each kind of constant and of initializer. A fix in one leaves the others. So `wf_sema` crosses forms with places,
23,176 cells in 21 matrices. A cell is a unit of its own, and its answer is the refusal, the value of its `s`, or what the
program prints. A number is an `int`'s unless its size stands behind it, as in `5 (8 bytes)`.

- **Run:** `wf_gates --fixture sema BUSTER_WF_CC [CLANG]`, or with `-O2` behind it for `buster-opt`. The `self` gate runs
  both. They take 11 and 23 seconds on four CPUs. clang links the 1,012 programs, and compiles only `convert.c` for them.
- **The files** are in `src/samples/compiler/sema/`:

| File | Holds | Written by |
| --- | --- | --- |
| `expected.tsv` | clang's and gcc's answers, `CLANG \|\| GCC` where they differ | `wf_sema --refresh` |
| `picks.tsv` | whose answer counts where they differ, and why: clang's, unless C17 settles it or GNU C defines the extension | hand |
| `known.tsv` | the cells that `buster-cc` gets wrong, by issue and by the slice of work that owns the fix (T1 to O2, which the design for shared types and constants defines), with its wrong answer | hand, from `--list` |
| `known-opt.tsv` | only where `buster-opt -O2` differs from that | hand, from `--list` |

- **Five kinds of failure** are counted: a wrong value, a missing refusal, a false one, an abnormal end, and a driver that
  breaks: a crash, a hang, a refusal without a message, or one that leaves an object. A broken cell always fails. So does a
  wrong cell that isn't listed, and a listed one that is right or wrong in another way.
- **Conversions at run time** (#6089) are the matrices `convert` and `into`. A cell is a program that converts one form of
  expression in one place, from each of 15 arithmetic types or of 7 bit-fields to each destination. `convert.c` has the
  operands' ten values and the other side of every call, so the driver has nothing to fold or to inline. The answer has a
  checksum for each source and one for each destination. `convert.c`'s first comment says how to print the values.
- **The 16 binary operators** are in `into`, with the operand on either side of a variable or a literal, and in the forms
  that `buster-cc` has shortcuts for. `O_INTEGER`, `O_FLOATING` and `O_TYPE` in `convert.h` say how a result shows its
  type.
- **After a fix,** delete the lines of the cells that are right now. `wf_sema --list DRIVER EXPECTED PICKS KNOWN CLANG` prints them
  with `right` for an answer, and new wrong cells with `?` for the issue and the slice.
- **A new wrong cell** needs a fix, or an issue and a line. No fix may turn an accepted, right cell into a refusal without one.
- **`wf_sema --unit MATRIX ROW PLACE [OTHER_ROW]`** prints a cell's unit, with the names that a report gives.
- **To add a form or a place,** edit the tables in `tests/compiler/sema_cells.c` and run
  `wf_sema --refresh clang gcc src/samples/compiler/sema/expected.tsv src/samples/compiler/sema/picks.tsv`, which takes about seven
  minutes. It fails on a difference between the compilers that no line of `picks.tsv` decides. For the programs it also needs
  both to agree
  at `-O0` and `-O2` and with `-fsanitize=undefined`. Leave out units whose behaviour is undefined.
- **Every program runs twice,** with its stack in another place the second time. If the answers differ, as an address does, the
  answer is `unsteady`. `--refresh` does the same, and freezes no such answer.

## Constant values (`wf_opt_test --const`, #6202)

`wf_sema` asks whether a driver gives a form's value in a place. `src/tests/compiler/constant.c`, a part of `wf_opt_test`,
asks the functions of `compiler/constant.c` themselves, without a reader of C in front of them. What they compute floating
values with has [a test of its own](#floating-constants-wf_number_test-6274).

- **`wf_opt_test --const src/samples/compiler/constants`** takes a tenth of a second. The `opt` gate runs it, and the `san` gate
  runs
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

C17 5.1.1.3 requires a diagnostic for every syntax-rule or constraint violation. `src/samples/compiler/diag/` checks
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
the depfile anyway). `buster-cc` promises `refuse-all`, which also allows no depfile. Both promise `compile` for a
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
  - **Location and wording:** the reported line against the manifest's, which both compilers must give, and the severity
    and message, which are recorded, not judged.

  A pair passes when its `-bad` half passes diagnostic and promise and its control passes promise without
  reporting the token. Rejecting both halves fails the pair. The summary reports the six diagnostics and the six
  controls separately: `c17-diag-01 buster-cc: diagnostics D/6, refusals R/6, controls C/6, pairs P/6, location
  parity L/6`.
- **Required:** the digests, Clang and `buster-cc` passing all six pairs at the manifest's lines, and the checker's self-test.
  The self-test judges a missing diagnostic, a rejected control, a control that reports the token, a wrong diagnostic, a
  token that appears only in a file or directory name or before the label, a stale object and a leftover depfile
  after a refusal, a warning without a refusal and a crash, and each must fail. It also checks pairs that reject both halves. Then `true` runs as the
  candidate, and it must miss all six diagnostics and fail all six controls.
- **Pairs by clause:** `diag/clauses.txt` has 262 more, a line each: `CLAUSE|NAME|MESSAGE|INVALID|VALID`, from 6.4 to 6.10. It is where a new
  pair goes. The `diag` suite has Clang (`-std=c17 -pedantic-errors`) and `buster-cc -std=c17` refuse the invalid unit and compile the valid
  one. `buster-cc` must say MESSAGE and leave no object. The `errors` suite asks the same of `buster-opt -O2`. A violation that `main` accepts
  has no pair: the issues under [#5564](https://github.com/buster14a/buster/issues/5564) add theirs.
- **Count:** the suite prints `diagnostics: 268 C17 pairs`, the six and those by clause, and fails below issue #5636's target of 200. The
  units of `wf_fx_diagnostics` (`gates_fixtures.c`) and `tokens-bad.txt` are required too, but don't count: some need GNU extensions, such as
  case ranges, and several test one rule.
  GNU-profile checks, optional warnings and invalid programs without a diagnostic obligation stay outside that count.
  The subset cannot certify C17 conformance.
