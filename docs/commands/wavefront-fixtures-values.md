# Wavefront value fixtures: types, constants and initializers

Fixtures of `src/samples/compiler/values/`, which the `self` gate runs: each unit is built by `buster-cc`
and by clang, linked with the same clang-built harness, and must print clang's values. The others are under
[text and preprocessing](wavefront-fixtures-text.md) and [expressions, calls and code](wavefront-fixtures-code.md).
Part of [the wavefront guide](wavefront.md).

```sh
./build/wf_gates --fixture values build/buster-cc clang
```

- `long_double.c` ([#5559](https://github.com/buster14a/buster/issues/5559)): `l`/`L` floating constants have
  type `long double` in `sizeof`, `_Generic`, usual arithmetic conversions and prototyped calls; their 80-bit
  x87 values (including `0.1L`, `1.0L / 3`, `1e4000L`, a denormal, `LDBL_MAX`, `LDBL_MIN` and `LDBL_EPSILON`)
  in global, static, local, struct and conditional initializers; checked at every tile target too.
- `long_double_conv.c` ([#5575](https://github.com/buster14a/buster/issues/5575)): ordinary scalar long-double
  conversions go directly through x87 (`fild` with the unsigned 64-bit correction, `fistp` with the truncated
  rounding mode and 2^63 correction, and width-matched `fld`/`fstp` for float and double), never through a
  `double` intermediate; `__int128` uses libgcc's x87 helpers. Every integer width/signedness, 2^53+1, 2^63,
  2^64-1 and 128-bit values round trip, fractional truncation, `_Bool` and truth in `!`, `&&`, `||`, `?:` and
  statements, bit-fields (including automatic positional, designated and compound-literal initialization and
  compound assignment), `__int128` compound assignment from floating values, floating-to-integer casts in integer
  constant expressions (enums, array bounds, case labels and `_Static_assert`), assignments, arguments, returns
  and conditional arms; checked at every tile target too and compiled under ASan+UBSan in `san`.
- `float128.c` ([#5600](https://github.com/buster14a/buster/issues/5600)): IEEE binary128 through libgcc's
  soft-float routines, [the language guide](wavefront-language.md#ieee-binary128-__float128-_float128-5600): `q`/`Q` literals (`0.1q`, `1e4000Q`, a
  subnormal, a 112-bit hexadecimal constant), `+ - * /` over 15 values including signed zeros, infinities and NaN,
  every comparison and `&&`/`||`, truth in `!`, `if` and loops, conversions to and from every integer width,
  `__int128`, `float`, `double`, `long double` and `_Bool`, mixed operands, compound assignment (also of an `int`
  or `double` by a binary128), `++`/`--`, file-scope, static and local initializers folded in binary128, `_Generic`,
  pointers, ten-argument and stack-passed calls, `va_arg`, `struct { __float128 }` by value, and calls to and from
  the clang-built harness; checked at every tile target too. `float128_gnu.c` is built by wavefront and by gcc and
  must print gcc's values: the spellings clang lacks (`_Float128`, the `f128`/`F128` suffix) and pasted and
  stringized binary128 tokens.
- `cond.c`: conditional arms of different types take their usual arithmetic conversions (both arms,
  nested, at spill depth); pointer, struct, `__int128` and long double arms; GNU `a ?: b`.
- `packed_bitfield.c` ([#5558](https://github.com/buster14a/buster/issues/5558)): `char`, `short`, `int` and
  `long` bit-fields of packed structs (`#pragma pack(1)` and `__attribute__((packed))`) whose bits cross the end of
  their unit, so that they cover one byte more than the unit. `wf_emit_bitfield_load_split_cold` and
  `wf_emit_bitfield_store_split_cold` access such a field as its first byte and the unit after it, never past its
  last byte, and a `long` field's static initializer writes its ninth byte. The unit uses them as globals with
  static initializers, as locals and through pointers, with compound assignments; its harness puts the pointed-to
  structs right before a `PROT_NONE` page.
- `record_layout.c` ([#6117](https://github.com/buster14a/buster/issues/6117),
  [#6118](https://github.com/buster14a/buster/issues/6118), [#6119](https://github.com/buster14a/buster/issues/6119)):
  structs and unions whose members are nested, anonymous or bit-fields, with `packed`, `aligned` and `#pragma pack`
  ([the rules](wavefront-language.md#record-layout-6117-6118-6119)). It holds the sizes, alignments and offsets, initialized
  objects and functions that take and return the types; clang builds the harness from the same header, so each type crosses
  compilers. At every tile target too.
- `own_align.c` ([#6063](https://github.com/buster14a/buster/issues/6063)): `_Alignof` of objects at file scope and in blocks and of
  members, packed, under `#pragma pack` and anonymous ones too, whose declarations ask for an alignment, and of expressions that
  have only their type's, and names with an alignment, a visibility, `weak`, `used` and a register side by side. `attr_place.c` ([#6176](https://github.com/buster14a/buster/issues/6176)): attributes behind a
  declarator's `*`, in its parentheses and in front of later declarators, of objects, members, typedefs, parameters and in
  `for`, with the size, alignment and place of each and of its neighbours. Both are at every tile target, and `self` builds them
  with buster-opt too.
- `bitfield_bounds.c` ([#6006](https://github.com/buster14a/buster/issues/6006)): bit-fields of packed structs and unions
  whose bits lie in one to seven bytes, fewer than their type's unit has. The record may end with them, so the layout marks
  such a field in its type word (`wf_ty_make_narrow_bitfield`: an offset and width pair that no other field has) and both
  compilers access its own bytes alone, 3, 5, 6 and 7 of them in two or three parts. Its harness puts the records right
  before a `PROT_NONE` page too. At every tile target.
  A named bit-field of type `__int128` is refused, whatever its width: the type word has six bits each for a field's
  offset and width, over `__int128`'s flag. One without a name is laid out
  ([#6221](https://github.com/buster14a/buster/issues/6221)).
- `bitfield_neighbours.c` ([#6255](https://github.com/buster14a/buster/issues/6255)): bit-fields whose type's unit holds
  another member, too: before the run, behind it, behind a field without a width, in or around an anonymous struct, or a
  flexible array. Another thread may write that member meanwhile, so no access leaves the run
  ([the rule](wavefront-language.md#record-layout-6117-6118-6119)). A race would show a wrong one only by chance: the harness
  puts the bytes before the run, or behind it, on a `PROT_NONE` page instead, through a typedef with alignment 1. The unit also
  has unsized arrays of such records and of packed ones, which got an element too many where the last field's type reached past
  the record. At every tile target.
- `bitfield_cond.c` ([#6260](https://github.com/buster14a/buster/issues/6260)): a bit-field of each width, 1 to 64 bits, as
  the condition of `if`, `while`, `for` and `do`, with no bit set, each bit alone and every bit. The fields begin a unit, end
  one, or lie at bit 3 of a packed struct. At every tile target.
- `array_param.c` ([#5531](https://github.com/buster14a/buster/issues/5531)): C17 §6.7.6.3 array parameter
  qualifiers inside `[]` (`[static N]`, `[const N]`, `[restrict N]`, `[volatile N]`, `[static const restrict N]`,
  `[const static N]`, other qualifier/`static` orders and a `sizeof` constant extent), multi-dimensional and
  pointer-to-array brackets, and `[*]` / `[const *]` VLA prototypes. `wf_parse_param_array_extent_cold` consumes
  leading qualifiers and `*` and advances to the matching `]`, so each array parameter stays one decayed pointer
  and later scalar, SSE and stack-passed parameters keep their SysV AMD64 registers and slots. A bracket left
  unclosed before `,`, `)`, `;`, `{` or `}` is refused with `array parameter has no closing ']'` instead of
  swallowing the next parameter. Verified against clang at every tile target from 16 to 80 and under ASan+UBSan
  in `san`.
- `addr_const.c` ([#5577](https://github.com/buster14a/buster/issues/5577)): address constants in static
  initializers that are cast, offset, subtracted, compared or tested for truth: `(char*)&s.c + 4` is 4 bytes past
  `s.c`, `(uintptr_t)&a[1] + 8` adds 8 bytes, `&a[7] - &a[2]` is 5, `(char*)&s.m - (char*)&s` and
  `(long)&((struct S*)0)->m` are offsets, `_Bool b = a` and `&a[1] == &a[1]` are 1 and `!a` is 0, in file-scope
  objects, static locals and struct arrays with function pointers. [One reader](../c-types-and-constants.md#contract-2-constant-expressions)
  (`compiler/lower_constant.c`) has the rules: an address may be offset,
  cast to a pointer or a 64-bit integer, subtracted from or compared with an address in the same symbol, compared
  with a null pointer and tested for truth. The arm of `?:` and the operand of `&&` or `||` the condition does not
  select are parsed and typed but not evaluated (C17 6.6p3), so what fails there does not fail the initializer.
  Anything else on an address (`| 1`, `* 2`, a cast to `int`, two
  symbols) fails the unit with `initializer element is not a compile-time constant`, as clang does; the `values` suite
  keeps such refusals.
  `*` of a function or of a pointer constant to one is the function again, so `*f`, `**f` and `&*f` are `f`'s address
  ([#6164](https://github.com/buster14a/buster/issues/6164)); of a function pointer object it reads the object, which has a value if it is `const`.
  A string literal is an array lvalue in `.rodata`, so `&"XY"[1]`, `&*"XY"`, `&1["XY"]` and `L"XY" + 1` are
  relocations to it plus the scaled index ([#5860](https://github.com/buster14a/buster/issues/5860)). `"XY"[1]`
  folds to the element's value; a pointer
  initializer that is one literal alone skips the reader.
- `list_commas.c` ([#6717](https://github.com/buster14a/buster/issues/6717), [#6727](https://github.com/buster14a/buster/issues/6727)):
  commas that belong to an element, an argument or a declarator's initializer: those in parentheses, which array literals without a size counted,
  and those in a subscript and between a `?` and its `:`.
- `const_contexts.c` ([#6202](https://github.com/buster14a/buster/issues/6202), slice C3): what an initializer may read, in each
  [place that wants an integer constant expression](../c-types-and-constants.md#contexts): enumerators, widths, extents,
  designators, labels, assertions, alignments and null pointer constants, with calls and assignments that aren't evaluated. An
  array in a function has a variable length where its size only has a value. `__builtin_constant_p`, `_types_compatible_p` and
  `_choose_expr` are there in code as well, with Linux's `__is_constexpr` and its `max`. The `values` suite has what each place
  refuses, among them a width of 0 for a member with a name and an error in a body that is read only for the constant.
- `const_values.c` ([#6202](https://github.com/buster14a/buster/issues/6202), slice C2): static initializers that read objects with a
  value: `const` objects of each kind, at file scope and in functions, elements and members of them, through pointers that are
  `const` themselves, whole structures, and compound literals, `const` or not. Also vectors computed lane by lane
  ([#6084](https://github.com/buster14a/buster/issues/6084)), complex values in braces
  ([#6110](https://github.com/buster14a/buster/issues/6110)), a literal anywhere in the expression
  ([#6097](https://github.com/buster14a/buster/issues/6097)), and the builtins that fold
  ([#5983](https://github.com/buster14a/buster/issues/5983)). The object is identical at every tile target. The `values` suite
  has what has no value: an object that isn't `const`, or is weak or volatile, a union's other member, an element outside its
  array, a read as another type, and a weak symbol's address where it must not be null
  ([#6163](https://github.com/buster14a/buster/issues/6163)).
- `tls_addr.c` ([#5850](https://github.com/buster14a/buster/issues/5850)): address constants in thread-local
  objects, at file scope and `static` in a function: objects, string literals, functions, compound literals and
  `&&label`, in scalars, arrays and structures, printed beside the `.data` objects at the same offsets, in two
  threads and at every tile target. While such an initializer is evaluated, `wf_tls_init_swap_cold` points
  `data_sec` and `data_relocs` at `.tdata` and its own relocation table (`init_other`), which becomes `.rela.tdata`,
  the last of the standard sections and present only when it has an entry. An object with a relocation stays in
  `.tdata` even if its bytes are all zero. The compound literals it names have static storage duration and go to
  `.data` with their own relocations. A thread-local object named in a static initializer, an array too, is refused
  as not a compile-time constant. The `values` suite also wants the relocations in `.rela.tdata` alone, and
  `wf_opt_b1_test`'s `tls_addr` case checks that the B1 IR gives them to the right objects. `tls_label.c` replaces
  elements of thread-local and shared label tables whose relocations have the same indexes: a fix-up's `is_tls`
  chooses its table. Both fixtures also run as `buster-opt -O2` compiles them.
- `label_diff.c` ([#5857](https://github.com/buster14a/buster/issues/5857)): GNU label addresses in static
  initializers. `&&a` is an `R_X86_64_64` relocation, as before, now with `+ n` or `- n` too; `&&a - &&b` is a
  constant with no relocation. Parentheses, casts and constant conditionals work around them. A `WfLabelDataFixup` holds the two labels and the element's width, and
  `wf_label_data_resolve_cold` writes the value when the tile's labels have offsets. What a difference may do
  follows clang: its element has 4 or 8 bytes, a negative one wraps in `unsigned int`, a cast may not widen it or
  take it below 4 bytes, and arithmetic on it (`+ 1` included), a comparison, a truth test or a floating, `_Bool`,
  bit-field or pointer element is refused. Two exceptions, where clang stores a wrong value: the offset in
  `(&&a + 4) - &&b` is kept, and labels cast to pointers to wider types can't be subtracted. A value past a 4-byte
  element, an address in an element narrower than 8 bytes, a label at file scope and a token left over fail with a
  diagnostic. A later initializer that replaces a waiting element drops its fix-up (`wf_label_data_drop_cold`). The
  table holds 1,024 elements a function and an element past it fails the unit; functions of one tile used to share
  it, so 20 functions with 100 labels each failed. The values are compared with clang's, also at every tile target.
  The `values` suite also checks the relocations, a batch's objects against cold ones, and each refusal. B1 refuses a
  static initializer that computes with labels (`wf_opt_b1_test`'s `label_diff_refusal`).
- `label_table.c` ([#6065](https://github.com/buster14a/buster/issues/6065)): static tables of label addresses. One is
  changed by a call that the next call has to see, one leaves its function as threaded interpreters do, and others have
  the address of an entry taken, an entry read, entries without a label or volatile ones. There is also a scalar
  label address and a mixed initializer in a function called before its definition. The `opt` gate requires all
  of these to compile on the optimizing path.
  B1 uses the ordinary static initializer reader. In `reloc 0:blockaddr @run bb3`, the target names a function
  and an address-taken block in it. The binary form uses `SYM_NONE` with the function symbol in the low half
  of the addend and the block in the high half. K-Emit returns the indirect edge's label, including its moves.
  After branch sizing, the object writer relocates the table entry against `.text` at that label. Offsets,
  differences and thread-local tables still take the ordinary driver's code and appear in `--opt-report`.
- `array_typedef_ptr.c` ([#5589](https://github.com/buster14a/buster/issues/5589)): `T*` where `T` is an array
  typedef points to the whole array, as `elem (*)[N]` does: `sizeof *p`, its stride, `*p` decaying, a row pointer
  `r[i][j]`, a `va_list*` helper, `va_start(*p, n)` on a heap `va_list` and `longjmp(*j, v)` through a `jmp_buf*`.
  A pointer to a pointer to an array (`Pair**`, `elem (**)[N]`, one level more) keeps the array id and marker at
  depth two and more (`wf_ty_ptr_slow_cold`; `wf_ty_arr_id` reads it only at depth one, so the pointer steps by 8),
  and a parenthesized declarator's extra `*`s apply in locals, globals, typedefs, members and parameters.
- `narrow_cast.c` ([#5449](https://github.com/buster14a/buster/issues/5449)): casts to integer types narrower
  than 64 bits in constant expressions, in `long`, `long long`, `unsigned long`, `short` and `int` arrays
  (global and static local), scalars, struct members, enumerators and case labels. The cast converts its operand
  first (C17 6.3.1.3): `long b[] = {(int)0xffffffff}` holds -1, `unsigned long u = (unsigned)-1` holds
  `0xffffffff`, `(_Bool)256` is 1. `wf_const_cast` has the conversion. A floating object converts through such casts too:
  `double d = (unsigned char)300` holds 44 and `float f = (signed char)200` holds -56.
- `const_arith.c` ([#6202](https://github.com/buster14a/buster/issues/6202), slice C1): one arithmetic for every constant,
  each operation in its operands' own type: enumerators, extents, widths, designators, `case` labels and `offsetof`
  subscripts from floating, `__int128` and overflowing operands, complex products and quotients, differences of addresses beside
  floating operands, `float` literals that lie next to the middle of two values
  ([#6263](https://github.com/buster14a/buster/issues/6263)), and `#if`'s shifts out of range and unevaluated divisions by
  zero ([#6226](https://github.com/buster14a/buster/issues/6226)). A macro's constant above `LONG_MAX` with an `L` or `LL`
  suffix is unsigned, and `0x80000000`, an `unsigned int` elsewhere, is an `intmax_t` in `#if`
  ([#6212](https://github.com/buster14a/buster/issues/6212)). The `self` gate compares `buster-opt`'s objects at
  `-O0` and `-O2` too. The refusals, such as `#if 1 / 0` and `case 2.0:`, are in `diag/errors.txt`.
- `nan_fold.c` ([#6266](https://github.com/buster14a/buster/issues/6266)): NaNs in folded `float`, `double`,
  `long double`, `__float128` and complex constants, bit for bit. `wf_real_binary` gives an invalid operation
  (`0.0 / 0.0`, infinity minus infinity, `0.0` times infinity) clang's positive quiet NaN, not x86's negative
  one, and passes a NaN operand on with its sign, the first of two. The `self` gate compares `buster-opt`'s objects
  at `-O0` and `-O2` too. Finite results, zeros and infinities are controls. NaNs with a payload and signaling ones
  aren't covered: no initializer that the engine folds makes one. Code that runs keeps the instruction's NaN.
  For run-time comparisons, `wf_opt_b1_test --op-families` checks `predicate_values` (#6075). B1 can reuse
  an adjacent comparison when code tests its widened bit against zero or one. Reversing a floating condition
  also reverses its answer for unordered operands. The test includes a NaN and a shared comparison.
- `complex_fold.c` ([#6274](https://github.com/buster14a/buster/issues/6274)): folded complex `+ - * /` in `float`, `double` and
  `long double`, bit for bit with clang: rounding at each step, divisors whose squares leave the type's range, infinities and
  zeros. `buster-opt`'s objects too.
- `float_once.c` ([#6263](https://github.com/buster14a/buster/issues/6263)): literals of all four types are rounded once, by each
  way that they become tokens: middles between two values, both sides of the least ones, and more than 60 characters.
  `buster-opt`'s objects too.
- `uint_fold.c` ([#5495](https://github.com/buster14a/buster/issues/5495)): integer constant expressions with
  unsigned and 64-bit operands in static initializers, case labels, enumerators and array sizes. Each value has its type (an
  `INT64` literal's pool type, `sizeof`, `_Alignof` and `offsetof` unsigned long, a cast its type) and is kept as that type
  holds it (`wf_int_wrap`), and each operator computes in the type of the usual arithmetic conversions: `97u - 98` and
  `~0u` are 4294967295, `0xffffffffu + 1u` is 0, `(1u - 2) > 0` is 1, and `(unsigned long)-1 / 2` is unsigned too. `cmp`'s imm32 is sign-extended, so a case value outside `int32_t` (`case 97u - 98:`, `case
  4294967200:`) sets its switch's bit in `switch_wide` and the dispatch of a 64-bit switch loads such values into
  r11 (`wf_emit_switch_wide_cases_cold`); a negated `INT64` element (`-97u`) wraps in its type
  (`wf_const_neg_i64_cold`), and so does the least `long` (#6216). Objects of `sqlite3.c`, `shell.c` and Lua's 34 units are byte-identical.
- `stream_depth.c` ([#5453](https://github.com/buster14a/buster/issues/5453)): file-scope initializers longer than
  a tile, each followed by functions with nested blocks and another braced initializer. Such an initializer is
  lowered across tiles (`wf_try_begin_stream_init_cold`, `wf_stream_init_continue_cold`), and where a tile's part
  stops, two or three braces are still open. The driver scanned the rest of the tile from depth 0, so its brace
  depths wrapped below zero when the initializer closed, and once #5418's check landed, the next `{` failed the
  compile as 255 levels deep (zydis's `FILTERS_OPCODE` in RAD's `raddbg_main.c`). Nothing read those depths while
  the stream was active, so no object changed. The continuation now hands back as many consumed tokens as `{` and `(` are open at its
  stop, read from the tile's own depths, rewritten as those tokens; the next tile starts with them, and its scan
  starts at the true depth. The two functions are cold; no other function's instructions change, and the gate
  corpora's objects are unchanged. Verified against clang at every tile target from 16 to 80 and under ASan+UBSan.
- `open_array.c` ([#5851](https://github.com/buster14a/buster/issues/5851)): arrays of unknown size and flexible
  array members that name compound literals, at file scope and thread-local. Such an object has no size until its
  initializer ends, and its literals were placed right after what was reserved for it, so its later elements
  overwrote them. The walk now measures itself: when a level of `wf_init_global_run_cold` ends past its reserved
  bytes and placed a literal there, `wf_ginit_restart_cold` takes the sections back to the level's start, reserves
  what it wrote and has it read again. Without such a literal nothing is read twice. An initializer longer than a tile can't be
  read again: from the first tile with a literal on, its object is built in the middle of `.data`'s free bytes
  (`wf_stream_init_part_cold`) and moved back in front of its literals at the end (`wf_stream_init_join_cold`), so
  that object and literals can each have about half of what `.data` has left, or the compile fails with
  `data section capacity exceeded`. Both put the literals at the same offsets: the object is identical at every tile
  target. A second reading changes no type, symbol or constant: `open_array_types.c`, which declares types inside such
  an initializer, gives the same object when its arrays have sizes and are read once. `open_array_gnu.c` has compound
  literals with a flexible array member, compared with gcc's build, since clang refuses them.
- `stream_self.c` ([#6178](https://github.com/buster14a/buster/issues/6178)): initializers longer than a tile that
  name their own object, which `wf_try_begin_stream_init_cold` now binds first, as `wf_lower_global_decl_slow` does
  (`wf_bind_before_init_cold`). Both also complete an earlier `extern T a[];` there: `sizeof a` in the initializer of
  `T a[8]` read 0.
  They name it by its symbol, since where it lies isn't known until it ends. `ss_replaced` replaces elements that
  hold addresses: `wf_add_data_reloc_cold` looks for an earlier relocation up to `data_reloc_max_off`, which since [#6179](https://github.com/buster14a/buster/issues/6179) is
  the current object's own maximum. A compound literal starts with none, and the object that names it gets its own
  back when the literal ends. Before, nearly every address in an array of literals searched the unit's whole table;
  `wf_driver --test` counts what is looked at (`wf_test_literal_relocs`).
- `union_cast.c` ([#6241](https://github.com/buster14a/buster/issues/6241)): GNU C's cast to a union gives the member of the
  operand's type its value. `wf_expr_union_cast_cold` makes an object of its own for it, as a compound literal does. No
  member of a compatible type is an error, as in clang and gcc; members of an unnamed member count too, which both refuse. `buster-opt`
  leaves such a function to `-O0`'s code.
- `array_literal.c` ([#6192](https://github.com/buster14a/buster/issues/6192)): an array in a function takes a compound literal of its type, in
  GNU C. The literal's list makes the array itself (`wf_array_literal_init_cold`). Any other expression is an error. clang also refuses
  a literal with side effects, which the engine evaluates once. `buster-opt` leaves these functions to `-O0`'s code.
- `array_static.c` ([#6388](https://github.com/buster14a/buster/issues/6388)): the same for static arrays, whose type gets the literal's
  size. An array with an earlier declaration keeps that one's size (`extern int s[4]; int s[] = { 1, 2 };`), and a `_Complex` element without
  braces is one value when the elements are counted.
- `empty_init.c` ([#6388](https://github.com/buster14a/buster/issues/6388)): `{}` for a scalar inside an object is 0, also when the element
  had a value (`{ 1, 2, 3, [1] = {} }`).
- `open_array_len.c` ([#6716](https://github.com/buster14a/buster/issues/6716),
  [#6727](https://github.com/buster14a/buster/issues/6727)): open arrays with `{}` get a known zero count (`[0]`,
  `BUSTER_WF_COUNT_NONE`) across file scope, block scope, `static`, `_Thread_local`, compound literals, `sizeof`,
  `typeof`, `_Generic`, macros, and late-read inlines; unsized array compound literals and declarations ignore commas
  inside `(...)` and `[...]` when counting elements.
- `literal_init.c` ([#6664](https://github.com/buster14a/buster/issues/6664)): the same for whole static objects of every kind. The literal's own
  type says how its list is read (`wf_init_literal_ty_cold`), for members, too. An open array has the
  literal's size, and a vector the bits of a literal of another vector type. An array literal of another type is the address of its
  first element, as `int* p[2] = { (int[2]){ 1, 2 } }` needs. For a whole object it is an error, as is another structure's.
  A complex object converts the value of any arithmetic literal, which the constant evaluator reads.
  `__extension__` may stand before a literal. An empty list makes an array of no elements, and an earlier declaration's size comes first.
- `init_walk.c` ([#6113](https://github.com/buster14a/buster/issues/6113),
  [#6114](https://github.com/buster14a/buster/issues/6114), [#6115](https://github.com/buster14a/buster/issues/6115),
  [#6120](https://github.com/buster14a/buster/issues/6120), [#6205](https://github.com/buster14a/buster/issues/6205)):
  108 initializers, each for a static object and an automatic one, whose bytes must be clang's. One walk has these rules for both:
  - **Designators** are read by `wf_init_designators_cold`. In a GNU range it names the last element. The walk
    initializes that one and goes on there, and the others are copies of it, relocations included, so a value is
    evaluated once (`init_range_gnu.c`, against gcc; [#5760](https://github.com/buster14a/buster/issues/5760)).
    `init_range_struct.c` ([#6918](https://github.com/buster14a/buster/issues/6918)) crosses GNU range designators
    followed by trailing braced struct elements with flexible-array, pointer, floating, `__int128`, sub-aggregate,
    union, `_Bool`, label-address, and streamed elements across static, TLS, automatic, and compound-literal storage.
    When the value has no braces and an element had an earlier one, each member that gets a value is copied, not the
    element (`WfInitFrame.each`, [#6334](https://github.com/buster14a/buster/issues/6334)).
    Nested ranges multiply; more than three that can't be merged are refused.
  - **A later value** for the same subobject takes the earlier one back whole (C17 6.7.9p19). A frame knows which bytes
    had values before its last designator (`seen_lo`, `seen_hi`), and only a target among them is cleared first.
  - **A union** has the value of one member, so naming another one, or a part of it, clears it
    (`wf_init_union_switch_cold`). `init_notes` has the members that designators named, those of a range's
    copies too, for as long as the initializer is read. It holds 2^22 and fails the compile when it is full. A value
    for a range forgets what was noted about each of its elements (`wf_init_note_forget_rep_cold`,
    [#6307](https://github.com/buster14a/buster/issues/6307)). An initializer inside another one takes its notes back when it ends (`wf_init_note_rewind`, `wf_driver --test`).
  - **Linear time:** a frame knows how many relocations and notes there were when it began, so taking a value back looks
    only at its own. Outer designators that come back to an array's elements would still look at all that the array has
    ([#6254](https://github.com/buster14a/buster/issues/6254)), so both are found by where they lie: the notes about the
    same 64 bytes are a list (`wf_init_note_drop_cold`), and once a unit's searches have
    looked at 65,536 relocations (its first page costs more than they do in most units), one among more than 16 uses
    `data_reloc_index`, which has the relocation in each 8 bytes, and adds those it lacks. Whatever gives back the last of
    `data_relocs` calls `wf_data_reloc_index_cut`, and whatever else changes them, but for `wf_add_data_reloc_cold` and
    `wf_data_reloc_remove_cold`, calls `wf_data_reloc_index_drop`. `wf_driver --test`
    counts what is looked at for 24 kinds of element (`wf_test_replaced_values`) and compares the
    index's addresses with those of the plain look (`wf_test_reloc_index`), and `init_outer.c` has the values.
  - **An array of no elements**, `[0]`, is full from the start and drops what its braces hold. `[]` grows a static object whose own
    last member it is, and a value for it anywhere else is refused (`wf_init_open_member_cold`, `init_none.c`).
  - **Without braces**, a union takes one value or one member's: `wf_init_field_after` steps every walk behind it,
    also when it starts with a bit-field or holds an anonymous struct.
  - `buster-opt` refuses a function where a designator changes a union's member, or may, so it gets `-O0`'s code.
- `init_places.c` ([#6202](https://github.com/buster14a/buster/issues/6202), slice C5): where values go, by one walk
  (`wf_init_next` in `compiler/lower_initializer.c`), for static and automatic objects, literals and arrays without a size.
  Forty structures inside one another, with all their braces or none ([#5607](https://github.com/buster14a/buster/issues/5607);
  rows beside it have 4,096 aggregates open at once, and the refusal of one more); braces around an anonymous member, which
  the count took for one value ([#6890](https://github.com/buster14a/buster/issues/6890)); unions whose member starts with unnamed bits, that stand
  in a row or are inside one another ([#6912](https://github.com/buster14a/buster/issues/6912)); a complex number's two parts, which `buster-opt` lost
  ([#6913](https://github.com/buster14a/buster/issues/6913)); a structure without members, whose value `buster-opt` stored over the next member; rows behind
  a range of them ([#6918](https://github.com/buster14a/buster/issues/6918)); a vector's first value that is a whole one; `{ { 5 } }` for a bit-field; an array literal inside an
  object, whose address its first element may hold; and structures by names, members, elements, `*` and `&`.
- `limits.c` ([#5607](https://github.com/buster14a/buster/issues/5607)): C17 5.2.4.1's limits. 127 parameters of ten types, among them
  structs in registers and in memory, `long double` and `__int128`, go from our code to clang's and back, through a prototype, a
  pointer, an old-style definition and `...`. The last digit of a parameter's number says its type, so a wrong value names its place. A
  macro has 127 parameters, a struct 63 definitions inside one another, and declarators have 12 pointers, 12 levels of
  pointers, arrays and functions, and 12 dimensions, whose elements say how the array is aligned in a struct. `limits_held.c` is a
  unity unit with twelve such functions, one behind the other and held back until they are named: each has to get its own list and
  its own promoted parameters.
- `wide.c` (#5310): constant byte offsets at and past the signed 32-bit limit, from a literal subscript
  (pointer, stack array, global array, a pointer held in a frame slot or a global), pointer `+`/`-` a
  constant, `+=`/`-=`, and a member offset after a subscript. The final displacement is computed at full
  width; one that fits keeps its disp32 or imm32, and one that doesn't is formed with `movabs` and an add.
  A subscript also takes that form when `disp + stride` doesn't fit, so a member offset after it never
  carries the postfix loop's 32-bit `.` add past the limit and the hot loop needs no check.
  Element types stay below 512 MiB (type sizes are #5311). The functions form addresses that the harness
  prints as differences from an unmapped base; three loads and a store each use one page mapped where the
  wide displacement lands. The `san` gate also compiles every value fixture under ASan+UBSan.
- `zero_fill.c` (#5315): local stack-slot zero-fill, including a 64 MiB zero-initialized local array (run on a
  72 MiB pthread stack after dirtying the stack), 512-byte `rep stosq` threshold boundaries (`503..520` B),
  partial and designated initializers, string-array and struct-array initializers, and deep expressions
  preserving live `wf_sreg[]` registers across large compound literals and GNU statement-expressions.
  Verified against clang and at every tile target from 16 to 80.
- `agg_copy.c` (#5287): aggregate copies of 8 to 72 bytes at every copy site (assignment through pointers and
  locals, initializers, array elements, by-value arguments in registers and on the stack, returns, `__int128`,
  `long double`) and zeroing of 8 to 520 bytes (both sides of the 512-byte `rep stosq` crossover), with guard bytes around each destination.
- `expr_types.c` ([#6003](https://github.com/buster14a/buster/issues/6003)): the type of an expression that is not
  evaluated, for `sizeof`, `_Alignof`, `_Generic`, `__typeof__` and `__auto_type`. `wf_infer_expr_type_cold` keeps
  what is still to apply in an explicit stack of frames (`WfTypeFrame`): postfix and prefix operators, a binary
  operator's right side, `_Generic`'s associations (`wf_generic_pick_cold`, which the lowering and B1 use too), and
  the declarations of a statement expression, which it binds until the last statement's type is known. An expression
  that it cannot type, or one with too many operators for the stack, fails the compile; it is no longer an `int`.
  The middle operand of `?:` is an expression of its own, so a `,` or `=` there isn't where the typer splits (#6230).
- `types.c` ([#6202](https://github.com/buster14a/buster/issues/6202)): 222 values that depend on a type which has a row or on a
  rule about two types: enums that a pointer, a member, a parameter or a typedef names before their bodies, in functions that
  stand before, between and after two of those and are read at once, when something names them or in their caller; typedefs' alignments of one byte and more, in structs, arrays and `_Alignof`; vectors past the
  128th, and vectors of `long` and of `long long` lanes; `_Atomic` pointers and structs; `?:` between pointers with `void *`, null pointer constants and qualifiers, and what is
  read or stepped through the result; steps over `void`, functions, empty structs, `[0]` and arrays of variable length;
  parameters with `[0]` in them, and `[0]` beside `[]` in `?:`; objects that a second declaration completes, also in bodies that are read late; `?:` in address constants; and the types
  of real parts and of unsigned bit-fields. `arms_*` have the `?:` of pointers in functions that `buster-opt` compiles itself: 30 spellings of a
  null pointer in each place, taken or not, and calls through a function pointer without a prototype beside one with it ([#6148](https://github.com/buster14a/buster/issues/6148)).
- `deep_pointers.c` ([#6077](https://github.com/buster14a/buster/issues/6077)): pointers of eight to twelve levels, and of five and
  six to a function, which a type's word can't count: read, written, stepped, passed and compared, and the qualifiers of each level.
- `redeclare.c` ([#6202](https://github.com/buster14a/buster/issues/6202)): 43 values of names that are declared more than
  once at file scope. An array behind a declaration with a size has that size, whatever its initializer holds, and
  `redeclare_main.c`, which clang builds, reads such arrays to their end. A function can be declared through a typedef behind
  another declarator, `F *p, f;`. A pointer to an array that one declaration counts, `gnu_inline` bodies, old-style
  definitions on both sides of a prototype, and types that a constant defines, are the others. The units that have to be
  refused are in `diag/clauses.txt` under 6.7 and 6.9, and in `wf_fx_diagnostics` as `again_*`.
- `list_names.c` ([#6202](https://github.com/buster14a/buster/issues/6202)): 38 values of tags and enumerators that a parameter list
  declares under names that the file has too, for functions that are read at once, held back or expanded, and for lists without
  a body. Behind each the file's names mean what they did. In 15 functions the list has a size that the entry computes, with
  names on both sides of a call.
- `scopes.c` ([#6202](https://github.com/buster14a/buster/issues/6202)): 23 values that depend on which declaration a name
  means, where blocks, `for`, statement expressions, expanded functions and parameter lists declare it again: where its scope
  begins and ends, what may stand twice, an enumerator that hides a variable, a parameter that the rest of its list names, and
  one that hides a prototype which nothing has read yet. The units that have to be refused are in `diag/clauses.txt` under
  6.7p3, and in `wf_fx_diagnostics` as `again_local_*` and `again_param_*`.
- `block_linkage.c` ([#6202](https://github.com/buster14a/buster/issues/6202)): 14 values about objects and functions that a block
  declares: which one a name means behind names that hide it, the composite type inside the block and the file's outside, the
  conversions of a call, and a name that is free again behind the block. The units that have to be refused are in
  `diag/clauses.txt` under 6.5.1p2 and 6.7, and in `wf_fx_diagnostics` as `linked_*`.
- `param_align.c` (#6624): 16 values for `aligned` parameters/typedefs (1–64B, K&R, variadic, >12 stack args, `always_inline`, joint 64-aligned vector param + 128-aligned local, bidirectional Clang/Buster ABI); `_Alignas` in `errors.txt`.
- `hidden_scopes.c` ([#6202](https://github.com/buster14a/buster/issues/6202)): 13 values of a function's own tags, enumerators and
  variables behind the first use of a file-scope declaration whose lists name undeclared tags, or that needs another one, of a variable
  with the name of a function that a block declares, and of a call by such a declaration in front of the file's prototype.
- `read_again.c` ([#6202](https://github.com/buster14a/buster/issues/6202)): 17 values of constants that declare a tag or an
  enumerator behind a use of an outer one with the same name, and that one reader leaves to another one half-way. In sizes,
  labels, widths, designators and initializers, and what the name means in the rest of the block.
- `half_float_fn_type.c` ([#6028](https://github.com/buster14a/buster/issues/6028)): the type of a function that has only a prototype, taken by
  `__typeof__`, `&`, `*`, `?:`, `,`, `_Generic` and the calls through each, in a unit with a typedef of a half float.
- `prototypes.c` ([#6202](https://github.com/buster14a/buster/issues/6202)): functions that are declared more than once, with a
  prototype, without one, by a typedef, in a list, in a block and by an old-style definition, in 52 orders: whether a call converts its
  argument, and what `_Generic` says; then every kind of parameter. All of it is C17 but for `gnu_inline`, and gcc agrees.
- `prototypes_gnu.c` (#6202): GNU C's prototypes that pass `char`, `short`, `_Bool` or `float` to an old-style definition as such.
- `str_address.c` ([#6167](https://github.com/buster14a/buster/issues/6167)): `&` of a string literal, a pointer to its array
  (C17 6.4.5p6), with each prefix, joined, in parentheses and for `__func__`: its type, `sizeof *&"abc"`, steps, reads, arguments and
  static initializers. The typer keeps a literal as a pointer with its size beside it and makes the array's type for `&` alone
  (`wf_str_array_type_cold`), so other literals make no type. At run time `wf_str_operand_type_cold` does the same in
  `buster-cc`, and `buster-opt`'s sink where a `&` is in front of the literal.
- `block_extern.c` ([#6154](https://github.com/buster14a/buster/issues/6154)): objects that a block declares `extern` before the
  file does. The block's declaration makes the symbol, and the file's binds the name all the same. It didn't, and then
  `return v;` gave the address of a `long v`.
- `function_step.c` ([#6169](https://github.com/buster14a/buster/issues/6169)): steps over functions, which are of 1 byte, from a name, a pointer,
  a member, a `?:`, `+=`, `++` and a difference, and of 8 over a pointer to a function. It is linked with `-pie`, too.
- `members.c` ([#6202](https://github.com/buster14a/buster/issues/6202)): 133 values about members of structs and unions, one after the other
  with a `char` between them, plain ones and those with qualifiers, several stars, attributes or a tag's first mention: where
  each lies, its size, its alignment and its type.
- `offsetof_index.c` ([#6109](https://github.com/buster14a/buster/issues/6109)): `__builtin_offsetof` with subscripts that
  vary, which `wf_lower_offsetof_cold` and `wf_sink_offsetof_cold` compute. They were 0, as every name was that the
  evaluator of integer constants couldn't fold. `wf_eval_const_expr_named_cold` returns a value that isn't known for the
  name's sake now, and its callers refuse it. `wf_eval_array_bound_cold` lets it be in a
  function's arrays and in parameters.
- `specifiers.c` ([#6202](https://github.com/buster14a/buster/issues/6202)): specifiers in rare orders and around attributes. A second
  thread shows that each `_Thread_local` object is one.
- `omitted_init.c` ([#6101](https://github.com/buster14a/buster/issues/6101)): GNU C's `c ?: b` in floating and address
  initializers. The reader pushes the condition's value again as the middle operand. It refuses an initializer with more
  than `BUSTER_WF_CE_STACK` (1,024) operands or operators waiting.
- `sizeof_operand.c` ([#5989](https://github.com/buster14a/buster/issues/5989)): the operand of `sizeof` and
  `_Alignof` is a whole unary expression, so `sizeof (a)[i]` is an element's size. One scan finds its end for the
  lowering, constant expressions and B1 (`wf_unary_expr_end_cold`): prefix operators, the casts after them, and a
  primary expression or compound literal with its postfix operators. The warm shortcuts for `sizeof (name)` and
  `sizeof (T)` take only operands that end at the `)`. The typer reads what isn't evaluated, subscripts, shift counts and
  both sides of `&&` and `||` too (#6498, #6499): `so_unread` counts the calls and steps in such operands, which are none
  but for an operand whose type is an array of variable size.
- `index_first.c` ([#5982](https://github.com/buster14a/buster/issues/5982)): `E1[E2]` with the pointer in `E2`,
  `(i + 1)[p]`. The index is evaluated first, into the register the pointer path loads its base into, so a computed
  index goes through the addition `i + p` instead (`wf_emit_index_complex`). An index or base that a call left in
  `rax`, and the operands waiting to the left of the subscript, are kept across a call between the brackets. The
  expression typer finds the type of `E2` when `E1` is no pointer.
- `const_ptr.c` ([#5590](https://github.com/buster14a/buster/issues/5590)): `->`, `[]`, `*` and `&` on constant
  pointers. One that fits a signed 32-bit immediate has no register: `wf_expr_postfix_rare_cold` and
  `wf_emit_index_complex` load it before they add an offset. Reads, writes, compound assignments, nested members,
  member arrays and bit-fields go to pages mapped at a 32-bit address, one with bit 31 set and a 64-bit one, and
  offsets are checked against `offsetof`.
- `const_ptr_addr.c` (#5590): `&((T*)N)->m` and `&((T*)N)[i]` for constants `N` that point at no object, 0 among them,
  as a hand-written `offsetof` has. **This is a compatibility contract, not defined C**: the address is `N` plus the
  offset, modulo 2^64, as clang and gcc give it. The unit dereferences none.
- `static_int128.c` ([#6011](https://github.com/buster14a/buster/issues/6011)): a static initializer with an `__int128`
  operand or object. A constant's integer has 128 bits, cut to its type, in initializers and in integer constant expressions
  elsewhere, such as an array bound ([#6218](https://github.com/buster14a/buster/issues/6218)).
- `str_subscript.c` (#5343): a subscript of a string literal by an integer constant in a constant
  expression, `"7"[0]`, which clang and gcc fold though C17 6.6 does not require it. Narrow, `L`, `u`, `U`
  and `u8` literals, stringized macro arguments, adjacent pieces and the terminating NUL fold to the element's
  value in static initializers, enumerators, case labels and array sizes (`wf_eval_str_subscript_cold`).
  The `values` suite also compiles one-line units that must fail with a diagnostic: an index outside the array and a
  string literal inside the index.
  The element folds however it is written ([#5979](https://github.com/buster14a/buster/issues/5979)): `("ab")[1]`,
  `1["ab"]` and `*"ab"` in all of these. A static initializer also folds `*("ab" + 1)` and a string literal inside
  the index: the reader puts the literal in `.rodata`, reads the element there, and takes the literal
  back if the value is no address in it (`wf_ce_drop_literals_cold`).
  A floating initializer never stores 0 for an operand it can't evaluate: the value keeps the reason
  (`WfConst.reason`), which fails the unit unless C leaves the operand unevaluated (`1 ? 2.0 : x`). An operand
  that is not evaluated keeps its type, which can be the whole expression's: `1 ? 16777217 : f` is 16777216 when
  `f` is a `float`. An integer initializer must be read whole, and so must an enumerator's value begin with
  something the evaluator reads (`wf_const_is_missing`).
- `function_name_sum.c` ([#6169](https://github.com/buster14a/buster/issues/6169)): a function's name plus a count that is 0
  at run time is the function's address, for functions that return a `double` and an `int`. The `values` suite links it with
  `-pie`, too: below 4 GB a sum that was cut to 32 bits doesn't show.
- `attr_front.c` ([#6423](https://github.com/buster14a/buster/issues/6423)): attributes in front of a declaration in a body
  (`aligned`, `cleanup`, `unused`, several lists, static objects, typedefs, functions), at eight depths of the stack, and those
  that belong to a statement or a label. `buster-cc` once lost all but `cleanup`.
- `function_truth.c` ([#6423](https://github.com/buster14a/buster/issues/6423)): whether a function is there, in 31 forms
  (`!f`, `if (f)`, `f && x`, `_Bool b = f`, `f == 0`, `f ?: g` and so on) for a function of another unit, one that is weak and
  missing, one that is weak and there, one of the unit, a weak one of the unit, a static one, and two that the unit defines below
  their uses. The address of one that isn't weak is never null, and both drivers know that. `references/named.txt` checks that
  their objects then don't need the name. In 16 more forms the address is needed after a test, or the test asks for something else:
  it is returned, called, converted to `double`, compared with 1, or in a `switch`.
- `generic_arms.c` ([#6288](https://github.com/buster14a/buster/issues/6288)): `_Generic` with compound literals,
  statement expressions and struct types in its operand and its arms. A comma or a colon inside of a group ends no arm,
  and what follows a compound literal belongs to it: `int: (int[]){ 8, 9 }[1]`.
- `generic_const.c` ([#6052](https://github.com/buster14a/buster/issues/6052)): `_Generic` in constant expressions:
  static assertions, enumerators, array sizes, bit-field widths, case labels, alignments, designators and static
  initializers. `wf_generic_const_pick_cold` finds the association; the integer and address evaluators then read its
  tokens as if they stood in parentheses in the selection's place, up to 16 selections deep (`WfGenericFrame`), and
  the floating one as a group. Unlike an expression that is evaluated at run time, a selection that no association
  matches is refused, and so is one whose result names an object, not 0. B1 takes an array for one of variable
  length only when the association picked isn't constant, whatever the controlling expression names.
- `long_string.c` ([#5606](https://github.com/buster14a/buster/issues/5606)): character arrays initialized
  from more than 4,096 characters of string literal (one literal, adjacent pieces, escapes, a `\u` sequence
  cut by the array's end, `L`), unsized, larger and shorter, at file scope, as locals and as struct members.
  An unsized array takes its length from `wf_adj_str_len_cold`, which counts the whole literal; a piece
  longer than the room left keeps the bytes that fit; a local array decodes the smaller of its literal and
  itself, and more than 4 KiB of that in the free tail of `.rodata`, cleared again afterwards
  (`wf_emit_local_str_init_cold`). Two 9 MiB automatic arrays, larger than the whole `.rodata` buffer, hold
  a short and a 5,000-character literal, on a 32 MiB thread stack.
- `paren_str.c` ([#5892](https://github.com/buster14a/buster/issues/5892)): character arrays initialized from a
  string literal in parentheses, `("ab")` or `(("a" "b"))`, which clang and gcc take as the literal though C17
  6.7.9p14 names only the bare one. Every place that sizes, counts or stores such an array finds the literal with
  `wf_init_str_pos`: the first piece when the parentheses hold only the literal and are the whole initializer, else
  the token it was given, so `("ab")[1]` stays an expression. The literal, bare or not, must fit the element type
  (`wf_init_str_cold`, [#5977](https://github.com/buster14a/buster/issues/5977)): `float a[3] = "ab"` and
  `char a[] = L"ab"` are refused, and so is such a literal in braces for an array of numbers. In braces a pointer or
  `_Bool` element takes the literal's address, so `_Bool a[3] = {"ab"}` is one `true`, and rows and structures take
  the literal by brace elision. An enumeration has its integer type here, so `U"ab"` fits an array of one. The `values` suite also requires the same object with and without the parentheses at file scope. Function bodies
  may differ in frame size alone, which follows the body's token count.
- `string_value.c`: where a string literal does and does not stand for the whole array. An array type of unknown
  size that reaches the declaration whole, from a later declarator of a list or a typedef, takes its count from the
  literal as `b[]` does ([#5938](https://github.com/buster14a/buster/issues/5938)). Inside braces a literal
  initializes a character array only if it is the whole value (`wf_init_whole_str`); `"abc"[2]` is a character,
  which brace elision gives to the first element ([#5939](https://github.com/buster14a/buster/issues/5939)).
- `elide.c` ([#5375](https://github.com/buster14a/buster/issues/5375)): values that leave out struct elements'
  braces, in globals, locals and static locals, from separate tokens and from the lexer's packed byte runs, and GNU
  empty structs given their braces, alone and as members; verified at every tile target from 16 to 80.
  `ev_unsized_locals` prints the size and bytes of local unsized arrays of aggregates
  ([#5376](https://github.com/buster14a/buster/issues/5376)): partial final elements, packed runs, nested braces among
  elided values, designators moving the index back and forward, multidimensional arrays, strings for `char` members,
  values of the element's struct type and unions. Such a local is sized before its stores by
  `wf_count_unsized_elems_cold`, a dry run of the initializer walk that emits nothing (globals and static locals
  are sized from the walk's written bytes).
  `ev_designators` prints the size and bytes of globals and sized locals with designators after elided values: a
  designator ends the frames brace elision opened inside the innermost brace (C17 6.7.9p17), and the values after a
  chained designator (`[2].width = 1, 2`) go on inside the member it chose.
  `elide_refuse.c` holds nine forms that give a struct with no named member values without its braces (global, local,
  static local, nested, an unnamed bit-field, a designator, an undeclared member type as in compiling the unity
  fragment `assembler.c` alone, and packed runs, global and local); each must be refused within 10 s with clang's
  `initializer for aggregate with no elements requires explicit braces`. Such a struct's frame took no token, and
  the enclosing array opened it again without end; `wf_elided_frame_ok_cold` now refuses it where brace elision opens
  a frame (`wf_init_elide_cold`). The `san` gate compiles `elide.c` under ASan+UBSan.
- `cl_elide.c` ([#5421](https://github.com/buster14a/buster/issues/5421)): unsized array compound literals of
  aggregates under brace elision, in functions and at file scope: `sizeof` of the literal and the bytes of the
  literal, with partial final elements, nested braces, designators, 2-D and 3-D scalar arrays and a struct declared
  in the type name. Their element count is a declared unsized array's:
  `wf_expr_compound_lit_cold` (a literal's storage in a function), `wf_eval_global_scalar_cold` (at file scope) and
  `wf_infer_expr_type_cold` (`sizeof`) call `wf_count_unsized_elems_cold`, so
  designators that move the index back and forward size the literal as clang does. Verified at every tile target
  from 16 to 80 and under ASan+UBSan in `san`.
- `scalar_excess.c` ([#5422](https://github.com/buster14a/buster/issues/5422)): braced scalars holding two and three
  values (`{2, 3}` for an `int`), which C17 6.7.9p2 forbids and clang accepts with `excess elements in scalar
  initializer`: it keeps the first value, discards the rest and goes on with the next subobject. Globals, static
  locals and locals, in 1-D and 2-D arrays, struct members, bit-fields, unsized arrays, among elided braces and
  designators, with nested braces, strings, floating values, expressions and packed runs among the discarded values.
  The walks used to put the second value in the next scalar and let the
  scalar's `}` end the enclosing object, dropping every later value. A braced scalar is a frame of one element now, and what
  is behind that is skipped. Excess elements of a braced array inside an object are skipped, too, and once went over
  the members behind it (locals #5501, static objects #6423). Wavefront prints no warning. Verified at every tile target
  from 16 to 80 and under ASan+UBSan in `san`.
- `local_init.c` ([#5275](https://github.com/buster14a/buster/issues/5275)): local aggregate initializers in
  `wf_init_local_mem_cold`: `{0}` / `{}` / `{0L}` / `{0u}` / `{'\0'}` / `{0.0}` / `{NULL}` fast exit on nested
  structs, unions, arrays and compound literals (preserving `-0.0` sign bits and empty-struct brace-elision
  refusals), brace-elision struct-type probing for direct calls, scalar calls, parenthesized calls, trailing
  operators (`f(...) + 1`, `f(...).x`, ternaries including `1 ? a : b`), compound literals, member/subscript/
  address-of/deref postfix chains (`(&p->a)->b`, `arr[idx].f`, `(*p).f`, `*ptr`) and function-pointer calls,
  flat single-level designated struct initializers with overrides, exact side-effect order and mid-initializer
  bailouts, and qword/dword/word/byte-packed local `char[N] = "..."` across lengths `0..65` (exact fit without
  NUL, truncated, padded, embedded NUL overrides, high-bit bytes, braced and 2D arrays). Verified against clang,
  at every tile target from 16 to 80, and under ASan+UBSan in `san`.
- `fenv_compare.c` ([#6796](https://github.com/buster14a/buster/issues/6796)): relational floating-point comparisons
  (`<`, `<=`, `>`, `>=`) with NaN under `#pragma STDC FENV_ACCESS ON` raise `FE_INVALID` (`comiss`/`comisd`/
  `fcomip`), while `==`, `!=`, truth conversions and `FENV_ACCESS OFF`/`DEFAULT` stay quiet (`ucomiss`/`ucomisd`/
  `fucomip`), across `float`, `double`, `long double`, branches, `?:`, `!`, unused comparisons, barrier-separated
  branches, folded constants, mixed file/body/nested `ON`/`OFF`/`DEFAULT` orders (per-function conservative rule:
  `ON` at entry or anywhere in a function keeps `ON` for that function without leaking past it), and deferred
  `static inline` / `always_inline`. Verified against clang and at every tile target from 16 to 80.
- `atomic_family.c` ([#5565](https://github.com/buster14a/buster/issues/5565)): GNU `__atomic_*` builtins outside the
  keyword set (`{and,or,xor,nand}_fetch`, `fetch_nand`, generic `load`/`store`/`exchange`/`compare_exchange`,
  `thread_fence`, `signal_fence`, `test_and_set`, `clear`, `always_lock_free`, `is_lock_free`), `__has_builtin`, and
  `__GCC_ATOMIC_TEST_AND_SET_TRUEVAL`: widths 1 to 16 bytes signed and unsigned, 3/5/12/24-byte structs, aliasing
  pointer pairs, operand conversions, side-effecting memory-order/weak/size/pointer arguments, unevaluated
  `always_lock_free` pointers in constant and runtime contexts, used and unused results, and four-thread contention on
  spinlocks, bitwise RMWs, and 24-byte compare-exchange, on both drivers against clang and across tile targets 16 to 80.
- `sync_builtins.c` ([#5565](https://github.com/buster14a/buster/issues/5565)): all 16 legacy GNU `__sync_*`
  builtins (`fetch_and_{add,sub,or,and,xor,nand}`, `{add,sub,or,and,xor,nand}_and_fetch`,
  `{bool,val}_compare_and_swap`, `lock_test_and_set`, `lock_release`) plus `__sync_synchronize` across 1, 2, 4
  and 8-byte signed/unsigned integers, `_Bool` and pointers, operand conversions,
  unevaluated optional trailing fence-list arguments, used and unused results, live values across calls,
  `__has_builtin`, `__GCC_HAVE_SYNC_COMPARE_AND_SWAP_{1,2,4,8}`, `sizeof`/`_Generic` typing, and 4-thread
  barrier-synchronized contention (including a `lock_test_and_set`/`lock_release` spinlock); 16-byte `__int128`
  `__sync_*` under `-mcx16` (`cmpxchg16b`, no libatomic calls) and baseline refusal are checked in `wf_opt_sync16`
  and `wf_vl_features`.
- `stdatomic_c11.c` ([#5565](https://github.com/buster14a/buster/issues/5565)): `#include <stdatomic.h>` and all 15
  `__c11_atomic_*` builtins (`init`, `load`, `store`, `exchange`, `compare_exchange_{strong,weak}`,
  `fetch_{add,sub,or,xor,and,nand}`, `thread_fence`, `signal_fence`, `is_lock_free`) across 1 to 16-byte
  signed/unsigned integers, `float`/`double`, `_Bool`, `_Atomic(T*)` scaled pointer arithmetic, `atomic_flag`,
  under-aligned packed `_Atomic` objects and under-aligned `expected` pointers via libatomic, exact-once argument
  evaluation, unevaluated `sizeof`/`_Generic`, `_Atomic` structs/long double, and 4-thread contention;
  `wf_opt_c11_atomic_vol_and_align` verifies volatile memory-order loads and libatomic calls for packed objects on both
  drivers.
