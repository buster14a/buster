# Wavefront: C's constraints on expressions

What the C17 standard says a program must not do in an expression, and which function refuses it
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

## Conversions

`&` of a bit-field is refused, and a conversion to a scalar type from a struct or union value, from a void expression, or between a floating value
and a pointer (`wf_cast_invalid_cold` in `wf_emit_cast_cold`).

## Arrays without a size in initializers

([#6495](https://github.com/buster14a/buster/issues/6495), 6.7.2.1p18, 6.7.9p3)

A flexible array member takes a value only as the last member of a static object itself, which grows. The walk over an initializer
(`wf_init_next`) asks `wf_init_open_member_cold` at the list, string, value or designator that would be the first one in such a member. A
string may also use the room of a larger member of a union around it, as in gcc. `[0]` is full from the start, so its values are in excess.
B1 leaves a function with either to `-O0`. More values than there are elements get no message
([#6493](https://github.com/buster14a/buster/issues/6493)).
