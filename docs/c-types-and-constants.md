# C types and constant expressions

Two contracts for the wavefront engine ([#4961](https://github.com/buster14a/buster/issues/4961)): what a type is, and
what a constant expression is. Each rule gets one implementation, which every reader, the typer, the evaluators and the
lowering use. [The slices](#the-slices) at the end split the work.

Status, on December 30, 2026: every slice is built.

- **Built:** the test matrix, [`wf_sema`](https://github.com/buster14a/buster/pull/6200) (slice S0), and T1:
  `compiler/type.c` has contract 1's rules, and this document says what T1 found that the plan didn't have.
- **Built:** T2, the one reader of declarators and the modes of a reading. "One reader per grammar", "Evaluated, or only read" and
  "Limits" say what it found that the plan didn't have.
- **Built:** T3, the one reader of specifiers and its table. "Specifiers (#6202)" in the
  [language guide](commands/wavefront-language.md) has its rules and its test.
- **Built:** `WfReal` and its functions, `c_wavefront_number.{h,c}` ([#6274](https://github.com/buster14a/buster/issues/6274)).
  The lexer, today's folding and both interpreters use them, so C1 finds them there.
- **Built:** **C1**, constant values, their facts and the arithmetic, in `compiler/constant.c` and
  `compiler/integer.c`.
- **Built:** **C2**, one reader of constant expressions, in `compiler/lower_constant.c`: every static initializer's value
  comes from it.
- **Built:** **C3**, the contexts, which `wf_const_int_cold` has as a table, with the same reader.
- **Built:** **C5**, one walk through an initializer at `-O0`, in `compiler/lower_initializer.c`.
- **Built:** **T4**, one rule for a name that is declared again, in `compiler/lower_entity.c`.
- **Built:** **C4**, one typer for what isn't evaluated, and **T5**, C17's limits on parameters, dimensions and nested definitions.
- **Built:** **O1**, [buster-opt's types](#buster-opts-types), and **O2**, [its constants and
  initializers](#buster-opts-constants-and-initializers): it has no reader of its own any more.
- **Proposed:** the other C interfaces here.
- **Checked:** what this document says about clang 23.1.8 and gcc 13.3, what it says the engine does today (at
  `1889e56db`), and the counts in [Evidence](#evidence).
- **Not measured:** what any of it costs. Each slice has to pass the 9700X's 1% gate, and [Cost](#cost) says where to
  look.

[C semantics as class bytes](c-semantics-bytes.md) is about how fast such rules can run over many nodes at once. This
document is about what the rules are and where a type is kept. The class byte there is a function of the type word
here, and the type id there is the word and the code of the unqualified type.

Paragraph numbers are C17's (N2310). "Refused" means a message and no object.

## Why

One rule has several copies today:

| Rule | Copies |
| --- | --- |
| What a declarator declares | one, `wf_parse_decl_item_cold`: at `-O0` since T2, in buster-opt since O1 |
| What the specifiers mean | the phrase reader's table (`wf_fs_read_phrase`) and a second loop |
| Whether two types match | `==` on type words, `wf_generic_types_match_cold`, `wf_fnptr_types_compatible_cold` |
| The type of `?:` | `wf_expr_tern_reduce_cold` in evaluated code, the typer elsewhere until C4, and buster-opt's |
| An integer constant's value | `wf_eval_const_expr_named_cold` and the reader of `lower_constant.c`. `wf_opt_eval_const_leaf`, until O1 |
| A static initializer's value | until C2: `wf_ac_*` for addresses, `wf_float_init_*` for floating values, the integer evaluator for the rest |
| Where an initializer's values go | until C5 four walks: static objects, automatic objects, element counts, buster-opt; since then `wf_init_next`, and buster-opt's until O2 |

A fix goes into one copy. #6008, #6041, #6042, #5960, #5983, #6011 and #6052 each fixed one, and #6064 had to add
`_Generic` to every evaluator and again to buster-opt. `wf_sema` puts each form in each place. Of its 22,548 cells,
`buster-cc` gets 13,052 right, compiles 2,082 to a wrong value, accepts 6,024 that it should refuse and refuses
1,384 that it should accept.

## Decisions

The owner's, which this document follows:

| Question | Decision |
| --- | --- |
| How a type is known | An interned number where the type word isn't enough. The 24-bit word stays, for code generation |
| Integer constant contexts | Fold what clang folds, and mark each fold as an extension |
| Where clang and gcc differ | clang's answer, unless C17 settles it or GNU C defines the extension |
| A function type's return type | Loses its own qualifiers, as C17 (DR 423) and gcc have it; clang keeps them |
| The typer | Merged into the evaluator last |
| buster-opt | In the last slices |

## What the target and the host decide

The engine writes code for x86-64 Linux and runs there. AArch64 Linux is to become a second target, and Arm, macOS and
Windows are to become hosts. The two contracts hold for all of them, and what differs has a name.

**The target decides these.** The first of T1 and C1 puts them into `compiler/type_target.h`, with x86-64 Linux's
values. They are constants, because the engine is built for one target, so no path gets a test.

| `BUSTER_WF_TARGET_` | Says | x86-64 Linux | AArch64 Linux | Windows x64 |
| --- | --- | --- | --- | --- |
| `LONG_BYTES`, `POINTER_BYTES` | sizes | 8, 8 | 8, 8 | 4, 8 |
| `CHAR_UNSIGNED` | the sign of plain `char` | 0 | 1 | 0 |
| `SIZE_T`, `PTRDIFF_T` | the types of `sizeof` and `p - q` | `unsigned long`, `long` | the same | `unsigned long long`, `long long` |
| `UINTMAX_T`, `INTMAX_T` | the types of `#if` | `unsigned long`, `long` | the same | `unsigned long long`, `long long` |
| `WCHAR_T` | the type of `L'x'` | `int` | `unsigned int` | `unsigned short` |
| `LONG_DOUBLE` | the format of `long double` | `WF_REAL_F80` | `WF_REAL_F128` | `WF_REAL_F64` |

**A format is not a type.** On Windows x64 `double` and `long double` have one format. They stay two types all the same,
and `long double` has the higher rank. So no rule asks for a format to match or to rank types.

**No host decides how a floating value is held.** clang has no `__float128` when it builds for Arm, macOS or MSVC's
ABI, and `long double` has other formats there. So nothing that ships names these two types. A constant is a `WfReal`, and
`c_wavefront_number.{h,c}` hold its two wide formats in integers:

```c
typedef enum WfRealFormat
{
    WF_REAL_F32,
    WF_REAL_F64,
    WF_REAL_F80,  // x87's
    WF_REAL_F128, // IEEE binary128
} WfRealFormat;

// A floating value. Its type says which member it is, so keeping a value never converts it.
typedef union WfReal WfReal;
union WfReal
{
    float f32;
    double f64;
    WfF80 f80;   // its significand, and its exponent with the sign
    WfF128 f128; // its two halves
};

WfReal wf_real_parse(WfRealFormat format, const char* text, const char** end); // rounded once, from the digits
WfReal wf_real_convert(WfRealFormat from, WfRealFormat to, WfReal a);
WfReal wf_real_from_int(WfRealFormat to, __int128 a, bool is_unsigned);
// Whether it fits. If not, the type's nearest value, and 0 for a NaN, as clang folds it.
bool wf_real_to_int(WfRealFormat from, WfReal a, uint32_t bits, bool is_unsigned, __int128* out);
WfReal wf_real_binary(WfRealFormat format, WfRealOp op, WfReal a, WfReal b);                      // + - * /
WfReal wf_real_fma(WfRealFormat format, WfReal a, WfReal b, WfReal c);                            // a * b + c
void wf_real_complex_mul(WfRealFormat format, const WfReal a[2], const WfReal b[2], WfReal out[2]);
void wf_real_complex_div(WfRealFormat format, const WfReal a[2], const WfReal b[2], WfReal out[2]);
WfReal wf_real_negate(WfRealFormat format, WfReal a);
WfRealOrder wf_real_compare(WfRealFormat format, WfReal a, WfReal b);  // less, equal, greater or unordered
void wf_real_store(WfRealFormat format, WfReal a, uint8_t* bytes);     // as an object has it, x87's padding 0
```

**Each function gives one result for one input, on every host:**

- **Rounding** is to nearest, ties to even, once for each operation and to that operation's format. Nothing is kept more
  precisely in between, and subnormal values stay as they are.
- **NaNs** are as clang and gcc fold them. An invalid operation gives the positive quiet NaN without a payload, not x86's
  negative one ([#6266](https://github.com/buster14a/buster/issues/6266), which `nan_fold.c` tests). A NaN operand is
  passed on and made quiet, the first one if both are NaNs. In one case only clang is followed: gcc gives an invalid
  product or quotient of operands with different signs, such as `-0.0 / 0.0`, a negative NaN.
- **Nothing outside counts:** not the caller's floating-point environment, not the locale, and not the C library. The
  integer code reads none of them. The host's own arithmetic, which reads short literals of type `double`, does depend on the
  rounding mode, so a compile runs in the default one: Linux starts each program with MXCSR and
  x87's control word at their defaults, whatever the caller set, and neither driver ever changes them. Nor can it change the
  locale from `"C"`: `wf_cc_glibc.allow` has no `setlocale`. `wf_gates --only number` checks both.
- **Literals** are rounded once, from all their digits to their own type, also a hexadecimal one with more digits than the
  type (6.4.4.2p3 leaves a decimal one more room). Too large a value is an infinity. Of the text, a literal takes what
  `strtod` would: `1e+` ends behind the `1`.
- **Conversions** are rounded once too, straight from the one format or integer to the other. A same-format conversion
  leaves the bits alone, a signalling NaN's too, and any other makes a NaN quiet and keeps the payload bits that fit. To an
  integer the fraction is dropped, and `wf_real_to_int` says whether the type holds the rest. If not, it gives the nearest
  value that it does hold, or 0 for a NaN, and the caller decides, because C leaves that open (6.3.1.4p1).
- **Complex `+` and `-`** go by parts, and so do `*` and `/` by a real operand, which has no imaginary part. **`*` and `/`
  of two complex values** are clang's, step by step, each step rounded to the format:
  - `(a + bi) * (c + di)` is `ac - bd` and `ad + bc`.
  - `/` first divides `c` and `d` by the power of two of the larger one, so that `cc + dd` neither overflows nor vanishes.
    The parts are `(ac + bd) / (cc + dd)` and `(bc - ad) / (cc + dd)`, and the same power corrects them.
  - Only if both parts are NaNs, infinities and zeros are looked at as in C17 G.5.1: an infinite factor gives an infinite
    product, for example.

  gcc rounds the exact result once instead, so its last place can differ.
- **`wf_real_store`** writes the target's bytes, the lowest first: 4, 8, 10 with six zeros behind them, or 16.

**They are for translation time alone,** where the default modes are in effect (F.8.2). Whether evaluated code may be
folded at all under `FENV_ACCESS` (F.8.4) is the lowering's question.

**The functions are integer code on every host,** also for `float` and `double`. So there is one implementation, and nothing
to agree on between hosts.

**On an x86-64 Linux host these values changed:**

- `float` literals: they were rounded twice ([#6263](https://github.com/buster14a/buster/issues/6263)).
- Literals of more than 255 digits: they lost the others with the exponent.
- Complex `*` and `/`: they were computed in `long double` by the textbook formulas.
- The padding of a `long double` in a long run of small integers: it wasn't set.

**Why the code is our own.** Two libraries with licenses that fit were looked at first:

| | Berkeley SoftFloat 3e | compiler-rt of LLVM 23.1.8 |
| --- | --- | --- |
| License | BSD, three clauses: its notice goes with every binary | Apache-2.0 with LLVM's exception, as here |
| binary128 | all four operations, comparisons and conversions | the same |
| x87's format | the same | none of its arithmetic: it is the processor's |
| `__int128` | no conversions | to and from both formats, for x87's through the host's `long double` |
| NaNs | by the processor that it is built for, none with these rules | these rules |
| Literals, complex values | none | complex values, for the types that the host has |
| To take over | 62 `.c` files, 8,221 lines with their headers | 38 files, 3,314 lines, for binary128 alone |

Either way the literals would have stayed to write, with integers of 21,000 bits and the rounding to every format. Once a
value can be rounded, an operation is 20 to 40 lines more. All of it is 1,000 lines.

**The tests** (`wf_gates --only number`, [guide](commands/wavefront-checks.md#floating-constants-wf_number_test-6274)):

- `wf_number_test` compares 21 million results with x87, SSE, libgcc and glibc, bit for bit: decimal and hexadecimal ties,
  signed zeros, infinities and NaNs, and both sides of the least normal and of the least subnormal value, in each format.
  A host without the formats has to get the same hash of all results. Built for AArch64 and run under QEMU, it does.
- Both drivers, built with a `long double` of 64 bits, write the corpora's objects byte for byte.

## Contract 1: types

### The same, compatible, variant

1. **Two types are the same** when their canonical types are. A tagged type is known by its declaration, never by its
   tag. So an `enum E` in an inner block is another type than an outer `enum E`.
2. **A variant** is a type with an `aligned` or `may_alias` of its own. Its canonical type is the plain one.
   `typedef int T;` can be repeated as an `aligned(64)` `int`.
3. **Compatible is a weaker rule** (6.2.7): an array of unknown or variable size with any of its element type, a
   function without a prototype with some that have one, an enum with its integer type. `_Generic`, redeclarations and
   pointer conversions ask for it. Repeating a typedef asks for the same type (6.7p3): both compilers refuse
   `int (*)[]` and then `int (*)[3]`.

### The word says how, not which

The 24-bit type word (`BUSTER_WF_TY_*`) says how a value is held: its size, class, pointer depth, struct or array
number. **Equal words mean equal size, natural alignment and passing class, and nothing else.** An `int` and an
`enum E` have one word, and so have an `int *` and a pointer to an `aligned(64)` `int`.

- **No code compares words to decide whether two types match.** That is `wf_type_same`'s and `wf_type_compatible`'s
  answer.
- **What the lowering computes on a word** must be the word of the type that C's operation gives. Where the word can't
  say it, as for the `*` of a `void *` or the step of a pointer to an array of variable length, the lowering takes the
  full type: from the name, the member or the signature, or from [the walk](#one-walk) over the operand. Or it refuses
  by name.

A run-time `?:` took its true arm's word before T1. So `(c ? ip : vp) + 1` stepped 4 bytes where both compilers step 1,
and `*(c ? (void *)0 : ip)` loaded one byte ([#6148](https://github.com/buster14a/buster/issues/6148)). Both drivers ask
`wf_type_conditional` now, with the operands' words. Two types that share a word, such as `long *` and `long long *`,
still give the first one, where a constraint is violated (6.5.15p3) and both compilers go on with `void *`.

### A type in the engine

```c
// A type: how a value of it is held, and what the word leaves out.
typedef struct WfType WfType;
struct WfType
{
    uint32_t word; // BUSTER_WF_TY_*
        uint32_t code; // in place: the qualifiers of its levels; or BUSTER_WF_TYPE_ROW and the number of its row
};
```

A **level** is a pointer's depth, as `WfTyEx` has it today: level 0 is the type itself, level 1 what it points to. An
array is on its elements' level. A function type is on its return type's.

A type is **in place** when all of these hold:

- Its word tells its shape: up to seven pointers to an object type or four to a function, and none of the kinds that
  rows are for.
- Each `const` and `volatile` is on levels 0 to 3, and each `restrict` on levels 0 to 2. So `int ****` and
  `const int ***` are in place, and `const int ****` isn't.
- Nothing is qualified behind a pointer to an array or a function.

The code then has 12 bits: from the lowest, four for `volatile`, four for `const`, one for types that share a word, and
three for `restrict`. The bit between them is set for `long long`, which has `long`'s word, and for `signed char`, which
has plain `char`'s. Which types share one is the target's choice. On Windows x64 the bit is set for `long`, which has
`int`'s word, and for `long double`, which has `double`'s. Where plain `char` is unsigned, it is set for
`unsigned char`. **Any other type has a row.** Every container uses this one test, so each type has one spelling.

**Rows are for**

- enums, `aligned` variants, and atomic structs and pointers. `may_alias` has none, since
  [nothing asks for it](#alias-classes);
- more pointers, or qualifiers on a deeper level, than fit. The word of a pointer with too many levels points to a struct
  number that stands for the pointer behind it;
- qualifiers behind a pointer to an array or a function;
- and anything built from one of these, but for a function's parameters, which its signature holds.

Not for structs, unions, vectors and the three complex types, which have a number in the word. There is one number for
each, however many there are: today the 129th vector type of a unit gets a new one at each mention
([#6193](https://github.com/buster14a/buster/issues/6193)).

```c
typedef struct WfTypeRow WfTypeRow;
struct WfTypeRow
{
    uint32_t word;      // the type's own
    uint32_t of_word;   // what it is made of: a pointer's target, an array's element, a function's return type, a
    uint16_t of_code;   // variant's or a qualified type's plain one
    uint8_t kind;       // WF_ROW_ENUM, _POINTER, _ARRAY, _FUNCTION, _ATOMIC, _ALIGNED or _QUALIFIED
    uint8_t quals;      // its own qualifiers
    uint32_t number;    // an enum's, an array's or function's in arr_info, an alignment
};
_Static_assert(sizeof(WfTypeRow) == 16u, "four rows in a cache line");
```

- **Rows never change.** Whether a struct is complete, its size and members stay in
  `structs[]`, and an enum's integer type beside its row. Nothing like `WfOptType`'s `ptr_cache` comes along.
- **An enum's number is its row's.** One that is used before its body, as GNU C allows, has no integer type yet, so its
  word can't have one: it takes a struct number that is marked as an enum's (`BUSTER_WF_STRUCT_IS_ENUM`). The word is
  read again (`wf_ty_fresh`) wherever a type is used, and has the integer type from the body on. A function that is held
  back or optimized later asks by its own position (`wf_enum_word_cold`).
- **What it is made of is a whole type,** word and code. So `*p`, "without its own qualifiers" and "the plain type of a
  variant" are one load each.
- **A row is found by its content** in a hash like `arr_ht`. The same content gives the same number.

### Where types are held

| Where | Today | After T1 |
| --- | --- | --- |
| Names (`ident_ty_extra`), members (`bf_meta`), undo entries, phrases | word and 13-bit code | word and 15-bit code: in place, or a tag and a 14-bit row number |
| A parameter list being read (`wf_param_pack`) | 19 bits of identifier, 13 of code | 17 and 15. The tag is then the word's sign bit, so `_mm512_movepi32_mask` finds the rows of 16 parameters |
| A signature's parameters (`param_words`) | the word with eight bits of code, or a number in `tyex_far` | the same, or a row: a `void` that isn't a pointer (bit 21 set, bits 4 to 6 clear), which no parameter is, with the row's number in the other bits |
| A row, B1's values | | word and code |

- **No container grows.** `WfFnSig` stays at 64 bytes, `WfStructField` at 20, `WfUndo` at 16, `WfPhraseMemo` at 64 and
  `ident_ty_extra` at 256 KiB.
- **`ident_ty_extra` loses its visibility and weak bits** to a table of its own. Bit 15 says that the name has an entry
  there, and `wf_swap_local_ex` goes on preserving it.
- **17 bits of identifier** are what `BUSTER_WF_MAX_IDENTS` needs. The assertion about it still allows 19, so T1 adds
  `_Static_assert(BUSTER_WF_MAX_IDENTS <= 131072u, ...)` beside `BUSTER_WF_PARAM_ID_MASK`.
- **16,383 rows a unit are enough.** The most that a unit of the corpora needs is 609 ([Evidence](#evidence)). If units
  ever come near, the type's spelling in a parameter list moves to `param_types` and bit 15 of `ident_ty_extra` to a
  bitset of 16 KiB. Codes then have 16 bits, for 32,767 rows.
- **A row's own `const` and `volatile` are in the row,** not in its code. Keeping them in the code, as `tyex_deep`
  does, would leave 4,095 rows, and headers with thousands of `typedef enum X { ... } X, *PX;` come near that.
- **One helper reads a type's own qualifiers.** Three places test bits of `ident_ty_extra` themselves today, in
  `compiler/encode.c`, `compiler/lower_always_inline.c` and `compiler/lower.c`. In a row's code those bits are part
  of its number.

What needs no row, though it isn't in the word either:

- **A function without a prototype.** `int ()` and `int (void)` are two types: both compilers refuse one typedef for
  both. They share an `arr_info` entry today. Its `total_bytes`, 0 for every function type now, will tell them apart. A function's name has no such entry, so its binding says it with a signature number that no signature gets,
  `BUSTER_WF_FUNC_OPEN_SIG`.
- **An array of 0 elements,** which GNU C has and which isn't one of unknown size. The count in `arr_info` is 0 for `[0]`
  and for `[]`, but each has a number of its own, whose entry in `arr_ht_slots` says which it is
  (`BUSTER_WF_ARRAY_NONE`). So the word alone tells them apart, also where the lowering has nothing else. Between the
  declarator and the type, a `[0]` is `BUSTER_WF_COUNT_NONE`.
- **A function's own declaration.** Its binding and its lazy prototype stand for its type until something asks for it,
  such as `__typeof__(f)` or a second declaration. Otherwise every prototype of a header would pay.
- **An array of variable length** ([#5560](https://github.com/buster14a/buster/issues/5560)). Its count in `arr_info`
  is the frame slot that holds its size, or the mark that nothing computes it.
- **What a typedef's own `aligned` asked for.** It is in the upper half of the typedef's binding, and the binding's
  top bit says that it isn't the type's own. A row is made only then. So `__m128i`, which asks for its natural 16, stays
  in place, and functions that return one stay on the fast path.
- **A vector with an alignment of its own,** such as `__m128i_u`, does get a row, whose canonical type is the plain
  vector. It also keeps its struct number in the word, because layout reads the alignment there.

### How long a number lives

Rows have the life of struct, array and signature numbers: they belong to a unit. Today's `tyex_deep` and `tyex_far`
live as long as the engine, so a unit can be refused because of the units before it
([#6194](https://github.com/buster14a/buster/issues/6194)).

| Event | What happens to rows and numbers |
| --- | --- |
| A new unit | Rows above the predefined ones are dropped and their hash slots cleared, as `arr_ht_slots` does for arrays |
| The end of a function | An array type with a frame slot means nothing any more. Its number doesn't come back within the unit, so a signature that has one, as in `typedef int Row[n]; extern void g(Row *r);`, still has a type of variable size. No rule reads the slot of a signature's type |
| Visibility and weak entries | Belong to a unit too: a byte for each name, and a log of them, which gives the names their bytes back |
| A remembered declaration phrase | Lives as long as the engine, so it holds a type in place, or "the type of its first name" where that is the declared type as it stands: `T x;` and `T f(int);`. Not `T x[4];`, and not `T f(int);` when `T` has qualifiers of its own. No other phrase with a row is remembered |
| A header replay | Holds tokens and macros, no types |
| The recorder | Writes rows to a section of their own, and gives members their qualifiers, which `WfRecField` has no room for today. The record version goes up |
| The table is full | Refused by name, counted per unit |
| Output | No number reaches an object, an order or a message |

**Parity.** A cold process for each unit, and a warm batch in given, reversed and shuffled order, with headers on
demand and in full, give the same objects. New fixtures: neighbouring units in which one number means different types, and a batch
whose types pass the cap together though no unit does. Leaving out any one rollback, the hash slots included, must fail
a fixture.

### The rules, once each

```c
WfType wf_type_pointer_to(WfEngine* eng, WfType t);
WfType wf_type_target(const WfEngine* eng, WfType t);                 // what `*` designates
WfType wf_type_qualify(WfEngine* eng, WfType t, uint32_t quals);
WfType wf_type_plain(const WfEngine* eng, WfType t);                  // without its own const, volatile and restrict
WfType wf_type_canonical(const WfEngine* eng, WfType t);              // and of a variant, the plain type
WfType wf_type_value(WfEngine* eng, WfType t);                        // reading an object; arrays and functions decay
WfType wf_type_parameter(WfEngine* eng, WfType t);                    // as a signature has it
WfType wf_type_promote(WfEngine* eng, WfType t, uint32_t bit_width);
WfType wf_type_arithmetic(WfEngine* eng, WfType a, WfType b);
bool wf_type_conditional(WfEngine* eng, const WfExprInfo* a, const WfExprInfo* b, WfType* out);
bool wf_type_same(const WfEngine* eng, WfType a, WfType b);
bool wf_type_compatible(const WfEngine* eng, WfType a, WfType b);
WfType wf_type_composite(WfEngine* eng, WfType a, WfType b);
bool wf_type_step_over(WfEngine* eng, WfType target, WfStep* out);    // bytes, or the slot that has them
uint32_t wf_type_own_quals(const WfEngine* eng, WfType t);
bool wf_type_complete(const WfEngine* eng, WfType t);                 // at the position that is being read
```

The typer, the evaluator, the lowering and buster-opt call these. For a type in place, `wf_type_pointer_to`,
`wf_type_target` and `wf_type_plain` are shifts and masks on the code. The lowering often knows only a pointer's word;
`wf_type_step` takes that.

| Rule | C17 | What to watch |
| --- | --- | --- |
| Pointer to | 6.7.6.1 | the depth that the word holds |
| Qualify | 6.7.3 | an array's qualifiers go to its elements |
| Value | 6.3.2.1p2-4 | drops `_Atomic` too; [#6159](https://github.com/buster14a/buster/issues/6159) keeps it |
| Parameter | 6.7.6.3p7, p8, p15 | an array or function becomes a pointer; own qualifiers go, `_Atomic` stays |
| Promote | 6.3.1.1p2 | a bit-field narrower than `int` becomes `int`, also an unsigned one |
| Arithmetic | 6.3.1.8 | the larger real type, complex if either is ([#6165](https://github.com/buster14a/buster/issues/6165)). By rank, never by format. Integers by rank and size: `unsigned int` with `long` is `long`, but `unsigned long` where both have 4 bytes |
| `?:` | 6.5.15p3-6 | null pointer constants; `void *`; qualifiers of both targets; the composite of compatible targets |
| Same, compatible, composite | 6.2.7, 6.7.2.2p4, 6.7.3p10, 6.7.6 | see below |
| Step | 6.5.6 | GNU C: 1 for `void` and functions, 0 for an empty struct ([#6177](https://github.com/buster14a/buster/issues/6177)); none for an incomplete type |

**One reader per grammar.** `wf_parse_decl_item_cold` is the only declarator reader, and `wf_read_specs`
(`compiler/lower_specifiers.c`) the only reader of specifiers, for [B1](#b1s-declarations) too. The phrase reader shares its table.
A reader returns its result, a whole type, and leaves nothing in engine fields.

**The fast paths** are the list in the comment of `wf_check_declarator`: a name behind stars, a parameter that has no more,
a cast, and two forms of arrays at file scope. The sanitizers' drivers ask the reader about each of them as well, and stop
if its answer differs. That covers the gates' corpora and fixtures, so no test has to name the shapes.

**A type name can't fail quietly.** Whatever starts with a type in parentheses is a type name, or an error. The old readers
gave up without a word, and `sizeof(int ()(int))` went on as an expression.

### Rules that needed settling

1. **Function types** drop the own `const`, `volatile` and `restrict` of the return type (6.7.6.3p5) and of each
   parameter (p15). They keep `_Atomic`, which makes another type (6.2.5p27): both compilers refuse
   `_Atomic int f(void); int f(void);`. So a qualified parameter has two types: the name's, which keeps the qualifiers
   for the body, and the signature's, which doesn't.
2. **Qualifying an array** qualifies its elements (6.7.3p9): `const A` for `int A[2][3]` is `const int[2][3]`. So `?:`
   with pointers to `int[3]` and `const int[3]` gives one to `const int[3]`, though 6.5.15p6 compares the two types by its
   letter: gcc and C23 have it so, and clang where the second is spelled `const A`.
3. **Alignment.** A pointer to a variant keeps it, so `_Alignof(*p)` is 64 for an `A *p` whose `A` has `aligned(64)`.
   `?:` with a plain `int *` loses it. For a typedef that is declared twice:
   - The largest alignment that its own declarations ask for counts, 0 for none. So `aligned(1)` beats none, and
     `aligned(4)` on an `int` beats `aligned(1)`, though 4 is natural.
   - It overrides the alignment of the type that the typedef names. `typedef A B` with `aligned(1)` is 1.
   - If no declaration asks, the later one's type has it. `typedef A T; typedef int T;` gives 4, and
     `typedef A *P; typedef int *P;` points to a plain `int`.
   - A `may_alias` on either declaration stays.
   - An array whose elements have a larger alignment than size is refused.

   gcc keeps the first declaration's alignment unless a later one asks for more. Where that differs, clang's answer
   counts.
4. **No prototype.** `int f()` is compatible with a prototype only if promotion leaves each parameter alone and it has
   no `...` (6.7.6.3p15). So `int f(float)`, `int f(short)` and a packed enum are refused after it.
5. **Variable size.** A variable count is compatible with any count (6.7.6.2p6).
   - `_Generic` takes `int (*)[3]` for an `int (*p)[n]`. It refuses `[3]` and `[4]` side by side there, and an
     association whose own type has a variable size (6.5.1.1p2).
   - In a composite type a constant count beats a variable one, and a variable one beats none (6.2.7p3). Of two
     variable ones the first keeps its slot, so that the result can still be stepped.
   - After `int g(int n, int a[n][n]);` and `int g(int, int (*)[3]);`, a declaration with `[4]` is refused.
   - A typedef of such a type can't be repeated (6.7p3).
6. **Pointer steps.** A pointer steps by the size of what it points to: 1 for `void` and for a function, 0 for an
   empty struct, and the slot's value for an array of variable length. A pointer to an incomplete type has no step,
   and adding to it is refused. Today it steps 0 at `-O0` and 1 at `-O2` (#5564).
7. **Vectors.** One type for one element type and count, whatever its alignment. Vectors of different signedness need a
   cast, as GNU C has it; clang converts them without one.

### What a late reading sees

Some text is read late: function bodies in buster-opt, held-back functions, and struct bodies and prototypes that
are stored first and parsed when something needs them. [Names as of the
definition](wavefront-one-front-end.md#names-as-of-the-definition) lets a function that is read late see the names as
they were at its definition. The type tables need the same clock: a position in the log of file-scope declarations.
`eng->now` is the position of what is being read, and "everything" by default.

| What can change after a function | How it is kept |
| --- | --- |
| What a name means: its type, qualifiers and alignment | a new entry in the log. The old one stays |
| An array, function or pointer type that a second declaration completes | a new type or signature number in that entry. No row, `arr_info` entry or signature changes in place |
| Whether a struct is complete, with its size and members | the position where its body was stored, in an array beside `structs[]`, whose entries have to stay at 24 bytes. Parsing the body later doesn't move it. In a block, an entry in the block's undo log as well |
| Whether an enum is complete, with its integer type | the same, in `enums[]` |
| The value of a `const` object | the position of its definition |
| Linkage, `inline` and symbols | as they are at the end of the file |

- **One function compares positions,** `wf_type_complete`. Whatever C asks a complete type for goes through it: sizes,
  `_Alignof`, steps and differences of pointers, members, and definitions of objects, parameters and return types. So
  does whatever needs an enum's integer type: promotion, compatible and composite. In GNU C an enum can be declared
  before its body, and `enum E *` matches `unsigned *` only once `E` is complete.
- **A late reading takes four steps,** and takes them back in reverse:
  1. Set the block scopes aside (`wf_hide_scopes`).
  2. Give the names in its tokens the meaning that they had at its position.
  3. Set `now`.
  4. Empty the cache of members if `now` went down.
- **A type made during a late reading** gets the reading's position, not the end of the log. Otherwise its own
  function would find it incomplete.
- **T1 has the second row** of the table for objects, also at `-O0`: `eng->types->redeclared` keeps the type that a second
  declaration replaced, with the number of functions held back until then as its position.
- **`weak` needs no position.** Both compilers keep the value of a `const` object that is declared weak after its
  definition, so [the definition settles it](#which-objects-have-a-value).

### The expression record

What an expression is, beside its value. [The walk](#one-walk) gives it for what isn't evaluated.

```c
typedef struct WfExprInfo WfExprInfo;
struct WfExprInfo
{
    WfType type;
    uint8_t category;  // WF_CAT_VALUE, WF_CAT_LVALUE, WF_CAT_FUNCTION or WF_CAT_VOID
    uint8_t bit_width; // of the bit-field that it is or keeps, or 0
    uint8_t alignment; // log2 of the object's or member's own, or WF_ALIGN_TYPE
    uint8_t flags;     // in a register, thread-local, null pointer constant
    uint8_t constant;  // the three facts of contract 2
};
```

| Expression | Type | Category |
| --- | --- | --- |
| an object's name, `(T){ ... }`, a string literal | its own | lvalue |
| a function's name | its own | function |
| `*e`, `e[i]` | the target's | lvalue, or function |
| `p->m`; `s.m` | the member's, with the object's qualifiers | lvalue; for `s.m` only if `s` is one |
| `f(...)`, `va_arg(ap, T)` | the return type's plain one; `T` | value, or void |
| `(T)e` | `T`'s plain one | value, or void |
| `++e`, `--e`, `e = x`, `e += x`, `e++`, `e--` | the value's of `e` | value |
| `&e` | pointer to `e`'s | value |
| `+e`, `-e`, `~e` | promoted | value |
| `* / % + - & ^ \|` | by the arithmetic rule, or the pointer's | value |
| `<<`, `>>` | the left operand's, promoted | value |
| `!`, `&&`, `\|\|`, comparisons | `int` | value |
| `p - q`; `sizeof`, `_Alignof`, `offsetof` | the target's `ptrdiff_t`; its `size_t` | value |
| `c ? a : b` | by its rule | value, or void |
| `(a, b)`, `({ ...; b; })` | the value's of `b` | value, or void |
| `(e)`, `__extension__ e`, the chosen arm of `_Generic` and `__builtin_choose_expr` | everything as it is | the same |

The other properties:

| Property | Rule |
| --- | --- |
| Bit-field width | The member's. Kept by `,`, `=`, `+=` and `++x`. Gone after a cast, `?:` and arithmetic, and after `x++`, where gcc keeps it |
| Own alignment | The declared one of a name or member; otherwise the type's |
| In a register, thread-local | Follows the designated object: kept by `s.m` and by an array object's `a[i]`, not through a pointer. So `&p[0]` is fine for `register int *p` |
| Null pointer constant | An accepted integer constant 0, or one cast once to `void *` |

- **`sizeof`, `__typeof__`, `__auto_type` and `&` refuse a bit-field *lvalue* only.** `sizeof(0, s.x)` and
  `sizeof(++s.x)` are fine, though both keep the width for promotion.
- **Round trips.** `*&e` has e's type, qualifiers and category. `&*p` has the type of p's *value*, so an own `const` or
  `_Atomic` is gone. `*fp` is the function, and `&*fp` is `fp`'s value. Tests cover each level up to one past each
  limit, `void *` (whose `*` still gives a `char` in the code generator, [#6157](https://github.com/buster14a/buster/issues/6157)), arrays,
  records, enums, `_Bool`, `__int128`, `long double` and atomics.

### Limits

C17 5.2.4.1 asks for 12 pointer, array and function declarators in any mix, 127 parameters and 63 struct definitions
inside one another.

| Limit | Before T1 | Now |
| --- | --- | --- |
| Pointers to an object | 7; the 8th gave wrong code | any number: T1's struct numbers stand for the deeper ones |
| Pointers to a function | 4; the 5th equalled the 4th | the same |
| Array dimensions in a row | 8, then refused or lost, by reader | 16, then refused by name |
| Array dimensions through typedefs | from 10 on a struct with one had another layout | any number |
| Parameters, arguments and macro parameters | 64, then refused; a macro's others were lost | 128, then refused by name |
| Struct definitions inside one another | 16, then refused | 64 with the outermost, then refused by name |
| Parentheses around a name | 8, and 1 to 6 in some places | 63, then refused by name |
| Structs nested in an initializer, `{ 7 }` | automatic: 16, then wrong code, and 24 at `-O2`; static: 63 | 4,096 open at once, then refused by name |
| the same with every brace | automatic: 16, wrong code at 17, then refused; static: 17, then refused | 255, the depth of all braces |

T5 found that no row or wider word is needed for any of these. A mask with a bit for each parameter is a `WfParamMask`, and a
function with more than `BUSTER_WF_PLAIN_SIG_MAX_PARAMS` parameters has a signature, because the short form in its binding has six
bits for their count.

## Contract 2: constant expressions

### One walk

One text reads expressions, `compiler/lower_walk_expr.c`: which token may stand where, precedence, and the limits. It is compiled
once for each emitter:

| Emitter | Its value | For |
| --- | --- | --- |
| `-O0`'s micro-ops, `wf_eval_expr` | `WfVal`, with the type word | evaluated code |
| buster-opt's IR, `wf_sink_walk_expr` | `WfB1Val` | evaluated code |
| types, `wf_type_walk_expr` with `compiler/lower_walk_types.c` (C4) | `WfExprInfo`, the record | what isn't evaluated |

- **"Not evaluated" means** only that no code is made and that a value it can't compute is no error. Everything in the operand is
  read: a call's arguments, both sides of `,` and `=`, the condition of `?:`. An undeclared name or a type error there is still
  refused, by the functions that evaluated code asks.
- **No value without its status.** Nothing returns 0 for "can't tell". Two bugs came from that: `vector_size`
  took what the evaluator had when it stopped ([#5573](https://github.com/buster14a/buster/issues/5573)), and `sizeof`
  of an array literal whose extent isn't folded was 0 ([#6195](https://github.com/buster14a/buster/issues/6195)).
- **A constant is asked for where a type depends on one,** of the reader of constant expressions: extents, the choice of
  `__builtin_choose_expr`, and `(void *)E` if E is an integer. It in turn asks the walk what a call or an assignment is.
- **A question is the tokens at one place:** a unary expression, whose end the walk finds, or all tokens up to a given one.
  `sizeof` asks the first way, so nothing looks for its operand's end beforehand.
- **Each question is answered once.** A value and a type are read from the same tokens, and a type name is read again where a compound
  literal may start. Without more, each level of nested `sizeof` would double the work
  ([#6967](https://github.com/buster14a/buster/issues/6967)). So inside a question the answers are kept in a log until the outermost one is
  answered (`wf_type_asked`): those of questions that asked others themselves, type names included. Any other one costs its own tokens again.
- **An answer counts** for the same tokens in the same buffer, asked for in the same way, if no limit ends the question elsewhere this time and
  what its tokens declare is still declared. A failed one counts as well, since a trial that fails is followed by another one. It fails again
  with its whole `WfFailure`, so a kind of failure that is added there is kept. All are forgotten when a `const` object gets its value.
- **Being full forgets none.** 2,048 answers and 4 KB of messages lie with the constant reader's tables. The next one moves them to a mapping
  with room for 1,048,576 answers, four for each token of the largest buffer, and 1 MB of messages, whose pages cost nothing until they are
  used. Past that the unit is refused by name. A log that dropped its 8,192 answers there had 810,611 questions for 12 levels of
  `__is_constexpr` with 1,000 operands beside each; now they are 48,082. Positions are hashed by a multiplication, so that operands at
  equal distances don't share a bucket.
- **`wf_test_type_work` counts the questions and the walks** in both engines: 13 forms, 8, 16 and 32 levels deep, with up to 70 operands beside each level,
  around a constant and around an error. Each level costs the same. Only where the size is variable do they grow with the square: evaluated
  code reads such an operand once for its type and once for its value. It also passes the first room of the log, with more than 8,192 answers
  and with more messages than it has, puts operands exactly 512 tokens apart, and has at most 3 probes for each lookup.
- **Calls inside one another ask no question,** so only the walks show what they cost: one for each argument, in every spelling of an overloaded
  function's name. In `(f)(x)` and `(&f)(x)` the name stays undecided until the call has read its arguments. When it was decided where it
  stands, the call read them a second time, and 48 levels took 1,225 walks instead of 49.
- **The tokens aren't changed.** A range ends at a limit that the walk checks. The end was a `;` written over the next token at first, and
  then `const int k = (__typeof__(sizeof(struct S { int x; })))3;` had no value: reading a struct evaluates the objects that wait, `k` too,
  from the same tokens.
- **Questions inside one another share one pair of stacks,** the outermost one's, with the limits of evaluated code. Readings of
  constants, which have 100 KB of their own each, nest 48 deep.
- **Not read:** the statements of a `({ ... })` before the last one, except for what they declare, and the values in a compound literal.

**Why the walk, and not another reader** (instructions by callgrind, x86-64-v3, at `372d01a13`):

| Way | Result |
| --- | --- |
| A mode in `wf_eval_expr` | a test at each step of the hottest code. One call there that never runs cost 0.08 to 0.25% ([#5836](https://github.com/buster14a/buster/issues/5836)) |
| Make the code and take it back | its values have the type word alone: no qualifiers, no lvalues, no own alignment. `__typeof__` and `_Generic` need them |
| The reader of constants | reads the typer's operands with 1,855 instructions each in `lnk.c` and 2,271 in `raddbg_main.c`, about as many as the typer, and that is before it has exact types |
| A third emitter | 0.60% fewer instructions for all of `lnk.c`, 0.18% for `raddbg_main.c`, 0.03% for `sqlite3.c` and 0.01% for `shell.c`. The two other emitters keep their machine code |

### Evaluated, or only read

The mode is a parameter, `WfWalk`, with the registers that the code has to keep. T2 brought it in place of the engine's
`vm_eval` flag, with `TYPE` and `SIZES`. The rules give what clang and gcc do in about 120 forms with
`f()` as a size:

| Mode | For | Makes |
| --- | --- | --- |
| `TYPE` | what isn't evaluated, and everything inside it, `__typeof__` too | the type and the constant. No code, data or symbols. A variable size stays "not computed" |
| `SIZES` | a type name or declarator that the program reaches | code for its sizes. Each size expression in it is evaluated |
| `VALUE` | evaluated code | all code |

- **`sizeof`** reads its operand in `TYPE`. If the type is an array of variable length, it reads it again: a type name
  in `SIZES`, an expression in `VALUE`. Such an array has a variable count, or elements that are such arrays
  (6.7.6.2p4). So `sizeof(int[3][f()])` calls `f`, and `sizeof(int (*[3])[f()])` doesn't. C17 leaves the second open.
- **`__typeof__(e)`** outside `TYPE` evaluates `e` if its type has a variable size anywhere, also behind a pointer.
  `__typeof__(type)` is read like any type name.
- **Neither loads the array.** `sizeof(*(int (*)[f()])0)` calls `f` and doesn't read address 0.
- **Casts, compound literals, `va_arg`, declarations and typedefs** compute their sizes each time that the program
  reaches them.
- **A parameter list is `TYPE`** (6.7.6.2p5) in prototypes, function pointers, typedefs and casts. Only a definition's
  own list is computed, on entry, its outermost sizes included. A return type isn't part of the list:
  `int (*(*h)(void))[f()];` calls `f`. `WfWalk` says that a list is read (`in_list`): any size in it may vary then, also one in
  a type name of the specifiers, `__typeof__(int (*)[f()]) a`.
- **`_Alignof`, `_Generic`'s control, `__builtin_types_compatible_p`, `__builtin_constant_p`** and an arm that isn't
  chosen are `TYPE`.
- **A size that has its frame slot** is never computed again: not by a second `sizeof(T)` of a typedef, nor by
  `sizeof` of an object.

**T2 found three more rules:**

- **What is computed can hide behind a function.** `(int (*(*)(void))[f()])0` calls `f`, so "has a variable size" looks at a
  function's result too (6.7.6p3). A function's parameters are left out.
- **`__typeof__(a[i++]) b, c;`** evaluates its operand once for each declarator, in clang and gcc alike. A size in a type name
  runs once for the whole list: `__typeof__(int[f()]) b, c;` (`WF_WALK_AGAIN`).
- **`__auto_type`** finds its type without the sizes, and takes them from the initializer's code
  ([#6223](https://github.com/buster14a/buster/issues/6223)).

**An operand that is read twice defines nothing twice.** What it declares is in scope behind it: both compilers take
`sizeof(struct S { int x; } [f()]); struct S s;`. So `TYPE` keeps its declarations, and a definition is known by the
token that its body starts with, with a tag or without. Meeting it again gives the same struct or enum, with its
number, members and enumerators.

**The compilers differ twice.** `__builtin_constant_p(sizeof(int[f()]))` doesn't call `f`: that is gcc's answer, whose
manual says that the operand isn't evaluated. An old-style parameter `int b[f()];` calls it: that is clang's, and C17
has it so (6.9.1p10).

### Three facts about a constant

With `int x;`:

| Fact | `2 - 2` | `0 * (1 << 99)` | `0 && x` | `1 / 0` |
| --- | --- | --- | --- | --- |
| **Known:** it has a value | yes | yes | yes | no |
| **Accepted** as an integer constant expression, by ISO C or as an extension | yes | yes | no | not evaluated |
| **ISO** (6.6p6) | yes | not evaluated | no | not evaluated |

The last two have a third answer, "only where not evaluated". `?:`, `&&` and `||` turn it into a yes for the operand
that they leave out, so `1 ? 0 : (1/0)` is accepted and ISO. "Yes" means that there is a value. "Only where not
evaluated" doesn't: `1 / 0` has none, and the least `int` divided by -1 has one.

**Two marks** stand beside the facts, because C asks how an operand is written:

- **A floating constant as written,** real and within its type's range. `(int)1.5` is a constant expression, and
  `(int)(1.5 + 2.5)` and `(int)-1.5` aren't. `1.0i` and `1e400` get no mark.
- **A call of `__builtin_constant_p`,** which lets `c ? a : b` leave out one operand altogether.

A known value also says whether an overflow was met on the way to it, because no builtin takes such an operand. Where
`__builtin_constant_p` chooses, clang forgets that of the operand taken.

| Expression | Accepted | ISO |
| --- | --- | --- |
| Integer or character constant, enumerator | yes | yes |
| Floating constant | no | no |
| `(e)`, `__extension__ e`, the chosen arm of `_Generic` or `__builtin_choose_expr` | as `e`, with its marks | the same |
| Cast to an integer type, of an integer | as its operand | the same |
| ... of a marked floating constant | yes if the value fits, and `_Bool` takes any; else only where not evaluated | the same |
| Any other cast from or to a floating type or a pointer | no | no |
| Operator on integers | its weakest operand's | the same |
| Operator with a floating operand | no | no |
| Overflow, a shift out of range, `1 << 31`, `-1 << 1` | yes | only where not evaluated |
| `/` and `%` by 0, and of a signed type's least value by -1 (`int`, `long`, `__int128`) | only where not evaluated | the same |
| Comma between accepted operands | only where not evaluated | the same |
| `&&`, `\|\|`, `?:` | the weakest operand's, after the rule above for the one left out | the same |
| `c ? a : b` where `c` has the second mark | yes if the operand taken has a value, else no | not reported |
| `sizeof`, `_Alignof(type)`, `__alignof__` | yes, whatever is inside | yes |
| `sizeof` of an array of variable length | no, and it has no value | no |
| `_Alignof e` | yes | no, it is GNU C |
| `offsetof`, and a builtin that folds | yes if each subscript or operand has a value without an overflow, else no | `offsetof` yes (7.19p3), a builtin isn't reported |
| Variable, call, assignment, compound literal, statement expression | no | no |

- **The ISO column** is C17's own rule. C17 doesn't know GNU C's builtins; "not reported" says that clang doesn't
  mention them.
- **A cast of any type keeps the second mark,** as in clang. `c ?: b` doesn't use it.
- **An array size in a type name is judged where it stands.** `sizeof(char[((1 << 99) & 7) + 1])` is accepted, and the
  size in it isn't ISO.
- **C17 decides against clang** for `(_Bool)2.5` and `1 ? 3 : (int)1e30`, which are integer constant expressions
  (6.6p6), and for `1 << 31`, which isn't one (6.5.7p4).

These rules predicted clang's answers for a million random expressions ([Evidence](#evidence)). Expressions in which
C17 decides against clang weren't compared.

### Contexts

Each caller names its context (`WfConstContext`), and `wf_const_int_cold` reads the expression up to the token that ends
it. One table says which fact a context needs and what happens without it:

| Context | Needs | Without it |
| --- | --- | --- |
| Enumerator, `case`, bit-field width, `_Static_assert`, array designator | known | refused |
| Array extent where C17 allows no variable length | accepted, or a value from a second evaluation | refused |
| Every other extent | accepted | the length is variable |
| Null pointer constant | accepted, and 0 | a plain integer or `void *` |
| `__builtin_choose_expr`, `_Alignas`, `aligned`, `vector_size`, a constructor's priority | accepted | refused |
| Static initializer | known, or an address | refused |
| `__builtin_constant_p` | known | 0 |

- **C17 allows no variable length** for an array at file scope, a `static` or `extern` one, a member, a compound
  literal, or an array with an initializer. There a value is enough for clang: `const int k = 2; static int a[k];` has
  two elements. The extent inside `(*p)[k]`, in a block's typedef and in `sizeof(int[k])` stays variable.
- **That second evaluation is stricter.** It stops at an overflow, and at a `__builtin_constant_p` that is 0 because
  its operand isn't constant, unless the operand has a side effect. So both compilers refuse
  `static char a[(!__builtin_constant_p(x) ? 5 : x) + 100];`.
- **Two readers, one arithmetic.** The evaluator of integers (`wf_eval_const_expr_named_cold`) reads first, since nearly
  all constants are numbers and enumerators, which it reads in a fraction of the time. What it doesn't take whole, the reader
  of `lower_constant.c` reads. Both compute with `constant.c`. If the second one has no value either, the first one's message
  stands.
- **An error stays an error.** What the first reader refuses is taken back for the second, but not what is wrong in the body
  of a struct or enum, or in a prototype, that was read on the way: those aren't read again (`fail_stays`).
- **A comma that is evaluated** folds, as in clang: `enum { A = (1, 2) };` is 2, though C17 doesn't allow it (6.6p3).
- **A fold that isn't ISO is marked** as an extension, with its reason, for `-pedantic` to report one day. gcc refuses
  most of them.
- **The table also has each context's range:** a width from 0 to the type's, a power of two for an alignment, a whole
  number of elements for a vector.

### Values and addresses

```c
typedef struct WfAddress WfAddress;
struct WfAddress
{
    uint32_t base;     // a symbol, a literal, a label, an automatic object's undo slot; 0 for a number
    uint8_t storage;   // WF_BASE_NONE, _STATIC, _WEAK, _FUNCTION, _STRING, _LABEL, _AUTOMATIC or _LANES
    bool designates;   // whether `object`, `elements` and `index` mean anything
    bool null;         // a null pointer constant, `(void *)0`
    bool hidden;       // a member that nothing can be read from: volatile, or not the one that its union holds
    int64_t offset;
    WfType object;     // the subobject that it designates
    uint32_t elements; // of the array it moves in, 1 for a lone object
    uint32_t index;    // there; equal to `elements` one past the end
};

typedef struct WfConst WfConst;
struct WfConst
{
    WfType type;
    uint8_t kind;    // WF_CONST_INT, _FLOAT, _ADDRESS, _LABEL_DIFFERENCE, or _BYTES of a struct, union or vector at `address`
    uint8_t facts;   // known; accepted and ISO, with three answers each; the two marks; an overflow
    uint16_t reason; // why it isn't known; C3 adds why it isn't ISO
    union
    {
        __int128 integer;
        struct
        {
            WfReal re;
            WfReal im;
        } real;           // each kept in its own type's format
        WfAddress address;
        struct
        {
            uint32_t label;
            uint32_t minus;
            int64_t offset;
        } difference;
        uint32_t name;    // of a value that isn't known: the name that it is for, or 0
    };
};

WfConst wf_const_cast(WfEngine* eng, WfConst a, WfType to);
WfConst wf_const_unary(WfEngine* eng, uint8_t op, WfConst a);            // by the operator's token
WfConst wf_const_binary(WfEngine* eng, uint8_t op, WfConst a, WfConst b); // && and ||, and the comma too
WfConst wf_const_select(WfEngine* eng, WfConst c, WfConst t, WfConst f, bool gnu); // `c ? t : f`, or GNU C's `c ?: f`
```

**A value that isn't known keeps its type,** its reason and its facts through every operator, so `1 ? 16777217 : f` is a
`float` for a `float f`, and `1 ? 3 : 1 / 0` is accepted. An lvalue is an address whose type is the object's:
`wf_const_decay`, `_address_of`, `_target` and `_member` go between the two.

**Contract 1 gives the types and steps.** `wf_const_select` has its type from `wf_type_conditional`, whichever operand is
taken: `(1 ? (int *)8 : (void *)4) + 1` is 9. For that an address knows whether it is `(void *)0`. `wf_type_step` gives
the step. It is 0 over an empty struct, and then a difference of two pointers has no value. Over an array of variable
length it isn't constant.

**An address keeps what it designates.** `*(&s.b)` is 42 and `*(s.a + 2)` is refused, though both are `s + 8`:

- **The base knows its storage.** An automatic one can be read and compared inside one initializer, never emitted or
  kept. So `static int x = *(&s.b);` works for an automatic `s`, and `const int *const p = &s.b;` gives `p` no value
  there.
- **A weak symbol's address isn't known to be non-null** ([#6163](https://github.com/buster14a/buster/issues/6163)),
  wherever `weak` stands, because the object file binds it weak. `-O0` can have relied on it before it reads the
  `weak`. Then that declaration is refused, as gcc does.
- **Only a cast to the same type, qualifiers at any level aside, keeps the subobject.** `*(int *)&n` is read for a
  `const int n`. Through `unsigned *`, through `void *` and back, or as `(const int *)&s` it isn't, but the address can
  still be emitted or compared.

**One arithmetic.** Each operation is done in the type that 6.3.1.8 gives its operands: integers in 64 bits, or 128
when the type asks, and cut to the type after each step; each floating type in its own format, by the functions of
`WfReal`; addresses; label differences; vectors lane by lane. Before C1 a cast from a floating expression
computed with integers, so `enum { N = (int)(1.5 * 2) };` was 2 ([#6152](https://github.com/buster14a/buster/issues/6152)).

**`#if` shares the operations, not the types** (6.10.1p4). An operation on two integers is a plain function without a
`WfConst`, `wf_int_binary` in `compiler/integer.c`, which `wf_pp_arithmetic` calls. It passes only the target's `intmax_t` and `uintmax_t`, so
`0xffffffffu + 1 == 0` holds in C and not in `#if`. A division by zero there is an error only where it is evaluated
([#6226](https://github.com/buster14a/buster/issues/6226)). A shift out of range is the one place where clang's two
evaluators differ: `#if` shifts everything out, and a constant shifts by its width less one. For a right shift in `#if`,
clang cuts the count to 32 bits first, so `5 >> 4294967296` is 5 there. That isn't copied: gcc and clang's own constants
give 0.

### Which objects have a value

- **A compound literal** can be read whether it is `const` or not. Only a literal whose own type is an array needs
  `const`, and only at file scope: clang reads `((const int[]){1, 2})[1]` and refuses it without `const`, but reads an
  array member of a struct literal either way.
- **A named object** has a value when all of these hold:
  - it is `const` itself (a `const` member of another object isn't enough), and nothing on the path is `volatile`;
  - it isn't weak where it is defined. A `weak` that comes later takes no value away;
  - its definition has an initializer, all of it constant, and comes before the use, by its
    [position](#what-a-late-reading-sees);
  - the read follows its path: inside the array, not one past, of the stored type, and in the member that a union
    holds.
- **A constant object** is its bytes, its address leaves and the member that each union holds. A `const` pointer
  therefore keeps the address itself: clang reads `*p` for `p = &s.b` and refuses it for `p = s.a + 2`.
- **Static storage:** the bytes come from the definition. Two notes stand beside them, only where bytes and
  relocations can't give the answer back: `const_leaves` says which addresses designate nothing, or the end of an array of
  how many elements, and `init_notes` which member a union holds.
- **A constant that took an address for one that isn't null** is noted with its symbol. A later `weak` of that name is
  refused, as gcc does.

**An automatic `const` object** has no image to read, so its initializer is read again when something asks:

- **Its declaration notes** the initializer's first token and the marks of both undo logs just after its own name, in
  `const_locals`, a stack beside the undo log. Only `const` objects have an entry there, so a name's binding stores nothing
  more. An entry goes with its scope: a parameter, which is never noted, can have the same name and the same place in the undo log
  afterwards. The entries of a function whose scopes are hidden are hidden, too (`const_local_first`).
- **On demand** the walk sets aside what was bound later, entries included, evaluates into a scratch image, and puts it back. It has its
  own save buffer and leaves the logs' counts alone. So what an initializer declares, as in
  `sizeof(struct Q { int x; })`, is pushed above and popped again, and overwrites nothing.
- **A search of the log skips what was set aside.** In
  `const int a = 10; const int b = a + 1; { const int a = 20; static int z = b; }`, reading `b` again must find the
  outer `a`, though the inner one still lies in the log above it.
- **String literals** of such an initializer have an entry each (`WfConstString`), made when the object is declared. The code that
  initializes the object notes there where it has put the literal, and that's its address in the value, too, since one literal is one
  array ([#7010](https://github.com/buster14a/buster/issues/7010)). Its bytes go into the scratch image when the value is read. One
  that no code has put anywhere, in a block that can't run, goes to `.rodata` when a static object gets its address.
- **It defines nothing twice,** by the rule for [operands that are read twice](#evaluated-or-only-read). The body in
  `struct S; const int a = sizeof(struct S { enum { K = 5 } x; }) + K;` is still read, because `K` is used behind it.
  Its tags and enumerators are bound for the reading, and `S` keeps its members.
- **It never nests.** One reading collects the names whose values aren't known yet, a work list evaluates them, and a
  second reading finishes. So each initializer is read at most twice, and a long chain stays linear.
- **A type that is completed later** isn't complete for it. After
  `enum E; const int n = _Generic((enum E *)0, unsigned *: 1, default: 2); enum E { A };`, `n` is 2, also when
  something asks for it behind the enum's body. The plan was to take completions back with the block's log. Instead
  the objects that still wait are evaluated just before a block's struct, union or enum body (`wf_ce_resolve_all_cold`):
  few functions have such a body, and no completion needs an entry.
- **`eng->now` stays** where it is. The tokens are the function's own, so the names in them have the right meaning.
- **`__builtin_constant_p` of something that isn't constant** has no value here either. clang refuses
  `const int a = __builtin_constant_p(x); static int s = a;`, because the optimizer could still find `x` to be
  constant.
- **Cycles and failures.** An object under evaluation is marked, and meeting it again gives no value. Every result is
  kept, failures too. A failure is an error only where the value is needed. Mark and result belong to the declaration's
  undo entry, which each declaration resets, so two `const int a` in nested or sibling blocks never share them.

### Where an initializer's values go

One walk, `wf_init_next` in `compiler/lower_initializer.c`, reads an object's initializer and hands out its values one at a
time: where the value goes (offset, type, and the range it is repeated over) and its tokens. It alone knows what C says about
the place: braces and those that were left out, designators, ranges, anonymous members, unions, strings, compound literals and
values in excess. It can stop between two values. A static initializer needs that when a value names a compound literal, whose
own list comes first, and a long one needs it at the end of a tile. `init_places.c` has what it decides.

| Use | A value | A later value for the same subobject first |
| --- | --- | --- |
| Static object, `wf_init_global_run_cold` | becomes bytes and relocations | clears the bytes, relocations and waiting labels |
| Automatic object and literal, `wf_init_local_mem_cold` | is computed and stored | stores zeros |
| Count of elements, `wf_count_unsized_elems_cold` | is passed over, whole when it has braces | |
| buster-opt's automatic object, from O2 on, `wf_sink_init_object_from` | becomes stores in its IR, or [a variable's value](#one-walk-four-places) | stores zeros |

- **The vector lanes for tables stay,** and the walk asks them at each step of a static object. They take what they can from its
  innermost frame, and it goes on behind that. In the RAD Debugger 9,000 values of static objects are left for the walk.
- **`.name = value` goes straight through it,** since most values of automatic objects come so: 19,000 of 21,400 in the RAD
  Debugger. It looks the member up and leaves the member behind it for a value that has no designator.
- **A field says itself whether it is in a union,** and whether the next one starts another member of it (`BUSTER_WF_FIELD_IN_UNION`,
  `BUSTER_WF_FIELD_ENDS_MEMBER`), from the record that it was declared in. Offsets don't tell: in
  `union { unsigned raw; struct { unsigned : 4; unsigned mode : 3; }; }` the second member's first name starts behind the first
  member's, and the values behind the union went into it.
- **The frames are one stack for all walks,** `BUSTER_WF_INIT_FRAMES` of them, in the mapping that has the levels of static
  initializers. A walk that starts inside another one, for a literal or a statement expression, stands on top of it. So any
  nesting that braces and types allow has room, and more is refused by name. `wf_init_end` ends each walk and puts back what is
  open in it. A walk can stop in the middle and the unit go on, where an expression is only tried as a constant.
- **Braces around a scalar** open a frame of one element, as braces around an aggregate do. Values in excess, more braces and
  empty ones need no rules of their own.
- **An expression's end is found once,** by the reader that needs it. The constant reader finds it as it reads. Code for a value
  is made from its tokens, so an automatic object's value is cut at the `,` or `}` outside its own brackets.
- **An expression without braces is a whole structure's value if it has that type,** by one rule for all uses
  (`wf_init_takes_whole`). Names, calls, members, elements, `*` and `&` in any parentheses are read by their
  declarations, and the typer reads the rest. It answers alike, but five times more slowly, and the RAD Debugger asks 7,200 times.
- **A later value clears the subobject first** (6.7.9p19): its bytes, relocations, address leaves and union members
  ([#6114](https://github.com/buster14a/buster/issues/6114)). One for a part of it leaves the rest, also where an expression
  gave the whole (C11 DR 413; clang does so after a designator, gcc doesn't).
- **A range is evaluated once and its block repeated** (`[off, off + len)`, N times). So nested ranges work, and one
  compound literal serves every element ([#5760](https://github.com/buster14a/buster/issues/5760)). GNU C defines the
  once; clang can't compile a range with a side effect.
- **An array takes a compound literal of its type** as its value, element by element, automatic
  ([#6192](https://github.com/buster14a/buster/issues/6192)) or static ([#6664](https://github.com/buster14a/buster/issues/6664)). A literal's list is
  always read as the literal's own type. The count passes over a literal, since counting inside each one would take twice as
  long for each level of nesting. **An array inside an object** has no value in C, so the literal's address is its first element's
  value (6.7.9p20), as in clang. Only where that can't hold one, a number, the list is read, as gcc does in static objects.
- **Refused:** a designator with an index for a structure or behind an array's end, an empty range, one with a name for an array,
  any for a vector, and a `,` without a value, as in clang and gcc.

## Redeclarations

Two records, because C has two:

- **The entity**, one per name with linkage in the unit: kind, linkage, thread-local, type over all its declarations,
  and whether it is declared, tentative or defined. Every declaration with linkage is checked against it, seen or
  hidden. So `extern int a` in one function and `extern long a` in another is refused.
- **The binding**, one per scope: what the name means here. Its type is the composite with the declaration *visible*
  here. So a block's `extern int a[3]` completes an outer `a[]` inside the block only, and an outer `a[]` after such a
  block stays incomplete.

A name's first file-scope binding is its entity. A separate record is made only where a block declares the name with
linkage, so `wf_fs_phrase_run` stays as it is.

**At file scope** (built) the binding and the symbol say everything that a second declaration has to agree with, so there
is no other record. Each reader of a declaration asks `compiler/lower_entity.c` when the name has a binding already, and
only then:

| Function | For |
| --- | --- |
| `wf_declare_object_again_cold` | an object. Returns the composite type, which the name has from there on |
| `wf_take_count_before_cold` | an array that leaves its size open behind one with a size: its initializer fills that one |
| `wf_declare_fn_by_tokens`, `wf_declare_fn_again_cold` | a function, from its parameters' tokens, or as read for an old-style definition and a typedef |
| `wf_declare_typedef_again_cold`, `wf_declare_enumerator_again_cold` | a typedef, which has to be the same type, and an enumerator, which can't be repeated |
| `wf_meet_tag`, `wf_defines_first` | a tag's kind and its one body, and whether that is read for the first time: some constants are read twice |

- **Functions are compared by their tokens first.** Most of a unit's second declarations are definitions behind their
  prototypes, 1,372 in `sqlite3.c`, and 1,026 of these prototypes were never read. `wf_params_read_alike` has both lists in one
  vector, up to 32 tokens each, drops the parameters' names and compares the rest. The other prototypes were read for a call.
  Their words are compared with the definition's once its list is read (`wf_declare_read_fn_cold`). Only what is spelled in
  another way is compared by its types.
- **Two bodies** show at the symbol, or, where a function waits until something names it, in one pass over those
  (`wf_check_defined_once_cold`) at the end of a unit that has a definition behind another declaration.
- **An old-style definition** has no prototype, but one behind it has to agree with its parameters (C17 6.7.6.3p15). So the
  function's signature keeps the words of all of them, and a binding with the number `BUSTER_WF_FUNC_NO_PARAMS_SIG` says that a
  definition's list was empty.
- **A size that only an initializer gives** doesn't conflict with that of a block in front: `extern int x[4];` in a block, then
  `int x[] = { 1, 2, 3 };`. clang and gcc compare the block's declaration with the open one. `BUSTER_WF_LINK_LOG_COUNTED` marks such a
  name. The blocks in front have to agree with each other, and one behind the initializer with the file.
- **On which side a late body stands:** it sees a definition behind it already. So such an array, if a body waits, and `int f() { ... }`
  take a place in the text's order (`wf_note_place_cold`), and each queued or held-back body knows how many there were in front of it
  (`places_known`). `wf_note_linked_cold` compares the two. The places are a list of their own, whose index by name is made
  when somebody asks. For the optimizer the names have the meanings from each place.
- **Looser than C17 for an empty list:** `int f() { ... } int f(); int f(int);` breaks 6.7p4, but clang and gcc both forget the
  definition's list at the `f()`. So we do, too, by the rule for errors below. The `f()` can also stand in a block, which is
  read later. So `int f(int);` leaves a note, `BUSTER_WF_LINKED_EMPTY`, and `wf_check_linked_cold` refuses it at the unit's
  end if no block had an `f()` and every function was read.
- **A block's `int f(int);` in front of `int f() { ... }`** is an error if that definition is the file's first declaration of `f`
  (6.7.6.3p15). It comes at the unit's end. clang takes the block's prototype if another block has said `int f();` before it; gcc
  and C17 don't.
- **A parameter list is a scope** (6.2.1p4). `struct S { ... }`, a first `struct S *` and an enumerator in it end with it, as
  its parameters do, and the body of a definition goes on with them. They go into the undo logs of blocks, where
  `eng->undo_base` says which entries are the list's, and `wf_leave_list_cold` takes them back at the `)`. Those of a
  definition stay in `eng->list_names` under the function, and `wf_enter_list_names_cold` binds them where its body begins,
  whether that is read at once, later or in a caller. An old-style definition's declarations are handled alike, as in gcc.
  Parentheses inside a list are no scope of their own: `eng->list_scope` is the list's.
- **A list with a size that isn't constant** is read twice, in place and at the function's entry, which computes the size
  (`wf_enter_vm_params_cold`). The body gets the names of the second reading, whose types its parameters have. Each one gets its
  type where it has been read (`wf_type_vm_param_cold`), so that `__typeof__(*a) *b` behind `int (*a)[n]` has a size. The first one
  stops computing at `f()` in `f() + sizeof(struct S { ... })`, but `wf_declare_unread_cold` still declares what stands
  behind it, for the parameters that follow.
- **Text is read more than once**: for its type, as a constant, and for its code. Two rules make that harmless:
  - **A reader never sees a name that is declared at its own first token or behind it.** In `K + sizeof(enum { K = 3 })` the first `K`
    is the outer one, each time. The undo logs know where a name was declared, so whoever begins at a token puts the rows from
    there on aside (`wf_hide_names`) and binds them again when it is done (`wf_show_names`). Its own declarations go
    then. If nothing had been read before, no row is aside, and its declarations stay. The question about a type, a constant
    expression, the code of a range of tokens and the specifiers of a further declarator all begin so. The operands of an
    `asm`, which are evaluated in an order of their own, are declared at once and need no more than that.
    `wf_hide_scopes`, for a declaration that is read from inside of a function, and the initializer of a `const` object that a
    constant needs put their rows aside with the same code (`wf_hide_rows_cold`).
  - **Text gives the same types, however often it is read.** `__auto_type s = (struct { int a; }){ 1 };` takes its type from the
    first reading and its value from the second. The records and enums of a function are noted by the token that they come from:
    the `{` of a body, or a tag that nothing in front of it declares, as in `(struct S *)0` (`wf_type_of_text_cold`). A body that is read
    again starts its members anew under the same number.
    A mention that is read again finds the type complete, so `sizeof(struct S)` in front of the body is refused only if the first
    reading checks it, which that of a typed statement expression's earlier statements doesn't.

  Two readers of constants that take turns, and a trial that failed, take their names back (`wf_names_take_back`).
- **An operand that isn't evaluated** declares what stands in it (6.2.1p4), also in a part that has no say in its type:
  the list of a compound literal behind `sizeof`, the operand that `__builtin_choose_expr` leaves out, those of
  `__builtin_constant_p` and `__builtin_assume`, the associations of a `_Generic` that its control doesn't pick.
  Whoever steps over such a part has it checked, too, in the text's order (`compiler/lower_unread.c`):
  - An expression is asked for its type (`wf_type_operand`), which refuses what the evaluator would, and declares.
  - A list goes through the one walk of initializers, with the use `WF_INIT_TYPES`: each value has to convert to its place's
    type, and at file scope to be constant (6.5.2.5p3). Nothing is stored.
  - A value without a place, as the last in `int a[2] = { 1, 2, x }`, is asked for its type wherever the list stands. No
    other reader sees it.
  - The statements of a statement expression are read with their scopes (`wf_type_statement_cold`): expressions, declarations,
    conditions, labels, `case` values, assertions, a `return`'s value and the operands of an `asm`. A statement that controls
    others is a scope, and so is each of those, braces or not. Nobody looks ahead for a statement's end: a stack says what ends where
    one does, and what stands in tail position shares a frame. Not checked: whether a `case`, `break` or `continue` stands in a
    statement that has them, and whether two `case` values are equal.

  The rest of a `_Generic` still only declares (`wf_declare_operand`, #6489): `_Generic(1, int: K, default: sizeof(enum { K }))`
  has the outer K in front. All of these are readers, too: what the part has declared before is forgotten first.
  A tag that a part only names is declared by that, too (6.7.2.3p8): in a block behind `sizeof((int[]){ sizeof(struct S *) })`, `struct S *p;`
  means that `S`, and `struct S { int a; };` another one.
- **Whoever looks ahead** needs the names that stand between, and takes them back, since the text is read in its order afterwards:
  - The count of a list's elements for `{ sizeof(enum { K = 3 }), [K] = 1 }`, and the comparison of a `_Generic`'s types for
    `int (*)[K]` behind such an association (`wf_declare_ahead_cold`).
  - The type of an expression that is evaluated later (`wf_peek_expr_type_cold`), as a cast to a union, `__auto_type` and a structure
    in a list ask for it. The arguments that choose an overloaded function are asked for alike.
  - The unwrapping of a string literal, which declares all that is around the literal once it has one.
  - The step of a `for`, which is declared in front of the body and forgotten behind it (`wf_forget_step`), where it is read.
- **A body or list that is read late** can meet a tag that the file declares behind it, of the same kind or another. That one
  isn't in scope (6.2.1p7), so a mention declares the function's own. `wf_tag_is_later` tells it from one in front, and
  `wf_tag_seen_sid` does so for the four fast readers of `struct S`. A function that is queued or held
  back has the number of tags from before it (`tags_known`). For a stored prototype, the tag's value says how many prototypes
  stood in front of the tag. For the optimizer the names have the meanings from each function's place.
- **A struct's body that waits to be read** declares the tags that it mentions at once (`wf_declare_waiting_tag`), since they
  are the file's from there on (6.7.2.3p8), and get their numbers in the text's order. A new tag in parentheses may be a
  parameter list's, so such a body is read at once.
- **What counts as an error is what both clang and gcc refuse.** Where they differ, C17 decides, and otherwise the unit is
  accepted: `static` behind a declaration that is only `inline`, and a `gnu_inline` body beside another.

**In blocks and parameter lists** (built) every declaration goes through `wf_declare_local`, which asks
`wf_declare_local_again_cold` when the name has a meaning already.

- **Which scope has it** the undo log says: beside each entry stands the token of the declaration (`undo_at`, for a tag
  `WfTagUndo.at`). So nothing is counted at a `{`. Two declarations that are both still in effect share a scope if
  `wf_scope_of_token_cold` says the same of their tokens: the depth of the braces that are blocks, and the `if`, `else`,
  `while`, `switch`, `do` or `for` that a header or an unbraced body belongs to (C17 6.8.4p3, 6.8.5p5). It reads backwards
  from the token to the end of the last statement. A parameter has the body's `{`, whose scope is the parameters' (6.2.1p4).
- **Tags and enumerators end with their statement**, though it has no `}`. The first one that a header or an unbraced body
  declares notes on `eng->statements` where that ends (`wf_enter_statement_cold`). Whatever reads the end of a statement asks
  `wf_end_statements_cold`, if any tag is bound at all. Three places need care:
  - Text that is read again takes the names of its first reading back, and `wf_drop_statements` the statement around it with
    them, if they are why it was noted. Sanitizer builds check at every pop that no statement's marks are left over.
  - The step of a `for` is lowered behind its body, which can end the statements around the `for`, too. An entry of its own
    holds those back (`wf_hold_statements`). What the header of a `for` declares has the `for`'s own marks.
    What the step declares is in scope in the body, too, so that is declared in front of it (`wf_declare_step`).
  - The condition of a `do` ends behind its `;`, and its body in front of `while`.
  - An `else` behind an `if` that is known not to hold needs a frame at `-O0` (`WF_CTRL_LAST_ELSE`), or nothing sees its end.
- **Twice in one scope** may stand a typedef of the same type, unless its size varies, and what has linkage.
- **buster-opt's reader** keeps the same log, and so finds the same. It has a table of the variables beside it, which an
  enumerator isn't in. A function whose enumerator hides a variable of an outer block takes `-O0`'s code, where it used to
  read the variable.
- **Two parameters of one name** show in one `vpconflictd` over the list's names (`wf_check_param_names`). For a prototype
  that stays unread, `wf_proto_names_repeat` takes what looks like a name from the list's kinds, and the list is read when two are
  alike.
- **A tag of another kind in a prototype that stays unread** (6.7.2.3p3) shows in the same pass, once a tile: the kinds have the
  list's `struct`, `union` and `enum`, and the tag's entry its own kind and how many prototypes stood in front of it
  (`wf_proto_has_other_tag`). A tag that the file declares behind the prototype is another one, for an `enum` as for the others.
- **A parameter is in scope in the rest of its list** (C17 6.2.1p7): `int f(char x, __typeof__(x) y)`. The plain reader
  meets no use of a name. The other one binds what its parameter names (`wf_enter_params_cold`).
- **A tag's body** notes its token at the tag's entry, since some constants are read twice. A second body, or an enumerator's
  second definition, is an error that stays (`wf_refuse_definition_cold`). The constant isn't read again then: the note would
  say that this body is the one that was read.

**Across scopes** (built) a block's `extern` object or function is noted in `eng->linked`, one entry for a name, with the
composite type of all such declarations (`wf_note_linked_cold`).

- **Where the block stands** it is compared with the file's declaration, seen or hidden, and with those of other blocks.
- **At the end of the unit** `wf_check_linked_cold` compares each entry with what the file says by then. So a file-scope
  declaration never asks whether a block came first.
- **The type in the block** is the composite one with a declaration that is visible and has linkage. The binding ends
  with the block. There is no rule any more that a name without a binding counts as declared if it has a symbol.
- **buster-opt** reads bodies at the end of the file, with the names of their place, through the same functions.
- **A body that is read again** notes nothing: it was expanded in a caller before, or B1 left it to `-O0`'s copy. Each reading
  makes the structs of its blocks anew, so `int g(struct own *);` would conflict with itself. The first reading that comes to
  its end counts, and one that breaks off takes its entries back (`wf_linked_begin`, `wf_linked_end`).

| Checked | Accepted | Refused |
| --- | --- | --- |
| Kind | the same typedef, prototype or `struct S;` again | an object, then a function, typedef or enumerator |
| Definition | `int x; int x;`, `int x = 1; int x;` | `int y = 1; int y = 2;`, two bodies of a function or struct, an enumerator twice |
| Linkage | `static` then `extern`; a `static` prototype, then a plain definition | plain, then `static`, also when the first is hidden; `{ int x; extern int x; }` |
| Hidden `static` | `static int x;`, a local `x`, then a block's `extern int x`. Undefined in C17, refused by gcc; for clang it names the static one | |
| Type | compatible: `int a[]; int a[3];` | `int x; long x;`, `int a[2]; int a[3];`, also across functions |
| Scope | the same name in an inner block; a block `extern` twice; a block `static`, then an inner `extern`, which is another object | one name for two locals, parameters, members or labels, or for a parameter and a local of the body |

**Order.** `-O0` keeps function bodies in a queue and lowers it before a name that exists changes its meaning, as
`extern int a[3];` does after `a[]`, since those bodies must not see it. It does so for objects, typedefs, enumerators and
prototypes, such as `int g(int);` after `g()`, and for the body of a structure whose tag it had. New names don't lower the
queue, because that could cost more than the 1% gate allows: they are [hidden](commands/wavefront-language.md#late-names)
from the bodies in front of them ([#6172](https://github.com/buster14a/buster/issues/6172)). buster-opt goes by the rules for
[late readings](#what-a-late-reading-sees).

## buster-opt's types

Slice O1, built. The numbers compare it with `main` at `ef7f31cd4`, on 2026-12-30.

Before O1, `opt/capture.c` read every declaration at file scope, every structure's body and every function's header a
second time, with readers of its own, into a second table of types (`WfOptType`). B1 carried a type of both tables with
each value. The second table was made when a type word had no qualifiers. Since T1 the word and its code say all that it did:

| What the capture's tables had | Who asked | Since O1 |
| --- | --- | --- |
| `volatile`, `_Atomic` and the other qualifiers of each level | B1, at each access | the type's code, which the value has |
| signatures | B1, at a call through a pointer | `fn_sigs`, as at `-O0` |
| 22 attributes | five have a reader: `noinline` (with `noipa` and `optnone`), `cold`, `returns_twice`, `target`, `used` | bits for each name, from the engine's reader of attributes |
| `[static N]`, "was an array", `packed`, sections, strings | nobody | gone |
| alias classes | nobody | gone: [see below](#alias-classes) |

### A value has its type

`WfB1Val.wf_ty` is the type's word, as before. Its code has bits 8 to 22 of `meta`, beside the kind and the memory flags.

- Each step of an expression asks the rules of `type.c`: `*` asks `wf_type_target`, `&` `wf_type_pointer_to`, a decaying array
  `wf_type_value`, a call `wf_type_result`, and `?:` `wf_type_conditional`.
- An access is `volatile` if its type's own level is. C adds one thing: so is a member of a volatile structure (6.5.2.3p3).
- So no expression lacks a type, at any level. The second table had gaps, from which
  [#6229](https://github.com/buster14a/buster/issues/6229) came. One was still open: at `-O1` a
  declaration got a type in that table only if its specifiers had a qualifier. So `int *volatile p` in a function wasn't
  volatile there, and a change to it between `setjmp` and `longjmp` was lost. At every level that went for a pointer to a function
  that returns `void`.

### B1's declarations

B1 had its own readers of specifiers, attributes, type names and declarators, with two of the five dimension loops. They
are calls of `wf_read_specs`, `wf_read_type_name_cold`, `wf_parse_decl_item_cold` and `wf_read_type_attr_cold`, with the
walk that only types. B1 binds its locals in the engine, so a name means the same to both.

- **An extent that isn't constant.** `WfDeclItem.extent_at` says where the first extent of the declared array stands. B1
  makes the code for an array of which only that one varies: it evaluates the extent once and keeps a pointer to
  the first element. Any other type of variable size stays with `-O0`.
- **What B1 has no code for** it finds in what these readers return and leave: `_Complex`, `__auto_type`, and an attribute that
  gives the object another type (`mode`), a name or section of its own, or a function to run at its end (`cleanup`). An
  attribute that asks for nothing no longer sends a function to `-O0`: that kept musl's `strlen`, `memchr` and `memset` there, for
  their `may_alias`.
- The quick reader in `wf_sink_local_decl`, for `T a, *b = 0;`, stays, as the engine's fast paths do.

### Attributes of functions

In buster-opt, `wf_attr_kind` also knows `cold`, `noinline`, `noipa`, `optnone` and `returns_twice`. They are bits of
`decl_link_attrs`. `wf_note_decl_link` hands them over with the name, and `ident_meta` adds them up over the file. The phrase memo refuses
a list with one, so that the general reader takes such a declaration.

### What the capture had kept away

The capture needed the tokens of every declaration, so buster-opt went without three shortcuts:

| Shortcut | Since O1 |
| --- | --- |
| A header's declarations by their phrase (`by_phrase`) | on. `wf_fs_bind_new` keeps the old meaning of a name that a stored function has |
| In a batch, a header's declarations on demand (`dm_items`, `demand.c`) | on |
| Plain local declarations by the quick reader: off with `-fstrict-aliasing`, and so from `-O2` on | on at every level, which changes code |

Two others stay off. Inline functions go through the general reader, which stores them. And no function's tokens stay in the tile
(`in_tile_lazy`), because the stored functions outlive it.

### Alias classes

No pass reads the class of a load or store. The optimizer's plan ([#5520](https://github.com/buster14a/buster/issues/5520))
holds that optimization back until a program needs it. Working the classes out took 0.25 to 0.35% of a compile at `-O2`.
They were also wrong for unions: a member had the class of its own type, but C allows reading a member other than the one
that was written last (the note to 6.5.2.3p3). So O1 takes them out. `-fstrict-aliasing` is accepted and has nothing to do.

Whoever builds that pass works the class out where B1 makes an access, from the value's type. The rules below are clang's,
which also tells pointers to different types apart and describes a structure's copy by its members. With them, two accesses
don't overlap if their classes differ and neither is "any":

| Access | Class |
| --- | --- |
| to a character type, a vector, a whole structure or union, or a bit-field's unit | any |
| to a member of a union, at any depth below it | any |
| through a type or structure with `may_alias` | any. What a pointer read there points to has its own class again |
| to an integer type | its rank's, for both signs. `long` and `long long` are two |
| to an enum | its integer type's. A packed enum can have a character type's, which is any |
| to a pointer | one for all pointers |
| to `float`, `double`, `long double` and their complex types | one each |

### What changes in the objects

Of 43,302 functions in 2,532 units (the corpora and `src/samples`), 54 have other code at `-O2`, for four reasons:

- 22 functions no longer set `al`, the number of vector registers in a variadic call, for a callee that isn't variadic: one
  with a prototype, or a pointer to `T (void)`.
- 8 functions read a pointer member that is `_Atomic` atomically. It was a plain load before.
- 1 function is no longer inlined, since its `noinline` stands inside the declarator.
- 14 functions fell back to `-O0` before and are optimized now. The rest are inlined into these or call them.

At `-O1` 70 functions change. Those that don't at `-O2` have a pointer variable that is itself `volatile`, or one that is `_Atomic`,
which a call's argument read with a plain load. Two more things are put right:

- The qualifiers in a parameter's own brackets, `int a[volatile 3]`, are the pointer's (6.7.6.3p7), in both drivers.
- `buster-opt -O1` refuses a `_Float16` variable, as every other level does.

The quick reader of declarations changes 518 functions from `-O2` on. A null pointer in a declaration is then a constant of pointer type, not an
integer that is converted, and most of the functions get an instruction or two shorter.

### What it costs and brings

callgrind's instruction counts, as a part of `main`'s, with x86-64-v3 builds:

| `buster-opt -O2` | The types | And the quick reader |
| --- | ---: | ---: |
| `sqlite3.c` | 0.966 | 0.954 |
| `shell.c` | 0.961 | 0.950 |
| `lnk.c` | 0.966 | 0.958 |
| 13 headers of the C library | 0.882 | 0.882 |
| `<immintrin.h>` | 0.887 | 0.887 |
| musl, 1,336 units in one process | 0.407 | 0.405 |
| c-testsuite, 220 units | 0.692 | 0.690 |
| Lua, 32 units | 0.779 | 0.772 |

`buster-cc` takes at most 1.0004 of `main`'s.

`wf_opt_test --opt1` checks the attributes in every place that a declaration can have them, and that none is left for the next unit.
`wf_opt_b1_test`'s `[qualifiers]` rows run at `-O1` and `-O2`, and the `self` gate compares batches with a header against each unit
compiled alone.

## buster-opt's constants and initializers

Slice O2, built. The numbers compare it with O1, on 2026-12-30.

B1 makes the IR for what a function evaluates. Before O2 it also answered questions that C's rules alone decide:

| Question | B1's own answer | Since O2 the engine's |
| --- | --- | --- |
| `sizeof`, `_Alignof` | `wf_b1d_expr_type_sizeof`, with paths for type names, strings, names and `*name` | `wf_eval_sizeof_size_cold` |
| `offsetof` | `wf_b1d_eval_offsetof`, a copy from before C2 | `wf_offsetof_walk_cold`, which also returns the subscripts that aren't constant |
| `_Generic` | `wf_b1d_select_generic_branch_cold`, and then `-O0`'s copy read the whole function again | `wf_generic_const_pick_cold` |
| `__builtin_choose_expr`, `__builtin_types_compatible_p` | none: the function took `-O0`'s code ([#6871](https://github.com/buster14a/buster/issues/6871)) | `wf_choose_split_cold`, `wf_builtin_answer_cold` |
| the value of a function's `const` object | none: `__builtin_constant_p(n)` was 0 for `const int n = 7;`, and a function with `static int s = n;` took `-O0`'s code | [its note](#which-objects-have-a-value) |
| where an initializer's values go | a brace walk with levels, designators and unions; one for vectors; two for structures that are split into variables | [`wf_init_next`](#where-an-initializers-values-go) |

So the engine divides the text, and B1 makes the code of the expressions in it. `wf_sink_eval_part` reads one, the arm that a
selection chooses or a subscript of an `offsetof`, up to the end that the engine gives.

### Constant objects in B1

- **B1 notes a `const` object where it binds it,** by `wf_note_const_local`, as `-O0` does. When something asks, the evaluator reads the
  initializer again. `sqlite3.c` has 164 such objects, and one of them is asked for.
- **A static one is noted in the same way.** At `-O0` its bytes are in `.data`. buster-opt has them in the IR's module, in the module's
  terms, so its value comes from its tokens as well.
- **A static object's binding has its symbol,** as at `-O0`, with the tag `BUSTER_WF_CE_SYM_IR`: `&s` is an address constant
  wherever a constant is read. Before, every name in a static initializer was bound a second time for that initializer.
- **A variable that isn't `const`** can be known to B1 all the same: `int k = 4;` makes `__builtin_constant_p(k)` 1, as in clang and
  gcc ([#6123](https://github.com/buster14a/buster/issues/6123)), if `k` has a constant's value there and nothing takes its address. No
  constant expression may use that.

### One walk, four places

`wf_init_next` has a fourth use, `WF_INIT_IR`. `WfB1Init` says where the values go:

| The object | A value |
| --- | --- |
| in memory | is stored at the object's address plus the offset |
| a scalar in a variable | is the variable's |
| a structure that is split into variables | goes to the member at the offset, and a structure to the members that it covers |
| a vector that is only a value | is a lane |

- **What the walk does by itself** each emitter has to do: take back a union's bytes or a subobject that had a value, and copy an
  element to the rest of its range. B1's are `wf_b1_init_zero_cold`, `wf_b1_init_take_back_cold` and `wf_b1_init_copy_cold`.
- **The walk knows types by their words.** B1 needs `volatile` as well, and the aggregates that are open say it: each one knows which
  member or element came last (`wf_sink_init_type`). So the frames stay as they are, and static tables pay nothing.
- **Lanes wait for each other,** also in an aggregate and without braces of their own. They become one vector, which is stored
  whole. A load over several stores isn't forwarded their bytes ([the coding style](coding-style.md) has the measurements).
- **Constants are gathered** and copied from `.rodata` as before ([#6600](https://github.com/buster14a/buster/issues/6600)), now also in
  braces behind a designator.
- **A packed run of integers** is constants or lanes, and in an object that is too large to gather a copy of its own. B1 couldn't read one,
  so a space in the text decided whether a function was optimized ([#6593](https://github.com/buster14a/buster/issues/6593)).
- **A structure can be split whatever its list looks like.** B1 used to scan the list first, with rules of its own, to see whether
  it could read it.
- **The zeros at the start** go when the values cover the object, as before.

### What O2 changes in the objects

`buster-cc`'s are identical. Of buster-opt's 43,000 functions, 305 differ at `-O2` and 276 at `-O1`, nearly all in `src/samples`. In the corpora
there are 26, of which 25 are shorter, and one has taken in a function that became short enough. SQLite, Lua and `radbin` have none:

- **Fewer zeros.** B1 cleared each braced member behind a designator, in case it had a value. The walk knows. Most of the 26 are in the RAD
  Debugger's linker, with `(HashMapKeyValue){ .key = { … }, .value = { … } }`.
- **Fewer functions with `-O0`'s code:** 1,876 instead of 2,014. No automatic object's initializer is a reason any more, and a static one's only
  with a difference or an offset of labels. What is left are types that the IR doesn't have, inline assembly and variable sizes.
- **Fewer functions read twice:** 155 of the samples instead of 582, with 0.8% of their tokens instead of 16.2%. `_Generic` was the
  reason for 414 of them.

### What O2 costs and brings

callgrind's instruction counts for a compile at `-O2`, as a part of O1's, with x86-64-v3 builds:

| Unit | | Unit | |
| --- | ---: | --- | ---: |
| `sqlite3.c` | 0.9997 | 13 headers of the C library | 1.0000 |
| `shell.c` | 0.9994 | `<immintrin.h>` | 1.0000 |
| `lnk.c` | 0.9930 | musl, 1,336 units in one process | 1.0006 |
| `raddbg_main.c` | 0.9888 | c-testsuite, 220 units | 0.9921 |
| `radbin_main.c` | 0.9945 | Lua, 32 units | 0.9981 |

`buster-cc` takes 1.0000 of what it took. The source loses about 720 lines. A structure of 16,384 fields with a designator for each
compiles in 0.018 s instead of 0.40 s, because the walk finds a member by the table of members, and B1 looked through the fields
([#6592](https://github.com/buster14a/buster/issues/6592)).

That table was full at 32,768 members, and from there on both compilers read the whole list of members for each designator again: 1.7 billion steps for
40,960 members, 4 to 7 seconds. It grows to 131,072 places now, twice the number of fields that a unit can have, so the list is read once, 40,964
steps, in any order (`wf_test_member_work`). Units start with the places that they had. The largest of the corpora, `raddbg_main.c`, uses fewer than 4,096.

**Checked** at `-O1` and `-O2`, with clang and gcc as references:

- 62,184 random initializers of `wf_gen`, half of them at each level: every byte is clang's, but for one literal's address, which nothing fixes.
- 24,373 random functions whose objects stay in variables: split structures, bit-fields, `volatile` members, vectors and packed runs, with
  calls, `?:`, `&&`, statement expressions, loops and `goto` in their initializers. Each has the value that clang or gcc gives.
- 55,495 random functions that ask for constants as a result, an extent, a `case`, an enumerator, a width, a designator or a static object's
  value. Each has clang's value.
- `src/samples/compiler/values/init_variables.c` has 28 of these forms for good, and `wf_opt_b1_test` the lists that the lexer packs. 19 faults planted in
  O2's code, a lane that isn't written or zeros that go too early for example, are found by these two and the older fixtures.
- **`wf_equiv`** named two mistakes that none of these shows. Two `static` pointers that get one string literal's address through `const` objects had a
  copy of the text each: they share it since then. And `(T){ v }` of a large vector was `v` itself, so `*to = (T){ *from }`
  went wrong where a `T` of small alignment lets the two overlap: the literal has its own copy now.
- A build with sanitizers finds nothing in 4,866, 3,746 and 8,136 more of these, and in 332 of the samples.
- `volatile`: 24 forms have the stores that they had, but one: a vector without braces of its own lost its `volatile`, and has clang's now.

The two compilers differ where a later designator names a part of what an expression gave: gcc drops the rest, and clang keeps it, which the engine
follows. clang has two faults there. After `.m = (S){ a }, .m.x = 0` `x` stays `a`, and after `.m = f(), .m.x = 5` a bit-field beside `x` is 0.

### What O2 leaves out

- **`__builtin_constant_p` of an inlined function's parameter** stays 0, which GCC's manual allows. The question would have to stay in the
  IR until the body has been copied, and the function's own copy would need a second lowering, or it would keep both arms. No program
  of the corpora asks it.
- **`T x = (T){ … };`** makes the literal beside `x` and copies it. The walk could make it in place, as it does for arrays. Ten functions
  would change, one of them in the corpora.
- **Errors in an association that `_Generic` doesn't choose** belong to
  [#6489](https://github.com/buster14a/buster/issues/6489). Since O2 its fix reaches both drivers, since the engine picks for both.

## Cost

- **The rules run on cold paths.** Compiling `sqlite3.c`, 269,376 lines, makes 246 calls of the typer, 277 of the
  integer evaluator, 313 of the address evaluator and 174 of the general declarator reader. The RAD Debugger, the
  heaviest unit, makes 2,781, 6,411, 2,575 and 32 calls. That is why these functions are scalar: there are too few
  operands at a time to fill a vector. The parameter words, the keyword table and `arr_info`'s hash stay as wide as
  they are.
- **What hot code must not get** is another load or branch for a type in place. A name's code is read where it is read
  today, and the test for a row is one bit. At most 1.3% of a corpus's names, 2.6% of its members and 1.1% of its
  parameters have a row.
- **T4** checks each second declaration of a name. `sqlite3.c` has 1,626 among its 6,471 at file scope, and no unit of
  the corpora has an `extern` in a block.
- **C2** adds a test of the type's `const` to each declaration of a block and to each definition at file scope, and no
  store to `wf_bind_push`.
- **T1's goal** is to win back the 0.3% that #6049's wider qualifiers cost.

## The slices

One pull request each, claimed by a comment on the tracker, [#6202](https://github.com/buster14a/buster/issues/6202).
Each keeps the corpora's objects identical except for a named fix, passes `wf_gates` and stays inside the 9700X's 1%
gate. **A slice is done** when `wf_sema`'s `known.tsv` and `known-opt.tsv` name it no more, and when what the last
column adds holds.

| Slice | Does | Deletes | Closes | And |
| --- | --- | --- | --- | --- |
| **T1** | The type table and its life, the rule functions, `wf_type_complete`, 15-bit codes, the expression record | `tyex_deep`, `tyex_far`, `wf_generic_types_match_cold`, `wf_fnptr_types_compatible_cold`, the run-time `?:`'s own rule, the clamp in `wf_ty_ptr` | #6077; #6148 at `-O0`; #6153; #6156's `_Generic`; #6157; #6160; #6165; #6169; #6177; #6193; #6194; #6225 | round trips and parity pass. A build with Windows x64's constants agrees with clang for that target on units of `_Static_assert`s: `_Generic`, compatible types, `int` with `long`, `double` with `long double` |
| **T2** | One declarator reader at `-O0`; the modes of a reading | the dimension loops, the four readers of `(*name)`, `vm_eval`, `vm_params`, `vm_types`, `last_type_code` | the rest of #5784, #5564's declarator group, #6156's two declarators, #6223, #6227 | **built.** Every local, member and file-scope name of the corpora has the type that it had, but for two fixes. Random declarators in 17 places agree with chains of typedefs |
| **T3** | One specifier table, for the phrase reader and buster-opt too | both specifier loops at `-O0`, those of B1 and the capture | the storage classes of block functions in #5564 | **built.** every set of up to five of 25 keywords agrees with clang in 13 places, but for three differences that C17 decides and `_Complex` integers: `buster-wf --specs` |
| **T4** | Entities and bindings; new types instead of changed ones; the queue is lowered before a prototype changes a name; the scopes of tags and enumerators | the rule for names without a binding | #6491; #5564's redeclaration group, #6154, #6224 | **built.** the cost on prototypes is measured. What a queued body sees behind it is #6172's |
| **T5** | **built.** 127 parameters (and so more than 64 bits in the three `kr_promoted_mask` fields), nested definitions, 16 dimensions on the readers that #6647 gave one limit | | #5607's pointers, parameters and definitions | 12 levels in any mix |
| **C1** | Constant values with their designated subobject, the three facts, the arithmetic, on `WfReal` for floating values | the four copies of a cast, `wf_float_val_*` with `wf_f80_*` and `wf_f128_*`, the arithmetic of `#if` | #6112, #6152, #6216, #6218, #6226, #6263, #6266, most of #6155 | **built.** operator × type × type agrees with clang, and so does the record's table of forms: `wf_opt_test --const`, with its inputs in `src/samples/compiler/constants` |
| **C2** | Static initializers, those with a null pointer constant included; objects with a value | `wf_ac_*`, `wf_float_init_*`, their dispatch | #5983, #6011, #5876, #6084, #6097, #6110, #6163, #6164, item 4 of #5948 | **built.** Random initializers that read random `const` objects agree with clang |
| **C3** | The context table, and the proofs that typing asks for | the callers' own rules; `wf_eval_const_expr_named_cold` stays as the fast path | #5564's constants group; #6123 at `-O0`; the rest of #6155; #6158; #6161; #6162; #6195; #5573's arguments | **built.** `(void *)(2 - 2)` is right through the old typer |
| **C4** | The typer merged into the walk | `wf_infer_expr_type_cold`'s own reader of operators, with its frames | #6159, #6967 | **built.** 100,000 random operands have clang's types, and what isn't evaluated has the messages of evaluated code |
| **C5** | One initializer walk at `-O0`, as deep as braces and types go | the static, automatic and counting walks | #5607's braces at `-O0`; #6890; what is left of #6113, #6114, #6115, #6120, #5760 and #6205 | **built.** Their tests and `wf_gen`'s initializers are right |
| **O1** | [buster-opt's types](#buster-opts-types) on the shared table | `WfOptType`'s table, the capture's readers, B1's, and their five dimension loops, `wf_opt_eval_const_leaf`; the alias classes | #6078; what is left of #6229 | **built.** The IR is unchanged or [explained](#what-changes-in-the-objects) |
| **O2** | [buster-opt's constants and initializers](#buster-opts-constants-and-initializers) | B1's `sizeof`, `_Alignof`, `offsetof`, selection and brace walks | #6592, #6593, #6871 and what B1 can know of #6123. (#5958, #6168, #6196, #5948 and #6115 were fixed in B1's copies.) | B1's fixtures are right. No function takes `-O0`'s code for an initializer |

**Order.** T1 to T5, C1 to C5, O1 and O2: all are built. A fix goes into the one reader or evaluator that each rule has now, never into a new copy.

**Late readings** are the second slice of [the other design](wavefront-one-front-end.md#slices). It brings the
positions and the four steps. T1 brings `wf_type_complete` and leaves `now` at "everything".

**No slice:** run-time arithmetic conversions in the lowering, which are [#6427](https://github.com/buster14a/buster/issues/6427) and wait for T1; what #5560 refuses on purpose, such as an
array of variable length with `cleanup`; record layout (#6117, #6118, #6119); the order in which bodies are read
(#6172); #5564's other groups; warnings.

## Evidence

The record is
[wavefront-type-constant-contracts-2026-12-23](https://github.com/buster14a/buster-performance/tree/a3784fd26373068cbdfa66bbdc15c5c215d80855/docs/measurements/wavefront-type-constant-contracts-2026-12-23)
in buster-performance:

- `wf_sema`'s counts, the census of types with its program, and the calls above;
- a script that asks clang and gcc again for each thing this document says about them that isn't a cell of `wf_sema`;
- 101 constants with both compilers' answers and this document's (`constants.tsv`);
- the program that makes random expressions with what [the rules](#three-facts-about-a-constant) predict and asks
  clang (`rules.c`). On a million of them, none of the four questions was predicted wrongly: whether an expression has
  a value, is accepted, is reported under `-pedantic-errors`, and folds as the size of an array at file scope. It
  skips what C17 decides against clang.

**Rows.** clang's own types of each unit, put through the rule in [A type in the engine](#a-type-in-the-engine):

| Corpus | Units | Most rows in a unit | Names with a row | Members | Parameters |
| --- | ---: | ---: | ---: | ---: | ---: |
| SQLite | 2 | 47 | 0.03% | 0.86% | 0.02% |
| Lua | 33 | 23 | 0.64% | 0.12% | 0.95% |
| musl | 1,361 | 10 | 0.05% | 0.02% | 0.01% |
| RAD Debugger | 5 | 609 | 1.33% | 2.58% | 1.08% |
| buster-cc and buster-opt | 2 | 108 | 0.24% | 1.50% | 0.26% |

The rows count the types of expressions too, whether or not the engine would ask for them. In the unit with 609, 335
are enums and 95 pointers to one of the others. Of its 12,744 declarations at file scope, 466 have a type with a row
and 113 of those are "the type of the first name", so at most 353 would miss the phrase memo.

**Cells known to be wrong,** by the slice that owns them, at `1889e56db`. T1, C1, C2, C3 and C5 since made theirs right:

| Slice | Wrong value | Missing refusal | False refusal | Abnormal end |
| --- | ---: | ---: | ---: | ---: |
| T1 | 1,792 | 14 | 1 | 3 |
| T2 | 18 | 81 | 7 | 0 |
| T4 | 6 | 5,172 | 0 | 0 |
| T5 | 102 | 0 | 50 | 0 |
| C2 | 16 | 17 | 277 | 0 |
| C3 | 86 | 200 | 1,039 | 0 |
| C4 | 26 | 372 | 0 | 0 |
| C5 | 32 | 0 | 10 | 3 |
| none (#5564's other groups, #6172) | 4 | 168 | 0 | 0 |

buster-opt at `-O2` differed from this in 21 lines of `known-opt.tsv`: 12 hold cells that it gets right, and 9 its
own failures, for O1, O2, T1 (#6169) and #6172. Since O2 it has 14 lines, all [#6172](https://github.com/buster14a/buster/issues/6172)'s
and all cells that buster-opt gets right, since it reads a function when the file has ended.
