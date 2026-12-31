# Wavefront: `-O0`'s generated code

Unwinding, alignment, `always_inline`, code that can't run, switches, inline assembly and vectors in the code of `buster-cc`. Part of
[the wavefront guide](wavefront.md), which has the tools, the builds and the gates.

## Unwinding and alignment

Every ordinary `-c` object with at least one emitted FDE carries an `.eh_frame` section (`SHT_X86_64_UNWIND`) with
clang's x86-64 CIE and one FDE per ordinary function, plus `.rela.eh_frame` `R_X86_64_PC32` relocations against the
`.text` section symbol (#5615). Wavefront frames share one prologue (`push rbp; mov rbp,rsp;` up to five callee-saved
pushes; `sub rsp`) and epilogue (`leave; ret`), so each FDE moves CFA from `rsp+8` to `rbp+16` across `push rbp; mov
rbp,rsp` and records the pushed registers after the push run. The FDE describes **call-site unwinding**: its body CFI
row stays in effect through `leave; ret`, so it is not an asynchronous unwind description for arbitrary instruction
addresses (for example, a sampling profiler in the epilogue). A C++ exception can then unwind through
wavefront-compiled C frames, and `backtrace()` walks them. The value fixture `unwind.c` with `unwind_main.cpp` covers
the issue's middle/deep pair, all five callee-saved pushes, static/alias/variadic/sret frames and `backtrace()` from a
callback (call-site unwinding, not asynchronous).

