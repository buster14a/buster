# One reader for `-O0` and `buster-wf-opt`

**Status: built, but for what [waits for something else](#slices).** The design has `buster-wf-opt` read each function
once instead of twice, and one piece of code decide what an expression or a statement means, for both paths. The single
reading takes 14% off the compile of `sqlite3.c`. Of the [typed operations](#typed-operations), the first group is done,
binary operators and conversions. The others come when C++ or AArch64 needs them, and run-time conversions from the types
design's functions are [#6427](https://github.com/buster14a/buster/issues/6427).

Part of [#5520](https://github.com/buster14a/buster/issues/5520), tracked in
[#6089](https://github.com/buster14a/buster/issues/6089). Cycles are from the Ryzen 7 9700X. Every figure is marked
measured or estimate. The measurements without a link are in [this design's
record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/wavefront-one-front-end-6089-2026-12-23),
taken at `9dd989d`.

**Words used here.** `-O0` is `buster-wf-cc`'s lowering, which is in `buster-wf-opt` too. B1 turns C into the
optimizer's IR, and B2, K-Emit and the encoder turn that into code. The **first lowering** is `-O0`'s pass over each
function in `buster-wf-opt`, whose code is thrown away. A **walk** is the loop over the tokens of an expression or a
body, and an **emitter** is what a walk calls to make code or IR. A function is **held back** if it is compiled only
when something names it: an `inline` one, or any `static` one in a unity unit.

## In brief

- **`buster-wf-opt` lowered each function with `-O0` first,** only to find errors. Then B1 read the same tokens again,
  with its checks off. Now B1 reads each function once and checks it.
- **`-O0`'s copy of the reader reads a function again only where it has to:** to word an error that B1 found, to compile
  what B1 can't, and to check what B1 stepped over.
- **The two walks are one text,** compiled once for `-O0`'s emitter and once for B1's.
- **A function sees the names as they were at its definition,** although all bodies are read at the end of the file.
- **Something that the optimizer can't do never hides an error.**
- **`buster-wf-cc` writes the same objects.** Its own code changes for two things that it has in common with B1: the
  errors for incomplete types, and the rule for binary operators.

## Contents

- [What was read twice](#what-was-read-twice), [what belongs where](#what-belongs-where)
- [One text, two emitters](#one-text-two-emitters), [typed operations](#typed-operations)
- [Names as of the definition](#names-as-of-the-definition), [errors and refusals](#errors-and-refusals),
  [references](#references-to-held-back-functions), [builtins](#builtins)
- [Until the types design is built](#until-the-types-design-is-built), [what else used the first
  lowering](#what-else-used-the-first-lowering)
- [What it costs](#what-it-costs), [the prototype](#the-prototype), [slices](#slices), [tests](#tests), [left
  open](#left-open)

## What was read twice

`wf_opt_codegen_try` called `wf_opt_codegen_check`, which lowers a function as `-O0` does and takes everything back that
it wrote. Then `wf_opt_codegen_fn` had B1 read the same tokens. The walks were two texts with the same structure, and
are one now, in `src/buster/compiler/`:

| Walk over | `-O0`'s before | B1's before | One text | Lines for both, for `-O0`, for B1 |
| --- | --- | --- | --- | --- |
| an expression | `wf_eval_expr`, 481 lines | `wf_sink_walk_expr`, 341 lines | `c_wavefront_walk_expr.c` | 145, 319, 193 |
| a body | `wf_lower_function_body_impl`, 386 lines | `wf_sink_walk_body`, 257 lines | `c_wavefront_walk_body.c` | 118, 273, 93 |

**One fault went with B1's own text.** Where a token wasn't an operand, it kept the value before, so `static struct S s
= (struct S){ { 4, 5 }, 6 };` in a function was `{ 4, 0, 0 }`. The shared text hands such a token to the reader of the
rare operands, which refuses it. B1's search for the end of an initializer is corrected as well, so it compiles this one
now ([#6168](https://github.com/buster14a/buster/issues/6168)).

**B1 relied on the first lowering having checked.** Without it, `buster-wf-opt` missed 149 of the 495 errors that
`buster-wf-cc` finds in 580 invalid units (measured). Five of them it misses today as well: two names that are declared
later ([#6172](https://github.com/buster14a/buster/issues/6172)), and two attributes and a pragma that `buster-wf-cc`
doesn't support. So 144 would have been lost. For each of the 149 the call chain in `-O0` showed what brings it back:

| What brings it back | Errors |
| --- | ---: |
| the shared checks, which were off while B1 read (`wf_checks_on`) | 24 |
| the shared text, which has the check in it: a missing `;` or operand, `break` and `case`, undeclared names, argument counts, conversions | 96 |
| a check in B1's own reader for declarations in a body | 25 |
| not a missing check: a limit of `-O0`'s, or an unknown `asm` | 4 |

**That list wasn't all.** Units for every place where `buster-wf-cc` raises an error, as far as they could be found,
showed 14 more kinds that B1's own readers lost: a missing comma in a vector's braces, for example, or a cast from an
8-byte vector to a `double`. A fuzzer that changes tokens in valid files found some 35 more, such as arithmetic on a
function's name. It also led to four faults that were wrong code for valid C on `main`: the bounds of a `case` range
weren't converted to the type of the `switch` ([#6295](https://github.com/buster14a/buster/issues/6295)), `struct T;` in
a function was ignored ([#6299](https://github.com/buster14a/buster/issues/6299)), `_Atomic(long (*)(long))` lost its
function ([#6317](https://github.com/buster14a/buster/issues/6317)), and a `static` table of labels left out what wasn't
a label ([#6065](https://github.com/buster14a/buster/issues/6065)). The `errors` suite has a unit for each kind. It
reaches 295 of those 810 places.

**Two texts also drift.** A fix or a new check has to be made in both, and
[#5564](https://github.com/buster14a/buster/issues/5564) has 117 more checks to come. Types haven't drifted far: over
SQLite, Lua, musl and the RAD Debugger the two walks agree on 1,124,934 of 1,134,878 types (measured), one after each
operand and each operation. The rest are other ways to write the same type, except for three rules that are wrong in
`-O0`: `va_start` has the type `int`, `c ? s : t` of two `short`s stays a `short`, and `c ? x : (void)0` has the type of
`x`. None of them gave a wrong value.

## What belongs where

| Part | Designed in |
| --- | --- |
| Reading expressions and statements, the typed operations, names as of the definition, errors and refusals, references, conversions at run time, the end of the first lowering | here |
| Types with `_Atomic`, their rules as functions, constants, declarators, initializers, redeclarations. The optimizer moves onto them last, in slices O1 and O2 | [C types and constant expressions](c-types-and-constants.md) |
| Which calls are inlined, and how | [#6090](https://github.com/buster14a/buster/issues/6090), which copies finished rows |
| Vectors and masks after B1 | [vectors and masks](wavefront-vectors.md) |

[C semantics as class bytes](c-semantics-bytes.md) derives the conversion rules that the types design turns into
functions. This design calls those functions and has none of its own.

## One text, two emitters

| The reader decides | The emitter does |
| --- | --- |
| which tokens may stand where, and precedence | makes micro-ops, or rows of the IR |
| what a name means at this place | where a value waits: a register, a slot or a row |
| the type of each operand and result, and the conversions | how an operation is made on this target |
| every constraint, and its message | which builtins it has |
| which held-back functions are referred to | |

**How it is compiled.** `c_wavefront_lower.c` includes each walk's file twice, with `BUSTER_WF_WALK_IR` as 0 for `-O0`
and, in the optimizing driver, as 1 for B1. What stands outside `#if BUSTER_WF_WALK_IR` is the same for both. For `-O0`
the rest is the lines that stood there before. For B1 it calls the IR emitter, in `.text.wf_opt_b1`. What a binary
operator means is one function for both, [`wf_arith`](#typed-operations).
`WfEngine*` is passed directly and never through a struct. That hides the engine from clang's constant propagation,
which cost 1.5% more instructions in [#5770](https://github.com/buster14a/buster/pull/5770).

**Where the hooks are.** Both expression walks already have the same shape, so the hooks are where they differ today: a
name, a call, a literal, a parenthesis before a type, the rare operands, `.` and `->`, the other postfix operators,
assignment, binary operators, unary operators and casts, `&&`, `||` and `?:`, and a value that has to wait. In a body
they are the expression statement, the declaration, the label, `if` and `while`, the start and end of a block, `return`,
and the rest.

**What stays in one copy only:**

- **`-O0`:** its shortcuts, the micro-op ring, the target registers and the condition codes. The shortcuts read some
  operands outside the walk: a call's argument that is a name, a constant, a string or `p->m`; a subscript by a name or
  a constant; `x = y;`, `x = 1;` and `return x;`. They take 16% of the steps on `sqlite3.c`, and have to come to the
  same types as the walk. The value tests ([tests](#tests)) check that.
- **B1:** its cache of locals (`loc_fast`), and the test after each hook whether the emitter refused or an error was
  found. Today it only asks for refusals: with the shared checks on, `case b:` with a variable `b` sends it into an
  endless loop.

**The type of an operand that isn't evaluated,** in `sizeof`, `__typeof__` and `_Generic`, already comes from one reader
for both, `wf_infer_expr_type_cold`. B1's shortcuts beside it (`wf_b1d_expr_type_sizeof`) go.

**The limits on code size stay.** `-O0`'s hot sections don't grow ([slices](#slices)). `.text.wf_opt_b1` stays within
24 KiB and without `vzeroupper`, as [#5601](https://github.com/buster14a/buster/issues/5601) asks. It has 22.8 KiB
with the first group of operations, which took 1.8 KiB off it. The messages of its checks are in cold code. Hot lines
cost time even when they save instructions: the lowerer of [#5822](https://github.com/buster14a/buster/issues/5822)
needed 163 hot cache lines where `wf_eval_expr` needs 75, and took 3.6% more cycles with 5% fewer instructions.

## Typed operations

The IR emitter never sees C's type word. The word has no room for the types of C++ and Rust, whose emitters are to be
the same ones ([#6135](https://github.com/buster14a/buster/issues/6135)). That design has a row format for operations,
and this is the list, as C needs it.

**The first group is built:** convert, and binary with compare.

- **`wf_arith` is C's rule,** in the shared text. For an operator and two C types it says how the operation works (on two
  scalars, a pointer and a count, two pointers, vectors or complex values), what the operands are converted to and the
  result's type. If C has no such operation, it reports the error. `-O0`'s emitter asks it for the operands that its fast
  paths don't take, B1 for all of them, and both for compound assignments. B1 had three copies of these rules.
- **`c_wavefront_opt_ops.c` has the operations of the IR:** `wf_op_convert`, `wf_op_binary`, `wf_op_step` and
  `wf_op_distance`. They take a `WfOpKind` and values, and no type of C.
- **It costs no time,** and the compiler is 261 lines shorter
  ([measured](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/wavefront-typed-operations-6089-2026-12-24)).

**Nine of the 21 rows below take no type of C now:** constants, variables and symbols, both steps, load and store,
convert, binary and compare, the declaration of a variable, and zeroed memory.

**The other twelve wait** for X6 of the [C++ design](cxx-rust-frontends.md), or for AArch64 if its port needs one sooner.
They would rework about 4,600 lines of B1 and remove few of them: B1 has one copy of each, and most of it builds rows of
the IR. Only a second caller shows whether an operation has the right form.

**A kind** says how a scalar is held: integer, floating, pointer or vector, its width in bytes, and for integers its
sign. A vector's kind has the kind of a lane and their number. **An access** is a kind, `volatile`, the memory order and
the alignment.

| Operation | Takes | B1 today | `-O0` today |
| --- | --- | --- | --- |
| constant | kind, bits | `wf_b1_make_imm_i`, `_imm_f`, `_imm_f80` | an immediate `WfVal` |
| variable, symbol | its number, an offset | `wf_sink_eval_ident` | the binding, `wf_leaf_warm` |
| step to a member | address, offset in bytes | `wf_b1_emit_member` | inline, after `wf_member_lookup` |
| step by an index | address, index, stride in bytes | `wf_b1_emit_index` | `wf_expr_postfix_slow_io_cold` |
| load, store | address, access | `wf_b1_emit_load`, `wf_b1_emit_store` | inline, `wf_expr_binop_io_cold` |
| load or store a bit-field | address, access of its container, offset, width, sign | `wf_b1_materialize_bf_cold`, `wf_b1_store_bf_cold` | `wf_emit_bitfield_load_cold`, `wf_emit_bitfield_store_cold` |
| copy a struct | two addresses, size, alignment, `volatile` | `wf_b1_store_agg_cold` | `wf_emit_assign_agg_cold` |
| convert | value, kind, kind | `wf_b1_convert_id`, `wf_b1_emit_cast` | `wf_emit_cast_cold` |
| binary, compare | operator, kind, two values of that kind | `wf_b1_emit_binop` | inline, `wf_emit_binop_slow` |
| negate, complement, not | operator, kind, value | `wf_b1_emit_unary` | `wf_emit_unary_op` |
| change in place: `op=`, `++`, `--` | operator, address, access, the kind to compute in, which value is wanted | `wf_b1_emit_assign`, `wf_b1_emit_incdec` | `wf_emit_assign_op`, `wf_emit_post_incdec_cold` |
| call | callee, call descriptor, values | `wf_b1_emit_call` | `wf_eval_direct_call_hot`, `wf_emit_call_full_cold` |
| builtin | its number, values, constants | `wf_b1_emit_bitscan`, `wf_b1_vec_builtin` and others | `wf_expr_rare_atom_warm` |
| atomic change, compare and exchange, fence | operator, address, access, values, both memory orders | `wf_b1_emit_atomic_builtin`, `wf_b1_emit_cmpxchg16b` | `wf_eval_atomic_rmw_cold`, `wf_emit_atomic_cas_cold` |
| variable arguments: start, take, copy | the list's address, the class of the argument | `wf_sink_eval_rare_atom` | `wf_emit_va_start_cold`, `wf_emit_va_arg_cold`, `wf_emit_va_copy_cold` |
| inline `asm` | its text, constraints, operands, clobbers | `wf_sink_asm_cold` | `wf_lower_inline_asm_cold` |
| start and end of `&&`, `\|\|`, `?:` | condition, the kind of the result | `wf_sink_sc_push`, `wf_sink_sc_reduce` | `wf_expr_sc_push_io_cold`, `wf_expr_sc_reduce_io_cold` |
| block, branch, `switch`, `goto`, a label's address, return | labels, condition, cases, value | `wf_b1_emit_br_id`, `wf_b1_emit_cond_br_id`, `wf_b1_emit_computed_goto` | labels and jumps as micro-ops |
| variable | kind or size and alignment, `volatile`, whether its address is taken, its end | `wf_opt_ssa_decl_local` | a register or a slot |
| space at run time: a variable length array, `alloca` | size, alignment, its end | `wf_sink_local_decl` | `wf_declare_vla_cold`, `wf_release_vlas_cold` |
| zero memory | address, size | `wf_sink_zero_mem` | in the initializers |

- **What B1 refuses today:** complex values, `cleanup`, and parameters with a variably modified type. They have no row.
  The reader still reads and checks them, and `-O0`'s copy makes the code.
- **The conversions are explicit.** The reader has promoted and converted the operands of a binary operator before the
  emitter sees them. Where C does an operation in one type and stores it in another, the operation names both kinds.
  `b -= w` is such a case ([#6060](https://github.com/buster14a/buster/issues/6060), fixed since).
- **An operation states its own rules, and the emitter assumes none.** A kind says how a value is held, not what happens
  at its limits. That is where languages differ:

  | | C's reader says | Another reader can say |
  | --- | --- | --- |
  | integer overflow | undefined if signed, wraps if unsigned or with `-fwrapv` | wraps, or is checked |
  | a shift count, a division or a conversion from floating that is out of range | undefined | checked, or saturates |
  | floating operations | may be contracted, by `FP_CONTRACT`; whether the environment is read, by `FENV_ACCESS` | neither |
  | an access | the alias class of its type | a class of its own, or none |

  The IR has flags for C's rules already (`BUSTER_WF_IR_F_NSW`, `_WRAP`, `_FP_CONTRACT_ON`, `_FP_FENV`). A checked
  operation gives its value and a flag, and the reader makes the branch. Control flow is never hidden in an operation.
- **A struct crosses as size, alignment and ABI class,** a pointer step as bytes.
- **A call descriptor** has the class of the result and of each argument, whether the function takes variable arguments,
  and whether it never returns or can return twice ([#6149](https://github.com/buster14a/buster/issues/6149)). The
  default promotions are already made.
- **Each operation has its token's position.** Debug information needs it from both emitters. Without `-g` it compiles
  to nothing.
- **For `-O0` an operation is only a name** for the function in the last column, which goes on taking C's types.
- **There is no tape.** C's reader calls the emitter at once. As five passes, lowering took 73 cycles for each body
  token, against 49 as one loop ([M1,
  measured](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/wavefront-m1-2026-12-12)). A
  reader that writes a tape, as C++ needs, can call the same emitter from there.

## Names as of the definition

C17 6.2.1p7 starts a name's scope at its declaration. `buster-wf-opt` reads all bodies at the end of the file, and each
one used to see what came after it. It accepted `int f(void) { return A; } enum { A = 3 };`, and it refused a valid call
because of a later definition ([#6172](https://github.com/buster14a/buster/issues/6172)).

**An undo log keeps what later declarations change.** Before a declaration at file scope changes what a stored function
names, the old meaning goes into the log (`WfOptNameLog`). Each function has a mark: how long the log was when the
function was stored. `wf_opt_names_for` gives the tables the names of a function by exchanging them with the entries
behind its mark, back or forth. A callee that goes into its caller is read with the names of its own definition, and so
is an `always_inline` body that `-O0`'s copy expands.

**A callee can be far from its caller.** If the tables passed every entry in between, a file with many changes and many
such calls would take time with its square. So if there are more entries than an eighth of the function's tokens, only
the ones of the names in its tokens are exchanged, and afterwards back again. The entries of a name are in a chain. That
costs what the function is long, however far away it is. A struct's body or a prototype that is parsed late inside of it
brings its own names. The `names` suite counts the exchanges for 128 and for 512 functions.

**Few declarations make an entry:** 13 in `sqlite3.c` with its 2,628 functions, 1 in all of Lua, and 6 to 9 in each of
the RAD Debugger's programs (measured). There is none for

- a declaration that repeats what a name means. Most later ones are definitions of functions that had a prototype;
- a name that no function so far has in its body. The capture notes the identifiers of each body, 16 tokens at a time;
- a second change between the same two functions.

| State | In an entry |
| --- | --- |
| a name's binding: its kind, type and constant | yes. Where an object is, a function's linkage and whether it needs an external definition are the end of the file's for every function (`wf_opt_bind_kept`) |
| the optimizer's own type of it, until O1 | yes |
| its tag | yes |
| qualifiers: the low 13 bits of `ident_ty_extra` | yes. `weak` and visibility, the upper bits, are the end of the file's |
| a prototype that isn't parsed yet: `fn_proto_idx` | yes |
| a signature | a later declaration used to change it in place. If only one of the two is a prototype, the later one gets a signature of its own (`wf_opt_keeps_sig`) |
| a struct or union that gets its body | no. It notes how many functions were stored before (`struct_from`) |

The types design keeps [its own tables by the same marks](c-types-and-constants.md#what-a-late-reading-sees). It adds
two things to this list: whether an enum is complete, and completions inside a block.

**Completion isn't a name.** A body can use a struct without naming it, as in `p->a`:

```c
struct S;
extern struct S* p;
int f(void) { return p->a; }   // refused: S is incomplete here
struct S { int a; };
```

So a struct notes how many functions come before its body, and it is incomplete for those (`wf_opt_struct_is_late`). The
tables and the cache of members always have the body, and every check asks. What needs the members or the size of an
incomplete type is an error now, also if the type never gets a body: a member, a copy, pointer arithmetic, `sizeof *p`.
So are objects, members, elements, parameters and results of such a type, in both drivers. `buster-wf-cc` reads
functions in batches and has no log, so there a type that gets its body in the same batch is complete.

**What is parsed late** takes the names of the place where something needs it: struct bodies and prototypes that are
stored as tokens. In `struct B* next;` the tag `B` may get its body later. If no `B` is declared at that place, the
later one is meant (`wf_opt_later_tag_cold`).

**The check:** a build that compares what each identifier of each body means when the body is stored and when it is
read. None of 1,305,982 differs, over SQLite, Lua, c-testsuite, the fixtures and the RAD Debugger. Without the log
399 did. The `names` suite has 91 programs, and `orderfuzz.py` in [the prototype's
record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/wavefront-one-reader-prototype-6089-2026-12-24)
shuffles declarations.

The alternative was to make the IR at the definition. It would save about 3 M cycles on `sqlite3.c` (estimate), because
bodies needn't be stored. But #6090 needs a callee's rows before its caller's, also when the callee comes later in the
file, and #6103 sizes its memory from the stored bodies.

## Errors and refusals

An **error** is the program's fault. A **refusal** is something that B1 or a later stage can't do.

| What happens | Then |
| --- | --- |
| B1 finds an error | it stops. `-O0`'s copy of the reader reads the function again and words the error, so both drivers say the same. If the function goes into callers, those are checked before it, in `buster-wf-cc`'s order |
| that copy finds none | the function gets its code. So a check of B1's that is too strict never refuses a valid program |
| B1 finds an error that `-O0`'s reader has no check for (`wf_b1_error`) | it stands even if that copy finds none, in B1's words |
| B1 steps over tokens: an `asm`, an arm of `_Generic` that isn't chosen, an operand that isn't evaluated | `-O0`'s copy checks the function afterwards |
| B1 lacks a type, an operation or a statement, or a limit is reached, such as the depth of a stack. That can show before the body, in the return type or a parameter | `-O0`'s copy checks the function (`wf_opt_codegen_check`), and then makes its code, or `--opt-strict` reports the refusal |
| too little room for the IR | not a refusal: B1 starts again with eight times the room |
| B2, K-Emit or the encoder refuses | B1's reading has already found the errors. `-O0`'s copy makes the code, or `--opt-strict` reports the refusal |

Both copies stop at the first error.

**Making a refused function's code isn't enough to check it.** That expands the calls of `always_inline` functions,
where an argument such as `++` passes. And a function with only an inline definition gets no code at all. So `-O0`'s
copy reads what B1 hasn't read to its end twice, for the checks and for the code. `sqlite3.c`, Lua and the RAD
Debugger have no such function. musl has 213, most of them because of inline assembly.

**A limit of `-O0`'s that something relied on has to be found, too.** `-O0`'s lowering refuses a frame of 2 GiB or more,
and K-Emit made a negative `sub rsp` for one. It refuses it itself now.

**A refusal isn't free.** The function then has the faults of `-O0`'s code. A check for a scalar passed to a structure
caught `bind` and `connect`, whose parameter is a transparent union, which `-O0` passes wrong
([#6261](https://github.com/buster14a/buster/issues/6261)). Only comparing objects shows such a thing.

**clang and gcc say what is valid.** The aim is not to accept exactly what `buster-wf-cc` accepts. But no error that
either driver reports today may be lost, and the message and its position stay.

## References to held-back functions

`buster-wf-cc` checks a held-back function if the code it makes refers to it. `buster-wf-opt` has to check the same
ones, also where the optimizer drops the reference. B1 records them where it reads the name (`wf_b1_refer`), and where
`-O0`'s copy reads a function, the symbols that it leaves behind say so (`wf_opt_codegen_rewind`). Measured on
`9dd989d`, with a function that has an error inside:

| Counts as a reference | Doesn't |
| --- | --- |
| a call, or the name as a value, even an unused one | `sizeof` and `__typeof__` of an expression |
| code that never runs: `if (0)`, `while (0)`, after `return`, the right side of `0 &&` and `1 \|\|`, the other arm of `1 ? :` | the controlling expression of `_Generic`, and its arms that aren't chosen |
| the initializer of a `static` local or of an object at file scope | a held-back function that nothing refers to |
| the size of a variable length array, also inside `sizeof` | |

**Being referred to and being checked are two questions.** The table is what is checked today, and no slice may lose any
of it. It isn't the goal: a violation in an inline function that nothing uses needs a message too (C17 5.1.1.3), and
clang gives one. So the reader keeps two facts for each held-back function, whether its code is needed and whether it
has been checked, and the second doesn't follow from the first. #5564 tracks checking every definition. That would read
as much of `sqlite3.c` as today, 3% more of Lua, and 4.6 times as many tokens of musl, whose headers have many inline
functions (measured). So it needs a decision of its own.

- **Registering a symbol isn't a reference.** `wf_b1_import_unit_globals` does that for every captured function.
- **Initializers of `static` locals don't go through the expression walk,** neither in B1
  (`wf_b1d_add_static_local_global`) nor in `-O0` (`wf_init_global_mem_cold`), so both record too.
- **A held-back function that only dead code names** is still read by `wf_opt_codegen_check_left`, only for its checks.
  What it refers to counts as well. Otherwise `c` would stay unchecked in a chain where dead code names `b`, and only a
  `static` local of `b` names `c`.

## Builtins

B1 has builtins that `-O0` doesn't: `__builtin_memcpy`, `_memmove`, `_memset`, `_constant_p` and `_alloca`, and the two
fences of `__atomic_`. So `-O0`'s copy says nothing of a builtin that it lacks while it only checks
(`wf_only_checking`). There is one exception: when B1 has just refused the same builtin, neither has it. Then that copy
names it, as `buster-wf-cc` does (`wf_builtin_is_missing`).

## Until the types design is built

The shared text covers expressions and statements. Local declarations, type names and initializers stay with B1's own
readers until O1 and O2 replace them. **The first lowering went before O1 and O2,** by the owner's decision, so those
readers have checks of their own in the meantime: what may follow a declarator and an initializer, an initializer on
`extern` or on a variable length array, `static` with a variable length, a nested function, a designator, an undeclared
name in an array's size, a conversion that isn't allowed, and a jump into the scope of a variable length array. They
call `-O0`'s check functions where they can, and O1 and O2 delete the calls together with the readers.

## What else used the first lowering

| Use | Now |
| --- | --- |
| a function's bracket depths and masks, which the shared functions that B1 calls look at, such as `offsetof`'s | B1 has them made for each function (`wf_structure_tile`) |
| a prototype that is still stored as tokens, which `-O0`'s call step parsed (`wf_materialize_fn_proto_cold`) | B1 has it parsed at the first use of the name (`wf_b1_materialize_proto`) |
| a function that a body declares first, whose name nothing else has bound | B1's reader for declarations binds it |
| a call that needs an inline-only body ([#6166](https://github.com/buster14a/buster/pull/6166)): `wf_ai_note_needed`, from `-O0`'s call step | B1's call step asks for it |
| the order of [#6090](https://github.com/buster14a/buster/issues/6090)'s callees | a scan of the function's tokens. It only proposes an order |

**The first three weren't errors, so the lost-error count didn't show them.** Without the first lowering, B1 read
another function's masks, and refused a `case offsetof(...)` for that. Without the prototypes it refused 72 functions of
the RAD Debugger that pass vectors.

**The call step decides, never a scan.** Only there is it known what the name means: a function, or a local or a pointer
that hides one. And since bodies are read at the end of the file, the function's linkage is final, also when its
definition or an `extern` declaration comes after the caller. A name that the scan proposes wrongly costs only its place
in the order.

## What it costs

`sqlite3.c`, user cycles, one core, a fresh process. The baseline is #5520's, `main` at `2f5b6515f`: 227.6 M user and
24.3 M kernel cycles.

| | Instructions a token | Mispredicts a token | IPC | M cycles today | After | Floor |
| --- | ---: | ---: | ---: | --- | --- | --- |
| First lowering | 106 | 1.03 | 1.75 | 33.1, measured | 0 | 0 |
| B1 before #6103 | 231 | 0.97 | 2.64 | 47.9, measured | | |
| B1 with #6103 | 156 | 0.84 | 2.35 | 36.5, measured | 36.5 and the next rows | 22 to 25 |
| The checks, the references and the shared text | 8 | 0.04 | | 0 | 1.7, measured in the prototype | 0 |
| Names as of the definition | 0.4 | 0 | | 0 | 0.5, measured in the prototype | |

- **The first lowering** is the difference of two builds of the baseline that write the same object: 15 interleaved
  rounds at each of two placements (33.0 and 33.3 M). On `9dd989d` it is 33.9 M. The stage table of [#5520's
  baselines](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/wavefront-opt-stage0-5520-2026-12-22)
  has 32.1 M from samples. B1's rows are from [#6103's
  record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/wavefront-opt-b1-5601-2026-12-23).
  B1 needs the bracket depths itself, so about 0.4 M of the first lowering stays (estimate).
- **Mispredicts,** at 25.6 to 35 cycles each, are 44% to 59% of the first lowering and 32% to 44% of B1. A check that
  always goes the same way adds none, so the checks should cost instructions and code size, not mispredicts.
- **Misses:** the first lowering has 21% of the L1I misses and 20% of the op-cache misses. They go with it.
- **The kernel's cycles:** without the first lowering there are about 0.5 M fewer. #6103 cuts what B1 adds to them from
  11.5 M to 3.8 M.
- **Names:** 141,634 of `sqlite3.c`'s 547,629 body tokens are identifiers (measured). Picking them out takes about 0.1 M
  cycles, comparing them 0.3 to 0.5 M (gathers of 16 at 30 to 45 cycles), and the log's larger entries 0.1 M.
- **"Capture and side tables"** is 5.2 M today, and #5520 plans 1.0 M for it. That assumed that bodies aren't stored.
  This design and #6090 store them, so about 3 M of it stays (estimate).
- **Run time doesn't change** as long as the objects are the same. Where a fault that is fixed by name changes one, it
  is measured.

**The alternative without B1** rebuilds typed IR from `-O0`'s micro-ops, so that the first lowering is the only reading.
Compile time alone doesn't rule it out:

| M cycles, with #6103 | Low | High |
| --- | ---: | ---: |
| `-O0`'s lowering without its encoder: in `buster-wf-cc`, and as the first lowering | 19.7 | 31.3 |
| reading 295,651 micro-ops ([counted](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/wavefront-opt10-encoder-corpus-5525-2026-12-22)) at 5 to 20 cycles, estimate | 1.5 | 5.9 |
| building the IR, estimate | 8.0 | 15.2 |
| **together** | **29.2** | **52.4** |
| **this design,** with the prototype's overhead | 38.7 | |

Its run time could at best equal today's, since the IR and everything after it would be the same. And the faults of
`-O0`'s register use, such as [#5852](https://github.com/buster14a/buster/issues/5852), would reach optimized code. It
stays a fallback.

## The prototype

Slices 2 to 6 were built and timed before anything was decided, on `main` at `a4b4b48fd`
([record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/wavefront-one-reader-prototype-6089-2026-12-24)).
User and kernel cycles together, in millions, the means of four code placements:

| Build | `sqlite3.c` | | `raddbg_main.c` | |
| --- | ---: | ---: | ---: | ---: |
| its base | 222.7 | | 631.1 | |
| **the prototype** | **191.4** | **-14.1%** | **561.4** | **-11.0%** |
| the base without the first lowering, and without its errors: the most that can be saved | 189.2 | -15.0% | 555.3 | -12.0% |
| the prototype with the names as of the end of the file | 190.9 | -14.3% | 560.8 | -11.1% |
| the base with a first lowering that makes no code, #6089's second way | 220.1 | -1.2% | | |

**On `main` the single reading saves as much** ([record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/wavefront-one-read-6089-2026-12-24),
eight placements): 13.9% on `sqlite3.c`, 11.1% on `raddbg_main.c`, 12.1% on `lnk.c`, 9.5% on `radbin_main.c` and 8.4% on
Lua.
**The names as of the definition cost half a percent** ([record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/wavefront-names-at-definition-6089-2026-12-24)):
1.005 on `sqlite3.c`, `radbin_main.c` and `lnk.c` and 1.006 on Lua, with a slowest placement of 1.010.

It writes the same objects as its base, and none of the 144 errors is lost. The owner chose this design for that on
2026-12-24, with the faster compiles first. It would have failed on any of these, and they stay its limits:

| It fails if | The prototype has |
| --- | --- |
| its overhead comes within 2.5 M cycles of what the first lowering costs on `sqlite3.c` | 2.2 M of 33.5 M |
| `.text.wf_opt_b1` can't stay within 24 KiB | 23,321 bytes |
| `wf_cc.o` can't stay identical | the same bytes |
| names as of the definition cost more than 1% on `sqlite3.c` or on the RAD Debugger | 0.25% and 0.1% |

## Slices

They are numbered as they were designed, and built in the order of this table. Each row is one pull request, claimed on
#6089.

| Slice | What it does | What goes | |
| --- | --- | --- | --- |
| 1 | The tests below | | done |
| 3, the walks | One walk over expressions and one over bodies | B1's own texts of `wf_sink_walk_expr` and `wf_sink_walk_body` | done |
| 4, 5 and 6 | **Each function is read once.** The shared checks are on in B1, and its reader for declarations has the missing ones. The reader records references. `-O0`'s copy reads only what B1 refuses or steps over | the first lowering: its calls in `wf_opt_codegen_try`, and #6090's for a callee | done |
| 2 | Names as of the definition, and errors for incomplete types in `buster-wf-opt` | names from later in the file | done |
| part of #5564 | The same errors for incomplete types in `buster-wf-cc`, and for objects, members and definitions in both | | done |
| 3, the operations | The first group of [typed operations](#typed-operations), binary operators and conversions: one rule for both drivers, and operations of the IR without a type of C | B1's three copies of C's rules | done |
| | The other twelve operations | | wait for X6 of the C++ design, or AArch64 |
| 7 | Run-time conversions from the types design's functions, in `-O0` too. Keeps [#5996](https://github.com/buster14a/buster/issues/5996)'s, which `builtin_convert.c` tests, and [#5853](https://github.com/buster14a/buster/issues/5853)'s rule, which `value_type.c` tests | the lowering's own copies of the conversions, with the fixes of #6060 and [#6181](https://github.com/buster14a/buster/issues/6181) | [#6427](https://github.com/buster14a/buster/issues/6427), after the types design's T1 |

- **Why 4, 5 and 6 were one:** while the first lowering ran, it found every error first. So no test could show whether
  B1's own checks work, and they would have cost up to 1% for nothing.
- **Why the names waited:** 4, 5 and 6 don't need them, and the faster compiles came first.

`wf_opt_codegen_check` stays for [what B1 hasn't read to its end](#errors-and-refusals), and `wf_opt_codegen_rewind` for
that and for a function that is refused in the last step.

**Every slice** passes `wf_gates` in full with `--opt-verify`. Two kinds of objects have to stay the same:

- **What the drivers write for a program** stays identical, except for correctness fixes that the pull request lists one
  by one.
- **`wf_cc.o`, the compiler's own object,** stays identical except in three slices, which take the 1% gate of
  [#4961](https://github.com/buster14a/buster/issues/4961): the errors for incomplete types, slice 7, and the first group
  of operations. Their rule is in the shared text, so `-O0`'s lowering changes with it. Only cold code grew there, by
  1,440 bytes.

**Slice 2 also needs this:** names, tags, array sizes, prototypes and completions that come later behave as in clang, in
ordinary, held-back and recursive functions.

**Slice 6 also needs all of this:**

1. **Refusals** in the return type, in a parameter, or before or after an error in the body never hide that error.
2. **References:** on every corpus, exactly the functions are checked that `buster-wf-cc` lowers.
3. **Qualifiers:** B1's IR has the right width, `volatile` and memory order for every access.
4. **Errors:** none of the 144 is lost, and a sanitizer build survives every invalid unit. `buster-wf-opt` crashes today
   on a member of an `int` or of a pointer (`p.a`), and on a cast to a struct.
5. **Valid code** is never refused, in the gates or in SQLite, Lua, musl and the RAD Debugger. The objects equal the
   parent's, except for faults fixed by name. `sqlite3VdbeExec`, `yy_reduce` and `luaV_execute` are optimized as before.
6. **Hot code** stays within its 24 KiB.
7. **Inline-only bodies:** #6166's fixtures pass with the decision in the call step. `always_linkage*.c` has two units
   whose bodies differ, `inline_late.c` has definitions behind their callers. New ones have a local variable and a
   function pointer that hide such a function.

## Tests

Slice 1 brings all of them but the values, and changes nothing under `src/`. What is wrong today is listed by name
and cause, and a test fails when any of it changes.

- **Lost errors** (`wf_gates --fixture errors`): the 495 errors that `buster-wf-cc` finds in the record's units, through
  both drivers: status, message, position, no object. In function bodies, the lost ones are found at 38 places in
  `-O0`'s lowering. A body for each is also in a held-back function, and in functions that B1, K-Emit and the last step
  refuse. B2 refuses only when memory runs out.
- **Names** (`--fixture names`): #6172's programs, and one for each kind of state in [the
  table](#names-as-of-the-definition), a function that a body declares first and calls among them. A build that notes
  what every name in every body means at the definition, and compares when the body is read, stays a script of the
  record. A kind of state that the log misses shows up there, as pragmas did in
  [#6124](https://github.com/buster14a/buster/issues/6124).
- **References** (`--fixture references`): a function for each row of the table above, one that is named only through a
  prototype in a body, and the chain through a `static` local, with one expected result for each driver.
- **Qualifiers,** in B1's IR (`wf_opt_b1_test`): the width, `volatile` and memory order of loads, stores, compound
  assignments and `++`, on objects, members, members of qualified structs, elements, and through one and two pointers.
  Machine code isn't enough: `return *p;` gives the same bytes for `int *`, `volatile int *` and `_Atomic int *`. B1
  loses `volatile` in some places today ([#6229](https://github.com/buster14a/buster/issues/6229)).
- **Values, in place of a typed trace.** The design first had a log of each operation and its kinds from both copies. A log
  shows that both think the same. Values against clang and gcc show that they are right, and need no code in the compiler.
  `wf_sema`'s matrices `convert` and `into` have every conversion and all 16 binary operators, for every pair of 15
  arithmetic types and for seven bit-fields, in both drivers, with the operands that `-O0`'s shortcuts read. An integer
  result is looked at in 128 bits, together with what a division by an `unsigned` and an `unsigned long` makes of it, so a
  wrong type shows for every value ([how](commands/wavefront-checks.md#types-and-constant-expressions-wf_sema-4961)). For
  whole programs, the objects stay the same from slice to slice, and `equiv` compares each function with clang's code.
- **The IR's operations without a front end:** `wf_opt_b2_test --exec` generates functions in the IR, and compares their
  operations and their native code with the IR's interpreter
  ([how](commands/wavefront-optimizer.md#running-b2s-operations-5833)). The functions of `c_wavefront_opt_ops.c` stand
  between that and the reader, and only the values above check them. C promotes integers of 8 and 16 bits, so it never asks
  them for arithmetic below 32 bits, and the IR's verifier refuses some of that. A front end that has such arithmetic
  widens it, and brings tests for it.
- **Conversions,** in [`wf_sema`](https://github.com/buster14a/buster/pull/6200): every scalar type in every place where
  C converts a value at run time, against frozen answers of clang and gcc. The record's matrix has 43,474 such cells. At
  `9dd989d` `buster-wf-cc` got 436 of them wrong, 124 of those by #6060 and #6181, which are fixed since.
  `buster-wf-opt -O2` gets 76 wrong, all with an `_Atomic _Bool`
  ([#6186](https://github.com/buster14a/buster/issues/6186)). `wf_gen` can't find most of them, because it draws no
  `_Atomic` objects, no `__int128` or `long double`, no builtins and no variable arguments.

**The checkers stay apart.** The IR's verifier, both interpreters and B2's checker share no code with the reader.

Each comparison first has to catch a fault that is planted for it: a changed conversion, a dropped check, a missed
reference, a lost `volatile`, a kind of state left out of the log.

## Left open

- `buster-wf-cc` also lets a function see some names that come after it (#6172), if both are in the same tile. It has no
  log and must not get slower, so it needs an answer of its own.
- **Errors don't always come in the file's order.** One outside the functions hides an earlier one in a function, always
  in `buster-wf-opt`, and in `buster-wf-cc` if both are in the same tile. The program is refused either way.
