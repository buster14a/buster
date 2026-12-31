# Wavefront: types, attributes and pragmas

The types beyond the plain ones, the attributes and pragmas that change an object, and the size limits. Part of
[the wavefront guide](wavefront.md), which has the tools, the builds and the gates.

## Types: the word, the code and the rows (#6202)

[The design](../c-types-and-constants.md#contract-1-types) says what a type is. `compiler/type.c` has the rules, one function
each, and lists them in its first comment. The typer, the constant evaluators and the lowering ask there, and none compares type
words to tell whether two types match.

- **A `WfType`** is a word (24 bits), which says how a value is held, and a code (15 bits) with what the word leaves out: `const`,
  `volatile` and `restrict` at each pointer level, and `signed char` or `long long`, which share `char`'s and `long`'s word. A
  type that those bits can't say, such as an enum's, an `aligned` typedef's, an `_Atomic` pointer's, or one's with a qualifier
  behind four pointers or behind a pointer to an array or function, has a row in `eng->types`, and its code is the row's number. `[0]`
  and `[]` have array numbers of their own.
- **Where they are:** in `ident_ty_extra` for a name, `WfStructField.bf_meta` for a member and the top of a parameter's identifier
  word (`wf_param_pack`). A reader returns a whole `WfType`. `wf_ident_code` reads a name's. A new way to declare
  something has to set the code. A local's belongs to its scope: `wf_bind_push` takes it with the binding, and `WfUndo.prev_ex` puts
  the outer name's back.
- **Functions:** a signature keeps a word for each parameter (`wf_param_word`, in `WfFnSig.param_words` and `fn_sig_ext_words`), its
  type word with the code in bits that no adjusted parameter's type has, or its row's number. A parameter's own qualifiers are left
  out (C17 6.7.6.3p15). Read a parameter's type with `wf_fn_sig_param_type` or `wf_param_word_type`. The result's qualifiers are in
  the code of the function's name or pointer, without its own (p5: `const int f(void)` returns `int`; gcc agrees, clang keeps the
  `const`). `int f()` has the signature number `BUSTER_WF_FUNC_OPEN_SIG`, or is variadic without parameters.