**Requested alignment** (#5571): `_Alignas` and `aligned` (bare `aligned` asks for 16) raise a member's offset, not
only its struct's alignment, also on a nested struct member and inside the specifiers; `#pragma pack` caps an
explicit member alignment as clang does. An `aligned` typedef keeps its alignment in its binding's upper half
(`wf_bind_typedef`), so members, objects and `_Alignof` of the name honour it (a pointer declarator drops it).
Globals, static and thread-local objects go to `max(16, type alignment, request)` and raise their section's
`sh_addralign` (`wf_obj_offset`). A local's slot is moved to its alignment; a function with a local aligned above 16
realigns its frame when it ends (`wf_realign_frame_cold`): the prologue's 7-byte `sub rsp, imm32` becomes `jmp` to a
stub after `leave; ret` and a 2-byte nop. The stub builds a second frame record at an aligned address below the
callee-saved pushes (saved rbp and a copy of the return address), copies the stack-argument qwords beside it, moves
rbp there and jumps back, using only r10 and r11. The epilogue starts with `mov rbp, [rbp]`. Both jumps are patched
into the text after a flush at the function's end, so a long function whose prologue was already flushed gets the
same bytes and objects stay the same at every tile target. Its FDE adds `DW_CFA_advance_loc 7` and
`DW_CFA_def_cfa_expression` `[rbp] + 16` (`wf_eh_mark_realigned`, a pass of its own run only when the unit has such
a function). A request that is not a power of two or is above 4096 fails. In a variadic function or a function with over
96 bytes of stack arguments (where the frame cannot be realigned, unless a stack parameter is aligned to as much), an
over-aligned local reserves `align - 16` bytes of slack in the 16-aligned frame (`WF_SYM_LOCAL_ALIGNED`) and computes
`(rbp + top) & -align` at each use (#6098).
A local smaller than 16 bytes that asks for 16 has its 8-byte slot moved to a multiple of 16.

`_Alignof` of an object or a member is its own alignment ([#6063](https://github.com/buster14a/buster/issues/6063)), as clang has it:
the largest that its declarations ask for, larger or smaller than its type's, and for a member no more than its place in the record
gives it. The typer's record of an expression has it (`WfExprInfo.alignment`). A local's is in its undo entry, in the upper half of
`prev_next_callee`; a member's request in the first byte of `bf_meta`; and that of a name at file scope in `link_log`. A body that
is read late sees what was declared before it: `WfRedeclared` and buster-opt's name log have the earlier alignment. An `aligned` on a
parameter (or an aligned typedef on a parameter) aligns its local home and sets `_Alignof(p)` as clang does ([#6624](https://github.com/buster14a/buster/issues/6624)):
definitions record explicit parameter `aligned` codes in `eng->param_aligns`, `-O0` and `always_inline` relocate parameters aligned
above 16 into a runtime-aligned slack slot bound through `WF_SYM_LOCAL_ALIGNED` (without realigning `rbp`, so variadic and >96B stack-arg
functions work too; vectors still pass on the stack at their natural byte size in `wf_sysv_stack_align`), and `buster-opt` aligns parameter allocas through `wf_opt_ssa_decl_local` (including when inlined). `_Alignas` on a
parameter is refused (C17 6.7.5p2). The value fixture `param_align.c` has 16 such values, for alignments of 1 to 64 bytes, old-style
and variadic definitions, more than 12 stack arguments, `always_inline`, and calls between clang's and buster's code.

An attribute behind a declarator's `*`, in its parentheses or in front of a later declarator belongs to that declarator
([#6176](https://github.com/buster14a/buster/issues/6176)); one among the specifiers belongs to each.
`src/samples/compiler/values/request_align.c` compares layouts and placements with clang, and `unwind.c`'s
`uw_aligned` throws and walks through a realigned frame. `sysv_packed_abi.c` checks SysV ABI classification of
packed structs with unaligned complex, vector, bit-field, zero-length array, nested struct/union and scalar members
across bidirectional calls with clang (#6955), and `sysv_deep_abi.c` checks deeply nested structs, unions and arrays
past 32 levels across bidirectional calls, constant designation and deep zero initializers (#6956).

**Arguments aligned above 16** (#6029): a memory argument goes at a multiple of its type's alignment, in the argument
area and in memory. A call that has one saves `rsp` in a frame slot, takes the area and rounds `rsp` down
(`wf_call_align_stack_cold`), and loads the slot after the call; other calls keep their `sub` and `add`. `va_arg` rounds
the overflow area's pointer to the type's alignment. In the callee the arguments start 16 bytes above rbp, so rbp is 16
below a multiple of the largest parameter alignment, and `wf_local_align_slot_cold` places over-aligned locals from
there. Only a local that needs more than the parameters do realigns the frame, whose record then goes 16 below such a
multiple too, so that the copied arguments keep their alignment.

**Results aligned above 16** (#6043): the caller's temporary for a result in memory is in its frame, at a multiple of 16. For
a type that asks for more it has room to spare, and `wf_call_align_ret_cold` rounds the address in `rdi` up at the call. The
frame isn't realigned for it, which a variadic function and one with over 96 bytes of stack arguments refuse. The value of
such a call is an lvalue through the address that the callee returns in `rax`, as `*p` is, not a frame slot.

**Compound literals aligned above 16** (#6056): an automatic compound literal whose type asks for more than 16 bytes
(structs, unions, arrays, vectors and over-aligned typedefs) reserves `align - 16` bytes of slack in its frame slot
(`wf_expr_compound_lit_cold`), builds its initializer in a 16-aligned scratch slot, copies into the rounded-up runtime
address, and returns an lvalue (or array address) through `sreg_v` without realigning the frame, so variadic functions
and functions with over 96 bytes of stack arguments keep compiling. File-scope compound literals of over-aligned typedefs
honour `wf_type_alignment` in `.data` (`wf_begin_global_lit_cold`), and `buster-opt` preserves typedef alignment across
`wf_b1d_parse_type_name` and aligns wider vector compound literals in `wf_b1_vec_from_lanes`. `aligned_compound.c` covers
these forms and contexts across eight stack depths.

## Packed expression operands

In `wf_eval_expr`, the result of a member lookup already holds the lvalue flag, the type and the member
offset. Its register and stack flag are clear. A single addition puts the base register and stack flag into
those free bits and sums the two 32-bit displacements. Only `.` keeps the base offset. For `->` the base
is the pointer register, after the load if one was needed.

For a binary operation the type of each operand, with whether it is in a register, in memory or a constant, indexes
`wf_operand_form`. Its rows supply the load, the promoted type, the width of an assignment, and two bytes in which
each bit is a combination that the fast path can't take: another width on either side, two constants, a narrow value
in memory, a pointer, a narrow assignment. The bytes of both operands and those of the operator (`wf_binop_op64`) are
and-ed, so that one test covers all combinations. The check of the full operand keeps arrays and other special types on
the general path. A pointer compares as an unsigned long and loads as a long.

[Instruction counts and cold compiles](https://github.com/buster14a/buster-performance/tree/79fe69651681305810c01b9e8002a1d3f7a90e37/docs/measurements/wavefront-packed-operands-2026-12-26)
showed 5.1–6.5% fewer instructions in the evaluator on eight projects. Whole-compile throughput rose
0.15% across those projects, with 50 of 64 comparisons faster. All seven checked functions had the
same page offsets in both builds at every placement.

## A value that nobody uses (#6230)

The engine keeps the place of an object until something needs its value. Where nothing does, a `volatile` or `_Atomic` object
still has to be read (C17 5.1.2.3p2). Four places have such a value: a statement, a part of a `for`, the left operand of a
comma and a cast to `void`. If a place is left there, they ask `wf_discard_access_cold`, which finds what the tokens name and
takes its qualifiers from the typer ([type extras](wavefront-language.md#type-extras-qualifiers-signed-char-and-long-long-5959-6008)).

- **Read:** scalars, bit-fields, structs, vectors and complex values, behind parentheses, casts, `__extension__`, `_Generic`,
  `__builtin_expect` and the last operand of a comma, from the arms of `?:`, and as a statement expression's last statement.
- **Not read:** any other object, as with clang `-O0`; the object that an assignment wrote; what a call returned.
- **Read whatever its type is:** an object for which the typer has none, though the emitters took the expression. That is so where
  more operators wait than fit its stack. `wf_fail_untyped_cold` marks these failures. Any other error that the typer finds
  stands: `diag/errors.txt` has the `discard_*` units for it.
- **Cost:** the hot expression loop has no code for it. A statement tests one bit of its value: two instructions, 0.1% of a
  compile. A comma goes through the cold `wf_expr_tern_push_cold` anyway. A cast to `void` has its operand's first token in its
  type word on the cast stack.
- **Assignments and calls:** nearly all places that a statement or a part of a `for` leaves are what an assignment or a call of
  a struct or a floating type left, 5,800 in the RAD Debugger. Asking about each took 0.9% of that compile. So
  `wf_leaves_no_read` first looks at up to 64 tokens at once and answers for these, also in parentheses and behind a comma, as
  RAD's macros write them. 32 are left to ask about. It never says so of anything else.
- **`buster-opt`** asks the same question (`wf_sink_discard`) and marks the load, so it doesn't depend on the optimizer's own
  type of the expression ([#6229](https://github.com/buster14a/buster/issues/6229)).
- **Fixture:** `volatile_unused.c` ([value fixtures](wavefront-fixtures-code.md)). For a volatile anonymous struct's member
  clang and gcc disagree; it has clang's type, so nothing is read.

## Addresses from outside the unit (#6106)

The address of a function that the unit doesn't define is loaded from the global offset table, `mov f@GOTPCREL(%rip), %rax`
with `R_X86_64_REX_GOTPCRELX`, as clang takes it. So is that of a weak function or object that the unit doesn't define. Both
drivers do it. An `lea` with `PC32` would need a fixed distance to the symbol, which a PIE doesn't have to a shared library's
function (GNU `ld` refuses the link) nor to address 0, where a weak symbol is that nothing defines (`lld` refuses too).

- **When:** a function's address is lowered before the unit's end shows whether the unit defines it, so every address is
  first an `lea`. `wf_build_elf` then turns those that need it into a `mov`, which is as long (`wf_outside_addresses_cold`).
  It looks only at units that took the address of a function that they had not defined, or that have a weak symbol. A linker
  turns the `mov` back into `lea` where the symbol is in the executable.
- **Weak by a declaration in a later body:** `extern int x __attribute__((weak));` inside a function counts for the whole
  unit, as in gcc; clang ignores it after a use of the name. `buster-opt` may read that body after code that uses the
  name. So a unit with `weak` in a body has all data from outside reached through its address (`weak_in_body`).
- **Only asked whether it's there (#6423):** the address of a function that isn't weak is never null, so `!f`, `if (f)`, `f && x`,
  `_Bool b = f` and `f == 0` don't need it. clang's object has no symbol for such a function either, and a linker takes a member
  out of a static library for each name that is open. `-O0`'s code loads the address for one `test` or `cmp`. `wf_mark_null_tests`
  finds such loads among the lowering's micro-ops, before a batch is encoded, and marks them with a REX.B, which does nothing in
  `lea f(%rip), %reg`. Raw bytes are no micro-ops, so `(double)(unsigned long)f`, which tests the sign and goes on to use the value,
  can't be taken for such a test. At the unit's end it is known which functions are weak, also by a later declaration, and
  `wf_settle_null_tests` makes the marked loads of the others `mov $1, %reg`. The optimizer knows the comparison when it lowers it
  (`wf_b1_emit_icmp_name`). `wf_find_unnamed_symbols` then leaves out each open symbol that no relocation names.
  [#6456](https://github.com/buster14a/buster/issues/6456) has the forms that are left.
- **Direct as before:** calls (`PLT32`); functions of hidden or protected visibility; and other data from outside, such as
  `stdout` (`PC32`), of which the linker puts a copy into the executable, as for gcc's code.
- **Fixture:** `wf_gates --fixture outside BUSTER_WF_CC [CLANG [LEVEL]]`, which the `self` gate runs for both drivers.
  `src/samples/compiler/attributes/outside.c` takes such addresses in each kind of expression. The symbols that it reads
  from the
  table are clang's, and GNU `ld` links it as a PIE, at a fixed address and statically to programs that print clang's values.

## Calls of `always_inline` functions are expanded where they stand (#5830)

clang and gcc expand these calls at `-O0` too, and headers count on it. The intrinsics are such functions, and a C17
`inline` definition without `extern` (6.7.4p7) has no other body to call: GCC's torture test `stdarg-4` doesn't link
without the expansion. `compiler/lower_always_inline.c` has all of it.

- **The mark:** the attribute sets a bit of the function's binding (`BUSTER_WF_FUNC_ALWAYS_INLINE_BIT`) and of its
  kept-back definition. `wf_eval_direct_call_hot` tests the bit in a comparison it made before, so other calls pay
  nothing; parenthesised, dereferenced and address-of forms `(f)(x)`, `(*f)(x)` and `(&f)(x)` are deferred in
  `wf_leaf_warm` and routed to `wf_eval_always_inline_call_cold` in `wf_expr_postfix_rare_cold` (#6151). The attribute
  alone keeps back a `static` function as `inline` does; an external function that has only the attribute keeps its
  external definition.
- **The expansion** (`wf_ai_expand`) is a statement expression whose block is the kept-back body, lowered from a slice
  of the lazy tile. Each argument is converted into a slot of the caller's frame. Then the names that the body uses and
  the caller hides get their file-scope meaning back, and the parameters are bound. The value of the last statement's
  `return` is converted to the function's type. A struct or vector that is in the frame stays there, and one behind an
  address is copied into it, since another operand's call may change the object before the value is used.
- **An argument that is the parameter:** when the body assigns nothing and takes no address, a variable of the
  parameter's type is bound as it is, if nothing in the caller takes its address. A vector's elements can be addressed
  without a mark, so a vector is bound so only for a body that can reach no memory: no pointer parameter, no global and
  no call but builtins and other such functions.
- **What is expanded:** a body of at most one statement and 32 tokens, and any body of a C17 inline definition, which has
  nothing to call. The compiler lowers a body again at each call, which is nearly all that an expansion costs it: with
  statements and 96 tokens, `lnk.c` took 2.6% longer to compile and radbin ran no faster. 88% of the calls that radbin
  executes are to bodies of one `return`.
- **What always stays a call:** a body with a `static` object, a label, `goto`, a `switch`, an `asm` statement, `__func__`,
  `cleanup` or its own `va_start`; a variadic function, one with a size in its parameter list to compute on entry, and one that returns an `__int128` or a `long double`; one that is
  being expanded already; and a call before the definition. A C17 inline definition that can't be expanded is called too,
  as another unit may have its external definition; without one, the linker names it. A function whose address is taken
  has its copy.
- **Limits:** eight levels, 256 body tokens for one outermost call, nested ones included (BLAKE3's portable rounds would hold
  56 copies of one function; 16,384 where nothing can be called), 65,536 for one function, and 512 expansions in a unit of
  bodies that define a type, since each makes a new one. Past a limit the call is a call. All of this depends on the
  function and the definitions before it, so objects are the same at every tile target.
- **Reading a function** happens once a unit, at its first call: first its tokens' kinds, which decide most, then its
  parameters and names. The intrinsics' headers define 4,104 of these functions and radbin calls 64 of them, so a
  definition costs one flag, and the first call lists their names for a look through 16 at a time.
- **Measured:** see the [record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/wavefront-5830-always-inline-2026-12-22).
- **Above `-O0`** ([#6080](https://github.com/buster14a/buster/issues/6080)) the expansion serves the functions that take
  `-O0`'s code there. The bodies come from the optimizer's store, where all of a unit's are by the time the first function is
  lowered, so one behind its caller is expanded too, as clang does. The optimized functions have
  [an inliner of their own](wavefront-inlining.md). The pass that checks each function first
  expands nothing: each called body is checked once, on its own.
- **Fixtures:** `always_inline.c`, `always_inline_needed.c`, `always_inline_c99.c` and `always_inline_paren.c` in
  `src/samples/compiler/values` ([the code fixtures](wavefront-fixtures-code.md)).

## Code that can't run leaves nothing in the object (#6319)

Programs are configured with `if` as well as with `#if`, so `if (0) missing();` must link without a `missing`, as it does with
gcc at `-O0`. The engine still reads such code, for its errors, and then takes back the micro-ops, the relocations,
the symbols and what it put in the data sections (`compiler/lower_dead_code.c`: `wf_dead_begin_cold`, `wf_dead_end_cold`). Only
the outermost such region has a mark, so nesting costs nothing. If a flush came in between, the text goes back to a label's
offset.

- **A known condition:** a constant that `wf_emit_cond` gets for an `if`, a loop, `&&`, `||` or `?:` decides. In a `switch` on a
  constant only the label that it chooses starts code.
- **Behind a jump:** nothing gets to a place whose last micro-op is a `jmp`, or stands for a call that doesn't return
  (`wf_unreached`): `__builtin_unreachable`, `__builtin_trap`, and functions declared `_Noreturn` or `noreturn`, which is a bit of
  their binding. Such a call may stand anywhere in an expression statement, as in the three common forms of `assert(0);`: it hides
  the statement's `;`, so that the reader looks whether anything gets behind the statement (`wf_end_no_return_cold`). The rest of
  the expression stays, and a call through a pointer counts as one that returns. A loop's end is reached by its condition and its
  `break`s (`ctrl_leaves`).
- **Code that something can jump into stays:** a statement with a `case` of a `switch` around it, or a label that a `goto` or a
  `&&` outside it names (`wf_dead_entered_cold`). The jump itself isn't asked whether it runs, so a dead loop of several statements
  behind a `return` keeps its code.
- **Static objects in a declaration behind a jump stay,** as in gcc: code behind a label in the block may name them.
- **A held-back function that only such code names** isn't emitted, but its errors are still reported: at the unit's end
  `wf_emit_referenced_inlines_cold` reads it like the others and takes it back (`dead_names`).
- **Not known at `-O0`:** plain 64-bit integer arithmetic that runs on the register hot path (`0x100000000ULL - 0x100000000ULL`)
  and algebraic identities with runtime values (`x * 0`). Constant pointers, floating-point, complex and 128-bit integer constants
  are tracked for constant conditions (#6454).
- **What it costs other code:** 0.3% to 0.9% of the compile time, by corpus
  ([record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/wavefront-dead-code-6319-2026-12-25)). No one
  test stands out: with all of them switched off the time is `main`'s to within 0.3%, and with one group switched off at a time no
  difference repeated. So the walk over statements stays as small as it was, a constant operand of `&&`, `||` or `?:` has a push
  function of its own, and new cold code is `preserve_most` (else its warm callers spill around the call). Two forms had cost much
  more: the empty statement behind `fail();;`, which is skipped now, and an interpreter's loop behind `goto *to[*p];`, which was
  read to its end three times although a label that the table names stands first in it.

## `_Atomic` objects (#5754)

Every read, store and update of an `_Atomic` object is one access of all its bytes, sequentially consistent, whatever expression leads
to it (`compiler/lower_atomic.c`, and `wf_emit_atomic_xadd_cold` and its neighbours in `lower.c` for scalars up to 8 bytes). Initializers are plain stores, as C17 7.17.2.1 has them.

| Object | Read | Store | `++`, `--`, `op=` |
| --- | --- | --- | --- |
| integers, `float`, `double` | `mov` | `xchg` | `lock xadd`, or a loop of `lock cmpxchg` |
| pointers | `mov` | `xchg` | `lock xadd` of the step in bytes |
| structs, unions, complex numbers and vectors of up to 8 bytes | one `mov` | `xchg` | `lock cmpxchg` loop |
| `__int128` | `__atomic_load` | `__atomic_store` | `__atomic_fetch_add_16`, `sub`, `and`, `or` and `xor`, else a loop of `__atomic_compare_exchange` |
| `long double`, `__float128` and what else has over 8 bytes | `__atomic_load` | `__atomic_store` | loop of `__atomic_compare_exchange` |

- **libatomic:** a program with an object of over 8 bytes needs `-latomic`, as with clang and gcc, whose objects can share it:
  the library alone decides between `cmpxchg16b` and a lock, so none of these is written out here.
- **Padding:** a store writes 0 to the bytes that the value doesn't have, the 6 of a `long double` and those between a struct's size and its
  atomic one. The loops compare all bytes of what they read, so they end whatever was there before.
- **A plain struct behind `*p = s`, an argument or an initializer** gives its own bytes, not the atomic object's larger size.
- **Optimizer:** `buster-opt` has the pointers in its IR (`wf_b1_step_atomic_pointer`). A function that touches an atomic struct or a type of
  over 8 bytes takes `-O0`'s code.
- **clang 23 differs** in four places, where this follows C17: it refuses `p += n`, which 6.5.16.2p1 allows; it updates a complex
  number by a load and a store, which loses other threads' updates; it converts the `1.5` of `i += 1.5` to `__int128` before it adds;
  and `x += 1` on a `long double` never ends if the object's padding isn't 0.
- **Not there:** steps of an atomic pointer to an array of variable length are refused by name. Reading a member of an atomic struct is
  undefined (6.5.2.3p5) and stays a plain access, as in clang.
- **Fixtures:** `atomic_objects.c` against clang, with the instructions and calls of its 759 functions, and `atomic_exact.c`
  ([fixtures](wavefront-fixtures-code.md)).

## Instructions outside baseline x86-64 (#5981)

`buster-cc` compiles for baseline x86-64, whatever `-march` says, and its macros say so, but for
`__GCC_HAVE_SYNC_COMPARE_AND_SWAP_16`. `buster-opt` has clang's macros for each `-march`, also at `-O0`. The `options` fixtures hold both to that
(#7174). `buster-cc`'s code has an instruction outside
that only where the source asks for one, by inline assembly or a `__builtin_ia32_*` intrinsic. One exception is left: a
16-byte `__atomic_compare_exchange_n` is `cmpxchg16b` without `-mcx16`
([#6000](https://github.com/buster14a/buster/issues/6000)). What the baseline has no instruction for is a sequence of the
ones it has (`compiler/lower_c17.c`):

| Operation | Instead of | Sequence |
| --- | --- | --- |
| 32-bit lane `*` | `pmulld` (SSE4.1) | two `pmuludq`, for even and odd lanes, and their low halves |
| 64-bit lane `==`, `!=` | `pcmpeqq` (SSE4.1) | `pcmpeqd` of both halves |
| 64-bit lane `<`, `<=`, `>`, `>=` | `pcmpgtq` (SSE4.2) | `pcmpgtd` of the high halves, or the borrow of `psubq` where they are equal |
| `__builtin_popcount`, `__builtin_parity`, and their `l` and `ll` | `popcnt` | pairwise sums and a multiplication, with one scratch register |
| `__builtin_floor`, `__builtin_ceil` | `roundsd` (SSE4.1) | truncation through a 64-bit integer below 2^52, corrected by 1, with `x`'s sign; a signaling NaN becomes quiet and raises `FE_INVALID` |

- The population count saves its scratch register: an assignment's or a shift's value can be live in `r11`.
- With `buster-opt` and a `-march` that has them, functions that take `-O0`'s code keep `popcnt` and `roundsd`; the vector
  operations have one sequence for every target.
- The value fixture `baseline_isa.c` compares all of them with clang.

## Casts and wide lanes of GNU C vectors (#6038)

A vector is an object in memory in `-O0`'s code, so a cast between a vector and an integer of its size moves bits between a
register and a frame slot (`wf_emit_vec_cast_cold`); an operand already in memory, `__int128` included, only changes its type.
A cast to or from anything else (another size, a pointer, a floating type, `_Bool`, a structure) is refused, as gcc does; clang
accepts only `_Bool` from a one-byte vector. A static object takes the integer's value in the same way, also where the vector is an array's
element or a member without braces, and arithmetic on vectors (`-(V)5LL`) is computed there lane by lane
([#6084](https://github.com/buster14a/buster/issues/6084)). `wf_ce_vector_cast_cold` refuses the same casts.

`++` and `--` on a vector add or take one in every lane, as gcc does; clang refuses them in C. Lanes of 16 bytes (`__int128`,
`long double`, `__float128`) have no SSE2 instruction: `+`, `-` and unary `-` run the scalar operation lane by lane
(`wf_emit_vec_wide_cold`), and their other operators but `&`, `|`, `^` and `~` are refused.
`src/samples/compiler/values/vector_cast.c` is compared with clang and `extra/vector_incdec.c` with gcc.
What may be a vector, and what may stand beside one, is in [the language guide](wavefront-language.md#gnu-c-vectors-vector_size-and-what-a-vector-can-be-an-operand-of-5573).

A list whose first value is a vector gives a vector object all of it, as in clang: `(v4){ x }` is `x`, and more values are
dropped (`wf_init_is_vector_expr_cold`, `values/vector_init.c`). gcc refuses such a list. A vector or a struct for a scalar in any list is
an error.

## Switch dispatch: jump tables (#5744)

`wf_emit_switch_dispatch_cold` (`compiler/lower.c`) emits a `switch` with at least 48 cases whose values span at
most 10 times the values its cases cover (a `case a ... b` range covers its span), and at most 4,096 values, as a bounds
check and a jump through a table of 32-bit entries in `.text` right after the `jmp *%rax`. Every other switch keeps the
linear `cmp`/`je` chain. Each entry is a raw 4-byte mop flagged as a branch, so the tile's label resolution writes it
as the case label minus the entry's own end: no relocation, no `.rodata`. The dispatch is `sub $lo` (`movabs` through
`r11` when a 64-bit `lo` needs it), `cmp $(n-1)`, `ja default`, `lea table+4(%rip),%r11`, `lea (%r11,%rax,4),%r11`,
`movslq -4(%r11),%rax`, `add %r11,%rax`, `jmp *%rax`. A value two cases hold goes to the first, as in the chain. The
value fixture `switch_table.c` covers each edge of the rule and every selector width. The census reads each entry as
an edge to its label, as it read the chain's `je`.

The 48-case floor is measured on the 9700X
([record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/switch-jump-tables-2026-12-21)):
with the issue's floor of 4, speedtest1 gained as much but radbin lost 1.5% of its cycles to 12% more mispredicts, in
the loops after RAD's ~40-value DWARF form switch. The likely reason: a chain's taken `je` tells the branch history
which value matched, the table's one `jmp` only which label, and that switch's values share labels.

## Inline assembly templates (#5574)

`wf_lower_inline_asm_cold` emits the closed set of musl and compiler templates it recognizes (the empty one
(below), `pause`/`hlt`/`mfence`/`syscall`, atomics, bit scans, SSE conversions, x87
`fabs`/`fsqrt`/`frndint`/`fprem`/`fprem1`/`fistpll` and CRTJMP). Any other statement template stops the compile with `'<template>' unsupported inline
assembly`, naming the template, and a file-scope `__asm__` (or GNU `asm`) does the same through
`wf_fail_file_scope_asm_cold`; neither writes an object.

Each template is matched whole (after collapsing whitespace), never by prefix or substring, and only with the
operand count, constraint strings and operand types its bytes were written for (`wf_asm_shape_cold`,
`wf_asm_op_class_cold`): the atomics take 32- or 64-bit integers or pointers of one size, `lock ; incl`/`decl`
32-bit and `incq`/`decq` 64-bit, `bsr` and `mov %%fs:0` 64-bit, the SSE forms floats or doubles as their mnemonic
says. `syscall` takes at most one `"=a"` output and the inputs `"a"`, `"D"`, `"S"`, `"d"`, then `"r"` register
variables bound to `r10`, `r8` and `r9` in that order. `cpuid` takes `"=a"` or `"+a"`, `"=b"` (or `"=r"` in clang's
`<cpuid.h>` template, which swaps `rbx` through it), `"=c"` or `"+c"` and `"=d"`, with the leaf as an `"a"` or `"0"`
input unless eax is in-out and an optional subleaf as `"c"` or `"2"`. A statement of more than 16 operands is
refused, and so are `asm goto` and a statement whose operand lists don't parse. Until this matching, musl's
`a_store` (`mov %1, %0 ; lock ; orl $0,(%%rsp)`) contained `lock ; or` and was compiled as an atomic OR, so every store that clears or overwrites bits kept the old ones: `pthread_spin_unlock`
left the lock held, as did the lock releases in `pthread_barrier_wait`, `pthread_cond_timedwait` and
`pthread_create`'s thread list (ordinary mutex unlock uses `a_swap` and was unaffected); 15 of musl's units changed,
every other object is byte-identical. The musl gate's run set now also runs musl's normal-mutex and spin-lock fast
paths (lock, trylock while held, unlock, reacquire) against clang's objects, which main's lowering fails. `src/samples/compiler/values/gnu_asm.c` and `asm_atomics.c` check musl's atomics, and the first
both `cpuid` forms against clang, and the `values` suite refuses bswap, `xchgl`, `addl`, both file-scope
spellings and near misses of musl's forms (`xaddl`, other `cmpxchg` operands, a `char` `cmpxchg`, `incl` on a
`long`, a 16-bit `bsf`, a `syscall` `"r"` input that is no register variable, a three-output `cpuid`, `pause` with
an operand).

**The empty template** (#5856) has no instruction, so its statement does what its operands ask for
(`wf_lower_empty_asm_cold`): it evaluates the outputs' objects, then the inputs, each once and in the order written,
and then stores the tied values, so crossed ties read every input first. A `"+"` operand is tied to itself, a memory
operand stays in place with its address evaluated, and clobbers do nothing more at `-O0`. A plain
variable in a register of its own, or a local that isn't `volatile`, and a constant need no code when they aren't
tied, so musl's barriers keep their bytes; a file-scope or static variable in a register operand is read, since its
name doesn't record `volatile` (#5862).

- **Constraints:** `r`, `q`, `Q`, `R`; `a`, `b`, `c`, `d`, `S`, `D`; `x`, `v`; `t`; `m`, `o`; `i`, `n` (inputs);
  `g`, `X`; any mix of them, `&`, and alternatives (`"+r,m"`) on operands that aren't tied. An input is tied by the
  output's number or `[name]`, or by naming the same single register (`"=a"(x) : "a"(y)`).
- **Tied values:** an integer or pointer is truncated or **zero-extended** to its output's width whatever its sign, as
  gcc and clang do at `-O0` (gcc leaves the upper bits of a narrow *rvalue* unspecified; the engine follows clang). A
  `_Bool` output takes the low byte. A floating, `__int128`, struct, union or vector value needs an output of its own
  type (`__int128` also truncates to an integer). A bit-field output keeps its width's low bits.
- **An output with no tied input** has an unspecified value in C: its object is evaluated and keeps its old value.
- **Refused:** the forms where gcc and clang differ or one refuses (a floating value tied to another type, a
  `__int128` output of a narrower input, a signed bit-field or a register variable as a tied input, `"=m"` tied to
  another object, alternatives with a tie), an output that reads a register (`"=a"(x)` alone, `"=r"` of a register
  variable), a value its constraint can't hold, and every other constraint letter. A register variable is known by the
  local's assembler name, which is in the undo entry of its binding (`wf_local_asm_reg_cold`): it ends with the scope,
  and what shadows the variable has none ([#5903](https://github.com/buster14a/buster/issues/5903)).

**A register variable at file scope**, `register unsigned long sp __asm__("rsp");`, is refused by name
(`wf_parse_object_label_cold`, [#5901](https://github.com/buster14a/buster/issues/5901)): no code here reads the register. A label
without `register` names the object's symbol, and a local's label never names a file-scope one's.

`src/samples/compiler/values/syscalls.c` ([#6094](https://github.com/buster14a/buster/issues/6094)) makes system calls with zero
to six arguments and reads the thread pointer.

`src/samples/compiler/values/empty_asm.c` is a matrix of constraint, type and storage class with the multi-operand
forms,
bit-fields, `volatile` reads counted by page faults, Linux's `OPTIMIZER_HIDE_VAR` and `RELOC_HIDE` and benchmark barriers. It prints the same with clang and
`gcc -O0`; the `values` suite compares it with clang and checks the refusals.

## Aggregate zeroing through xmm15, copies through r11 (#5287)

Zeroing of 16 to 504 bytes (`wf_emit_zero_slot_cold`) is `xorps xmm15, xmm15` and one SSE2 `movups` store per 16
bytes, the last ending at the slot's end; 512 bytes and more keep `rep stosq`. `movups` is baseline x86-64 (no ISA
flag); `xmm15` is caller-saved and the engine's floating-point code uses `xmm0`..`xmm7` only. The store is
`WF_MOP_MOVUPS_STORE` in the encoder's `0F_DS` format (`REX 0F 11 ModRM disp`, with its disp8 and disp0 narrowing and
the SIB fallback). Copies of 9 to 64 bytes (`wf_emit_rep_movsb_cold`) are 8-byte moves through `r11`, a 4-byte
remainder moved alone and any other as an 8-byte move ending at the size; an `[rsp+disp]` operand (stack arguments)
is raw bytes. A copy whose destination starts inside its source on the same base, or with an overlapping remainder
ends inside it, and copies past 64 bytes keep `rep movsb`.

Copies stay out of `xmm15`: the engine writes most aggregates field by field with 8-byte stores, and on Zen 5 a
16-byte load spanning two of them doesn't forward. `radbin --rdi raddbg` (one thread, radbin built by the engine) ran
16.4% slower with `movups` copies of 16 to 64 bytes, with `ls_bad_status2.stli_other` up from 53 M to 137 M; with these
8-byte copies and `movups` zeroing it ran 3.8% to 4.9% faster than before (9700X, buster-performance
`wavefront-5287-zero-copy-2026-12-21`).
