# C semantics as class bytes

A derivation, for the wavefront engine ([#4961](https://github.com/buster14a/buster/issues/4961)), of a
representation in which type checking, implicit conversions, constant evaluation and lowering run on AVX-512 byte
arithmetic, masks and in-register table lookups, and of the operations that must stay ordered, with a proof for each.
It applies the [data-parallel first](../AGENTS.md#data-parallel-first) rule to C's semantics: where C fixes an order,
name the ordered part, prove it is one and keep it small.

Status, on December 21, 2026:

- **Nothing here is implemented.** The engine types expressions with its 24-bit type word (`BUSTER_WF_TY_*`,
  `BUSTER_WF_TYEX_*`) and scalar code such as `wf_expr_usual_arith`.
- **Checked:** integer promotion, the usual arithmetic conversions, the rule for integer conversions that need no
  code, and the three gadgets of [the ordered residue](#the-ordered-residue). The programs and their output, and 18
  design oracles for scopes and pointer pairs, are in
  [buster-performance](https://github.com/buster14a/buster-performance/tree/1ef3079329bc0042701de09ee448ad697011955f/docs/measurements/c-semantics-bytes-4961-2026-12-21).
- **Not run:** the constraint lookup, the result rules, the constant-evaluation rounds and the lowering lookups. They
  are designs.
- **No throughput is claimed.** [What this does not show](#what-this-does-not-show) has the measurements that argue
  against building it as separate passes, and the censuses that would decide.

The target is C17 on x86-64 System V (LP64). Initializers with brace elision, variable-length arrays, `_Atomic` and
GNU extensions are not covered. [C types and constant expressions](c-types-and-constants.md) has the rules for those, and
where the engine keeps a type.

## Summary

- A type is a **class byte** and a 32-bit **type id**. The class byte's low six bits index a 64-entry table in one
  `vpermb`, so every function of one class is one instruction for 64 nodes.
- The classes are numbered so that the usual arithmetic conversions are `max` across widths and `or` within one:
  five instructions for 64 operand pairs, with no table.
- Constraints are a lookup that returns the set of right-operand categories an operator allows for a left category,
  and one bit test.
- An implicit conversion is a byte per operand edge; for integers it is a compare, because a value held in 64 bits as
  its own type extends it is already the value in every wider type.
- **Three dependences are ordered**, each P-hard by a gadget that costs a constant number of tokens a gate: macro
  state across directives, whether a name is a type across one shape of ambiguous statement, and a declaration's type
  through a constant that needs another declaration's type. Each is scheduled by dependence level, not by token.
- Everything else in the four phases is a lookup, a scan with a bounded summary, a sort, or a round per level of an
  expression tree.

## Representation

### Node columns

One row per expression node, in postfix order, as columns:

| Column | Width | Holds |
| --- | --- | --- |
| `kind` | 1 byte | the operator |
| `cls` | 1 byte | the class in bits 5–0, lvalue in bit 6, integer constant expression in bit 7 |
| `ty` | 4 bytes | the type id, of the unqualified type |
| `qual` | 1 byte | the type's own qualifiers: `const`, `volatile`, `restrict` |
| `val` | 8 bytes | a constant's value, held as its type holds it: sign- or zero-extended to 64 bits |
| `lhs`, `rhs` | 4 bytes each | the operands' rows |

`vpermb` reads only the low six bits of an index byte, so the two flags in `cls` cost nothing in a lookup and need no
masking before one.

### The class byte

| Bits 5–3 (tier) | Classes |
| --- | --- |
| 0: narrower than `int` | 0 `_Bool`, 1 `char`, 2 `signed char`, 3 `unsigned char`, 4 `short`, 5 `unsigned short` |
| 1: 32-bit | 8 `int`, 9 `unsigned` |
| 2: 64-bit | 16 `long`, 17 `unsigned long`, 18 `long long`, 19 `unsigned long long` |
| 3: 128-bit | 24 `__int128`, 25 `unsigned __int128` |
| 4: `float` | 32, and 36 `float _Complex` |
| 5: `double` | 40, and 44 `double _Complex` |
| 6: `long double` | 48, and 52 `long double _Complex` |
| 7: not arithmetic | 56 pointer, 57 array, 58 function, 59 struct, 60 union, 61 `void`, 63 poison |

In the arithmetic tiers bit 0 is unsigned, bit 1 is `long long` and bit 2 is complex. Poison is the class of an
expression that already has a diagnostic; it absorbs later checks.

The constant evaluator's two-bit class (`wf_const_class` and `wf_const_common` in `c_wavefront_lower.c`: bit 1 for 64
bits, bit 0 for unsigned) is this byte restricted to tiers 1 and 2 without the `long long` bit, and its rule for a
common class is the one [below](#usual-arithmetic-conversions).

### Type table

Pointers, arrays, functions, structures and unions are unbounded in number, so they are interned: a type id indexes
columns `cls`, `base` (the pointed-to, element or return type), `base_qual` (that type's qualifiers, a byte), `size`,
`align` and `complete`. Three properties are chosen:

- **An id names an unqualified type.** A type's own qualifiers travel beside its id: in a node's `qual` column, or
  in the `base_qual` of a type derived from it. `int *` and `const int *` are two ids whose rows have the same `base`
  and different `base_qual`; `int **` and `const int **` have different `base` ids.
- **Identity is equality.** Equal unqualified types have equal ids, so "the same type but for its qualifiers" is one
  `vpcmpeqd`. Compatibility is that equality except for arrays of unknown size and functions without a prototype;
  those pairs are found by their class and compressed to a cold queue.
- **The first 64 ids are the classes.** An arithmetic type's id is its class byte, so an arithmetic result's `ty` is
  `vpmovzxbd` of its `cls` and takes no table access.

Interning is a set insertion: the order of insertions changes ids and nothing else. Ids are made deterministic by
giving each new type the position of its first occurrence, which is a sort and a deduplication, not an ordered walk.

## Operations

### Integer promotion

`p = vpermb(cls, PROMOTE)`, where `PROMOTE` maps the classes of tier 0 to 8 (`int`) and every other class to itself
(C17 6.3.1.1p2: `int` holds every value of each type narrower than it). The table's entries have bits 6 and 7 clear,
so the result is a bare class. A bit-field's class is set where its member is read, by one compare of its width
against 32 (`wf_ty_promote_bitfield` in `c_wavefront_base.h` is the engine's form).

### Usual arithmetic conversions

For promoted classes `p` and `q` (C17 6.3.1.8):

```text
either = p | q
same   = vptestnmb(p ^ q, 0x38)                     ; one mask bit per pair: equal tiers
r      = vpblendmb(same, vpmaxub(p, q), either)     ; or within a tier, max across tiers
r      = r | (either & 4)                           ; complex if either operand is
```

Why it is the standard's rule:

- **Different tiers.** The result is the operand of the higher tier. For floating tiers this is the rule's first
  three steps, and a floating type wins over any integer. For two integer tiers the wider type has the greater rank;
  if the two have the same signedness it is the result; if it is unsigned, an unsigned type of rank at least the
  other's is the result; and if it is signed it holds every value of the narrower unsigned type, so it is the result.
  The tier is in the byte's high bits, so `vpmaxub` returns that operand's byte.
- **The same tier.** In tier 1 the result is unsigned if either operand is. In tier 2 the four types are the
  products of two independent bits: the result has the greater rank (the `or` of the `long long` bits), and it is
  unsigned if either operand is, including the one case that takes the rule's last step, `unsigned long` with
  `long long`, where `long long` cannot hold every `unsigned long` and the result is `unsigned long long`. That is
  `or`. No total order of the four gives this, which is why the rule is not `max` alone.
- **Complex.** The type domain is kept apart from the real type's rank (6.3.1.8p1), so the complex bit is an `or`
  over the whole byte.

Run with these instructions over every pair of the 20 arithmetic types, the rule and promotion agree with what
clang's `_Generic` selects for `(A)0 + (B)0`: 0 mismatches of 400.

### Constraints

An operator's constraints (C17 6.5.5 to 6.5.17) depend on its group and on each operand's **category**, a
coarsening of the class:

| Category | Members |
| --- | --- |
| 0 | integer |
| 1 | real floating |
| 2 | complex |
| 3 | pointer to an object type |
| 4 | pointer to `void` |
| 5 | pointer to a function |
| 6 | structure or union |
| 7 | `void` |

A category is `vpermb(cls, CATEGORY)`; for a pointer it is refined by the class of its `base`, one gather on the
pointer lanes. There are 11 operator groups: `*` and `/`; `%` and the bitwise operators; shifts; `+`; binary `-`;
relational; equality; `&&` and `||`; assignment (with argument passing, `return` and initialization, which convert
"as if by assignment"); the conditional operator's arms; and the comma.

```text
allowed = vpermi2b(group << 3 | category_a, ALLOW)   ; 16 x 8 entries: a set of right categories
bit     = vpermb(category_b, ONE_HOT)
ok      = vptestmb(allowed, bit)
```

Four masks refine `ok`, and they are kept apart because the operators need different ones:

- **Null pointer constants.** An integer constant expression of value 0, or one cast to `void *`, is a flag of the
  expression, not a class: it is accepted against any pointer where the group allows it.
- **Compatible pointed-to types.** Relational and equality operators, subtraction, assignment and the conditional
  operator take pointers to qualified or unqualified versions of compatible types (6.5.8p2, 6.5.9p2, 6.5.6p3,
  6.5.16.1p1, 6.5.15p3). The test therefore ignores the pointed-to types' own qualifiers: `vpcmpeqd` on the gathered
  `base` ids, which name unqualified types. `int *` compares with `const int *`; `int **` does not compare with
  `const int **`, whose `base` ids differ. Lanes that fail the equality but have array or function bases go to the
  cold queue.
- **Qualifiers, where the direction matters.** Assignment and what converts as if by it: the left pointed-to type
  must have every qualifier of the right one, `vptestnmb(base_qual_b, ~base_qual_a)`. Comparison and subtraction have
  no qualifier test, and the conditional operator's result takes the `or` of the two (6.5.15p6).
- **Completeness.** Subtraction and pointer plus or minus an integer need a complete object type (6.5.6p2, p3), a
  test of the base's `complete` column. Relational comparison does not: two pointers to one incomplete structure
  type compare.

Nine pointer pairs in the record's `oracles.py` fix these cases; clang and gcc agree on all of them.

### Result types

A second lookup on the same index gives a rule: the usual arithmetic conversions' result, the promoted left operand
(shifts), `int` (comparisons and logical operators), the left operand's type (assignment), the pointer operand's
type, or `long` (pointer difference). Each candidate is a register that already exists, so the rule is applied by
masked moves under `vpcmpeqb` masks of the rule byte. Conditional arms that need a composite type go to the cold
queue.

### Implicit conversions

A conversion belongs to an edge between an operand and the type its operator needs. Keep every integer value in 64
bits, extended as its own type extends it. Then the value's 64 bits already are its value in any type that can hold
it, and for a source key `s` and a destination key `d`, each (log2 of the size in bytes, unsigned):

> No code is needed if the destination is 64-bit, or `s == d`, or the conversion widens and is not from a signed to
> an unsigned type. Otherwise the value is re-extended as the destination extends it: one `movsx` or `movzx` chosen
> by `d` alone.

The rule is about a pair of types, not a value: it says whether the re-extension can be left out for every value of
the source type. `int` to `unsigned short` needs it although the value 1 already has the destination's form. The
check compares two things with the compiler's own `(D)(S)v`, over the 64 ordered pairs of 8-, 16-, 32- and 64-bit
signed and unsigned types and 100,000 values a pair:

- **Pair-level eligibility.** The rule says no code exactly when no tested value's held bits change: 0 mismatches,
  with 31 of the 64 pairs needing no code.
- **Result bits.** After the pair's action (nothing, or the re-extension) the held bits are those of the converted
  value, for every tested value: 0 mismatches.

A simpler rule, "any widening is free", fails the first comparison: `signed char` to `unsigned short` widens and
changes the held bits of every negative value.

The other conversions are a byte from `vpermb(source_group << 3 | destination_group, CONVERT)` over eight groups:
integers of at most 64 bits other than `unsigned long`, `unsigned long` (its conversions to and from floating types
are their own sequences), 128-bit integers, `float`, `double`, `long double`, `_Bool` as a destination (a test
against zero from any source) and pointers. `vpcompressb` drops the edges that need no code, and the kept bytes'
positions in the output are a prefix sum of the kept mask.

### Lvalue conversion and decay

An lvalue becomes its value except under the operators C17 6.3.2.1p2 lists (`sizeof`, unary `&`, `++`, `--`, the
left operand of `.` and of an assignment). An array or function designator becomes a pointer except under `sizeof`
and unary `&`, and an array also where it is a string literal that initializes an array. The exemption is a
function of the parent's kind and the operand's slot: `vpermb(kind[parent], EXEMPT)` gives the exempt slots, and the
mask of nodes to convert is the class or lvalue test and-not the exemption. A decayed node's `ty` is the type's
`pointer_to` column.

### Constant evaluation

Values are evaluated eight to a register, one round per level of the tree from the leaves. In a round the nodes of
one level are independent. Each operator family runs on the lanes compressed to it: addition, subtraction and
multiplication (`vpaddq`, `vpsubq`, `vpmullq`), bitwise operators, shifts by `vpsllvq`, `vpsrlvq` or `vpsravq`, and
comparisons by `vpcmpq` or `vpcmpuq` under the unsigned bit. Every result is then put back in its type's form by a
left shift of 64 minus the type's width and a right shift, arithmetic or logical by the unsigned bit, with both
counts from a table on the class. Division and remainder lanes are compressed out to scalar code: there is no vector
integer division, and they need the zero and overflow checks.

The operands `&&`, `||` and `?:` do not evaluate may hold a division by zero. Every lane is evaluated, a failing
lane sets poison, and the selecting operator drops the poison of the operand it does not select. The integer
constant expression flag is the `and` of the operands' flags under a table on the operator, and the null pointer
constant flag is that flag and a zero value.

### Lowering

At `-O0` a node's code is a function of its operator group, the representation of its result (32- or 64-bit
integer, `float`, `double`, x87, 128-bit, or an aggregate in memory, a `vpermb` of the class) and where its operands
are. The template is one `vpermi2b` on (group, representation). An operand's place is the depth of the expression
stack, the prefix sum over postfix order of +1 for a leaf and -1 for a binary operator. Conversion bytes are
interleaved by a prefix sum of each node's count, and code offsets are a prefix sum of encoded lengths; branches for
`&&`, `||` and `?:` take their targets from those offsets. With 32-bit displacements a length does not depend on an
offset. With short forms, lengths and offsets are a fixpoint that only grows, a few rounds and not an order. The
templates feed the existing micro-op records (`WfMopOp`) and `wf_encode_flush`.

## The ordered residue

A computation over a sequence is a **scan** when item `i`'s state is `f_i` applied to item `i - 1`'s and the maps
compose into summaries of bounded size: all states then follow in a logarithmic number of rounds, in practice a few
vector passes. A computation is **ordered** here when the circuit value problem reduces to it. That problem (given
a circuit of NOR gates in topological order and its inputs, find the output) is complete for polynomial time under
logarithmic-space reductions, so unless every polynomial-time problem has a shallow parallel algorithm (NC = P), an
ordered computation has dependence chains as long as the input chooses, however it is rearranged.

Each reduction below writes a gate as a constant number of tokens and ends in a probe that is valid C exactly when
the output is true, so deciding whether to emit an object or a diagnostic is already hard. The three gadgets were
checked on a circuit with fan-out, a wire read after it was cleared and a gate cleared by both inputs: 72 probes
under each of clang 23.1.8 and gcc 13.3.0 with `-std=c17 -pedantic-errors`, 0 mismatches.

### 1. Macro state across directives

A wire is a macro that is defined (true) or not. A gate `g = NOR(a, b)` is:

```c
#if !defined(a) && !defined(b)
#define g
#endif
```

By induction over the gates in order, `g` is defined after its lines exactly when neither input is. So whether a
later `#if` group is compiled depends on a chain of earlier directives as deep as the circuit.

- **Ordered unit:** a directive that reads or writes macro state (`#if` and its relatives, `#define`, `#undef`,
  `#include`).
- **Stays vector:** the text between two such directives is expanded against one fixed table; a skipped group is
  scanned as bytes; the lexer and the expansion's copies do not depend on the order.

### 2. Whether a name is a type

A wire is an ordinary identifier that is a typedef name (true) or a function (false):

```c
typedef _Bool t;      /* a true input */
_Bool f(_Bool);       /* a false input */

void circuit(void)
{
    typedef _Bool g;  /* every gate starts as a type, in the enclosing block */
    {
        a((g)(a));    /* g = NOR(a, b) */
        b((g)(b));
    }
}
```

Here `a` and `b` are inputs or earlier gates. The statement `a((g)(a));` has two readings, and both are valid:

- **`a` is a typedef name.** It is a declaration: the specifier `a` and the parenthesized declarator `(g)(a)`, a
  function `g` taking `_Bool` and returning `_Bool`. It hides the outer `g` to the end of the block (6.2.1p4). A
  second such declaration from the other input is a compatible redeclaration.
- **`a` is a function.** It is a call of `a`. If `g` is still a type, the argument is a cast of `a`'s address to
  `_Bool`. If `g` is a function, the argument is a call of `g` with `a`'s address, which converts to the `_Bool`
  parameter as if by assignment (6.5.16.1p1).

So every wire is at every point a typedef name for `_Bool` or a function `_Bool(_Bool)`, and `g` is a type after
its two statements exactly when neither input is. Whether a later token is a type name, and with it the parse,
depends on a chain as deep as the circuit.

The ordered part is narrower than typedef visibility:

> **Lemma.** Let a block item, or the first clause of a `for`, begin with an identifier `A`, let its reading as a
> declaration declare `B`, and let its reading as an expression read `B`'s token as a primary expression. In a valid
> program `B` is not a typedef name from there to the end of the innermost scope that holds it, unless a later
> declaration says otherwise, whichever reading holds.
>
> **Proof.** The declaration declares `B` as an object or function in that scope, to its end. The expression needs
> the visible `B` to be an object, a function or an enumeration constant (6.5.1p2), and that declaration's scope is
> this one or one that encloses it. ∎

`A * B;` and `A (B);` are of that form, and `A B;` has no reading as an expression. Each is an event "`B` is not a
type from here to the end of this scope" that does not depend on what `A` is. A wrong reading is found afterwards as
a mask (a declaration whose `A` is not a type, an expression whose `B` is one). At file scope there are no expression
statements, so a leading identifier is a type.

Typedef visibility over such events and the `typedef` declarations is, for a use, the latest event for its name
whose scope is still open at the use. That needs the scopes themselves, and **brace depth is not a scope map**:

```c
typedef int T;

void f(void)
{
    for (int T = 0; T < 1; ++T)
        ;
    T x;
}
```

`T` is an object inside the loop and a type again after it, with no brace between. A selection or iteration
statement is a block, and so is each of its substatements, braced or not (6.8.4p3, 6.8.5p5); a prototype's
parameters have a scope of their own, and a function definition's share its body's (6.2.1p4). So:

- **Scope events.** An entry and an exit for each compound statement, each selection and iteration statement and
  each of their substatements, each prototype and each function definition. The events nest, and an entry carries
  the identity of the scope it opens. Where an unbraced statement ends comes from the statement parse, which this
  document does not derive.
- **Resolution by scope identity.** A declaring event holds from its position to the exit of the scope it was made
  in. For each name, the events and the uses are sorted by position; an event opens an interval that its scope's
  exit closes; the intervals of one name nest because scopes do; and a use takes the innermost interval that holds
  it, a nearest smaller value over interval depth within the name. An event of a scope that has closed is thereby
  skipped, which a "last event before the use" scan would not do.

The loop above and eight more scopes that no brace delimits are oracles in the record's `oracles.py`.

- **Ordered unit:** a statement that begins with an identifier and whose expression reading has the declared name
  inside a type name, as the gadget's cast does. The schedule is the scan with those statements as "no event", then
  a check of each, then a rescan from the first that the check flips.
- **Stays vector:** every other declaration and every use.

### 3. A declaration's type through a constant

A wire is an array of two `char` (true) or of one (false). A gate is:

```c
char g[1 + (sizeof a == 1 && sizeof b == 1)];
```

`sizeof g` is 2 exactly when neither input's is. The same dependence runs through enumeration constants, array
bounds, bit-field widths, `_Alignas`, `_Static_assert`, `_Generic` and `case` labels: a type needs a constant that
needs a type.

- **Ordered unit:** a level of the graph in which a declaration points at the declarations whose types its constants
  read. The declarations of one level are independent.
- **Stays vector:** sizes, alignments and offsets within a level, and the constants' evaluation.

### What the proofs do and do not bound

The three problems are hard, not slow: each is scheduled in as many rounds as its deepest chain, and the work of a
round is the vector kernels. The proofs say that depth cannot be bounded for all inputs. They say nothing about the
depth of real programs, which is a census ([below](#what-this-does-not-show)).

## What is not ordered

| Operation | Form |
| --- | --- |
| Scopes | nested entry and exit events of blocks, selection and iteration statements, prototypes and function definitions; the enclosing scope is a nearest smaller value over event depth |
| Looking up a name | per name, declarations and uses sorted by position; the innermost open declaration is a nearest smaller value |
| Interning types and strings | sort and deduplicate; ids by first occurrence |
| Structure layout | a scan whose summary is a table from the offset modulo the largest alignment to the bytes added |
| Labels, `goto` and `case` | sort and match |
| Stack depth, micro-op positions, code offsets | prefix sums |
| Promotion, conversions, constraints, result classes | lookups and masks on one node or one edge |
| A node's type from its operands' | a round per level; see below |
| A constant's value from its operands' | a round per level; see below |

Within one expression a node depends on its operands, and a chain of them is as long as the tree is high. That is a
depth, not an order in the sense above:

- **Classes.** With one operand fixed, an operator is a map on 64 classes, and two such maps compose in one
  instruction, `vpermb(f, g)`. A spine of operators therefore contracts in a logarithmic number of rounds. Type ids
  do not: a member access or a dereference is a table access keyed by the previous step's result, a chain of gathers
  no longer than the spine.
- **Values.** One expression's value is a term over a fixed finite algebra (64-bit words with a class), and evaluating
  such a term is the membership problem of a fixed bottom-up tree automaton, which Lohrey places in NC¹ ("On the
  parallel complexity of tree automata", RTA 2001). The constants of that result are of no practical use, and no
  bounded summary is known for C's mixture of wraparound, truncating division, shifts and narrowing, so the schedule
  is a round per level. What makes values hard is sharing, and sharing enters only through names, which is the third
  ordered dependence.

## What this does not show

- **That it is faster.** [Milestone M1](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/wavefront-m1-2026-12-12)
  built lowering as branch-free passes over records and measured their sum at 72.67 cycles a covered body token on
  `sqlite3.c`, against 49.2 for the fused loop. The
  [statement census](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/wavefront-5260-simt-census-2026-12-17)
  found the commonest statement skeletons to be 3 to 9 tokens long, so 64 lanes rarely fill within one statement, and
  batching across statements is the pass structure M1 refuted. The use these records leave open is the tables inside
  the fused loop: one lookup where `wf_expr_usual_arith` and the conversion code branch.
- **How deep real chains are.** Two censuses would decide whether any of this is worth building, and neither was
  run: the mispredicts at the conversion branches of the body loop with the entropy of the operand classes given the
  operator (a lookup removes only what the branch predictor does not already get), and the number of statements of
  the second ordered form in `sqlite3.c` and the RAD Debugger units, expected to be near zero.
- **The parts not covered:** where an unbraced statement ends (the statement parse that the scope events need),
  initializers with brace elision and designators, variable-length arrays, `_Atomic`, the composite type's slow path
  and GNU extensions.
