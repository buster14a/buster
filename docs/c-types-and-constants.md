# C types and constant expressions

Two contracts for the wavefront engine ([#4961](https://github.com/buster14a/buster/issues/4961)): what a type is, and
what a constant expression is. Each rule gets one implementation, which every reader, the typer, the evaluators and the
lowering use. [The slices](#the-slices) at the end split the work.

Status, on December 23, 2026:

- **Built:** only the test matrix, [`wf_sema`](https://github.com/buster14a/buster/pull/6200) (slice S0).
- **Proposed:** the C interfaces here. Those of T1 and C1 are fixed once this document's review is cleared. Then both
  slices can start.
- **Checked:** what this document says about clang 23.1.8 and gcc 13.3, what it says the engine does today (at
  `e5e2dd1`), and the counts in [Evidence](#evidence).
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
| What a declarator declares | `wf_parse_decl_item_cold`; four readers of `(*name)`; the dimension loops around the eight calls of `wf_eval_array_bound_cold`; five more in buster-wf-opt |
| What the specifiers mean | the phrase reader's table (`wf_fs_read_phrase`) and a second loop |
| Whether two types match | `==` on type words, `wf_generic_types_match_cold`, `wf_fnptr_types_compatible_cold` |
| The type of `?:` | `wf_expr_tern_reduce_cold` in evaluated code, `wf_infer_expr_type_cold` elsewhere, and buster-wf-opt's |
| An integer constant's value | `wf_eval_const_expr_named_cold`, the integer half of `wf_ac_*`, `wf_opt_eval_const_leaf` |
| A static initializer's value | `wf_ac_*` for addresses, `wf_float_init_*` for floating values, the integer evaluator for the rest |
| Where an initializer's values go | four walks: static objects, automatic objects, element counts, buster-wf-opt |

A fix goes into one copy. #6008, #6041, #6042, #5960, #5983, #6011 and #6052 each fixed one, and #6064 had to add
`_Generic` to every evaluator and again to buster-wf-opt. `wf_sema` puts each form in each place. Of its 21,248 cells,
`buster-wf-cc` gets 12,312 right, compiles 2,024 to a wrong value, accepts 5,911 that it should refuse and refuses 995
that it should accept.

## Decisions

The owner's, which this document follows:

| Question | Decision |
| --- | --- |
| How a type is known | An interned number where the type word isn't enough. The 24-bit word stays, for code generation |
| Integer constant contexts | Fold what clang folds, and mark each fold as an extension |
| Where clang and gcc differ | clang's answer, unless C17 settles it or GNU C defines the extension |
| A function type's return type | Loses its own qualifiers, as C17 (DR 423) and gcc have it; clang keeps them |
| The typer | Merged into the evaluator last |
| buster-wf-opt | In the last slices |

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

Today a run-time `?:` takes its true arm's word. So `(c ? ip : vp) + 1` steps 4 bytes where both compilers step 1, and
`*(c ? (void *)0 : ip)` loads one byte ([#6148](https://github.com/buster14a/buster/issues/6148)).

### A type in the engine

```c
// A type: how a value of it is held, and what the word leaves out.
typedef struct WfType WfType;
struct WfType
{
    uint32_t word; // BUSTER_WF_TY_*
    uint16_t code; // in place: the qualifiers of its levels; or BUSTER_WF_TYPE_ROW and the number of its row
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

The code then has the 12 bits that it has today: four for `const`, four for `volatile`, three for `restrict`, and one
that tells `long long` from `long` and `signed char` from `char`. **Any other type has a row.** Every container uses
this one test, so each type has one spelling.

**Rows are for**

- enums, `aligned` and `may_alias` variants, and atomic structs and pointers;
- more pointers, or qualifiers on a deeper level, than fit;
- qualifiers behind a pointer to an array or a function;
- arrays of 0 elements, which GNU C has, so that they aren't arrays of unknown size;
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
    uint8_t kind;       // WF_ROW_ENUM, _POINTER, _ARRAY, _FUNCTION, _ATOMIC, _ALIGNED, _MAY_ALIAS or _QUALIFIED
    uint8_t quals;      // its own qualifiers
    uint32_t number;    // an enum's, an array's or function's in arr_info, an alignment
};
_Static_assert(sizeof(WfTypeRow) == 16u, "four rows in a cache line");
```

- **Rows never change.** Whether a struct is complete, its size and members, and an enum's integer type stay in
  `structs[]` and a new `enums[]`. Nothing like `WfOptType`'s `ptr_cache` comes along.
- **What it is made of is a whole type,** word and code. So `*p`, "without its own qualifiers" and "the plain type of a
  variant" are one load each.
- **A row is found by its content** in a hash like `arr_ht`. The same content gives the same number.

### Where types are held

| Where | Today | After T1 |
| --- | --- | --- |
| Names (`ident_ty_extra`), members (`bf_meta`), undo entries, phrases | word and 13-bit code | word and 15-bit code: in place, or a tag and a 14-bit row number |
| A parameter list being read (`wf_param_pack`) | 19 bits of identifier, 13 of code | 17 and 15. The tag is then the word's sign bit, so `_mm512_movepi32_mask` finds the rows of 16 parameters |
| A signature's parameters (`param_words`) | the word with eight bits of code, or a number in `tyex_far` | the same, or a row: a `void` that isn't a pointer (bit 21 set, bits 4 to 6 clear), which no parameter is, with the row's number in the other bits |
| A row, buster-wf-opt's tables | | word and code |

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
  `c_wavefront_encode.c`, `c_wavefront_always_inline.c` and `c_wavefront_lower.c`. In a row's code those bits are part
  of its number.

What needs no row, though it isn't in the word either:

- **A function without a prototype.** `int ()` and `int (void)` are two types: both compilers refuse one typedef for
  both. They share an `arr_info` entry today. Its `total_bytes`, 0 for every function type now, will tell them apart. A
  function's name has no such entry, so its binding says it in bit 5, which is free. Today `int f();` counts as
  `f(...)` at file scope, one cause of [#6156](https://github.com/buster14a/buster/issues/6156), and as `f(void)` in a
  block.
- **A function's own declaration.** Its binding and its lazy prototype stand for its type until something asks for it,
  such as `__typeof__(f)` or a second declaration. Otherwise every prototype of a header would pay.
- **An array of variable length** ([#5560](https://github.com/buster14a/buster/issues/5560)). Its count in `arr_info`
  is the frame slot that holds its size, or the mark that nothing computes it.
- **What a typedef's own `aligned` asked for.** It is in the upper half of the typedef's binding, which holds only a
  larger alignment today (the cause of [#6153](https://github.com/buster14a/buster/issues/6153)). A row is made only
  where the alignment differs from the type's own. So `__m128i`, which asks for its natural 16, stays in place, and
  `wf_fs_read_phrase` has to drop its test that a named typedef has no alignment of its own. Otherwise every function
  that returns an `__m128i` leaves the fast path.
- **A vector with an alignment of its own,** such as `__m128i_u`, does get a row, whose canonical type is the plain
  vector. It also keeps its struct number in the word, because layout reads the alignment there.

### How long a number lives

Rows have the life of struct, array and signature numbers: they belong to a unit. Today's `tyex_deep` and `tyex_far`
live as long as the engine, so a unit can be refused because of the units before it
([#6194](https://github.com/buster14a/buster/issues/6194)).

| Event | What happens to rows and numbers |
| --- | --- |
| A new unit | Rows above the predefined ones are dropped and their hash slots cleared, as `arr_ht_slots` does for arrays |
| The same preamble again (sticky) | The same, down to the preamble's count |
| A preamble is captured or restored | Rows are a pool table. Their hash slots are a record like `WF_PRE_K_ARR`, which fills the hash again |
| The end of a function | An array type with a frame slot means nothing any more, and its number may come back for another array. So no entity and no signature keeps one: where a signature is made, a slot anywhere in its types becomes the mark "not computed", also behind a typedef, as in `typedef int Row[n]; extern void g(Row *r);` |
| Visibility and weak entries | Belong to a unit too: a pool table, append-only with the last entry of a name counting, as `fn_align_ids` is |
| A remembered declaration phrase | Lives as long as the engine, so it holds a type in place, or "the type of its first name" where that is the declared type as it stands: `T x;` and `T f(int);`. Not `T x[4];`, and not `T f(int);` when `T` has qualifiers of its own. No other phrase with a row is remembered |
| A header replay | Holds tokens and macros, no types |
| The recorder | Writes rows to a section of their own, and gives members their qualifiers, which `WfRecField` has no room for today. The record version goes up |
| The table is full | Refused by name, counted per unit with its preamble |
| Output | No number reaches an object, an order or a message |

**Parity.** A cold process for each unit, and a warm batch in given, reversed and shuffled order, with and without the
pool, give the same objects. New fixtures: neighbouring units in which one number means different types, and a batch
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
bool wf_type_step(WfEngine* eng, WfType pointer, WfStep* out);        // bytes, or the slot that has them
uint32_t wf_type_own_quals(const WfEngine* eng, WfType t);
```

The typer, the evaluator, the lowering and buster-wf-opt call these. For a type in place, `wf_type_pointer_to`,
`wf_type_target` and `wf_type_plain` are shifts and masks on the code, as `wf_tyex_ptr` and `wf_tyex_deref` are.

| Rule | C17 | What to watch |
| --- | --- | --- |
| Pointer to | 6.7.6.1 | the depth that the word holds |
| Qualify | 6.7.3 | an array's qualifiers go to its elements |
| Value | 6.3.2.1p2-4 | drops `_Atomic` too; [#6159](https://github.com/buster14a/buster/issues/6159) keeps it |
| Parameter | 6.7.6.3p7, p8, p15 | an array or function becomes a pointer; own qualifiers go, `_Atomic` stays |
| Promote | 6.3.1.1p2 | a bit-field narrower than `int` becomes `int`, also an unsigned one |
| Arithmetic | 6.3.1.8 | the larger real type, complex if either is ([#6165](https://github.com/buster14a/buster/issues/6165)) |
| `?:` | 6.5.15p3-6 | null pointer constants; `void *`; qualifiers of both targets; the composite of compatible targets |
| Same, compatible, composite | 6.2.7, 6.7.2.2p4, 6.7.3p10, 6.7.6 | see below |
| Step | 6.5.6 | 1 for `void` and functions (GNU C); none for an incomplete type |

**One reader per grammar.** `wf_parse_decl_item_cold` becomes the only declarator reader. For specifiers, T3
generalizes the phrase reader's branch-free table (`wf_fs_word_bit`, `wf_fs_type_of`). A reader returns its result and
leaves nothing in engine fields such as `last_ty_extra`, or `vm_params` and `vm_types`, which came with variable length
arrays. **Fast paths** are a closed list of shapes that give the general reader's answer, and a parity test holds them
to it.

### Rules that needed settling

1. **Function types** drop the own `const`, `volatile` and `restrict` of the return type (6.7.6.3p5) and of each
   parameter (p15). They keep `_Atomic`, which makes another type (6.2.5p27): both compilers refuse
   `_Atomic int f(void); int f(void);`. So a qualified parameter has two types: the name's, which keeps the qualifiers
   for the body, and the signature's, which doesn't.
2. **Qualifying an array** qualifies its elements (6.7.3p9): `const A` for `int A[2][3]` is `const int[2][3]`.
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
6. **Pointer steps.** A pointer steps by the size of what it points to: 1 for `void` and for a function, and the slot's
   value for an array of variable length. A pointer to an incomplete type has no step, and adding to it is refused.
   Today it steps 0 at `-O0` and 1 at `-O2` (#5564).
7. **Vectors.** One type for one element type and count, whatever its alignment. Vectors of different signedness need a
   cast, as GNU C has it; clang converts them without one.

### The expression record

What an expression is, beside its value. The typer returns it from T1 on, and C4 fills the last properties.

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
| `p - q`; `sizeof`, `_Alignof`, `offsetof` | `long`; `unsigned long` | value |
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
  limit, `void *` (whose `*` gives `char` today, [#6157](https://github.com/buster14a/buster/issues/6157)), arrays,
  records, enums, `_Bool`, `__int128`, `long double` and atomics.

### Limits

C17 5.2.4.1 asks for 12 pointer, array and function declarators in any mix, 127 parameters and 63 struct definitions
inside one another.

| Limit | Today | After T1 and T2 | After T5 and C5 |
| --- | --- | --- | --- |
| Pointers to an object | 7; the 8th gives wrong code | the 8th is refused by name | 12 or more |
| Pointers to a function | 4; the 5th equals the 4th | the 5th is refused by name | 12 or more |
| Array dimensions | 8; more is refused or lost, by reader (#6078) | one answer at `-O0`, and no fewer than any reader takes today | 12 or more |
| Parameters | 64, then refused | the same | 127 |
| Struct definitions inside one another | 16, then refused | the same | 63 or more |
| Structs nested in an initializer, `{ 7 }` | automatic: 16, then wrong code, and 24 at `-O2`; static: 63 | the same | 64 for both, then refused by name |
| the same with every brace | automatic: 16, wrong code at 17, then refused; static: 17, then refused | the same | 64 for both, then refused by name |

## Contract 2: constant expressions

### One walk

One walk reads an expression, evaluated or not. It always gives the record, and it proves a constant wherever a type
depends on one.

- **"Not evaluated" means** only that no code is made and that a value it can't compute is no error. An undeclared name
  or a type error there is still refused.
- **One exception:** `sizeof` and `__typeof__` do evaluate an operand whose type has a variable size (6.5.3.4p2). So
  the caller says whether code may be made, as `vm_eval` does now.
- **No value without its status.** Nothing returns 0 for "can't tell". Two bugs of today come from that: `vector_size`
  takes what the evaluator had when it stopped ([#5573](https://github.com/buster14a/buster/issues/5573)), and `sizeof`
  of an array literal whose extent isn't folded is 0 ([#6195](https://github.com/buster14a/buster/issues/6195)).

```c
// Reads [s, e). The constant is stored where VALUE is given and the expression has one.
void wf_walk_expr(WfEngine* eng, uint32_t s, uint32_t e, WfWalkMode mode, WfExprInfo* out, WfConst* value);
// The integer that a context asks for, or a message: the one entry point of enumerators, widths, extents and the rest.
bool wf_const_int(WfEngine* eng, uint32_t s, uint32_t e, WfConstContext context, int64_t* out);
```

### Three facts about a constant

With `int x;` and clang's answers:

| Fact | `2 - 2` | `0 * (1 << 99)` | `0 && x` |
| --- | --- | --- | --- |
| **Known:** it has a value | yes | yes | yes |
| **Accepted** as an integer constant expression, by ISO C or as an extension | yes | yes | no |
| **ISO** (6.6p6) | yes | no | no |

Each fact implies the one above it. The last two can also be "only where not evaluated", so an operand has one of three
answers for each:

- **A comma and a division by zero** are "only where not evaluated". `?:`, `&&` and `||` turn that into "yes" for the
  operand that they leave out. So `1 ? 0 : (1/0)` is accepted and ISO.
- **A variable, a call and an assignment** are "no", evaluated or not. So `0 && x` and `1 ? 3 : f()` have a value, but
  aren't accepted.
- **A cast and an operator** take the weaker of their operands' answers.
- **An overflow** is accepted and not ISO. `__builtin_constant_p(x) ? x : 0` is accepted, and clang reports nothing for
  it.

### Contexts

Each caller names its context. One table says which fact it needs and what happens without it:

| Context | Needs | Without it |
| --- | --- | --- |
| Enumerator, `case`, bit-field width, `_Static_assert`, array designator | known | refused |
| Array extent where C17 allows no variable length | known | refused |
| Every other extent | accepted | the length is variable |
| Null pointer constant | accepted, and 0 | a plain integer or `void *` |
| `__builtin_choose_expr`, `_Alignas`, `aligned`, `vector_size`, a constructor's priority | accepted | refused |
| Static initializer | known, or an address | refused |
| `__builtin_constant_p` | known | 0 |

- **C17 allows no variable length** for an array at file scope, a `static` or `extern` one, a member, a compound
  literal, or an array with an initializer. There a known value is enough for clang:
  `const int k = 2; static int a[k];` has two elements. The extent inside `(*p)[k]`, in a block's typedef and in
  `sizeof(int[k])` stays variable.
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
    uint8_t storage;   // WF_BASE_NONE, _STATIC, _WEAK, _THREAD, _AUTOMATIC, _FUNCTION, _STRING, _LITERAL or _LABEL
    bool designates;   // whether `object`, `elements` and `index` mean anything
    int64_t offset;
    WfType object;     // the subobject that it designates
    uint32_t elements; // of the array it moves in, 1 for a lone object
    uint32_t index;    // there; equal to `elements` one past the end
};

typedef struct WfConst WfConst;
struct WfConst
{
    WfType type;
    uint8_t kind;    // WF_CONST_INT, _FLOAT, _ADDRESS, _LABEL_DIFFERENCE or _BYTES
    uint8_t facts;   // known, accepted, ISO, and the two "only where not evaluated"
    uint16_t reason; // why it isn't a constant, or isn't ISO
    union
    {
        __int128 integer;
        struct
        {
            __float128 re;
            __float128 im;
        } real;           // each kept in its own type's format
        WfAddress address;
        WfConstBytes bytes; // of a struct, union, array or vector in the scratch image, with its address leaves
    };
};
```

**An address keeps what it designates.** `*(&s.b)` is 42 and `*(s.a + 2)` is refused, though both are `s + 8`:

- **The base knows its storage.** An automatic one can be read and compared inside one initializer, never emitted or
  kept. So `static int x = *(&s.b);` works for an automatic `s`, and `const int *const p = &s.b;` gives `p` no value
  there. A weak symbol's address isn't known to be non-null ([#6163](https://github.com/buster14a/buster/issues/6163)).
- **Only a cast to the same type, qualifiers at any level aside, keeps the subobject.** `*(int *)&n` is read for a
  `const int n`. Through `unsigned *`, through `void *` and back, or as `(const int *)&s` it isn't, but the address can
  still be emitted or compared.

**One arithmetic.** Each operation is done in the type that 6.3.1.8 gives its operands: integers in 64 bits, or 128
when the type asks, and cut to the type after each step; each floating type in its own format; vectors lane by lane;
addresses; label differences. Today a cast from a floating expression computes with integers, so
`enum { N = (int)(1.5 * 2) };` is 2 ([#6152](https://github.com/buster14a/buster/issues/6152)). `#if` can share it.

### Which objects have a value

- **A compound literal** can be read whether it is `const` or not. Only a literal whose own type is an array needs
  `const`, and only at file scope: clang reads `((const int[]){1, 2})[1]` and refuses it without `const`, but reads an
  array member of a struct literal either way.
- **A named object** has a value when all of these hold:
  - it is `const` itself (a `const` member of another object isn't enough), and nothing on the path is `volatile`;
  - its symbol isn't weak;
  - its definition has an initializer, all of it constant, and comes before the use in the file;
  - the read follows its path: inside the array, not one past, of the stored type, and in the member that a union
    holds.
- **A constant object** is its bytes, its address leaves and the member that each union holds. A `const` pointer
  therefore keeps the address itself: clang reads `*p` for `p = &s.b` and refuses it for `p = s.a + 2`.
- **Static storage:** the bytes come from the definition. Address leaves and union members are noted beside them only
  where bytes and relocations can't give them back. C2 measures that cost on the corpora's tables.

**An automatic `const` object** has no image to read, so its initializer is read again when something asks:

- **Its declaration notes** the initializer's first token and the marks of both undo logs just after its own name. The
  notes are in an array beside the undo log, one place for each entry, because `WfUndo` stays at 16 bytes. Binding a
  name clears its place.
- **On demand** the walk sets aside what was bound later, evaluates into a scratch image, and puts it back. It has its
  own save buffer and leaves the logs' counts alone. So what an initializer declares, as in
  `sizeof(struct Q { int x; })`, is pushed above and popped again, and overwrites nothing.
- **A search of the log skips what was set aside.** In
  `const int a = 10; const int b = a + 1; { const int a = 20; static int z = b; }`, reading `b` again must find the
  outer `a`, though the inner one still lies in the log above it.
- **A body that is read again is the same definition.** `struct S; const int a = sizeof(struct S { int x; });`
  completes the outer `S`, so a second reading meets a complete one. A tag remembers its body's first token, and that
  token again is no second body. The body is still read, because what is declared inside it may be used behind it, as
  in `sizeof(struct S { enum { K = 5 } x; }) + K`. Its tags and enumerators are bound for the reading, and `S` keeps
  its members.
- **It never nests.** One reading collects the names whose values aren't known yet, a work list evaluates them, and a
  second reading finishes. So each initializer is read at most twice, and a long chain stays linear.
- **A struct completed after the mark stays complete.** That can't change a value, because an initializer that needs
  the complete type was already refused at its declaration.
- **Cycles and failures.** An object under evaluation is marked, and meeting it again gives no value. Every result is
  kept, failures too. A failure is an error only where the value is needed. Mark and result belong to the declaration's
  undo entry, which each declaration resets, so two `const int a` in nested or sibling blocks never share them.

### Where an initializer's values go

One walk gives each subobject in order (offset, type, bit-field) with its value's tokens. The static image, automatic
stores, element counts and the scratch image all use it, and so does `wf_stream_init_continue_cold`, which stays on
top.

- **A later value clears the subobject first** (6.7.9p19): its bytes, relocations, address leaves and union members
  ([#6114](https://github.com/buster14a/buster/issues/6114)).
- **A range is evaluated once and its block repeated** (`[off, off + len)`, N times). So nested ranges work, and one
  compound literal serves every element ([#5760](https://github.com/buster14a/buster/issues/5760)). GNU C defines the
  once; clang can't compile a range with a side effect.
- **An array takes a compound literal of its type** as its value, element by element. Today an automatic one gets the
  literal's address ([#6192](https://github.com/buster14a/buster/issues/6192)).

## Redeclarations

Two records, because C has two:

- **The entity**, one per name with linkage in the unit: kind, linkage, thread-local, type over all its declarations,
  and whether it is declared, tentative or defined. Every declaration with linkage is checked against it, seen or
  hidden. So `extern int a` in one function and `extern long a` in another is refused.
- **The binding**, one per scope: what the name means here. Its type is the composite with the declaration *visible*
  here. So a block's `extern int a[3]` completes an outer `a[]` inside the block only, and an outer `a[]` after such a
  block stays incomplete.

A name's first file-scope binding is its entity. A separate one is made only at a second declaration or a block-scope
`extern`, so `wf_fs_phrase_run` stays as it is.

| Checked | Accepted | Refused |
| --- | --- | --- |
| Kind | the same typedef, prototype or `struct S;` again | an object, then a function, typedef or enumerator |
| Definition | `int x; int x;`, `int x = 1; int x;` | `int y = 1; int y = 2;`, two bodies of a function or struct, an enumerator twice |
| Linkage | `static` then `extern`; a `static` prototype, then a plain definition | plain, then `static`, also when the first is hidden; `{ int x; extern int x; }` |
| Hidden `static` | `static int x;`, a local `x`, then a block's `extern int x`. Undefined in C17, refused by gcc; for clang it names the static one | |
| Type | compatible: `int a[]; int a[3];` | `int x; long x;`, `int a[2]; int a[3];`, also across functions |
| Scope | the same name in an inner block; a block `extern` twice; a block `static`, then an inner `extern`, which is another object | one name for two locals, parameters, members or labels, or for a parameter and a local of the body |

**Order.** Function bodies wait in a queue. A redeclaration that changes what a name means, as `extern int a[3];` after
`a[]` or `int g(int);` after `g()`, lowers that queue first, since those bodies must not see it. `static inline` bodies
and buster-wf-opt read later still, which is [#6172](https://github.com/buster14a/buster/issues/6172)'s to change.

## Cost

- **The rules run on cold paths.** Compiling `sqlite3.c`, 269,376 lines, makes 246 calls of the typer, 277 of the
  integer evaluator, 313 of the address evaluator and 174 of the general declarator reader. The RAD Debugger, the
  heaviest unit, makes 2,781, 6,411, 2,575 and
  32. That is why these functions are scalar: there are too few operands at a time to fill a vector. The parameter
      words, the keyword table and `arr_info`'s hash stay as wide as they are.
- **What hot code must not get** is another load or branch for a type in place. A name's code is read where it is read
  today, and the test for a row is one bit. At most 1.3% of a corpus's names, 2.6% of its members and 1.1% of its
  parameters have a row.
- **T4** checks each second declaration of a name. `sqlite3.c` has 1,626 among its 6,471 at file scope, and no unit of
  the corpora has an `extern` in a block.
- **C2** adds one store to `wf_bind_push`, which `sqlite3.c` runs 8,769 times.
- **T1's goal** is to win back the 0.3% that #6049's wider qualifiers cost.

## The slices

One pull request each, claimed by a comment on the tracker, [#6202](https://github.com/buster14a/buster/issues/6202).
Each keeps the corpora's objects identical except for a named fix, passes `wf_gates` and stays inside the 9700X's 1%
gate. **A slice is done** when `wf_sema`'s `known.tsv` and `known-opt.tsv` name it no more, and when what the last
column adds holds.

| Slice | Does | Deletes | Closes | And |
| --- | --- | --- | --- | --- |
| **T1** | The type table and its life, the rule functions, 15-bit codes, the expression record | `tyex_deep`, `tyex_far`, `wf_generic_types_match_cold`, `wf_fnptr_types_compatible_cold`, the run-time `?:`'s own rule | the `_Generic` half of #6077; #6148 at `-O0`; #6153; #6156's `_Generic`; #6157; #6160; #6165; #6169; #6193; #6194 | round trips and parity pass |
| **T2** | One declarator reader at `-O0` | the dimension loops, the four readers of `(*name)` | #5976, the rest of #5784, #6156's two declarators | #5560's fixtures pass |
| **T3** | One specifier table, from the phrase reader's | the second specifier loop | | every keyword set of up to five agrees with clang |
| **T4** | Entities and bindings; the queue is lowered before a name changes its meaning | | #5564's redeclaration group, #6154 | the cost on prototypes is measured |
| **T5** | Types past the word, 127 parameters (and so more than 64 bits in the three `kr_float_mask` fields), nested definitions | the clamp in `wf_ty_ptr` | the rest of #6077; #6078 at `-O0`; #5607's pointers, parameters and definitions | 12 levels in any mix |
| **C1** | Constant values with their designated subobject, the three facts, the arithmetic | the four copies of a cast, `wf_float_val_*` | | operator × type × type agrees with clang |
| **C2** | Static initializers, those with a null pointer constant included; objects with a value | `wf_ac_*`, `wf_float_init_*`, their dispatch | #5983, #6011, #5876, #6084, #6097, #6110, #6112, #6163, #6164, item 4 of #5948 | |
| **C3** | The context table, and the proofs that typing asks for | `wf_eval_const_expr_typed_cold` | #5564's constants group; #6123 at `-O0`; #6152; #6155; #6158; #6161; #6162; #6195; #5573's arguments | `(void *)(2 - 2)` is right through the old typer |
| **C4** | The typer merged into the walk | `wf_infer_expr_type_cold` | #6024; #6063 at `-O0`; #6159; #6167 | the typer's fuzz finds 0 wrong |
| **C5** | One initializer walk at `-O0`, 64 levels | the automatic and counting walks | #6113, #6114, #6115, #6120, #5760 and #5607's braces at `-O0`; #6192 | `wf_gen`'s initializers are right |
| **O1** | buster-wf-opt's types on the shared table | `WfOptType`'s table, the capture's and B1's five dimension loops | #6078, #6148 and #6154's block half at `-O2` | the IR is unchanged or explained |
| **O2** | buster-wf-opt's constants and initializer walk | `wf_opt_eval_const_leaf`; B1's `sizeof`, `_Alignof`, `offsetof`, `__builtin_constant_p`, selection and brace walk | #5958; #6168; #6196; the rest of #5948; #6063, #6123, #6115 and #6192 at `-O2` | B1's fixtures are right |

**Order.** T1 and C1 start together once this review is cleared. T2 to T5 and C2 to C5 follow side by side. C2 needs
T1, C4 needs C3, and C5 needs C2. O1 and O2 are last. **Until a slice lands,** a fix in its area goes into the reader
or evaluator that the slice keeps, not into a new copy.

**What buster-wf-opt keeps for itself.** `tbaa_class` moves to a table of its own, keyed by a type's word and code.
`[static N]` and "was an array" stay with each parameter in `WfOptUnitStore`, and `packed` with the struct or member,
because no type has them: a parameter `a[static 256]`, `a[256]` and `*a` have one type.

**No slice:** run-time arithmetic conversions in the lowering (#5853, #6060); what #5560 refuses on purpose, such as an
array of variable length with `cleanup`; record layout (#6117, #6118, #6119); the order in which bodies are read
(#6172); #5564's other groups; warnings.

## Evidence

The record is
[wavefront-type-constant-contracts-2026-12-23](https://github.com/buster14a/buster-performance/tree/4448d2b61f413779e8c626472685c6eec9cf74e8/docs/measurements/wavefront-type-constant-contracts-2026-12-23)
in buster-performance: `wf_sema`'s counts, the census of types with its program, the calls above, and a script that
asks clang and gcc again for each thing this document says about them that isn't a cell of `wf_sema`.

**Rows.** clang's own types of each unit, put through the rule in [A type in the engine](#a-type-in-the-engine):

| Corpus | Units | Most rows in a unit | Names with a row | Members | Parameters |
| --- | ---: | ---: | ---: | ---: | ---: |
| SQLite | 2 | 47 | 0.03% | 0.86% | 0.02% |
| Lua | 33 | 23 | 0.64% | 0.12% | 0.95% |
| musl | 1,361 | 10 | 0.05% | 0.02% | 0.01% |
| RAD Debugger | 5 | 609 | 1.33% | 2.58% | 1.08% |
| buster-wf-cc and buster-wf-opt | 2 | 108 | 0.24% | 1.50% | 0.26% |

The rows count the types of expressions too, whether or not the engine would ask for them. In the unit with 609, 335
are enums and 95 pointers to one of the others. Of its 12,744 declarations at file scope, 466 have a type with a row
and 113 of those are "the type of the first name", so at most 353 would miss the phrase memo.

**Cells known to be wrong,** by the slice that owns them, at `e5e2dd1`:

| Slice | Wrong value | Missing refusal | False refusal | Abnormal end |
| --- | ---: | ---: | ---: | ---: |
| T1 | 1,791 | 12 | 1 | 3 |
| T2 | 16 | 81 | 0 | 0 |
| T4 | 3 | 5,168 | 0 | 0 |
| T5 | 102 | 0 | 50 | 0 |
| C2 | 16 | 14 | 239 | 0 |
| C3 | 39 | 113 | 695 | 0 |
| C4 | 25 | 371 | 0 | 0 |
| C5 | 32 | 0 | 10 | 3 |
| none (#5564's other groups, #6172) | 0 | 152 | 0 | 0 |

buster-wf-opt at `-O2` differs from this in 20 lines of `known-opt.tsv`: 12 hold cells that it gets right, and 8 its
own failures, for O1, O2, T1 (#6169) and #6172.
