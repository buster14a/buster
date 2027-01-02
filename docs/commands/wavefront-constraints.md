# Wavefront: C's constraints on expressions and switches

What the C17 standard says a program must not do in an expression, a call or a switch, and which function refuses it
([#5564](https://github.com/buster14a/buster/issues/5564)). Part of [the wavefront guide](wavefront.md), which has the tools, the builds and the
gates. [The guide to checks](wavefront-checks.md) has the grammar's rules, the switches that turn checks off, and the fixtures: a new rule adds
its violations to `diag/errors.txt` and a pair to `diag/clauses.txt`.

## Operands

([#6498](https://github.com/buster14a/buster/issues/6498), [#6499](https://github.com/buster14a/buster/issues/6499))

Each operator asks one function what it takes before it applies. `-O0`'s emitter, the optimizing driver's builder (B1) and
the walk for what isn't evaluated (`compiler/lower_walk_types.c`) ask the same ones. So both drivers refuse the same programs with the same message,
`sizeof(-p)` is refused as `-p` is, and a new rule goes in there once:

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

## Conversions without a cast

([#6497](https://github.com/buster14a/buster/issues/6497), C17 6.5.16.1p1)

`wf_convert_invalid_cold` says whether a value goes to an object, a parameter or a function's result, and both drivers and the typer ask it
wherever one does. It takes the *words* of the two types, so it accepts what clang and gcc only warn about: lost qualifiers, and pointers to
integers that differ in their sign. Two pointers need compatible targets or a `void*`, and a pointer takes no integer but the constant 0.
An enum has its integer type's word, so an `int*` for an `enum E*` passes as well where `enum E` is an `unsigned`, which clang and gcc refuse.

- Most pairs are plainly valid. `wf_types_differ`, two instructions without a branch, finds the others where a store or a `return` is inlined, and
  `wf_convert_may_fail` everywhere else.
- The reader of a direct call compares nothing. It leaves the call's arguments, its function and their number in `WfEngine.call_log`, and
  `wf_calls_check_warm` compares the calls of about ten functions at once with the words of their parameters. A check in the reader or at each
  function's end cost three times as much, since its code had left the cache each time. `wf_calls_settle_cold` checks earlier where a pragma or the
  tokens change, or the log is full.
- The initializers of static objects ask it before a constant is stored (`wf_eval_global_scalar_cold`), and so do the shortcuts for numbers and
  strings in tables. The shortcuts for whole rows of integers never write to a pointer.
- An explicit cast has rules of its own (`wf_cast_invalid_cold`, `wf_struct_cast_invalid_cold`): no struct or union value, no void expression,
  and nothing between a floating value and a pointer. `&` of a bit-field is refused.

## Calls

([#6492](https://github.com/buster14a/buster/issues/6492), 6.5.2.2)

`wf_call_count_check_cold` counts the arguments of a call by name, and `wf_call_through_check_cold` those of any other callee, which has to be a
function or a pointer to one. A variadic function needs its named ones. A function without a prototype, `f()` or an old-style definition,
takes any count and type but void. What counts is the declaration that the calling body has seen: one that is read late doesn't know a
prototype from behind it ([second declarations](wavefront-language.md)).

Both drivers require a call for the value-returning `__atomic_*` keywords, `__builtin_inf`, `__builtin_inff`, `__builtin_huge_val`
and `__builtin_offsetof` ([#7185](https://github.com/buster14a/buster/issues/7185)). Even a call that takes no arguments needs
its parentheses. The shared `offsetof` reader checks this in constant expressions too. The [library builtins](wavefront-language.md#builtins)
keep their ordinary function addresses.

## Switches

([#6500](https://github.com/buster14a/buster/issues/6500), 6.8.4.2, 6.8.1p2)

An integer as the key, one `default`, and a switch around each `case` and `default`. `goto *` takes what converts to `void*`.

## Arrays without a size in initializers

([#6495](https://github.com/buster14a/buster/issues/6495), 6.7.2.1p18, 6.7.9p3)

A flexible array member takes a value only as the last member of a static object itself, which grows. The walk over an initializer
(`wf_init_next`) asks `wf_init_open_member_cold` at the list, string, value or designator that would be the first one in such a member. A
string may also use the room of a larger member of a union around it, as in gcc. `[0]` is full from the start, so its values are in excess.
B1 leaves a function with either to `-O0`. More values than there are elements get no message
([#6493](https://github.com/buster14a/buster/issues/6493)).

## Modifiable lvalues

([#6496](https://github.com/buster14a/buster/issues/6496), 6.5.16p2, 6.5.2.4p1, 6.5.3.1p1, 6.5.3.2p1; `compiler/lower_place.c`)

What `=`, `++` and `--` change is an object that is neither `const` nor an array nor a record with a `const` member, and `&` takes an object or
a function, but no `register` variable. The typer knows all of it (`wf_check_modifiable_cold`) and is too slow for each store.

- In `-O0` what the walk reads leaves marks in `WfEngine.place_mark`: each name's type code, a bit for a member whose type mentions a `const`
  (`wf_member_lookup_marked`), and all of them for what may look like an object and be none (`wf_place_mark_value`): the result of a call, a cast, a `,`, a
  `?:` or an assignment, and a value that lies in a slot, as those of `long double` do. Each operator and each statement (`wf_place_begin`) begins
  without marks, and an index leaves none, so they are of one operand.
- An assignment tests the marks and the value's flags when its operator is read, before the right side, `++` and `--` when they are applied. The test is the
  same for every binary operator and nearly never holds: one that asked for an assignment first was mispredicted 5,000 times in `sqlite3.c`. Of its
  18,000 stores 530 have a mark. `wf_place_check_store_warm` settles most by the last four tokens in front of the operator, a longer operand by the last 64:
  whether names, members and elements make it up. A `[` that is still open ends that look, as in `y[t[i = 1]]` (#7287). If one of their types mentions a
  `const`, `wf_place_follow_cold` follows them. That one
  can be another struct's member of the same name: `WfEngine.place_member` goes by names.
- What is left, `(a, b)->c = 1`, `*(T*)x = 1`, `f(x)->y = 1` or `y ? z : x = 1`, goes to `wf_place_check_cold`, which reads the tokens, and from there to
  the typer. B1 asks about every store that way.
- A `&` asks if the walk has a value (`place_value`), or if it has applied a cast or a sign right there (`place_value_end`). In a function with a
  `register` it also asks whether its operand is such a variable: the undo log's entry of the name says which token declared it
  (`wf_place_is_register_cold`).
- A new kind of value that can lie in a slot, or a new way to a `const`, needs its mark. The record's `slots.py` has 98 kinds of values, 21 kinds of stores and ten types.
- Slower were a call for each store (+2.1% of `sqlite3.c`'s time), a log that was read once per scope (+2.9%) and a scan of each body.
- `values/modifiable.c` has what is stored to, stepped and addressed where
  the tokens in front of the operator look like a value or a `const` object and are none: groups that go on
  (`++(++p)->x`, `&(&q)[0]`), casts and steps under a `*`, a `const` that belongs to something else on the way, `&` as the
  binary operator in front of a `register` variable, and what `_Generic` selects. `mo_short` has each kind of the short
  statements that `lower_walk_body.c` reads without the walk over an expression. What is refused is in `diag/errors.txt`.
- The [record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/wavefront-modifiable-lvalues-6496-2026-12-30) has the generators, which compare both drivers
  with clang: `storefuzz.py` (random stores), `slots.py`, `castp.py` (10,192 stores through casts) and `atomst.py` (atomic objects).
