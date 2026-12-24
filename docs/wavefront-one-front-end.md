# One reader for `-O0` and `buster-wf-opt`

**Status: being built, in [this order](#slices).** The design has `buster-wf-opt` read each function once instead of
twice, and one piece of code decide what an expression or a statement means, for both paths. The tests and the shared
walks are done. `buster-wf-opt` still reads each function twice, and that goes next. [The prototype](#the-prototype)
without the second reading compiles `sqlite3.c` in 14.1% fewer cycles, to the same object.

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

- **Today** `buster-wf-opt` lowers each function with `-O0` first, only to find errors. Then B1 reads the same tokens
  again, with its checks off.
- **The two walks are one text,** compiled once for `-O0`'s emitter and once for B1's. The text checks what it reads.
  Once B1's checks are on, the first lowering goes. That saves up to 33 M of the 228 M user cycles that `sqlite3.c`
  takes, less what the checks cost.
- **A function sees the names as they were at its definition,** although all bodies are read at the end of the file.
- **Something that the optimizer can't do never hides an error.**
- **`buster-wf-cc` doesn't change,** but for its errors for incomplete types and, in the last slice, its conversions.

## Contents

- [What is read twice](#what-is-read-twice), [what belongs where](#what-belongs-where)
- [One text, two emitters](#one-text-two-emitters), [typed operations](#typed-operations)
- [Names as of the definition](#names-as-of-the-definition), [errors and refusals](#errors-and-refusals),
  [references](#references-to-held-back-functions), [builtins](#builtins)
- [Until the types design is built](#until-the-types-design-is-built), [what else uses the first
  lowering](#what-else-uses-the-first-lowering)
- [What it costs](#what-it-costs), [the prototype](#the-prototype), [slices](#slices), [tests](#tests), [left
  open](#left-open)

## What is read twice

`wf_opt_codegen_try` calls `wf_opt_codegen_check`, which lowers the function as `-O0` does and takes everything back
that it wrote. Then `wf_opt_codegen_fn` has B1 read the same tokens. The walks were two texts with the same structure,
and are one now, in `src/buster/compiler/`:

| Walk over | `-O0`'s before | B1's before | One text | Lines for both, for `-O0`, for B1 |
| --- | --- | --- | --- | --- |
| an expression | `wf_eval_expr`, 481 lines | `wf_sink_walk_expr`, 341 lines | `c_wavefront_walk_expr.c` | 145, 319, 193 |
| a body | `wf_lower_function_body_impl`, 386 lines | `wf_sink_walk_body`, 257 lines | `c_wavefront_walk_body.c` | 118, 273, 93 |

**One fault went with B1's own text.** Where a token wasn't an operand, it kept the value before. The shared text hands
the token to the reader of the rare operands, which refuses it, so the function gets `-O0`'s code. That gave `static
struct S s = (struct S){ { 4, 5 }, 6 };` in a function its right value
([#6168](https://github.com/buster14a/buster/issues/6168)).

**B1 still relies on the first lowering having checked.** The checks in the shared text are off while B1 reads
(`wf_checks_on`), and its own readers of calls, declarations and other statements lack some. After a declaration, for
example, they step over a `;` if there is one, and go on if there isn't.

So the first lowering can't just be dropped. Without it, `buster-wf-opt` misses 149 of the 495 errors that
`buster-wf-cc` finds in 580 invalid units (measured). Five of them it misses today as well: two names that are declared
later ([#6172](https://github.com/buster14a/buster/issues/6172)), and two attributes and a pragma that `buster-wf-cc`
doesn't support. So 144 would be lost. For each of the 149 the call chain in `-O0` shows what brings it back:

| What brings it back | Errors |
| --- | ---: |
| the shared checks, which are off while B1 reads (`wf_checks_on`) | 24 |
| the shared text, which has the check in it: a missing `;` or operand, `break` and `case`, undeclared names, argument counts, conversions | 96 |
| a check in B1's own reader for declarations in a body | 25 |
| not a missing check: a limit of `-O0`'s, or an unknown `asm` | 4 |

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
the rest is the lines that stood there before, so `wf_cc.o` stays identical byte for byte. For B1 it calls the IR
emitter, in `.text.wf_opt_b1`. The typed operations are to take the place of most of these parts, as hooks with a name.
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
  same types as the walk. The typed trace ([tests](#tests)) checks that.
- **B1:** its cache of locals (`loc_fast`), and the test after each hook whether the emitter refused or an error was
  found. Today it only asks for refusals: with the shared checks on, `case b:` with a variable `b` sends it into an
  endless loop.

**The type of an operand that isn't evaluated,** in `sizeof`, `__typeof__` and `_Generic`, already comes from one reader
for both, `wf_infer_expr_type_cold`. B1's shortcuts beside it (`wf_b1d_expr_type_sizeof`) go.

**The limits on code size stay.** `.text.wf_hot_be` and `.text.wf_warm_be` can't change, since `wf_cc.o` doesn't.
`.text.wf_opt_b1` stays within 24 KiB and without `vzeroupper`, as
[#5601](https://github.com/buster14a/buster/issues/5601) asks. It has 22.02 KiB with the shared walks, so the checks have
about 2 KiB of room there, and their messages belong in cold code. Hot lines cost time even when they save instructions: the
lowerer of [#5822](https://github.com/buster14a/buster/issues/5822) needed 163 hot cache lines where `wf_eval_expr`
needs 75, and took 3.6% more cycles with 5% fewer instructions.

## Typed operations

The IR emitter never sees C's type word. The word has no room for the types of C++ and Rust, whose emitters are to be
the same ones ([#6135](https://github.com/buster14a/buster/issues/6135)). That design has a row format for operations
but no list yet. This is the list as C needs it. The names are proposals.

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

C17 6.2.1p7 starts a name's scope at its declaration. `buster-wf-opt` reads all bodies at the end of the file, so today
a function also sees what comes after it. It accepts `int f(void) { return A; } enum { A = 3 };`, and it refuses a valid
call because of a later definition ([#6172](https://github.com/buster14a/buster/issues/6172)).

**The step.** The capture gives each function a mark: how many entries the log of file-scope declarations had then
(`bind_log_mark`). Each identifier gets one more number: the entry that last changed its type or its tag. Before a body
is read:

1. Its identifiers' numbers are compared with the mark, 16 at a time.
2. Those that are newer get the meaning back that they had at the mark.
3. The body is read. Then the final meanings return, before `wf_finish_func_sym_cold` reads and writes the function's
   own binding.

**A declaration that repeats a type leaves the number alone.** Most later entries are definitions of functions that
already had a prototype, and they mean the same. If each of them counted, 8,758 names in 1,980 of `sqlite3.c`'s 2,544
functions would be given back. With the rule it is 3 names there, 2 in all of Lua, none in musl, and 8 of 21,362 in the
RAD Debugger's five programs (measured). Where it isn't certain that two types are the same, the number changes, which
only costs the two writes.

The alternative was to make the IR at the definition. It would save about 3 M cycles on `sqlite3.c` (estimate), because
bodies needn't be stored. But #6090 needs a callee's rows before its caller's, also when the callee comes later in the
file, and #6103 sizes its memory from the stored bodies.

**What has to be kept for a mark:**

| State | Today | Needed |
| --- | --- | --- |
| a name's binding: its kind, type, constant | logged | as it is. Its place in the object, which a tentative definition gets later, comes from the end of the file |
| the optimizer's own type of it, until O1 | logged, but an entry is rewritten when the binding is the same (`wf_opt_bind_log_update_meta`) | no entry is rewritten that a function's mark already covers |
| qualifiers: the low 13 bits of `ident_ty_extra` | not logged | in the entry |
| a prototype that isn't parsed yet: `fn_proto_idx` | not logged | in the entry |
| a signature | changed in place by a later prototype or definition (`wf_bind_func_sig_cold`, `wf_bind_func_plain_slow_cold`) | a new signature, so that older entries keep theirs |
| a tag | not logged | entries of its own |
| whether a struct is complete | only its final state. A body that is stored and not parsed yet (`has_lazy`) counts as complete | the mark at which its body was stored or parsed |
| a held-back function's own mark | taken before its name is bound, so a recursive one would miss itself | taken after |
| the log itself | holds 524,288 entries and then drops new ones silently (`wf_opt_bind_log_record`). `raddbg_main.c` needs 43,908 | a full log is an error |

The types design keeps [its own tables by the same marks](c-types-and-constants.md#what-a-late-reading-sees). It adds two
things to this list: whether an enum is complete, and completions inside a block.

**Completion isn't a name.** A body can use a struct without naming it, as in `p->a`:

```c
struct S;
extern struct S* p;
int f(void) { return p->a; }   // refused: S is incomplete here
struct S { int a; };
```

So a struct carries the mark of its completion, and whatever needs a complete type compares it with the function's mark.
Member lookup has to learn that. Three functions fill its cache: `wf_member_lookup_l2`, `wf_member_lookup_l2_fi` and
`wf_member_lookup_unindexed_cold`. The test goes there, so a hit costs nothing. The cache is emptied before the first
body, and whenever a body has an earlier mark than the one before it.

The error needs a message of its own. For an incomplete struct `wf_fail_no_member_cold` says nothing today, and the
access becomes an `int` at offset 0. The check is missing in both drivers, also for a struct that is never completed
([#5564](https://github.com/buster14a/buster/issues/5564#issuecomment-8000325715)), so it comes first.

**What always comes from the end of the file:** linkage, `inline` and whether an external definition is needed, which
are bits of the same binding; `weak` and visibility, the upper bits of `ident_ty_extra`; asm names and symbols; and the
function's own name. What is given back is therefore the type, not the whole word. The log is off while bodies are read,
and `wf_b1_import_unit_globals`, which registers the unit's symbols, runs before the first name is changed.

**The same step, with a mark of their own,** goes to:

- **the parameter list** of a held-back function, whose tokens are stored apart from the body;
- **struct bodies and prototypes that are parsed late** (`wf_materialize_struct_cold`, `wf_materialize_fn_proto_cold`),
  which take the names as they are at that moment.

A callee whose finished rows #6090 copies into its caller needs nothing: its names are resolved already.

**Errors come in the file's order.** If something outside the functions doesn't compile, its message waits, and the
functions before it are checked first. The held-back ones aren't: `buster-wf-cc` doesn't read them then either. Today
such an error hides an earlier one in a function, always in `buster-wf-opt`, and in `buster-wf-cc` if both are in the
same tile.

## Errors and refusals

An **error** is the program's fault. A **refusal** is something that B1 or a later stage can't do.

| What happens | Then |
| --- | --- |
| B1 lacks a type, an operation or a statement. That can show before the body, in the return type or a parameter | `-O0`'s copy of the reader reads the function again and makes its code. It finds every error on the way |
| the same with `--opt-strict` | `-O0`'s copy reads it only for its checks, as `wf_opt_codegen_check` does today. If it finds no error, the refusal is reported |
| too little room for the IR | not a refusal: B1 starts again with eight times the room, as today |
| a limit of the shared text, such as the depth of its stacks | an error, with the same number and message in both copies. In B1 they are refusals today |
| B2, K-Emit or the encoder refuses | B1's reading has already found the errors. `-O0`'s copy makes the code, or `--opt-strict` reports the refusal |

`-O0`'s copy never refuses what B1 refuses, so nothing after the refused place stays unread. Both copies stop at the
first error.

**clang and gcc say what is valid.** The aim is not to accept exactly what `buster-wf-cc` accepts. But no error that
either driver reports today may be lost, and the message and its position stay.

## References to held-back functions

`buster-wf-cc` checks a held-back function if the code it makes refers to it. `buster-wf-opt` has to check the same
ones, also where the optimizer drops the reference. Today it learns them from the symbols that the first lowering leaves
behind (`wf_opt_codegen_rewind`). The reader records them instead, where it reads the name. Measured on `9dd989d`, with
a function that has an error inside:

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

B1 has builtins that `-O0` doesn't: `__builtin_memcpy`, `_memmove`, `_memset`, `_constant_p` and `_alloca`. So the
reader asks the emitter which ones it has. When `-O0`'s copy reads a function only for its checks, B1's builtins count
as known, and any other unknown one is an error. Today that pass lets every name through that begins with `__builtin_`
(`wf_only_checking`).

## Until the types design is built

The shared text covers expressions and statements. Local declarations, type names and initializers stay with B1's own
readers until O1 and O2 replace them. Two things are missing there (measured):

- **The shared checks are off.** With them on, B1 refuses one valid file of 1,348 in SQLite, Lua, musl and the RAD
  Debugger, because it takes `sizeof(struct S[n])` for a constant. The other objects stay the same.
- **About ten kinds of check** in the reader for declarations: what may follow a declarator and an initializer, an
  initializer on `extern` or on a variable length array, `static` with a variable length, a nested function, a
  designator, an incomplete type, an undeclared name in an array's size, a conversion that isn't allowed, and a jump
  into the scope of a variable length array.

**The first lowering goes before O1 and O2,** by the owner's decision. So those readers get the missing checks in the
meantime. They call `-O0`'s check functions where they can, and O1 and O2 delete the calls together with the readers.

## What else uses the first lowering

| Use | Afterwards |
| --- | --- |
| a function's bracket depths and masks (`wf_structure_tile`). B1 computes them only for some of its readers. The shared functions that it calls, such as `offsetof`'s, find the first lowering's | B1 computes them for every function, in its first pass over the tokens (`wf_b1_sink_prescan`) |
| a prototype that is still stored as tokens. `-O0`'s call step parses it (`wf_materialize_fn_proto_cold`), and B1's doesn't | the call step in the shared text parses it |
| a function that a body declares first: B1 refuses it if nothing has bound it yet | the reader for declarations binds it |
| a call that needs an inline-only body ([#6166](https://github.com/buster14a/buster/pull/6166)): `wf_ai_note_needed`, from `-O0`'s call step | the same step in the shared text, in both copies |
| the order of [#6090](https://github.com/buster14a/buster/issues/6090)'s callees | a scan of the function's tokens, which #6090 has already. It only proposes an order |
| [SPMD](spmd.md) wants it to learn the words' syntax and types | the shared text learns them. The slice that removes the first lowering corrects the sentence there |

**The first three aren't errors, so the lost-error count doesn't show them.** Without the first lowering, B1 reads
another function's masks, and refuses a `case offsetof(...)` for that. Without the prototypes it refuses 72 functions of
the RAD Debugger that pass vectors. With masks and prototypes of its own, all 1,348 files give the same objects as today
(measured).

**The call step decides, never a scan.** Only there is it known what the name means: a function, or a local or a pointer
that hides one. And since bodies are read at the end of the file, the function's linkage is final, also when its
definition or an `extern` declaration comes after the caller. Until #6090's inliner is there, B1's copy refuses such a
call, and `-O0`'s copy makes the function's code. A name that the scan proposes wrongly costs only its place in the
order.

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
| 4, 5 and 6 | **Each function is read once.** The shared checks are on in B1, and its reader for declarations gets the missing ones. The reader records references. `-O0`'s copy reads only what B1 refuses or steps over | the first lowering: its calls in `wf_opt_codegen_try`, #6090's for a callee, and the loop in `wf_opt_codegen_rewind` that records references | next |
| 2 | Names as of the definition, and errors for incomplete types in `buster-wf-opt` | names from later in the file | |
| part of #5564 | The same errors for incomplete types in `buster-wf-cc` | | |
| 3, the operations | The typed operations | most of what differs between the two copies of a walk, and B1's own readers of expressions and statements, about 4,000 lines | gets a plan of its own |
| 7 | Run-time conversions from the types design's functions, in `-O0` too. Fixes [#5839](https://github.com/buster14a/buster/issues/5839), [#5853](https://github.com/buster14a/buster/issues/5853) and [#5996](https://github.com/buster14a/buster/issues/5996) | the lowering's own copies of the conversions, with the fixes of #6060 and [#6181](https://github.com/buster14a/buster/issues/6181) | after the operations and the types design's T1 |

- **Why 4, 5 and 6 are one:** while the first lowering runs, it finds every error first. So no test can show whether
  B1's own checks work, and they would cost up to 1% for nothing.
- **Why the names wait:** 4, 5 and 6 don't need them. Until then a function sees later names as it does today (#6172).

`wf_opt_codegen_check` stays for the two rare cases above, and `wf_opt_codegen_rewind` for those and for a function that
is refused in the last step.

**Every slice** passes `wf_gates` in full with `--opt-verify`. `wf_cc.o` stays identical except in the errors for
incomplete types and in slice 7, which take the 1% gate of [#4961](https://github.com/buster14a/buster/issues/4961).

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

Slice 1 brings all of them but the typed trace, and changes nothing under `src/`. What is wrong today is listed by name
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
  loses both in some places today ([#6229](https://github.com/buster14a/buster/issues/6229)), and reads no volatile
  object that is a whole statement ([#6230](https://github.com/buster14a/buster/issues/6230)).
- **The typed trace,** with the typed operations: both copies log each operation with its token and its kinds. The
  differences are listed, and the list only shrinks.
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

- What the typed operations cost. Nothing of them is built.
- `buster-wf-cc` also lets a function see some names that come after it (#6172). It has no log and must not get slower,
  so it needs an answer of its own.