- **Enums before their bodies** (#6225): `enum E;` and a pointer to `enum E` are GNU C. Until the body, the word has a struct number
  marked `BUSTER_WF_STRUCT_IS_ENUM`, and everything that needs a complete type refuses it. `wf_ty_fresh` gives the integer word from
  then on. A new way to read a type out of a name, a member or a signature has to call it.
- **Deeper pointers** (#6077): a word counts seven pointer levels, or four to a function. For one more it points to a struct
  number marked `BUSTER_WF_STRUCT_IS_POINTER`, which stands for the pointer behind it, and `wf_ty_fresh` gives that one's word. So
  take a pointer's word from `wf_ty_pointer_to` wherever the target can be a pointer: `wf_ty_ptr` has no number to give.
- **`_Atomic` types** (#5754): the word keeps the qualifier where an access depends on it. A scalar has `BUSTER_WF_TY_ATOMIC`. A
  pointer, struct, union, complex number or vector gets a struct number of its own, whose `vec_elem_ty` is the plain type's word:
  the pointer's is marked `BUSTER_WF_STRUCT_STANDS_IN`, and `wf_ty_fresh` reads through it; the others have the same members, and the size and
  alignment of `_Atomic` (3 bytes become 4). `wf_ty_unatomic` gives the plain word, which every value has. `eng->ptr_assign_cold`
  says that the unit has such a type, so that others don't look. What the accesses compile to is in
  [the code guide](wavefront-codegen.md#_atomic-objects-5754).
- **A row belongs to its unit**, and 16,383 are the most. `buster-wf --test`
  (`wf_test_deep_rows`) fills the table and goes one past, which has to fail the compile. So does the function types' table
  (`wf_test_qualified_type_tables`).
- **Another target's constants** are in `compiler/type_target.h`. The `target` suite builds `buster-cc` with Windows x64's and has
  it agree with clang on the static assertions of `diag/windows_types.c`.
- **Second declarations:** an object has the composite of both types from there on (`wf_declare_again_cold`). While functions are held
  back, `eng->types->redeclared` keeps what it was, and a body that is read late has the type of its own place: at `-O0` by
  `wf_names_at_cold` and, for one that is expanded in its caller, `wf_ai_names_at`; in `buster-opt` by its log of names. So does a
  function that gets its first prototype while others are held back (`wf_note_prototype`): their calls of it stay without one.
  A function has the prototype that any of its declarations gives (`wf_fn_has_prototype_cold`): `f()` behind `f(long)`, an old-style
  definition too, takes nothing back, and a later prototype completes it. A block's prototype holds in the block. An old-style
  definition reads what its prototype passes (`wf_fn_passes_as_cold`), which in GNU C can be a `float` or a `char`.
- **Not covered:** incompatible second declarations aren't refused ([#5564](https://github.com/buster14a/buster/issues/5564)). A
  qualifier behind the seventeenth star in a row or a later one is.
  A function that nothing declares before a block does keeps the block's declaration for the rest of the file. In C its scope ends
  with the block (C17 6.2.1p4), so a later call without a declaration has to be refused, and a later `f()` has no prototype
  (`names/names.txt`, `block_*`; step T4).
- **Fixtures:** `src/samples/compiler/values/type_quals.c` names 286 types from every kind of declaration, call and expression,
  functions
  included; `types.c` computes 186 values with types that have rows, and `deep_pointers.c` reads through up to twelve levels; both against clang, at every tile target. The `batch`
  suite's `rows`, `bodies`, `neighbours`, `siblings` and `links` hold the tables' life, and `wf_sema` the rules.

## Specifiers (#6202)

`compiler/lower_specifiers.c` reads what stands in front of a declarator or in a type name: `static const unsigned long int`,
`T const`, `struct S`. `wf_read_specs` is the one reader for declarations, members, parameters and type names at `-O0`.

- **A list is a set of words,** a bit for each keyword (`WfSpecWord`), in whatever order they stand. `wf_spec_run` turns up to
  eight tokens into their words without a branch on what they are. A name, a tag, `_Atomic`, `auto` and attributes end a
  run, and the reader takes them one at a time.
- **The type** comes from `wf_spec_types`, by a multiplication of the set's type words that puts each of the 36 valid mixes in a slot of its
  own. The entry has its mix, so any other one finds that it isn't there. Two entries in one slot don't compile. A new type
  keyword needs a bit, its entries and perhaps another factor.
- **What else may stand there** is one mask for each place (`wf_spec_refused`, `WfSpecPlace`) and the rules about pairs
  (`wf_spec_storage_ok`). `wf_spec_rare_cold` words the errors. `inline`, `_Noreturn`, `_Thread_local` and a block function's storage class depend on
  the declarator: `wf_spec_check_declarator_cold`.
- **Most lists are one token,** a keyword or a name, and the next token's kind shows it (`wf_spec_ends`). `wf_read_specs` and
  `wf_parse_fast_type_warm` answer those from `wf_spec_plain_types` or the name's binding, without a set. Always making one cost
  `sqlite3.c` 0.7% more instructions.
- **The quick readers** use the same table: `wf_parse_fast_type_warm` for casts and locals, `wf_spec_quick` for parameters and declarations at
  file scope, the phrase reader, and in buster-opt B1's declarations and the capture's. They leave what they don't
  take to the general reader, and never refuse.
- **Types whose size varies** come from `__typeof__` and `_Atomic()`. `wf_read_spec_list_cold` refuses one in front of a declarator at file
  scope, and the reader of members any of them. A type name and a parameter may have one there, as in `int a = sizeof(__typeof__(int (*)[k]));`.
  `_Atomic()` of an array, a function or a qualified type is refused (6.7.2.4p3).
- **C17 against clang:** `unsigned unsigned` and `static static` are refused (6.7.2p2, 6.7.1p2), as gcc has it. clang only warns.
  `_Complex` alone is GNU C's `_Complex double`.
- **Attributes** don't take the keywords behind them. When they did, `__attribute__((unused)) _Thread_local int x;` was an
  ordinary object that all threads shared.
- **Tests:** `src/tests/compiler/specs.c` takes every set of up to five of the 25 specifier keywords, 142,505 with repeats, in 13 places:
  1.85 million cells against clang's frozen answers, compiled in one process in 2 s on four CPUs. Those with a `const` are judged as lists of
  6 to 20 tokens too. Its first comment has the forms and the answers that aren't clang's.
  - `buster-wf --specs src/samples/compiler/specs/expected.tsv` is for `-O0`, and `wf_opt_test --specs` for the capture. `buster-wf --specs-driver
    BUSTER_OPT FILE` starts `buster-opt` for sets of up to three in function bodies, since only it has B1.
  - `buster-wf --specs-refresh CLANG FILE` asks clang again, in half a minute. `--specs-unit PLACE LETTERS` prints a cell.
  - `values/specifiers.c` and `diag/errors.txt` (`specifiers_*`) have the types and the messages.

## Complex types (#5562)

The `-O0` engine compiles `float`, `double` and `long double _Complex` and leaves C17 6.10.8.3's
`__STDC_NO_COMPLEX__` undefined. With `--wf-opt` a function that has a complex value takes this code (#5956). A complex type is a synthetic struct with no fields (`wf_make_complex_type_cold`):
two elements' size and alignment, `vec_elem_ty` its element type and `is_vector` false, so it keeps the baked
24-byte `WfStructInfo`. Its values live in memory like other aggregates, and every operation
(`wf_emit_cx_binop_cold`, `wf_emit_cx_unary_cold`, `wf_emit_cx_part_cold`, `wf_cx_convert_cold`,
`wf_cx_to_real_cold` in `compiler/lower_c17.c`) reads its operands' parts from memory, computes in
`xmm0`-`xmm3` or on the x87 stack and writes a fresh frame slot, clobbering no general register but R11 (and those a
real operand's conversion or a library call uses, which save and restore them). Semantics follow clang -O0:

- **ABI:** `float _Complex` is one SSE eightbyte (`xmm0` packed), `double _Complex` two (`xmm0:xmm1`), `long double
  _Complex` the class `WF_SYSV_X87_PAIR`: in memory as an argument, in `st(0)` (real) and `st(1)` (imaginary) as a
  return value. A complex member of a struct marks the eightbytes it touches SSE.
- **Arithmetic:** the usual arithmetic conversions give the complex type of the operands' common real type. `+` and
  `-` work by parts, and a real operand contributes no imaginary part (`a - z` negates `z`'s imaginary part, keeping
  signed zeros). `*` and `/` by a real operand work by parts. Two complex operands multiply and divide through
  libgcc's `__mulsc3`/`__muldc3`/`__mulxc3` and `__divsc3`/`__divdc3`/`__divxc3`, as do a real dividend and a complex
  divisor, so Annex G's infinities and NaNs match. `==` and `!=` compare both parts, unary `-` flips both signs, `~`
  (GNU) conjugates, `!` and conditions test either part against zero, and `++`/`--` add or subtract 1 from the
  real part. GNU `__real__`/`__imag__` are in `wf_emit_cx_part_cold`.
- **Parts and operators:** GNU's `__real__` and `__imag__` (also spelled without the final `__`,
  `__real`/`__imag`) are keyword token kinds recognized when interned (`wf_kw_kind_for_eng`), kept in the keyword
  range so the preprocessor keeps treating them as identifiers for stringizing, pasting and macros, and given
  `BUSTER_WF_ROLE_UNARY` so expressions parse them like unary `-`. On a complex value they yield the addressed part
  as an lvalue of the element type (`__real__ z = x`, `&__imag__ z`, `__imag__ p->d`, `__real__ arr[i]`); on an
  arithmetic value `__imag__` yields a +0 of its type and `__real__` the value itself. `wf_emit_cx_part_cold` emits
  those, constant initializers fold them and their addresses in `compiler/lower_constant.c`, integer
  constant expressions there or in `wf_eval_const_expr_named_cold`;
  pointers and other aggregates fail with a diagnostic.
- **Conversions:** to a complex type takes a real value and +0, or the parts converted through one correctly rounded
  x87 store. A complex value converted to a real type gives its real part, to `_Bool` whether either part is nonzero.
  Assignments, initializers, arguments, returns and conditional-operator arms convert this way.
- **Constants:** an imaginary constant (`1.0i`, `2.5iF`, `1.0fi`, `0x1p-3j`, `1e3iL`) is a complex value with a +0
  real part, float with an `f` suffix and long double with `l`. Static initializers fold complex constant
  expressions (`WfConst`'s imaginary part); braces around a complex initializer give
  its real and imaginary parts, as clang's extension does. `__builtin_complex(re, im)` (glibc's and musl's `CMPLX`)
  makes a value from two real floating operands of one type.

GNU's `__complex__` and `__complex` alternate spellings of `_Complex` are recognized as the same keyword token in
`wf_kw_kind_for_eng`, so they compile the supported element types and refuse integer ones identically. Integer complex
types (`_Complex int`, GNU, and its `__complex__`/`__complex` spelling), integer imaginary constants (`1i`, including
in unevaluated `sizeof`, `_Alignof`, `_Generic` and `__typeof__` operands) and imaginary constants in a `#if`
expression fail with a diagnostic. Dormant macro bodies, skipped groups and stringized or unused macro arguments
still compile. The `values` suite runs `complex.c` against clang at every tile target and checks the
refusals; musl's 68 `src/complex` units are back in `wf_gates`' 1,336-unit musl gate and in the `musl1336` benchmark
series.

## What waits to be read

The body of a struct at file scope and the parameters of a prototype are saved unread until something needs them, and most in headers
never are. What C refuses in them has to be found all the same ([#6494](https://github.com/buster14a/buster/issues/6494),
[#6490](https://github.com/buster14a/buster/issues/6490)). So those in the unit's own file, which it mostly uses, are read where they stand
(`wf_is_own_text_cold`; `WfOwnText` has which tokens of a tile those are):

- **Bodies** (C17 6.7.2.1p3 to p5, 6.7p3), all of them (`wf_read_body_here_cold`).
- **Prototypes** (6.7.6.2p1) with an array (`wf_list_is_read_here_cold`). `sqlite3.c` has 45 among 3,605.

At the end of a tile or before the next typedef (`wf_check_waiting_protos`), the compiler reads a waiting prototype, even in a header,
if a parameter begins with a name that is no typedef's or an attribute follows an opening parenthesis (`wf_proto_lacks_type`).
In `int f(T a); typedef int T;` the parameter has no type. In `int f(int (__attribute__(()) T)); typedef double T;` the parameter
is an `int` named `T`. Only a typedef already in scope would make it a function parameter adjusted to a pointer (#7204).
If something in the list isn't supported, only the names are looked at. A parameter `void x` is found only where something uses the function.

What a header has and nothing uses isn't looked at: a wrong body there compiles until something needs it. Looking at each cost 3.2% of the
instructions on musl's 1,336 files. But a body or an array there with `_Generic` or `__typeof__` is read, too: a later declaration could complete
the type that it asks for, and change its size (#6490, `values/later_types.c`).

A declaration that nothing uses must not fail for what the compiler doesn't have, such as `_Float16`: `wf_fail_limit_cold` says so, and an unknown
name that is reserved for the implementation (7.1.3) counts as that. Then the first reading is taken back, and the declaration waits after all.

Array bounds have one test, `wf_array_dim`, which every reader of a suffix calls. It refuses a negative number, so `char ok[cond ? 1 : -1]`
is an assertion. Array types have another, in `wf_make_array_type_cold`: elements are complete, so not themselves an array without a size.

## Builtins

What a builtin takes and gives is one row of a table in `compiler/lower.c`: `wf_named_builtins` for the ones without a
keyword and `wf_keyword_builtins` for the others. What isn't evaluated (`wf_type_builtin_cold`), `-O0`'s emitter
(`wf_eval_named_builtin_cold`) and B1 (`wf_sink_named_builtin`) read the same row, so a builtin has one type in `sizeof` and
where it is called, and one count of arguments.

- **To add one,** write its row. The two emitters then don't compile until their switches over `WfNamedBuiltin` have a case for it.
- **Arguments are converted** to the row's parameter types as if by assignment. `__builtin_expect` takes and gives a `long`. In
  B1 a comparison in it stays one, for the branch that tests it.
- **Where nothing evaluates the call,** its arguments are read all the same, an ordinary function's too, and what the emitters refuse is
  refused: an undeclared name, a wrong operand, a lane that isn't constant.
- **A bare name** cannot stand for a call to a value-returning `__atomic_*` keyword, `__builtin_inf`, `__builtin_inff`,
  `__builtin_huge_val` or `__builtin_offsetof` ([#7185](https://github.com/buster14a/buster/issues/7185)). Even a call that takes
  no arguments needs its parentheses. The same check applies to `__builtin_offsetof` in constant expressions.
- **`__builtin_add_overflow`, `__builtin_sub_overflow` and `__builtin_mul_overflow`** compute the exact result in a representation that holds it,
  `__int128` in `-O0` for operands and results of up to 64 bits, and compare it with what the third argument's type keeps. The store has the object's qualifiers, so one to a `volatile` object
  stays. A `const` or `_Atomic` object is refused, as by clang and gcc, and a `_Bool`, as by gcc alone. The three types may differ and have up to 128 bits.
  If one is 128-bit, both emitters use a 256-bit bit pattern, extending each operand by its own signedness, and compare it with the
  re-extended destination after truncation. B1 forms a product from four unsigned 64-bit limb products and corrects its upper half
  for negative inputs. No signed overflow or truncation can hide a mathematical overflow ([#6475](https://github.com/buster14a/buster/issues/6475)).
- **The library's functions** (`__builtin_strlen`, `__builtin_printf`, `__builtin_abort`, `__builtin_memcpy`, `__builtin_sqrt` and others,
  [#6555](https://github.com/buster14a/buster/issues/6555)) have a table of their own, `wf_library_builtins`, with a prototype for each.
  The first use of one declares it (`wf_library_builtin_bind_cold`), at file scope and with the function's name as its asm label. From there
  on both drivers have an ordinary declared function. Its arguments convert, `printf` is variadic and nothing comes behind `abort`.
  The three precisions of `nexttoward`, `scalbln` and `remquo` take a `long double` direction, a `long` exponent and an `int*` quotient
  respectively ([#6876](https://github.com/buster14a/buster/issues/6876)). To add a function,
  write its row. `puts`, `putchar`, `fprintf`, `vfprintf` and `exit` are gcc's alone; clang doesn't know them. As in gcc, the address of one can be
  taken, which clang refuses. A call is a constant expression only if the reader
  of constants folds it, as `strlen` of a literal, `abs` and `copysign` (`wf_ce_builtins`).
- **`__builtin_roundeven`, `__builtin_roundevenf` and `__builtin_roundevenl`** ([#6879](https://github.com/buster14a/buster/issues/6879))
  use the target math library for nearest-even rounding independent of the current rounding mode. Link with a libm that provides all three names.
- **`__builtin_fabs` and `__builtin_fabsf`** clear the sign without a call, so they need no `-lm`, as in clang and gcc. `__builtin_fabsl` calls `fabsl`.
- **`__builtin_shufflevector`** has as many lanes as it is given, which aren't counted as a call's arguments. B1 takes 64, and a
  function with more gets `-O0`'s code.
- **`__builtin_constant_p`, `__builtin_types_compatible_p` and `__builtin_choose_expr`** are read by the reader of constants
  (`compiler/lower_constant.c`), in code too ([#6123](https://github.com/buster14a/buster/issues/6123)). The first is 1 for what
  that reader finds constant, as clang's is without its optimizer, and its operand is never evaluated. The last is the operand
  that it takes, an lvalue too, and the other one isn't read. B1 leaves functions with the last two to `-O0`'s code.
- **`va_start`, `va_arg`, `va_end` and `va_copy`** take a `va_list`, or the pointer that a parameter of that type is. Any other operand is an
  error, and so is a second operand of `va_arg` that isn't a type name alone (`wf_check_va_list_cold`, [#5637](https://github.com/buster14a/buster/issues/5637)).
- **Refused:** too many or too few arguments, an operand that can't convert, a vector of another size, two different vectors in a
  shuffle, and a lane that neither has. A pointer for an integer parameter is accepted, as in any call.

**`typeof`** is `__typeof__` in the GNU modes, which are the default, and an ordinary identifier with `-std=c17`, as `asm` is
(`wf_kw_kind_for_eng`).

## GNU `__auto_type` (#5576)

`__auto_type` is a built-in typedef name at the fixed identifier id `BUSTER_WF_AUTO_TYPE_KW_ID` (368, after the baked
predef names; `wf_pp_seed_auto_type_cold`, and `--dump-baked-predefs` adds it to tables that lack it), so every
statement and declaration dispatcher already takes it as a declaration's type without a new test on the hot paths. Its
typedef type is a void-array marker the fast type parsers refuse; the general specifier parsers replace it with
`wf_parse_auto_type_cold`'s deduction: the initializer's type after `_Generic`'s lvalue, array and function
conversions. A statement-expression initializer is typed with its block's declarations bound for the moment
(`wf_stmt_expr_declare_cold`, with their qualifier bits, put back afterwards), so the
temporaries of a type-generic `({ __auto_type a_ = (a); ... })` macro and block-local arrays resolve. A
declaration without a name and an initializer, a braced, `void` or bit-field initializer, and a pointer declarator
fail with a diagnostic. `src/samples/compiler/values/auto_type.c` checks the deduced sizes, `_Generic` types and values
against clang, at every tile target too, and the `values` suite the refusals.

## IEEE binary128 (`__float128`, `_Float128`, #5600)

`__float128` and `_Float128` are one keyword token (`WF_TOK_KW_FLOAT128`, recognized when an identifier is interned)
and one type: long double's encoding with the `UNSIGNED` bit (`wf_ty_float128`), which no floating type otherwise sets.
Every path that only stores, copies, lays out, addresses or initializes to zero serves it as a 16-byte, 16-aligned
long double (`wf_ty_is_ldouble` is true for both), and a pointer to it keeps the bit as `PUNSIGNED`, so `*p` and `p[i]`
give binary128 back. The paths that compute test `wf_ty_is_float128` first (`wf_ty_is_x87` is the 80-bit format
alone, and `wf_ty_ldouble_same` says two wide types need no conversion):

- **Operations** (`compiler/lower_c17.c`, `wf_emit_f128_*`). A binary128 value lives in memory like a long double.
  An operation loads its binary128 operands into `xmm0`/`xmm1` before it saves the nine caller-saved general
  registers, calls libgcc (`__addtf3`, `__subtf3`, `__multf3`, `__divtf3`; `__eqtf2`, `__netf2`, `__lttf2`,
  `__letf2`, `__gttf2`, `__getf2`, each relation one signed test of the int result, so NaN compares as C requires;
  `__floatsitf`, `__floatunsitf`, `__floatditf`, `__floatunditf`, `__floattitf`, `__floatuntitf`, `__fixtfsi`,
  `__fixunstfsi`, `__fixtfdi`, `__fixunstfdi`, `__fixtfti`, `__fixunstfti`, `__extendsftf2`, `__extenddftf2`,
  `__trunctfsf2`, `__trunctfdf2`, and `__extendxftf2`/`__trunctfxf2` for long double), and leaves the result in a
  fresh 16-byte frame slot, or an integer or `float`/`double` result in a slot read back past the restore. Negation
  flips the sign bit of a copy; truth is `__netf2(x, 0)`. Floating values live in general registers between
  operations, so no XMM register is live across these calls. A binary operator with a binary128 operand converts the
  other one to binary128, long double included, as gcc and clang order the formats.
- **Calls.** `wf_sysv_struct_class` gives binary128 `WF_SYSV_VEC16`, the class of a 16-byte vector, and a struct field
  of it is SSE then SSEUP, so arguments, results, the stack slots past `xmm7`, the callee's parameters and `va_arg`
  use the vector paths: one XMM register each, or a 16-aligned stack slot. The variadic prologue saves each of
  `xmm0`-`xmm7` whole (`movupd`, the same 8 bytes as the `movsd` it replaces), since `va_arg` reads all 16 bytes of
  a binary128 or 16-byte vector slot.
- **Constants.** A `q`, `Q`, `f128` or `F128` suffix gives a `WF_FLOAT_LIT_FLOAT128` literal, read by
  `wf_real_parse`; its `f64_pool` entry indexes `f128_lit_pool`, which only grows, so every copy of
  the token (macro expansions, header recordings) keeps a valid index. A stringized literal whose spelling was lost is
  spelled as an exact hexadecimal constant. A constant holds a binary128 value in its own format (`WfReal`), and
  initializers and integer constant expressions fold it with `compiler/number.c`'s integer code, so `1.0q / 3` and
  `0.1q` are gcc's bits.
- **Complex.** There is no complex binary128 type: `_Complex __float128` (which gcc does not accept either), complex
  arithmetic with a `__float128` operand (`wf_cx_real_kind` in a function, `wf_type_arithmetic` in a
  constant, `?:` arms included) and a binary128 imaginary constant (including in unevaluated `sizeof`,
  `_Alignof`, `_Generic` and `__typeof__` operands) fail with a diagnostic and no object instead of computing as long
  double; the `values` suite pins each. Conversions between `__float128` and the complex types go through the real part, as
  `float128_gnu.c` checks against gcc.
- **`--wf-opt`.** The B1 IR has no binary128 type and refuses a function with a binary128 operation, conversion, literal
  or initializer, which the base lowering then compiles. `wf_opt_b1_test`'s `float128_refusal` suite checks those refusals directly, since a matching
  program result through the fallback-enabled driver cannot tell B1 support from fallback.

The same work fixed three long double paths binary128 shares: an `int` or `double` compound-assigned a long double
(`d += ld`) read the long double's first bytes as an integer (`wf_emit_assign_wide_cold` now does the operation in the
wide format and converts back), `++`/`--` on a long double loaded it as a 2-byte integer (`wf_emit_ldouble_incdec_cold`),
and the value of `a || b` or `a && b` with a long double or `__int128` last operand tested its first bytes.

## Pragmas that change the object (#5303)

`#pragma` and `_Pragma` either give clang's object or stop the compile with a diagnostic naming the pragma
(`wf_pp_pragma_object_cold`). Of those that only affect diagnostics, `GCC diagnostic` counts, and the others stay ignored.

- **`weak NAME`** leaves a `WF_TOK_PRAGMA_PACK` coded `BUSTER_WF_PRAGMA_WEAK_BIT | id` in the token stream, so lowering
  takes it in token order wherever it takes a pack, and its declaration dispatch keeps its code. `wf_apply_pragma_pack`
  sends it to `wf_lower_pragma_weak_cold`. Clang's result for a name it has already seen depends on what it had
  emitted: a declaration not yet used becomes weak, while a definition or a use stays global. So the name must have no
  declaration, symbol or asm label yet, or the compile fails. `wf_build_elf` then binds every global symbol of the name
  `STB_WEAK`, defined or undefined (`wf_apply_pragma_weak_cold`, one test per unit when no pragma was seen); a static
  one fails, as in clang. `weak NAME = ALIAS` and a `_Pragma("weak ...")`
  inside an expression fail with a diagnostic. A header with `#pragma weak` isn't recorded.
- <a id="pragmas-in-a-captured-body"></a>**In a function body (#6124, #6139),** a pragma takes effect where it stands in the
  file, as in clang: a `pack`, `visibility` or `weak` holds for the code after the function too, also when the function is
  never emitted. The body itself is lowered later, never or more than once, so `wf_take_body_pragmas_cold` applies its pragmas
  before that and leaves each one's token with just `eng->pragma_pack` from there on; the body starts with that of its own
  place. It runs where the optimizer captures a body and where `-O0` queues or keeps one. A queued function with a pragma is
  lowered at once, behind the ones queued before it (`wf_flush_pragma_fn_cold`). `-O0` looks for the pragma's token once a
  tile (`wf_has_pragma`), and a tile with one inside braces is read without phrases. A `weak` whose name the
  function has before it, as a parameter, a local or in an expression, fails, and so does any in an old-style definition.
- <a id="late-names"></a>**A function sees what the file declares in front of it (C17 6.2.1p7, #6172),** though `-O0` reads its body later: a queued one at
  the end of the tile or in front of the next object, a held-back one at the unit's end, and an `always_inline` one in each
  caller. `late_names` has each name that the file binds for the first time behind a waiting body, with how many queued and
  held-back functions stand in front of it. `wf_flush_queued_fns` hides them all and shows them again function by function.
  Identifiers are numbered as they first appear, so a name above a body's last one (`last_name`) can't stand in it: of the
  names behind a held-back body, `wf_hide_names_behind` hides only those up to that while the body is read, and one above
  all of them (`held_ident`) isn't noted. `wf_ai_late_names_cold` sets an expanded body's own as it binds parameters. A
  structure's body flushes the queue, if a tag had it before.
- **`STDC FENV_ACCESS ON` and `STDC FP_CONTRACT OFF`** in a body that the optimizer captures, as directives or by
  `_Pragma`, hold for the whole function and no other (`wf_opt_capture_pragmas_cold`). `FENV_ACCESS OFF` and `FP_CONTRACT ON`
  in a body change nothing, so a pragma there only takes a permission away.
- **`GCC visibility`** leaves a `WF_TOK_PRAGMA_PACK` coded `BUSTER_WF_PRAGMA_VIS_BIT | op | vis` (op 1 push, 2 pop) in
  the token stream; lowering keeps a 16-deep push stack (`wf_apply_pragma_visibility_cold`) in token order and an
  unmatched `pop` fails. Clang ignores a visibility pragma missing `)`, naming an unknown visibility, or with
  trailing tokens (its ignored-pragmas warnings), leaving the stack unchanged; `wf_pp_pragma_object_cold` validates the
  whole `push(name)` operand and trailing whitespace before emitting a token and likewise ignores the rest. Clang maps
  `push(hidden)` and `push(internal)` to `STV_HIDDEN`, `push(protected)` to
  `STV_PROTECTED` and `push(default)` to `STV_DEFAULT` (tracked explicitly via `BUSTER_WF_LINK_LOG_VIS_SET`); `pop`
  restores the previous visibility. The first explicit visibility (pragma or attribute) a file-scope or block-scope
  `extern` declaration gives an identifier sticks in `ident_link` (`wf_note_ident_vis`, `wf_note_vis_decl_cold`, #6378).
  Deferred inline bodies (`WfDeferredInline.vis`), `always_inline` expansions and optimizer-captured bodies
  (`WfOptFnDesc.pragma_visibility`) save the visibility active where the body begins alongside `pragma_pack`.
  In-body visibility pragmas, one name declared under conflicting visibilities, and uncalled deferred inline bodies
  are left out. `WfObjSym.type` keeps
  STT_* in bits 0-3 and the symbol's `STV_*` in bits 4-5; global symbols get their identifier's visibility in
  `wf_add_sym_id` and declaration updates, aliases keep their own declaration's visibility, and `wf_build_elf` writes
  `st_other`. A `_Pragma("GCC visibility ...")` inside a declaration or expression fails; a direct `#pragma` inside a
  function body changes the visibility of the file-scope declarations that follow it, as in clang. A recorded header
  keeps the pragma among its tokens, and each unit reads it there.
- <a id="diagnostic-pragmas"></a>**`GCC diagnostic` and `clang diagnostic` (#6497)** matter for the conversions that are errors by default and that a warning's name
  allows (`wf_warning_allows`, which reads `-Wno-NAME` too). The preprocessor keeps the state and its pushes, up to 64 deep
  (`wf_pp_pragma_diagnostic_cold`). Where the state changes, it leaves a `WF_TOK_PRAGMA_PACK` coded `BUSTER_WF_PRAGMA_ALLOW_BIT` with the
  whole of it, which lowering keeps above the packing in `eng->pragma_pack`, so it goes with a body wherever the packing does.
  The line can stand anywhere, and lowering takes the token only between two statements of a block or two declarations of the file.
  `wf_place_pragmas_cold` (`compiler/lower_pragma.c`) moves any other one before a tile's structure is read: what it allows
  counts from the beginning of the statement or declaration around it, and what it takes back from the next one on. So within that one
  statement more compiles than with clang, and never less. A header whose pragmas depend on the state that it was entered with isn't
  recorded for replay.
- **Refused:** `redefine_extname`, `ms_struct` (but `off` and `reset`), `clang section` and `clang attribute` fail.
- **Fixtures:** `wf_gates --fixture pragma BUSTER_WF_CC [CLANG]` ([suites](wavefront-checks.md#fixture-suites-5992)), run by `wf_gates`' `self` gate.
  - `weak.c`: weak definitions, objects and undefined references, through `#pragma` and `_Pragma` (also from a
    macro), give clang's `readelf -s` binding, visibility and section kind, and the program linked with `-no-pie`
    prints clang's value.
  - `visibility.c`: hidden, protected and default objects and functions, nested `push`/`pop` including `push(default)`
    inside hidden, `_Pragma` and macro forms, hidden declarations whose definition or reference comes later, a
    function referenced before a later hidden prototype (the undefined symbol stays `STV_DEFAULT`, as clang's),
    tentative declarations, weak plus hidden, aliases, and a body's unbalanced push, give clang's `readelf -s` binding
    and visibility; linking it with `visibility_main.c` (which defines the hidden externs) prints clang's values.
  - `body.c`: the pragmas inside function bodies, with both drivers: a push and its pop in one body, in two and at file
    scope, nested ones, bodies that are never emitted or expanded twice, and names made weak before their declaration. A batch of it at five
    tile targets gives the unit's own object.
  - `visibility_block.c`: block-scope `extern` objects, functions, TLS, dead branches, statement expressions and
    attributes across ordinary, `static`, `static inline`, C99 `inline`, `extern inline` and `always_inline` bodies
    (#6378) on both drivers and in batches at 5 tile targets.
  - `visibility_negative.c`: missing `)`, extra tokens, unknown visibility, and missing operands, in `#pragma` and
    `_Pragma` forms inside live visibility scopes, are ignored as clang ignores them and leave the symbols unchanged.
  - 15 refused units each fail with a diagnostic and leave no object.

## Attributes that change the object (#5572)

`__attribute__((...))` lists are walked item by item (`wf_skip_attr_cold`, `wf_apply_attr_item_cold`); a name may be
spelled `__name__`. Attributes that only advise (`cold`, `pure`, `nonnull`, `format`, `unused`, `deprecated`,
`warn_unused_result`, ...) stay ignored. Those that change linkage, layout, the calling convention or control flow give
clang's object or stop the compile with a diagnostic naming them:

- **`weak` and `visibility` on any declaration.** A file-scope declarator's attributes reach a hook once its name and
  trailing attributes are known (`wf_note_decl_link`, one predicted test of `decl_link_attrs` for every other
  declaration). `weak` sets bit 15 of `ident_ty_extra` (`BUSTER_WF_IDENT_WEAK_BIT`); `wf_build_elf` then binds every
  global symbol of the name `STB_WEAK`, defined or undefined, as clang does when any declaration is weak
  (`wf_apply_attr_weak_cold`, run only when a unit had one); a weak static fails, as in clang. That holds for a name with an
  asm label, whose symbol has the label's name, and for a declaration in a body, whose attributes say nothing of the function
  around it (#6423). `visibility("hidden"
  | "internal" | "protected" | "default")` goes through #5303's per-identifier visibility bits, the attribute taking
  precedence over `#pragma GCC visibility` (`wf_decl_vis`), so `visibility("default")` exports a declaration inside
  `push(hidden)`.
- **In front of a declaration in a body** attributes are among its specifiers, as at file scope, so `aligned` and `weak` there
  count for each declarator (`attr_front.c`). In front of a statement or behind a label they belong to that.
- **`constructor` and `destructor`, with or without a priority**, register the function (`init_fns`); `wf_build_elf`
  writes one 8-byte `R_X86_64_64` entry per function to `.init_array`, `.fini_array` or `.init_array.N` /
  `.fini_array.N` (clang's names) with its `.rela` section; 65535 and above is the default priority, as in clang, and
  a negative one fails.
- **`aligned` on functions** (#5861), on the declaration, the definition or both: each declaration that raises a
  function's alignment appends its name and value (`wf_note_fn_align_cold`), and the largest one counts, as in gcc and
  clang. The loops that call `wf_lower_function` test the list's count for each function; for a listed one
  `wf_place_aligned_fn_cold` flushes what is encoded and pads `.text` with `int3` before the prologue, so labels, the
  symbol, the `.eh_frame` record and relocations take the aligned place without being moved. `.text`'s `sh_addralign`
  is the largest alignment of its functions (at least 16), and `__alignof__` of the name gives the recorded value
  (8 without the attribute, as before). An aligned typedef of a function type aligns what it declares. When the object
  is written, a listed function whose address does not meet its request fails the unit: a declaration after the
  definition, which clang ignores with a warning, or an alias of a less aligned function. The bodies of deferred inline
  functions, and all bodies under `--wf-opt`, are lowered at the end of the unit, so an `aligned` that only a block in
  one of them gives comes too late for a file-scope `__alignof__`. The 1,025th entry in a unit fails.
- **`section("name")` on objects and functions** (file-scope and static local objects, and functions, `sec_objs`, #5572, #5792): `wf_extra_layout_cold` moves each object
  out of `.data`, `.rodata` or `.bss` into its section in declaration order, at its `aligned` attribute's alignment or
  else the largest power of two up to 16 that divides its size (at least its type's alignment, and no padding between
  objects of one type, which `__start_NAME`/`__stop_NAME` walks need). The symbol moves with it (pseudo section
  index `BUSTER_WF_SH_EXTRA | n`), `.rela.data` entries inside it move to `.relaNAME` in a single pass, and the moved
  ranges are compacted out of `.data`, `.rodata` and `.bss` so payloads are not duplicated (#6590). Flags follow clang: `A` for a const object without relocations unless the name is
  `.data*` or `.bss*`, `WA` otherwise; `NOBITS` for a zero object in a `.bss*` section. Functions placed in a custom
  section (`section(".text.hot")`, `section("mysec")`, ...) move out of `.text` into an `AX` section of that name
  (align at least 16, or `aligned(N)`), with their relocations partitioned into `.relaNAME` before
  `wf_fold_local_text_relocs`, their label-address relocations and `.eh_frame` FDEs targeting a local `STT_SECTION`
  symbol for that section, and `section(".text")` keeping the function in `.text`. Mixing a function and an object in
  one section, naming a reserved non-executable section on a function, and `section` on a thread-local object fail.
- **`alias("target")` on objects** (#5855; global or static target, scalar, array, struct or thread-local): the name
  is bound with its own declared type and gets a symbol only when something names it, so an alias that nothing uses
  leaves the symbol order as it was. `wf_build_elf` then defines the symbol at its target
  (`wf_object_alias_target_cold`), which may be defined later in the unit or be an alias itself. Refused with a
  message: a target the unit does not define under that assembler name (a target with an `asm` label included, which
  clang accepts by its label), a cycle, a function as the target, a thread-local mismatch, a name that is also defined
  or initialized, and one name with two targets. `extern __typeof(f) g __attribute__((alias("f")))` (musl's
  `weak_alias`) declares a function, as a function typedef does, and the name takes its target's signature
  (`wf_bind_fn_typedef_decl_cold`). On a block-scope
  declaration `alias` is ignored, as in clang.
- **`ifunc("resolver")`** is an alias entry (`WfSymAlias.is_ifunc`) materialized as an `STT_GNU_IFUNC` symbol at the
  resolver's address; the object then says `ELFOSABI_GNU`, as LLVM's does. A resolver not defined in the unit fails.
- **`cleanup(fn)`** on automatic locals: `fn(&var)` runs, innermost variable first, on every way out of the scope
  (`wf_cleanup_*_cold`): the block's closing brace, `return` (after the value is computed; rax, rdx, xmm0 and xmm1, or
  st(0), are kept in a 48-byte frame slot across the calls), `break` and `continue` (the variables in braced blocks
  inside the loop or switch), `goto` (those whose scope the label is outside of, found by scanning the function body
  for the label: a brace depth below the variable's between the goto and the label, or a label before its
  declaration), and falling off the function's end. The variable always gets a frame slot. A function without the
  attribute pays one predicted test of `cleanup_count` at each closing brace and return. `cleanup` also works in a
  `for`-loop initializer (ending when the loop finishes or is exited) and in a statement expression (running after the
  yielded value is captured and before control leaves the expression). `cleanup` on a static or extern, more than 512 in
  scope at once (arrays of variable length, whose scopes end the same way, included), a computed `goto` whose targets
  are not all inside the cleanup scope and a returned vector wider than 16 bytes fail. The optimizing path's IR builder
  refuses a function with one (`wf_sink_decl_has_cleanup`), which then takes the `-O0` lowering.
- **`mode(QI | HI | SI | DI | TI | byte | word | pointer | unwind_word)`** on a typedef of an integer type gives the integer type of
  that size with the same signedness (`TI` is `__int128`); other modes, `mode` on a non-integer type and `mode` on a
  declaration other than a typedef fail.
  On Linux x86-64, `unwind_word` produces `long` or `unsigned long`, with 8-byte alignment. `unwind_mode.c` checks
  the public Clang `<unwind.h>` types and both attribute spellings in hosted and freestanding builds (#6788).
- **`overloadable` and `unavailable`** (`lower_overload.c`, #6927): Clang's function overloading in C (needed by
  hosted `<tgmath.h>`). Functions declared with `overloadable` share a lazy overload set keyed by base name (at file
  and block scope) and emit Clang's Itanium-mangled symbol names (`_Z`/`_ZL` with base-36 substitutions), while at most
  one unmarked overload keeps its unmangled name and `__asm__` labels override either. Calls (direct, parenthesized,
  `&f(...)`, and unevaluated `sizeof`/`__typeof__`/`_Generic`) rank viable candidates by Clang's C conversion tiers
  (exact, multi-level qualification adjustment, integral/floating/complex promotion, standard conversion, pointer-to-`_Bool`,
  complex/real, C `void *` to `T *`, `...`, and C-extension qualifier-drop/incompatible pointers) and refuse no match,
  ambiguity, `unavailable` winners, missing prototypes, mismatched redeclarations, duplicate definitions, and
  non-function targets. Units without these attributes allocate no overload table and execute no extra hot-path code.
- **Refused:** `ms_abi`, `vectorcall`, `naked`, `weakref`, `interrupt`, `ms_struct`, `target_clones`,
  `no_caller_saved_registers`, `preserve_most`, `preserve_all`, `preserve_none`, `ext_vector_type` and
  `address_space` fail with `'NAME' attribute is not supported`. `regparm`, `stdcall`, `fastcall` and `thiscall` do
  nothing on x86-64 and stay ignored, as does `scalar_storage_order`, which clang ignores; `transparent_union`
  (glibc's `__SOCKADDR_ARG` under `_GNU_SOURCE`) stays ignored too, a union of pointers being passed as one pointer
  either way.
- **Fixtures:** `wf_gates --fixture attributes BUSTER_WF_CC [CLANG [BUSTER_LD]]`, run by `wf_gates`' `self` gate:
  `linkage.c`'s weak, visibility and ifunc symbols equal clang's per `readelf -s`, and the program linked `-no-pie`
  with `linkage_main.c` (which overrides the weak definitions and leaves weak references undefined) prints clang's
  values; `sections.c` adds clang's sections (name, type, flags); `alias.c`'s object aliases have clang's symbols and
  print clang's values linked with `alias_main.c` from either compiler, and a batch of units with and without the same
  aliases, pooled and not, gives each unit's own object; `fn_align.c`, linked with GNU ld and buster-ld, puts every
  function at its alignment with clang's `__alignof__` and results, one `.eh_frame` record each, the same object at
  eight tile targets, and batches whose units ask for different alignments; `kr_attrs.c` checks that `weak`, `aligned(256)`,
  `visibility("hidden")` and `section("sx")` before the first old-style parameter declaration attach to the function
  as in clang; `overloadable.c`'s mangled symbols match clang's; 60 refused units fail naming the attribute or overload
  error and leave no object. The value fixtures `attr_cleanup.c`, `attr_init.c`, `overloadable.c` and `tgmath_ctrl.c`
  print clang's values at every tile target.

## GNU C vectors: `vector_size` and what a vector can be an operand of (#5573)

**Where it stands decides what it applies to,** as in clang. Among the specifiers, in front of the type or behind it, it makes the
type that every declarator starts from, so `int __attribute__((vector_size(16))) *p` is a pointer to a vector. Behind a declarator,
or in front of a later one of a list, it belongs to that declarator alone and applies to its whole type:
`int *p __attribute__((vector_size(16)))` asks for a vector of pointers and is refused, where gcc takes the pointer to a vector.

- **Reading it.** `wf_read_attr_cold` gives the bytes that a list asks for to who passes a `WfAttrOut`, and that reader of a type gives them
  to `wf_type_vector_cold`: the reader of specifiers (`wf_read_spec_list_cold`), the one of declarators and B1's own
  (`wf_b1d_take_attributes`). Everyone else calls `wf_skip_attr_cold`, which refuses it. So a new place for attributes can't lose one, as all but a typedef at file scope did.
- **What it costs a type without one.** The loop over members runs for every structure of every header and has no register to spare, so the
  size and the alignment that attributes in front of a member ask for are one word there, with one test. Variables of their own, there and
  in the readers of specifiers before #6696, and a second function around the reader of attributes made `buster-opt` execute 0.4% more
  on Lua and 0.3% more on musl.
- **Sizes:** a positive multiple of the element's with a power of two of elements, as gcc has it, and at most 4,096 bytes, since a
  vector's alignment is its size. The argument has to be an integer constant expression that both compilers take:
  `(8, 16)` and `(int)(8.5 + 7.5)` are refused.
- **Elements:** integers but `_Bool`, and real floating types. An `enum` counts as its integer type, as in gcc. Refused are pointers,
  arrays, functions, structures, complex and `_Atomic` types and vectors.
- **An error in a structure's body or in a prototype** that nothing uses isn't found, as every other error there, since those are read
  when they are needed.

**Operands.** `wf_vector_operands_invalid_cold` has the rule for both emitters and for the typer:

| Beside the vector | Taken |
| --- | --- |
| another vector | one of its size, whatever its lanes, as clang does. A shift's count needs as many lanes; `%`, shifts and bitwise operators need integers |
| an integer, for integer lanes | one that is no wider than a lane, or a constant that a lane holds, signed or not: `v + 1L`, `v & 0x80000000` |
| a floating value, for floating lanes | one of the lanes' type or a narrower one, or a constant that a lane holds exactly: `f * 2.0`, but not `f * 0.1` |
| an integer, for floating lanes | one whose type the significand holds, or a constant that a lane holds exactly |
| a floating value, for integer lanes | one of a lane's size, which clang converts |
| the count of `v << s` | any integer; and `s << v` makes every lane of any integer `s` |

- **A scalar that has to be a constant** is an immediate, or its tokens are read again (`wf_check_lanes_cold`), since a floating
  constant's value is only in the code by then. The emitter leaves a mark, and `wf_eval_expr` checks its whole expression at its end if
  there is one: any more use of the operator's place inside that walk costs its loop a register. B1 leaves an expression that isn't an
  immediate to `-O0`'s copy of the reader, by `unread`, and keeps its own code. An operand of `sizeof` isn't checked for this.
- **Without a cast** a vector becomes another of its size and nothing else, in an assignment, an initializer, an argument, a result and
  `?:` (`wf_record_value_invalid_cold`). `wf_emit_explicit_cast_cold` is the cast's own function, and the only one that makes an integer
  of a vector: `wf_emit_cast_cold`, which every other conversion uses, refuses that. `wf_type_conditional` has the rule for `?:`, which
  both emitters and the typer ask. clang also takes a scalar there, for every lane,
  and a vector of one element where a scalar stands; gcc refuses both, and so do we.
- **Refused, too:** `!v`, `v && w`, `~` of floating lanes, and a vector as a condition or in `switch`.
- **Sizes above 16 bytes** are objects in memory for both emitters, which compute them in pieces of 16. They are passed and returned in
  memory above 64 bytes, as clang does.

**The value fixtures.** Each prints sizes, alignments or a hash of the lanes against clang; the groups `vector_places` in `gates_values.c`
have the refusals.

- `vector_places.c`: `vector_size` in every place of a declaration and of a type name, at file scope, in blocks and in
  declarations whose initializers are longer than a tile (#6458), and the scalars that may stand beside a vector.
- `vector_large.c`: vectors of 128, 256 and 4,096 bytes in every operator, in calls, and as aligned objects and members.
- `complex_to_scalar.c`: complex values where 14 real types stand without a cast, in initializers, assignments and arguments.
- `record_layout.c` also has members with an attribute in front of their declarator or behind its `*`.

## Record layout (#6117, #6118, #6119)

`wf_parse_struct_body_cold` places each member as it reads it, by clang's rules (gcc's too except where noted):

- **Members** (`wf_place_member_cold`): `packed` on the record or the member drops the alignment of the member's type, an aligned
  typedef's included; the member's own `_Alignas` or `aligned` raises it again; `#pragma pack(N)` caps the result. It is the same for
  scalars, for a struct or union defined inside the record and for an anonymous one.
- **A declarator in parentheses, or with an attribute in front of it or behind its `*`** (`wf_parse_member_cold`, #5573): the
  attribute counts for that member alone, as in `int a, __attribute__((aligned(16))) b, c;`. The usual declarators don't get there.
- **Bit-fields** (`wf_place_bitfield_cold`): one that would cross its type's storage unit starts the next, unless it is packed or any
  `#pragma pack` is in force. A packed one has alignment 1, but under `#pragma pack(N)` its type's, at most N. An unnamed one
  doesn't align the record. A union grows by the bytes that the bits need, not by the unit.
- **What an access of a bit-field covers** (`wf_end_bitfield_run_cold`): its type's storage unit, if that stays inside the run.
  A run is what C17 (3.14) makes one memory location: bit-fields without another member or a field without a width between
  them. Beyond it a second thread may write at the same time
  ([#6255](https://github.com/buster14a/buster/issues/6255)). The end of the run is known at the next member or at `}`, and then a
  field whose unit leaves the run gets fewer bytes. The unit's bytes in the run are cut into parts of 4, 2 and 1, and the
  field has the part that it is in, or, if it is in two, its own bytes. Fields side by side so have equal accesses: a load
  waits when a narrower store has written a part of its bytes just before. The type word has the bytes
  (`wf_ty_make_narrow_bitfield`), and the field's offset is the access's first byte.
  `buster-wf --test` (`wf_test_bit_field_words`) goes through every field that a type word can hold: it must read back as it was
  written, no other may have the same word, and `-O0`'s loads and stores must take the bytes that it says. `wf_opt_b1_test`'s
  `[bit-fields]` suite holds the layout of 9,988 records against the ABI and the run, and B1's accesses against the layout.
- **The record**: its own `aligned`, before or after the body, isn't capped by `#pragma pack`.
- **`packed` after the body** must be known before the first member, so `wf_body_packed_after_cold` finds the closing brace, 64 token
  kinds at a time, and reads the attributes behind it. Bodies that are deferred (M2.5b) have none.
- **`packed` on an enum**, in front of its tag or behind its body, picks the smallest integer type that holds its constants
  (`wf_enum_type_for_cold`, #6691). They stay `int` where `int` holds them all. `aligned` in either place is the type's, as in clang,
  so later uses of the enum have it too; gcc ignores it there.
- **Attributes of a nested type** stand between `struct` and `{`, after `}`, or in front of the member's declaration; the last are the
  member's, not the type's. clang applies them to an anonymous member too, gcc ignores them there. `struct T { ... };` without a
  declarator declares a type and no member.
- **Kept out of the member loop**: a plain member takes only its type's alignment (`wf_place_member`). Requests, packing, bit-fields
  and nested bodies are functions of their own, because their state in the loop spilled its registers, 25 instructions a member.
- **A deferred body that needs another one** (`struct S2 { char a[sizeof(struct S1)]; };`) parses it inside itself, so a chain of
  them nests, and the caps on parentheses and braces start again in each. `wf_materialize_struct_cold` bounds the stack instead
  (#5443): past 512 KB `wf_stack_room_cold` looks up the stack's limit and raises the soft one to 64 MB, as far as the hard one
  allows. With less than 4 MB of that left, or half of a limit of 8 MB or less, the compile fails with `struct definitions that need each other nested too deeply`.
  **The engine needs a stack of 8 MB**, the usual limit, and lowers on the main thread. With less, the check still refuses most
  such chains, but a unit nested near the caps can overflow the stack, with a deferred body or without one.

## Explicit hard-limit failures

Every fixed capacity across `src/buster/compiler/{engine.h,lex.c,intern.c,pp.c,lower_c17.c,lower.c,encode.c}` (floating and integer literal pools, macros, hide-set pool, header cache, pragma-pack stack, string pool, structs/unions, struct fields, arrays, function signatures and `BUSTER_WF_MAX_PARAMS`, undo log, control frames, goto labels, switch cases, label data fixups, symbol aliases, section buffers, `label_off`, `patches`, `relocs`, `syms`, and dynamic `__LINE__` slots) sets `eng->failed = true` and `eng->fail_reason` via `wf_fail_cold` instead of silently dropping or clamping data.

### Type, object, frame and `.bss` size limits (#5311)

Sizes and offsets live in 32-bit records (`WfStructInfo.size`, `WfStructField.byte_off`, `WfArrayInfo.total_bytes`,
`WfObjSym.value` and `.size`), so layout computes them in 64 bits and refuses what the records cannot hold. Below
these limits `sizeof`, `offsetof`, member offsets, symbol sizes and `.bss`/`.tbss` placement match clang; at a limit
the compile stops with exit 1, a `fatal error: wavefront compile failed` message and no object:

| What | Accepted | Message |
| --- | --- | --- |
| A type or object (struct, union, array, member offset) | below 2^31 bytes (largest `char[0x7fffffff]`) | `type or object size reaches 2^31 bytes` |
| An array dimension | below 2^31 | `array dimension reaches 2^31` |
| A function's frame below `%rbp` | below 2^31 - 16 bytes | `local frame reaches 2^31 bytes` |
| `.bss`, `.tbss` | at most 2^32 - 16 bytes each | `.bss or .tbss passes 2^32 - 16 bytes` |
| Array dimensions in a row, in one declarator | 16 | `a declarator with more than sixteen array dimensions in a row is not supported` |

`wf_parse_decl_item_cold` reads every declarator (#6202) and refuses the seventeenth dimension in a row, a 65th in all, and more than the
63 parentheses inside one another that C17 5.2.4.1 asks for ([#6078](https://github.com/buster14a/buster/issues/6078)). buster-opt's capture of signatures drops it: `-O0`'s reader refuses the
prototype when something names it.

**Common declarators are read without it.** `wf_check_declarator`'s comment lists their shapes. The sanitizers' drivers, and any built
with `-DBUSTER_WF_CHECK_DECLARATORS=1`, ask the reader about each of them too and end if the two differ.

**C17 5.2.4.1's counts** ([#5607](https://github.com/buster14a/buster/issues/5607)). `limits.c` has each at C17's number, and the rows
`wf_vl_limits` the last that is taken and the first that isn't:

| What | C17 | Accepted | Message |
| --- | ---: | ---: | --- |
| Pointers, arrays and functions in a declarator | 12 | any number of pointers, 16 dimensions in a row | as above |
| Parameters of a function | 127 | 128 | `function parameter count exceeds BUSTER_WF_MAX_PARAMS` |
| Arguments of a call | 127 | 128 | `call argument count exceeds BUSTER_WF_MAX_PARAMS` |
| Parameters of a macro, `...` included | 127 | 128, in C++ 256 | `a macro has more than 128 parameters`, where it is first used |
| Struct and union definitions inside another | 63 | 63 | `struct nesting depth exceeded` |

An array for each parameter has `BUSTER_WF_MAX_PARAMS` entries, or `BUSTER_WF_IR_MAX_ARGS` where only the IR is known, never a number of its own: `buster-opt`'s calls had 64, 72 and 80, and
one of them would have been written past its end.

C17 requires 65,535 bytes in an object. Before the checks, structs from 512 MiB and arrays from 2 GiB compiled with
exit 0 to wrong sizes and offsets. The checks are `wf_checked_size`, `wf_array_dim`, `wf_frame_sub` and
`wf_section_end` in `compiler/engine.h`; struct layout keeps its running bit offset in 64 bits. `.data`, `.tdata`
and `.rodata` are bounded by their buffers first. Constant-subscript and pointer-arithmetic displacements are #5310.
