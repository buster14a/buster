# Wavefront value fixtures: expressions, calls and code

Fixtures of `src/samples/compiler/values/`, which the `self` gate runs: each unit is built by `buster-cc`
and by clang, linked with the same clang-built harness, and must print clang's values. The others are under
[text and preprocessing](wavefront-fixtures-text.md) and [types, constants and initializers](wavefront-fixtures-values.md).
Part of [the wavefront guide](wavefront.md).

```sh
./build/wf_gates --fixture values build/buster-cc clang
```

- `i128_array.c` ([#5575](https://github.com/buster14a/buster/issues/5575)): one-dimensional signed and unsigned
  `__int128` array subscripts have 16-byte width and match `__int128`/`unsigned __int128` in `_Generic` for
  file-scope and local arrays; values with nonzero high 64 bits round-trip through array stores and loads with both
  64-bit halves preserved, without floating-point conversion. This pins `wf_make_array_type_cold`'s element
  encoding independently of the variadic calls below; verified against clang at every tile target from 16 to 80
  and under ASan+UBSan in `san`.
- `variadic_long_double_callee.c`, `variadic_long_double_caller.c` ([#5575](https://github.com/buster14a/buster/issues/5575)):
  the two sides of variadic calls with `long double` fixed parameters and trailing `long double` arguments.
  The caller passes integers, `float`, `double`, `__int128` and `long double` to fixed `long double` parameters
  and long doubles through `...` (literals, arithmetic, casts, members and `__int128` conversions), including
  a ten-parameter fixed signature, mixed int/double/long-double varargs, `va_copy`, and calls through function
  pointers. The callee reads the converted named parameters and the trailing long doubles through `va_arg`.
  `wf_make_array_type_cold` now encodes a one-dimensional `__int128` array's element type like a pointer to
  `__int128` (`FLOAT` with pointee size class 0), so subscripting yields `__int128` rather than a 64-bit scalar
  and its conversion to `long double` uses the 128-bit helper. Each file is built by wavefront, clang `-O0`/`-O2`
  and gcc `-O0`/`-O2`, and all 25 pairings, linked with clang's `variadic_long_double_main.c`, must print what
  clang `-O0` with clang `-O0` prints; both files are checked at every tile target from 16 to 80 and compiled
  under ASan+UBSan in `san`.
- `return_bounds.c` ([#6257](https://github.com/buster14a/buster/issues/6257)): structures, unions and vectors of 1 to 16
  bytes that are returned in `rax`, or in `rax` and `rdx`, alone or after a `double` or a hole. `wf_emit_return_eightbyte_cold`
  loads each byte of the object once and no other: 1, 2, 4 and 8 in one load, 3, 5, 6 and 7 in two or three that don't overlap.
  An `_Atomic` object is as large as the power of two at or above its value, and up to 8 bytes are one load. The harness puts
  each value at the start and at the end of a page between two `PROT_NONE` ones and returns it through a pointer, an element, a
  member, `?:`, past a `cleanup` variable (which `buster-opt` leaves to this lowering), from a local, from a parameter in
  memory, out of an expanded body with seven operands waiting in registers, and from `const`, `volatile` and `_Atomic` objects.
  Values can't show a byte that is read twice or an object read in parts, so `wf_vl_returned_bytes` counts them in the object code.
- `aligned_args_callee.c`, `aligned_args_caller.c` ([#6029](https://github.com/buster14a/buster/issues/6029)):
  the two sides of calls with arguments aligned to 32, 64 and 4,096 bytes, by `_Alignas`, `aligned`, a nested member,
  a union and a 32-byte vector: named and variadic, after arguments that leave a gap, more than 255 eightbytes into the
  area, with calls among the arguments, and in callees whose own locals need more, less or as much. Every callee prints
  its parameters' misalignment. `aligned_args_main.c` calls at eight stack depths 16 bytes apart. The fixture is paired,
  checked at every tile target and compiled in `san` as `variadic_long_double`'s is. Every pairing names
  `-march=x86-64`: a gcc whose default target has AVX passes the vector in a register. No call is in a function with a
  variable length array: clang `-O0` itself doesn't align the area there, though gcc does.
- `double_vector_callee.c`, `double_vector_caller.c` ([#6048](https://github.com/buster14a/buster/issues/6048)): the two
  sides of calls with a vector of one `double`, which clang and gcc pass in memory, unlike the other vectors of 8 bytes:
  named, variadic, through a pointer, after the integer registers, with an over-aligned typedef (which doesn't move it), and
  as a member of structures, a union and arrays, which also return in memory. It is paired as `variadic_long_double` is, and
  again without gcc under `-DDV_BARE_RETURN`: the vector itself returns in `xmm0` for clang and wavefront and in memory for
  gcc. Checked at every tile target and compiled in `san`.
- `aligned_results_callee.c`, `aligned_results_caller.c` ([#6043](https://github.com/buster14a/buster/issues/6043)):
  the two sides of calls that return such types in memory: stored, read by member, subscript and address, as arguments,
  in conditionals, statement expressions and initializers, beside live values, and through pointers, in variadic and
  realigned functions and beside 112 bytes of stack arguments. Each callee adds the misalignment of the object it returns
  to a counter that the caller prints last, unless gcc built it: gcc `-O2` itself puts some of these temporaries at a
  multiple of 16 only. Calls that return a 32-byte vector stay in the caller's file: clang uses two registers for it, gcc
  and wavefront memory. The fixture is paired, checked at every tile target and compiled in `san` as `aligned_args` is.
- `aligned_compound.c` ([#6056](https://github.com/buster14a/buster/issues/6056)): over-aligned compound literals (32–4096 bytes) across forms and contexts.
- `builtins.c` ([#5565](https://github.com/buster14a/buster/issues/5565)): every supported ordinary builtin (`expect`,
  `clz`/`ctz` and 64-bit forms, `popcount` forms, `bswap16`/`32`/`64`, `rotateleft`/`rotateright`, `floor`/`ceil`,
  `inf`/`huge_val`/`inff`/`nanf`, `offsetof`, `va_list` and the `va_*` family, the supported `__atomic_*` and
  `__sync_synchronize`, `trap`/`unreachable`/`assume`/`prefetch`, and `__typeof__`) compiles and matches clang.
  Ordinary `<math.h>` `signbit` (which expands through `__builtin_signbitf`/`__builtin_signbit`/`__builtin_signbitl`)
  and those three direct builtins also accept every valid real floating argument type (including float/double/long
  double conversions), signed zero, subnormals, infinities and NaNs, evaluate the argument once, and fold static
  initializers to clang's exact 0/1 values. The `values` suite also checks that undeclared unknown `__builtin_*` names are
  refused with a diagnostic naming the builtin and leave no object, in calls, initializers, `sizeof` and value uses,
  while dormant macro bodies, skipped groups and declared functions keep compiling.
- `overflow.c` ([#5638](https://github.com/buster14a/buster/issues/5638)): the three overflow builtins for 36 pairs of integer
  types and eight types of the result, with 32 edge values for each operand, as a value, deep in an expression and as a condition, and with
  bit-fields and `_Bool`. Each argument is evaluated once. The stores to a `volatile` object are counted, by faults on a protected page:
  clang makes all six, gcc `-O2` two.
- `builtin_args.c` ([#5862](https://github.com/buster14a/buster/issues/5862)): `va_end` evaluates its argument and
  `__builtin_expect` its second one, once each, `volatile` reads included. An argument proven free of side effects
  emits no code (`wf_arg_needs_eval_cold`). An object with static storage, a parameter, a dereference, a
  subscript and a member access are always evaluated, since the engine does not record whether they are `volatile`.
  `__builtin_nondeterministic_value` takes only its argument's type and evaluates nothing
  ([#6088](https://github.com/buster14a/buster/issues/6088)): the argument is lowered for its errors and its type, and
  then its code is taken back, so the object doesn't refer to what only the argument names.
  Lists that are parameters, `const`, a typedef's, an array's element and copies of each other give their arguments
  ([#5637](https://github.com/buster14a/buster/issues/5637)).
- `volatile_unused.c` ([#6230](https://github.com/buster14a/buster/issues/6230)): 134 functions with `volatile` and
  `_Atomic` objects whose value nobody uses, in every kind of statement, `for` part, comma operand and cast to `void`, beside
  assignments, calls, `&` and `sizeof`, which read nothing. The objects are on pages that `volatile_unused_main.c` closes: each
  access faults, is noted, and runs with the pages open for that one instruction. So it prints every access in order, and a
  read that is missing, extra or out of order shows. A wide object's instructions count once. Checked at every tile target.
  The `cutoff_*` and `beside_*` functions are for `wf_leaves_no_read`, which decides most cases from at most 64 tokens: both
  sides of that limit, and a volatile object beside an assignment, a call, `?:`, brackets or a block that looks like one.
- `builtin_types.c` ([#6341](https://github.com/buster14a/buster/issues/6341),
  [#6083](https://github.com/buster14a/buster/issues/6083)): the type of each builtin where nothing evaluates it, in `sizeof`,
  `_Generic`, `__typeof__` and `__auto_type`, and shuffles to 63, 64 and 128 lanes, `_mm512_unpacklo_epi8`'s among them.
- `library_builtins.c` ([#6555](https://github.com/buster14a/buster/issues/6555)): the library's functions under their builtins' names,
  their results' types and arguments that convert, without a header; functions that end in `__builtin_abort`, and variables with the functions' names.
- `builtin_convert.c` ([#5996](https://github.com/buster14a/buster/issues/5996)): each scalar builtin with an operand of each
  arithmetic type, `_Complex` ones and bit-fields too, as a value, from volatile memory and deep in an expression. A builtin
  converts it to its parameter's type, and `__builtin_expect` is a `long`.
- `two_phase.c`: two-phase tile lowering (`bdepth==0` `FILE_SCOPE` sweep then continuous `FUNC_BODY`
  sweep), C17 ordering flush guards (`#pragma pack`, forward struct completion, K&R prototypes, globals
  and weak functions), lazy `static inline` deferral (unused, direct, transitive, address-taken and
  recursive), minimal-width bitfield global stores, and 2D flat small-struct array initializers,
  verified at every tile target from 16 to 80.
- `unity.c` includes `unity_a.c`, `unity_b.c` and `unity_c.c`, which makes it a unity unit. Its static
  functions are named directly, through a chain, by a table of function pointers, by address, before their
  definition and by each other; they take records, floating types and a variadic tail, keep a static local,
  exercise `INT64`/`FLOAT`/`STR`/`CHAR` payloads and 61/64-token tail boundaries in the unified packed
  deferred store (#5487), one lays out its own record under `#pragma pack`, and old-style definitions
  convert their promoted `float` parameters (#5882). The functions nothing names
  call a function that has no definition, so the link fails if one is emitted. Two more are marked `used`,
  on the definition and on a separate declaration, and the `values` suite looks for both in the object where `nm` is
  installed. Verified at every tile target from 16 to 80.
- `lazy_member.c`, `memb_sat.c`, `unity_grow.c` ([#5487](https://github.com/buster14a/buster/issues/5487)): lazy
  per-struct `eng->members` indexing (`BUSTER_WF_STRUCT_MEMBERS_INDEXED`, `BUSTER_WF_MEMB_SMALL_LIMIT = 4`).
  `wf_member_insert` appends to `eng->struct_fields` and pre-warms `member_l1` (`64 KiB`) while deferring
  `512 KiB` `eng->members` hash probing until a `member_l1` miss on a complete struct with more than 4 fields
  (`wf_member_lookup_unindexed_cold`, scanning `<= 4`-field structs inline and setting
  `BUSTER_WF_STRUCT_MEMBERS_INDEXED` only after every field fits within 128 probes; any indexed miss or
  saturation falls back to `eng->struct_fields` via `wf_member_list_lookup_cold`). `lazy_member.c` exercises
  `<= 4` and `> 4` field structs across two waves of 4,992 filler struct fields forcing `member_l1` eviction,
  designated initializers (`wf_member_lookup_l2_fi`), anonymous struct/union flattening, and
  `__attribute__((packed))` with bit-fields. It also chains `.` and `->` through a stack object and a
  stored pointer, then checks narrow promotions, a wide sum with an `int` literal and pointer equality.
  The fixture runs against Clang at every tile target from 16 to 80.
  `memb_sat.c` saturates the 32,768-slot `eng->members` table with 42,000 struct fields (600 × 70) and checks
  offsets after `member_l1` eviction across pre-, boundary-, and post-saturation structs; `unity_grow.c` grows
  the packed deferred inline store across `wf_grow_inl_cold` (initial batch caps 4,096 dwords / 256 defs) and
  verifies batch == single-TU object parity and sanitizer cleanliness under ASan+UBSan+LSan and MSan.
- `unwind.c` ([#5615](https://github.com/buster14a/buster/issues/5615)) with the C++ harness `unwind_main.cpp`:
  ordinary C frames carry `.eh_frame` CIEs/FDEs, so `throw` from a callback unwinds through the issue's
  middle/deep pair, a function saving all five callee-saved registers, a static function, a weak alias, a
  variadic frame and a hidden memory-return aggregate; `backtrace()` from a callback walks at least 8 frames
  through `deep`; this is call-site unwinding from a callback, not asynchronous unwinding. `readelf
  --debug-dump=frames` must parse every wavefront FDE without warnings.
- `brace_depth.c` ([#5418](https://github.com/buster14a/buster/issues/5418)): compound statements nested 253
  deep inside function bodies, with and without a local a level, and unbraced `if`/`while`/`for` bodies at 252.
  `WfTile.brace_depth` is a byte, and the control stack keeps 255 as the target depth of an unbraced body, so a
  `{` at depth 255 read as that body (the program hung) and 256 wrapped to 0 (crashes, wrong code). The
  structure scans fold their `{` bytes into an unsigned maximum (one masked `vpmaxub` a 64-token word) and test it
  once a tile; a `{` holding 255 fails the compile with "braces nested 255 or more levels deep" and empties the
  tile so nothing lowers it. A closing delimiter with no matching opener is detected on that token and fails early
  with "unmatched closing '}'" or "unmatched closing ')'" instead of either nesting-limit diagnostic. If both a
  wrapped opener and an unmatched closer occur in one scan, the first fault in token order selects the diagnostic.
  The `values` suite requires the nesting diagnostic at 254 to 257, 300, 511, 512 and 1000 nested statements, where clang
  compiles and runs the unit, the unmatched-closer diagnostics for a lone `}` and `)`, and the first-fault ordering
  with later openers after an unmatched closer. The executed cost is one instruction a full word plus 1, 5 and 8 a
  scan call (11,054 on `sqlite3.c`, 3,145 on `shell.c`, 9,805 on Lua's 34 units).
- `expr_depth.c` ([#5437](https://github.com/buster14a/buster/issues/5437)): conditional operators, GNU `?:`,
  nested `&&` and `||`, assignments and unary operators 63 deep, and casts 15 deep. `wf_eval_expr` packs its
  operator stack depth into 6 bits of `d_osp`; the binary push checked it, but the pushes of `?`, `?:`, `&&`, `||`,
  unary operators and casts did not, and a 16th pending cast was dropped. Past 63 the depth carried into the flags
  and the paren depth above it, and a `?:` chain of 968 terms spun forever. The value stack indexes the scratch
  registers (`wf_sreg`), which had 32 entries, so a `?:` or assignment chain of 33 terms already compiled to the
  wrong registers. Each push now fails the compile with `expression stack capacity exceeded` where the binary push
  does (`BUSTER_WF_EXPR_OSP_LIMIT`), as does a 16th cast, and `wf_sreg` has 128 entries, past the highest index
  that limit allows (71). The `values` suite requires that diagnostic, within 10 seconds, one past each limit and for
  968- and 2000-term `?:` chains, all of which clang compiles.
- `loop_return.c` ([#6715](https://github.com/buster14a/buster/issues/6715)): a `return` that is the last statement of its
  function, in a loop without braces. The loop's step and way back come behind it, not the epilogue, so it needs its jump.
- `stmt_expr_return.c` and `stmt_expr_live.c` ([#6035](https://github.com/buster14a/buster/issues/6035)): a `return` in a
  statement expression, the second with values live around it.
  A `return` at the end of the text being lowered falls into the epilogue without a jump, which is right only for a
  whole body: `fn_return_jumps` makes it jump in a statement expression and in `main`, whose `return 0` follows.
- `vla_scope.c`, `vla_types.c`, `vla_align.c` and `always_inline_scope.c`
  ([#5560](https://github.com/buster14a/buster/issues/5560)): arrays of variable length and variably modified types.
  - **Types.** An array type whose size is not a constant has its own `WfArrayInfo`, whose `elem_count` names the frame
    slot with the array's bytes (`wf_count_varies`). `sizeof` loads the slot, and a subscript, a step or a difference of
    pointers scales by it. The code that computes the slots is emitted where the program reaches the declarator: a
    declaration, a type name in `sizeof`, a cast or `va_arg`, and a function's entry read it with `wf_walk_sizes`.
    Any other reader gets `BUSTER_WF_VLA_UNKNOWN`, and a use that needs such a size fails the compile.
  - **Storage.** `wf_declare_vla_cold` lowers the stack pointer, aligned, and keeps the array's address in a slot, from
    which a name bound as `WF_SYM_VLA` loads it. The scope is an entry of `cleanups` without a function, so everything
    that ends a cleanup variable's scope gives the stack pointer back. A `return` doesn't: the epilogue needs no stack
    pointer.
  - **Parameters.** C17 6.9.1p10 has a definition's sizes computed on entry, side effects included. The list's tokens stay
    in the lazy token store, whose offset the function's flags carry (`BUSTER_WF_FN_VM_LIST_SHIFT`), and
    `wf_enter_vm_params_cold` reads them again with the parameters bound.
  - **C17** has every form, so `__STDC_NO_VLA__` (6.10.8.3) is not defined; the fixture fails to compile if it is. A
    `goto` or a `switch` that jumps into the scope of a variably modified declaration (6.8.6.1p1, 6.8.4.2p2) is
    diagnosed at the declaration (`wf_check_jumps_into_cold`).
  - **Jump scopes** ([#6582](https://github.com/buster14a/buster/issues/6582)). Both readers build the facts in
    `lower_jumps.c` on demand for the complete function body. A single mask scan finds possible origins. When a
    scope query needs labels, one grammar walk puts them in token order. A range tree combines each target's
    first and last origins. For the labels after a declaration and before
    its closing brace (or the end of its entire `for`), either extreme outside the scope proves an illegal entry.
    A separate suffix records the next case or default, skipping inner switches and excluding generic associations.
    A jump out keeps the prefix of open scopes containing the destination. A single stack restore releases the
    arrays being left, in place among cleanup calls. `vs_siblings` checks this among sibling blocks at equal depth.
    In B1 a label can bypass earlier declarations. Each binding records how many already checked bindings a
    later label can skip. On leaving a statement expression only the last enclosing initializer can still finish
    and need checking again (`after_expression` in `opt/exec/verified.c`).
    `buster-wf --test` counts the work on unused labels, repeated targets, distinct targets and initializer lists.
  - **Refused** are GNU C's and C23's uses: an array of variable length with `cleanup` or an initializer, a computed `goto`
    that may leave its scope; and more than 512 in scope at once, cleanup variables included.
  - `buster-opt` lowers an array with one extent whose address, size and type nothing asks for, where nothing declares it
    again before the function returns, as a loop would, for its stack space goes back only then (`wf_b1_lowers_vla`). Any
    other function with a variably modified type takes `-O0`'s code.
  - An `always_inline` body's scopes are above `cleanup_base`, so that its blocks don't end its caller's: they ran the
    caller's cleanup functions early.
  - The caller's tags stay too ([#6199](https://github.com/buster14a/buster/issues/6199)). A block's end drops the tags of the deeper
    blocks, and a body's depths start at 1 again, so `wf_ai_hide_caller` puts an entry at depth 0 above the caller's, where this
    stops. Without it a `while` in the body dropped a tag of the caller's inner block, and the caller then read another
    `struct`'s member. The control stack is the only other state with a depth in it, and `wf_ai_statements` keeps it.
- `edge_borrow.c` ([#6100](https://github.com/buster14a/buster/issues/6100)): loops with sixteen doubles and a vector, an
  `__int128` or a `long double` alive. Moves between spill slots on the back edge borrow a vector register, and
  `wf_b2_borrowed_width` saves all 16 bytes of it, whatever moves. It was saved at the width of the value that moves.
- `declared_scope.c` ([#5601](https://github.com/buster14a/buster/issues/5601)): variables that only their declaration
  defines, which are one value in every block (`wf_opt_ssa_var_is_value`), but not where a `case` or a `goto` label
  enters their scope behind it. The program reads those only when they have a value, which the compiler can't see.
- `homes_start.c` ([#5601](https://github.com/buster14a/buster/issues/5601)): loops over more variables than there are
  registers, which one block writes together: pairs from one constant, copies, and addresses of local arrays. The register
  that brings a constant to a home's spill slot must not be one that another home of the same block has just got. Also a
  `switch` on a constant, which finds no register free and has no spill slot either.
- `case_conditional.c` ([#6079](https://github.com/buster14a/buster/issues/6079)): case labels with a `?:` in them. The
  value's reader decides where the label's `:` is, in both compilers: `wf_eval_const_expr_named_cold` takes a `:` only
  for an open `?`. It also reads GNU C's `c ?: b`.
- `dead_code.c` ([#6319](https://github.com/buster14a/buster/issues/6319)): code that can't run, before and between code
  that uses the same strings, constants, `__func__`, static and thread-local objects and tables. Both take their places in the
  object when they are first read, so what the first one put there must not be missed when it is taken back. Also values
  waiting around such code, labels in it whose addresses a table has, and regions longer than the buffer of micro-ops.
  `dc_twins_*` count where a `?:` whose condition is known has another type, value or pointer step than the same one with a
  variable condition, for pairs of arithmetic and of pointer types in both orders: the two have a rule for the type each.
- `stmt_expr_goto.c` ([#6051](https://github.com/buster14a/buster/issues/6051)): a `goto` out of a statement expression
  with values live around it. Those are pushed, by the statement expression or by a call or compound literal that it is
  an operand of; `push_bytes` counts them, each statement expression being lowered has its extent and its count in a
  `WfStmtExprScope`, and the jump first pops down to the count at its label (`wf_goto_pop_cold`), a `return` to zero. A
  computed `goto` is refused when its function's labels are under different counts, which `buster-opt` compiles.
  `wf_next_label_cold` finds the labels, for this and for the cleanups that a `goto` runs. `stmt_expr_jump.c`
  ([#6253](https://github.com/buster14a/buster/issues/6253)) breaks and continues out of statement expressions across
  loops, switches, cleanups and variable-length arrays, keeping outer frames behind a sentinel and popping to the
  target frame's pushed depth after any VLA release.
- `stmt_expr_value.c` ([#6020](https://github.com/buster14a/buster/issues/6020)): a statement expression's value when
  its last statement holds a compound literal. `wf_stmt_end_cold` walks the block forward, for the lowering and for
  the typer: a `}` ends a statement only when its `{` opens a compound statement, which after a `)` takes an `if`,
  `while`, `for` or `switch`. It needs no type names, so a typedef declared in the block doesn't matter.
  `wf_stmt_kind_cold` then says, for both, whether the last statement has a value. The fixture asks for the types of
  such expressions as well as their values.
- `always_inline.c` (#5830): calls of `always_inline` functions with parameters and results of every type kind,
  alone, right of a live value or as an argument; names shared by caller and body; arguments the body modifies or
  takes the address of; bodies that stay calls; and variadic, realigning or 20-parameter callers. The suite checks that
  expanded functions leave no copy in the object. `always_inline_needed.c` uses C17 inline definitions with no external
  copy, `always_inline_c99.c` adds loops, early returns and pragmas, and `always_inline_paren.c` (#6151) calls them via `(f)(x)`,
  `(*f)(x)` and `(&f)(x)`: they link only if every call expands.
- `assign_operand.c` ([#5751](https://github.com/buster14a/buster/issues/5751)): an assignment, compound assignment,
  `++` or `--` as an operand, `1 + (d += 2)`. When the target's address is in the result's register, the value is made
  in `r11`, so code that runs until the store keeps out of `r11`: a conversion from or to `float` or `double`, the 1.0
  of a step and the load of a bit-field write no general register but their destination, and the conversions of an
  `__int128` save what they use. `r11` is no place to wait: a left operand in it moves to its slot's register before
  the right one is evaluated (`BUSTER_WF_PUSH_MOVE_REGS`). `deep_operand.c` has more operands waiting.
- `comma_inside.c`: commas and colons in braces and brackets end no association of a `_Generic` and no argument.
  `wf_find_outside` skips every kind of group, and what splits by the depths of the tile, which count parentheses and
  braces, uses it where a bracket stands between. `_Generic(x, int: (T){ 1, 2 }, default: 0)` once selected `(T){ 1`.
- `init_again.c` ([#6323](https://github.com/buster14a/buster/issues/6323)): declarations and compound literals that a
  `goto` runs again in their block, whose values read the object's last value. Where a value names something and a `goto`
  behind the list goes back over it (`wf_jump_back_cold`), the list makes its object in another place and copies it.
  The ordinary path can zero the omitted elements first. For [#6585](https://github.com/buster14a/buster/issues/6585),
  both readers track the last direct jump to a label already placed and the last computed jump. Only a crossing
  requires looking for a name in the list. Both readers stop at its closing brace. The jump work test puts 512
  lists in one declaration with a back edge and checks that only the last, which names an object, needs a copy.
  The fixture checks a label placed after an earlier query and a compound
  literal read through an alias on computed re-entry. The self gate compares both drivers' objects on either side of
  the old 65,536-token cutoff, with and without a real back edge. A statement expression keeps its own
  record of placed labels through its final operand. In `opt/exec/jump_lists.c` the self gate checks that
  an outer jump needs no second array slot and that jumps within the expression preserve the old value.
- `value_type.c` ([#5853](https://github.com/buster14a/buster/issues/5853)): who uses the value of an operation gets it in
  the operation's type, already converted. An assignment to a `char` or `short` in memory, in 28 contexts and at seven
  places: the hot store in `wf_eval_expr` leaves the right operand as the value where the assignment ends its expression,
  which only a statement may see ([#5741](https://github.com/buster14a/buster/issues/5741)). A statement's walk has the
  flags `BUSTER_WF_EXPR_UNUSED` and nothing else, and every other caller's are different. `+`, `-` and `~` of a `_Bool`
  or of a narrow atomic object are an `int` ([#5839](https://github.com/buster14a/buster/issues/5839)).
- `compound_wide.c` ([#6060](https://github.com/buster14a/buster/issues/6060)): `a op= b` with `b` wider than `a`. The
  operation has the common type of both (C17 6.5.16.2p3), but its result's low bits are all an integer object keeps, and
  `+`, `-`, `*`, `&`, `|` and `^` take those from the operands' low bits, so they stay at the object's width. `/=` and `%=`
  don't: by an `__int128` they are done in 128 bits (`wf_cassign_needs_i128`). A `_Bool` object keeps whether the whole
  result is nonzero, so its operation is as wide as `b`.
- `deep_operand.c` ([#5852](https://github.com/buster14a/buster/issues/5852)): the same operands, and shifts, divisions,
  subscripts, structs, vectors and `__int128` values, with 0 to 12 others waiting to their left. The rule: a register that
  holds a live operand, or the address of a pending assignment target, is written only by its owner, and no value waits in
  `r11`. The value stack's slots from 5 on have `rdx`, `rcx` and `rax`, which shifts, divisions and conversions write, so
  there everything waits in the frame: values by `wf_spill_vtop_cold`, the address of an assignment's target or of a
  struct operand as a `BUSTER_WF_VAL_ADDR_WAITS` value, which only cold code reads. An operator down there runs in
  `rsi` and `rdi`, saved around it (`wf_expr_deep_binop_cold`), as it would at slot 3; `wf_eval_expr` has no code for this.
- `elvis_wide.c` ([#6111](https://github.com/buster14a/buster/issues/6111)): GNU `a ?: b` with an `__int128`,
  `long double`, `__float128` or complex `a`, whose result is an address. `wf_lower_cond_gnu_cold` reads `a` once into a
  slot, tests that copy and gives its address to the join of `c ? a : b`.
- `ternary_wide.c` ([#6181](https://github.com/buster14a/buster/issues/6181)): `c ? a : b` with an `__int128` arm and
  another arithmetic arm. Both arms take their common type (C17 6.5.15p5): with a `float` or `double` arm the result
  is a floating value in a register, not an address like other results with a 16-byte arm (`wf_tern_reduce_i128_fp_cold`),
  and with an `unsigned __int128` arm it is unsigned. One arm of type void leaves no value
  ([#6499](https://github.com/buster14a/buster/issues/6499)).
- `static_linkage.c` ([#5394](https://github.com/buster14a/buster/issues/5394)): ISO C17 §6.2.2 ¶4–5 internal-linkage
  inheritance (`STB_LOCAL`) from prior file-scope `static` and `static inline` function prototypes onto subsequent
  non-`static`, `extern`, `inline`, K&R, `ret_fnptr`, and `used` declarations/definitions, plus unreferenced
  `static inline` deferral, `gnu_inline` external-linkage preservation, file-scope `static`+`extern` object
  initializers, and multi-TU link, warm-engine and header-replay isolation (`static_linkage_hdr.h`).
  Verified against clang values and `nm` bindings, at every tile target from 16 to 80, and under ASan+UBSan in `san`.
- `inline_linkage_a.c`, `inline_linkage_b.c`, `inline_linkage_c.c`, `inline_linkage_d.c` and `inline_linkage_main.c`
  with `inline_linkage.h` ([#5605](https://github.com/buster14a/buster/issues/5605)): ordinary C99 §6.7.4p7
  multi-TU linkage. A pure `inline` definition emits no external definition and its calls, address-taken uses and
  symbols stay undefined global references resolved by another unit; `extern inline`, a plain file-scope
  declaration and an inline definition after either provide the external definition. A `WfBind` bit records that a
  file-scope external declaration was not `inline` without `extern`; pure C99 inline definitions are kept in
  `WfDeferredInline` with `BUSTER_WF_INL_C99_ONLY` and skipped unless that bit is set, while GNU inline keeps its
  mode. The `values` suite compares values and `nm` bindings with clang, cold/batch/reverse-order/`--no-demand` objects,
  `--wf-opt -O2` cold and batch objects and symbols, cross-linked callers and providers, every tile target from 16
  to 80, and that linking without an external definition fails like clang. Verified under ASan+UBSan in `san`.
- `always_linkage_a.c`, `always_linkage_b.c` and `always_linkage_main.c` with `always_linkage.h`
  ([#6080](https://github.com/buster14a/buster/issues/6080)): the same for `always_inline` C17 inline definitions, over two
  units whose bodies differ. A direct call has its own unit's body and needs no external definition, an address is the
  external definition's, and a later `extern` declaration makes one. Objects of clang, `buster-cc` and
  `buster-opt -O2` are linked in all nine pairings, their symbols are compared, and every tile target gives the same.
- `call_conversion.c` ([#5586](https://github.com/buster14a/buster/issues/5586)): ordinary calls through function
  pointers convert every argument to the pointed-to function's parameter types, in variables, struct members,
  array elements, callback parameters, typedefs, dereferences and `&` of a function, including variadic,
  struct-returning, `long double` and more-than-six-parameter calls. Function pointer types carry an `arr_info`
  descriptor (`BUSTER_WF_FN_TYPE_MARK`) with their return type and interned `WfFnSig`; declarator parsers register
  the parameter list, `wf_emit_call_full_cold` reads the signature and return type from the descriptor, and
  `wf_ty_deref_ext` resolves the descriptor's return type. Verified against clang and at every tile target from
  16 to 80.
- `fn_typedef.c` ([#5598](https://github.com/buster14a/buster/issues/5598)): a function typedef (`typedef int
  F(int);`) names a function type, the direct function pointer word without its pointer level
  (`wf_ty_is_fn_type`: `STRUCT` and `VOID` with no `ptr_depth`), so `wf_ty_ptr` makes `F*` exactly `int (*)(int)`:
  `*p` on it is a function designator, as for a spelled pointer, in tables, members and `**p`. A parameter `F f`
  is adjusted to the pointer (`wf_ty_adjust_param`); the type's size is 1 and its alignment 4, as clang gives them
  (`wf_sizeof_struct_cold`). `F f;` declares a function
  ([#5740](https://github.com/buster14a/buster/issues/5740)). `__typeof__(f)` and the type name `int(int)` give the same
  type ([#6042](https://github.com/buster14a/buster/issues/6042)). Verified against clang and at every tile target from
  16 to 80.
- `transparent_union.c` ([#6261](https://github.com/buster14a/buster/issues/6261)): arguments for parameters of a transparent
  union, which `bind`, `connect` and `accept` have under `_GNU_SOURCE`: pointers, null, strings, integers and floats, in
  registers and on the stack, through pointers, variadic, and to functions that are inlined. The argument goes where the
  union would. A float for a union that also has an integer passes its bits in a general register, as from gcc; clang
  converts it to the first member, so it gets those unions written out.
- `narrow_call_callee.c`, `narrow_call_caller.c` ([#5557](https://github.com/buster14a/buster/issues/5557),
  [#5669](https://github.com/buster14a/buster/issues/5669)): who converts `_Bool`, `char` and `short` values at a
  call, under C17 6.5.2.2p7 and the SysV x86-64 ABI as clang and gcc implement it.
  - **Arguments, the caller.** It converts the argument to the parameter's type and extends it to 32 bits, by sign
    for a signed type and by zero otherwise; a `_Bool` is 0 or 1 in all 32 bits. clang's optimized callees read
    `edi` whole (`mov %edi,%eax` for `int f(unsigned char c) { return c; }`); gcc's extend again. The same holds in a
    stack slot, through a pointer with a prototype, and for the named parameters of a variadic function. An
    argument without a parameter type (after `...`, or with no prototype) takes the default promotions.
  - **Results, the caller.** A result is valid in `al` or `ax` alone, and a `_Bool` is 0 or 1 in `al`; the rest of
    `eax` is whatever the callee left (`lea 0x11(%rdi),%eax` from clang and gcc at `-O2`). The caller extends it by
    the result's type before any use.
  - **The callee** relies on neither: it reads its parameter's low byte or word on entry and converts at `return`
    (#5556), so its objects also work with a caller that leaves the upper bits alone.
  Every call path converts, and only the calls that need it pay ([#5747](https://github.com/buster14a/buster/issues/5747)).
  A function with a `_Bool`, `char` or `short` result, or a `char` or `short` parameter among the first six, carries
  `BUSTER_WF_FUNC_NARROW_BIT` (bit 55, free when bit 32 is clear: with bit 32 it is the variadic `GP_VAR` mark) and
  the parameters in bits 58..63 (`wf_bind_fn_narrow_mask`). `wf_eval_direct_call_hot` tests that bit with bit 32 and
  otherwise has no conversion code: the call body (`wf_direct_call_body`) and `wf_eval_call_1nl_body` are one
  implementation each, instantiated with a constant `narrow` flag, false in the hot path and true in
  `wf_eval_direct_call_narrow_cold` and `wf_eval_call_1nl_narrow_cold`. There `wf_call_arg_load_narrow_cold` loads
  each such argument converted in one mop where it can: a constant as its converted value, an lvalue of the
  parameter's size by a load with the parameter's extension, a register-held local of the parameter's size and
  signedness by a move (every write to such a local narrows it, and the hot assignment paths refuse those targets),
  any other register value by one `movzx`/`movsx`. Any other lvalue is read at its own width and then converted:
  the lvalue does not say whether it is volatile, and `narrow_width.c` checks that no such argument reads a volatile
  or `_Atomic` object narrower than it is. A narrow result is extended from `al` or `ax` into the destination in place
  of the `mov` (`wf_emit_call_ret_narrow_cold`, in `wf_eval_call_reg_warm` and `wf_emit_call_full_cold` too, which
  convert by the signature). `_Bool` parameters and a narrow parameter passed on the stack still mark the function
  for the full paths. Converting on the hot path for every call cost `sqlite3.c` 0.87 instructions per body token;
  sending every narrow-signature call through the full paths cost about 1% of each gated corpus's compile time. The
  definition's prologue, which narrows such parameters already, is unchanged. Each file is built by wavefront, clang `-O0`/`-O2` and gcc `-O0`/`-O2`, and all 25
  pairings of a callee build with a caller build, linked with clang's `narrow_call_main.c`, must print what clang
  `-O0` with clang `-O0` prints (9 pairings without gcc); the callee file calls back into the caller file, so each
  is on both sides. Both are checked at every tile target from 16 to 80 and compiled under ASan+UBSan in `san`.
  A function first declared at block scope keeps its parameter types (`wf_bind_block_proto_cold` parses the list
  where it stands, so the block's typedefs resolve, and binds it as a file-scope prototype is bound), so its calls
  convert as well; before, the list was skipped and the arguments were promoted as for an unprototyped call.
- `kr_call.c` ([#5614](https://github.com/buster14a/buster/issues/5614)): ordinary calls before old-style (K&R)
  definitions in the same unit apply the default argument promotions and pass double/int/long arguments as their
  declared types. A K&R definition parses its parameter list before flushing queued functions; its parameter ids
  and types now live in `eng->def_param_ids`/`def_param_types`, not the prototype-materialization scratch that a
  flush reuses. Every declared `float` parameter converts its incoming promoted `double` at entry, from an SSE
  register or from the stack past the eighth FP argument. Verified against clang and at every tile target from 16
  to 80. A definition lowered later than it is parsed keeps that conversion
  ([#5882](https://github.com/buster14a/buster/issues/5882)): the optimizing path's captured functions carry
  `kr_float_mask` in `WfOptFnDesc`, a unity unit's deferred `static` functions carry `BUSTER_WF_INL_KR_FLOAT`, and
  the B1 builder types every parameter of an old-style definition at its promoted type (`BUSTER_WF_OPT_FN_OLD_STYLE`:
  `f64` for `float`, `i32` for `char`, `short` and `_Bool`,
  [#5926](https://github.com/buster14a/buster/issues/5926)) and converts it at entry (`wf_opt_b1_test`'s
  `kr_float_params` and `kr_narrow_params`). `wf_gates`'
  `self` gate also builds `kr_call.c`, both `kr_declarator` files and `unity.c` with `buster-opt --wf-opt` at
  `-O0` and `-O2`; every pairing of those objects with clang's must print what clang's objects print.
  `double g();` in a block has the signature that it has at file scope, variadic and without parameters, so its calls
  promote too ([#5637](https://github.com/buster14a/buster/issues/5637)). `buster-cc` used to make such a call by the
  path for integers and pointers, which turned a `float`, `long double`, `_Complex` or `struct` argument into an integer.
- `kr_declarator_callee.c`, `kr_declarator_caller.c` ([#5859](https://github.com/buster14a/buster/issues/5859)):
  old-style definitions whose parameters have full declarators. `wf_parse_kr_params_cold` reads each one with
  `wf_parse_decl_item_cold`, the file-scope declarator reader, asking it for parameter array extents (`[static 2]`,
  `[n]`, `[const 3]`), and adjusts arrays and functions to pointers; before, it read stars and a name alone, so
  `int (*fp)(int)` stayed an `int`. `wf_find_tile_safe_limit_cold` scans the tile masks backwards. If a
  result declarator leads back to an identifier list followed by a declaration, all intervening semicolons stay with
  the definition, even past 1,024 tokens ([#6486](https://github.com/buster14a/buster/issues/6486)). The result can
  be a pointer to an array, even one of pointers to arrays, or a pointer to a function returning a function pointer.
  A malformed declaration in the list fails the compile. Rows: pointers to
  functions (prototyped, unprototyped, variadic) and to arrays, arrays of function pointers, function and array
  parameters and their typedefs, lists of declarators, an order other than the identifier list's, promoted `char`,
  `short` and `float` parameters, and calls past six integer and eight floating arguments, made without a prototype.
  All 25 pairings of a callee build with a caller build (wavefront, clang `-O0`/`-O2`, gcc `-O0`/`-O2`; 9 without
  gcc), linked with clang's `kr_declarator_main.c`, must print what clang `-O0` with clang `-O0` prints. Both files
  are checked at every tile target from 16 to 80 and compiled under ASan+UBSan in `san`. Beside them, six malformed
  lists that clang refuses must fail with their diagnostic and no object, two valid lists must compile, and a list
  of 60 function pointers with nested callbacks must give the same object at targets 100 to 1,500 in steps of ten.
  The suite also compares complete objects for `krd_pick` at 135 and a small factory at 26 and at the default cut
  after padding. The driver's `--test` tries every prefix of five small definitions, including the cut after a
  preceding attributed declaration or typedef.
- `proto_declarator_callee.c`, `proto_declarator_caller.c`
  ([#5880](https://github.com/buster14a/buster/issues/5880), [#5881](https://github.com/buster14a/buster/issues/5881)):
  prototyped definitions whose parameters have full declarators. `wf_parse_fn_params_cold`'s fast path reads a type,
  stars and a name; `wf_parse_fn_param_slow_cold` reads every other parameter with `wf_parse_decl_item_cold` in
  `WF_DECL_MODE_PROTOTYPE_PARAM`, which also takes abstract declarators, and adjusts arrays and functions to
  pointers. Before, it read `(*name` and passed over the rest, so `int (*t[])(int)` and `int (*p)` became pointers to
  functions, and `int g(int)` or `int (k)` lost the parser's place and the definition was missing from the object with
  exit 0. A `(` where the name may stand opens a parameter list when `)`, `...` or a type follows it, a typedef name
  included (`int (T)` takes a `T`, C17 6.7.6.3p11). The same reader serves parameter lists of function pointers,
  members and block-scope prototypes.
  A list that can't be read (no known type, a malformed declarator, an array of functions, a function returning an
  array or a function, a trailing comma, `...` before the end) and anything but a body, `,` or `;` after a function
  declarator fail the compile. So does a list of names alone, `(a, b)`, unless it is a definition's own: the list's reader takes it
  only where its caller sets `may_be_names` ([#5976](https://github.com/buster14a/buster/issues/5976)). A prototype nothing names, and a static inline function nothing calls, keep their
  lists unread, so theirs are not diagnosed.
  The fixture is paired, checked at every tile target and compiled in `san` as `kr_declarator`'s is. Beside it, 23
  lists that clang refuses must fail with their diagnostic and no object, and four valid ones must define `f`.
  Extents that are not constant (`int (*p)[n]`) are read too
  ([#5560](https://github.com/buster14a/buster/issues/5560)).
- `fn_typedef_decl.c` ([#5740](https://github.com/buster14a/buster/issues/5740)): a plain declarator through a
  function typedef (`typedef unsigned char F(int); F f;`, `extern F f;`, `static F g, h;`, `typedef F G; G g;`)
  declares a function with no storage, at file and block scope, with the signature the typedef's function type
  names (#5598's descriptor: return type and parameter types resolved where the typedef was declared, read by
  `wf_fn_typedef_sig_cold`), so a block that shadows a typedef the parameter list names does not change it.
  `wf_lower_tile`'s fast path and the body's statement dispatcher leave `F name` to the slow and cold declaration
  paths, whatever the binding's upper half (#5571's alignment) holds: `wf_lower_global_fn_item_cold` and
  `wf_lower_block_fn_cold` bind each such declarator, as a spelled-out prototype is bound. `F *p` keeps its paths and objects. Covers narrow, floating, `_Bool`, struct, variadic, unprototyped and `(void)` lists, lists with an `F*`
  object after the functions, attributes, `asm` labels, an aligned function typedef, `(*f)(x)`, a block declaration
  hiding a local object, shadowed parameter typedefs, and a typedef'd struct with an `F*` member (still a struct).
  Verified against clang and gcc and at every tile target from 16 to 80.
- `fn_declarators.c` ([#6041](https://github.com/buster14a/buster/issues/6041),
  [#6042](https://github.com/buster14a/buster/issues/6042), [#5960](https://github.com/buster14a/buster/issues/5960)): a
  function inside another declarator, `short (*(*p)(int))[5]`, as an object, member, local, parameter, typedef and type
  name, and a function whose result points to one, `long (*(*f(int))(int))(void) { ... }`. `wf_parse_decl_item_cold` reads all
  of a declarator and then builds the type from the outermost level in. The fixture also declares pointers,
  functions, aliases and parameters through `__typeof__(f)`, and asks `_Generic` for each type with its pointer levels.
  Verified against clang and at every tile target from 16 to 80.
- `one_reader.c` ([#6202](https://github.com/buster14a/buster/issues/6202), T2): declarators in every place, with half of its
  functions in `one_reader_main.c`.
  - **Functions through a typedef** anywhere in a list, at file scope and in blocks (#5784), called, passed and compared.
  - **Sizes in type names,** counted: `__auto_type`, `va_arg` and casts compute them once (#6223), and `__typeof__` evaluates its
    operand as `sizeof` does (#6227).
  - **Sizes in parameters:** only those of a definition's own list are computed, at each entry.
  - **Shapes:** 63 parentheses around names, and attributes with qualifiers behind them.
- `fold_reloc.c` ([#5292](https://github.com/buster14a/buster/issues/5292)): direct PC-relative `.text` -> `.text`
  relocations (`R_X86_64_PLT32` / `R_X86_64_PC32`) targeting `STB_LOCAL` symbols defined in `.text` are resolved
  directly into `eng->text` and compacted out of `.rela.text` in `wf_build_elf` (`wf_fold_local_text_relocs`),
  while `STB_GLOBAL`, `STB_WEAK`, weak aliases (verified with strong overrides in `fold_reloc_main.c`),
  `SHN_UNDEF`, cross-section (`.rodata`/`.data`/`.bss`), and `.rela.data` (`R_X86_64_64`) relocations are
  preserved. The `values` suite checks `readelf -Wr` on `fold_reloc-wf.o` and on an all-static unit emptied to zero
  `.rela.text` entries, and verifies tile invariance from 16 to 80; the `san` gate compiles `fold_reloc.c` under
  ASan+UBSan.
- `callee_save.c` ([#5302](https://github.com/buster14a/buster/issues/5302)): trims unused tail callee-saved
  prologue pushes (`WF_MOP_NOP`) and matching epilogue reloads (`wf_epilog_mops`) down to `eng->fn_next_callee`
  on the unflushed path (`eng->flush_gen == fn_gen`, gated on `fn_mops < BUSTER_WF_PROLOG_TRIM_MAX_MOPS` with
  mid-body flushes at `BUSTER_WF_MOP_MID_FLUSH_AT` for `--tile-target` invariance), and patches the
  prologue's `sub rsp` to the stack that the body used, a multiple of 16 with the saved registers. Longer functions keep
  every push and at least 256 bytes. `callee_save_main.c` checks all five callee-saved register canaries (`rbx`,
  `r12`–`r15`), aligned `movaps` + `snprintf("%f")` calls across `0..5` used registers, small/large frames,
  multi-return, variadic, hidden `sret`, indirect calls, `cmpxchg16b`, `cpuid`, `setjmp`/`longjmp`,
  borderline-mop unflushed functions, and large flushed functions; the `values` suite checks exact prologue push counts
  via `objdump -d` and tile invariance from 16 to 80, and `san` compiles `callee_save.c` under ASan+UBSan.
- `compare_exchange.c` ([#6259](https://github.com/buster14a/buster/issues/6259)): `__atomic_compare_exchange_n` on 1 to 16
  bytes writes `*expected` only when it fails. After a success that memory may be another thread's, which two threads show only
  by luck, so `expected` is also the object itself: the exchange always succeeds, and a store after it undoes it. In
  `buster-opt` the store has a block of its own (`wf_b1_begin_failed`), so operands, arguments and variables read before
  the exchange, and stepped before it (`a++`), are also used behind that block.
- `atomic_128.c` ([#6679](https://github.com/buster14a/buster/issues/6679)): 16-byte (`__int128` and `unsigned __int128`) and
  narrow (1 to 8-byte) GNU `__atomic_*` value builtins (`load_n`, `store_n`, `exchange_n`, `compare_exchange_n`,
  `fetch_{add,sub,or,and,xor}`, `{add,sub}_fetch`) on both drivers against clang, with signed and unsigned types, conversions of
  narrower and floating operands, live registers across calls, results used and unused, and barrier-synchronized four-thread
  contention; `wf_opt_atomic16_calls` verifies the libatomic `*_16` relocations from both drivers, and `atomic_builtin_operands`
  checks that unsupported operand types are refused before an object is written.
- `atomic_builtin_args.c` ([#6676](https://github.com/buster14a/buster/issues/6676), [#6675](https://github.com/buster14a/buster/issues/6675)):
  same-width and cross-width operand conversions (`float`/`double`/`long double` to integer, `unsigned char`/integer/floating/pointer
  to `_Bool` checking raw stored bytes, bitfields, widths 1 to 8 bytes plus 16-byte `compare_exchange_n`, signed and unsigned,
  results used and unused) and exact-once evaluation of memory-order and `weak` arguments (direct/indirect calls, increments,
  commas, statement expressions, `_Atomic` and `volatile` reads, live registers across calls); `wf_opt_atomic_vol_args` checks
  that both drivers retain volatile loads in `memorder` and `weak`.
- `atomic_objects.c` ([#5754](https://github.com/buster14a/buster/issues/5754)): pointers, `__int128`, `long double`, `__float128`,
  complex numbers, structs of 1 to 40 bytes and unions behind `_Atomic`, read, stored, stepped and updated through pointers, members,
  elements, calls, `?:` and commas, and initialized from plain ones. The harness prints every byte of the objects, padding
  included, puts them at the end of a page in front of a closed one, and updates them in four threads. Operands of every kind
  wait over the library's calls (`waiting_*`), and `durations` has objects of each storage duration. Each function's name says which
  instruction or which of libatomic's functions it has to have (`large_loop_*` calls `__atomic_load` and `__atomic_compare_exchange`), and `wf_opt_atomic` reads those from both
  drivers' objects, since a missing lock shows only by luck.
- `atomic_members.c` reads the members of 320 structs through atomic pointers, each when it is new and again when the tables of
  structs and members have grown (#5349). `buster-wf --test` (`wf_test_atomic_members`) checks that they do grow for such a unit, and what a full
  table and a number that no struct has give.
- `atomic_exact.c` has what clang 23 refuses or gets wrong there
  ([the list](wavefront-codegen.md#_atomic-objects-5754)). `extra/atomic_exact_main.c` prints C17's results, which `wf_opt_atomic` has as text.
- `returns_twice.c` ([#6090](https://github.com/buster14a/buster/issues/6090)): values that only the second return of `_setjmp` needs keep
  their places in the frame while the code behind the first one fills others. Once under that name and once under one that only its
  declaration, `returns_twice`, makes known. `returns_twice_main.c` has that function, which jumps to `_setjmp`.
- `fold64.c` ([#5309](https://github.com/buster14a/buster/issues/5309)): 64-bit, `uint32_t`, and sub-32 `IMM op IMM`
  constant folding in `wf_expr_binop_io_cold` / `wf_fold_const_binop_cold` (leaving `.text.wf_hot_be` untouched),
  64-bit and `uint32_t` literal immediate packing (`wf_expr_rare_atom_warm`, `wf_leaf_slow`), constant index
  displacement folding (`wf_expr_postfix_slow_io_cold`, guarded by `#5310`'s wide-address check), and constant
  bitfield stores (`wf_emit_bitfield_store_imm_cold`). Covers `sizeof` arithmetic, `1ULL << 40`, `296L % 7L`,
  `(0xffffffffU + 0L) / 2L`, `0xffffffffUL > 0L`, signed vs unsigned shifts/comparisons/division, `int32_t` overflow
  into `int64_t`, untaken UB guards (`0 ? 1/0 : 7`, `INT64_MIN / -1`, negative/`>= width` shifts), pointer-immediate
  scaling, constant enum/negative/side-effect/wide indexes, and plain/volatile bitfields. The `values` suite also checks
  `objdump -d` on `fold64-wf.o` (no `div`/`idiv` in `f_sizeof_div`/`f_long_mod`, no `imul` in
  `f_idx_enum`/`f_idx_neg`, no `push` in `f_bf_const`) and tile invariance from 16 to 80; `san` compiles `fold64.c`
  under ASan+UBSan.
- `pointer_params.c`: an `int` without a cast for a pointer to a pointer to a function or array keeps its sign.
- `pointee_addr.c` ([#5278](https://github.com/buster14a/buster/issues/5278)): direct-pointee address-taken
  precision in `wf_scan_addr_taken` (`&p->f`, `&p->a.b`, `&p[i]`, `&(p->f)`, `&((p)[i])`, `&(*p)` keep
  pointer params/locals register-eligible) alongside mandatory soundness cases (`&p` later in same scope,
  `&(p)`, `&((p))`, outer-subscripted `(&p)[0]` / `(&(p))[0]` / `(&((p)))[0]`, inner `&p` inside `&p[...]`,
  `(__typeof__(p)*)&p`, `&__extension__ x`, `&__real__ x` and `&_Generic(...)`, struct `&s.f` / `&(s.f)` /
  `&((s.f))`, inner-block shadowing, local 1D/2D/typedef
  arrays and GCC vectors, pointer-to-array `&pa[i][j]` including the 5th callee-saved slot, inverted `&i[p]`,
  and the 64-entry `addr_taken_ids` overflow boundary at 63/64/65 real marks). The `values` suite verifies values
  against clang, checks `objdump -d` register vs stack homing, and verifies tile invariance from 16 to 80;
  the `san` gate compiles `pointee_addr.c` under ASan+UBSan.
- `nested_regs.c` ([#5300](https://github.com/buster14a/buster/issues/5300)): callee-saved register homing for
  nested-block locals and `for`-loop counters in both `wf_stmt_local_decl_warm` and
  `wf_lower_local_decl_loop_cold`, with block-exit register reuse (`WfUndo.prev_next_callee`, suppressed once
  any `goto`, named label, `&&label`, or computed `goto *` sets `fn_pad0` bit 1), high-water
  `eng->fn_peak_callee` for `#5302` prologue/epilogue trimming, top-level `volatile` tracking
  (`BUSTER_WF_TYPE_VOLATILE`) pinning volatile locals across `setjmp`/`longjmp`, sub-32-bit integer
  narrowing (`wf_emit_narrow_warm`) on register-homed initializers, `({ ... })` reentrancy, and braced scalar
  initializers. `nested_regs_main.c` checks values against clang and all five callee-saved register canaries
  across nested/sibling `for` loops, deep shadowing, forward/backward/computed `goto`, `switch` blocks and
  Duff's-device loops, `> 5` concurrent locals (including pointer `r12` avoidance), `volatile` + `setjmp`,
  `&x` vs `#5278` pointees, sub-32 narrowing, `({ ... })`, and nested floats/doubles; the `values` suite verifies exact
  `objdump -d` push/reload counts and frame sizes, and zero-frame-access loop bodies plus tile invariance from 16 to 80, and
  `san` compiles `nested_regs.c` under ASan+UBSan.
- `compact_encode.c` ([#5239](https://github.com/buster14a/buster/issues/5239)): branch-free AVX-512 compact
  encodings in `wf_encode_flush` and `wf_encode_flush_sib_cold` (`disp0` and `disp8` with mandatory
  `rbp`/`r13` `Mod=01 + disp8=0` and `rsp`/`r12` SIB `0x24`, `imm8` ALU/CMP/IMUL `0x83`/`0x6B` boundaries
  `-129/-128/127/128`, `MOV_RI32` `0` -> `xor r32, r32` vs non-zero `C7` 32/64-bit sign-extension, bare REX
  `0x40` omission preserving `spl`/`bpl`/`sil`/`dil` byte-register accesses and 2-byte `PUSH_R`, RIP-relative
  32/64-bit relocation offset sync, and flushed large-frame prologue `sub rsp` patching). The `values` suite verifies
  values against clang, checks `objdump -d` on `compact_encode-wf.o` (zero `(bad)` decodes, compact `xor`/
  `disp0`/`disp8`/`imm8`/`0x0(%r13)`/`(%rsp)` SIB encodings, zero `%[abcd]h` misencodings), and verifies tile
  invariance from 16 to 80; `san` compiles `compact_encode.c` under ASan+UBSan.
- `call_abi.c` ([#5274](https://github.com/buster14a/buster/issues/5274)): warm direct-call lowering
  (`wf_eval_call_reg_warm` / `wf_expr_call_slow_cold` in `.text.wf_warm_be`, leaving `.text.wf_hot_be`
  untouched) and shared SysV AMD64 `<= 16 B` eightbyte struct classification (`wf_sysv_classify_struct_cold`,
  reused across warm calls, `wf_emit_call_full_cold`, callee prologue, and callee returns). Cross-checks both
  directions (Wavefront caller to clang callee and clang caller to Wavefront callee, plus nested Wavefront
  calls) for `String8` (`{uint8_t*, uint64_t}`), `{u32, u32}`, `{u8, u64}`, `{f32}`, `{f32, f32}`,
  `{f32, f32, f32}`, `{f64, f64}`, `{i64, f64}`, `{f64, i64}`, `{f32, i32}`, `{f32, i32, f32, f32}`,
  `{i64, f32}`, `{f32, f32, i32}`, packed unaligned (`MEMORY`) vs packed naturally-aligned (`INTEGER`),
  bitfields, `aligned(16)` single-eightbyte structs, padding-only first eightbytes, empty `struct {}` with
  side effects, nested calls producing `<= 16 B` structs as arguments, live outer registers, implicit
  conversions and array decay, exact `6`-GP / `8`-XMM / simultaneous `6`-GP+`8`-XMM saturation, and
  cold-fallback boundaries (`> 6` GP, `> 8` XMM, SysV non-splitting overflow, `> 16 B` hidden `sret`,
  `_Bool`, variadic, and indirect calls). Verified against clang, at every tile target from 16 to 80, and
  under ASan+UBSan in `san`.
- `switch_i128.c` ([#6239](https://github.com/buster14a/buster/issues/6239)): 128-bit `switch` dispatch on signed
  and unsigned `__int128` in both `buster-cc` and `buster-opt` (zero fallbacks): cases differing only in the high
  64 bits, negative and extreme constants, GNU case ranges (empty, full, spans above 2^64, crossing 0/2^64/2^127),
  signed/unsigned 32- and 64-bit enumerators, fallthrough, missing default, nested mixed-width switches, loops with
  mutation and side effects, constant selectors, 52 cases, pointers and globals. Verified against clang, at every
  tile target from 16 to 80, and under ASan+UBSan in `san`.
