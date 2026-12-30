// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// A volatile or _Atomic object is read where nobody uses its value (#6230): as a statement, in a `for`, on the left of a comma and cast to void
// (C17 5.1.2.3p2, 6.3.2.1p2). An assignment, a call and the operand of `&` or sizeof read nothing. volatile_unused_main.c has the objects on
// pages that it closes and prints which ones each function reads and writes, in order.
#include "volatile_unused.h"

// 56 tokens. The quick look at an unused value (wf_leaves_no_read) takes at most 64, so the cutoff rows have 63 to 67.
#define VU_8 +1 + 1 + 1 + 1
#define VU_56 VU_8 VU_8 VU_8 VU_8 VU_8 VU_8 VU_8

#define VU_FORMS(X)                                                                                                  \
    /* An object as a whole statement. */                                                                            \
    X(object, v;)                                                                                                    \
    X(parentheses, ((v));)                                                                                           \
    X(pointer, *p;)                                                                                                  \
    X(element, p[1];)                                                                                                \
    X(element_index_first, 1[p];)                                                                                    \
    X(element_sum, *(p + i);)                                                                                        \
    X(address_and_back, *&v;)                                                                                        \
    X(member, s.m;)                                                                                                  \
    X(member_arrow, ps->m;)                                                                                          \
    X(member_bits, ps->bits;)                                                                                        \
    X(member_wide_bits, s.wide;)                                                                                     \
    X(member_array, ps->list[i];)                                                                                    \
    X(member_nested, ps->in.b;)                                                                                      \
    X(member_inline, ps->own.q;)                                                                                     \
    X(member_inline_array, ps->owns[i].q;)                                                                           \
    X(member_inline_behind, ps->behind.q;)                                                                           \
    X(member_deep, ps->a.b.deep;)                                                                                    \
    X(member_of_volatile, pvs->plain;)                                                                               \
    X(member_plain, ps->plain;)                                                                                      \
    X(union_member, u.i;)                                                                                            \
    X(array_name, ps->list;)                                                                                         \
    X(array_first, *ps->list;)                                                                                       \
    X(kinds_int, c; h; l; b; e;)                                                                                     \
    X(kinds_float, f; d; ld;)                                                                                        \
    X(kinds_wide, w128; vec; vec[1];)                                                                                \
    X(kinds_struct, in; one; odd; big; *pin;)                                                                        \
    X(kinds_complex, z; __real__ z; __imag__ z; (void)z; z, 1; z = 1;)                                               \
    X(kinds_pointer, vp; *vpp; fp;)                                                                                  \
    X(typedef_object, td; tds[1];)                                                                                   \
    X(atomic, at;)                                                                                                   \
    X(atomic_pointer, *pat, 1; (void)*pat;)                                                                          \
    X(pointer_atomic, atp;)                                                                                          \
    X(pointer_atomic_parts, atp, 1; (void)atp; (i, atp); atps->next; (void)(*atps).next; &atp; sizeof atp;)          \
    X(plain, plain; (void)plain; plain, 1; *pplain;)                                                                 \
    X(cast_pointer, *(volatile char*)at4;)                                                                           \
    X(cast_pointer_struct, ((volatile In*)at4)->b;)                                                                  \
    X(cast_pointer_away, *(int*)at4; (void)*(int*)at4;)                                                              \
    X(cast_pointer_void, *(volatile void*)at4; (void)*(volatile void*)at4;)                                          \
    X(call_pointer, *give(); give()->m; (*give()).plain; give()[0].list[1];)                                         \
    X(call_through, (*pgive)()->m, 1; (void)pgive()->m;)                                                             \
    X(call_result, give(); give_in(); (void)give_in(); give_in(), 1;)                                                \
    X(literal_member, (volatile In){ 1, 2 }.a; (volatile int[]){ 1, 2 }[1], 1;)                                      \
    X(local_struct, struct L { int a; volatile int m; }* q = at4; q->m; (void)q->m;)                                 \
    X(local_typeof, __typeof__(v)* q = at4; *q; (void)*q;)                                                           \
    X(local_array, volatile int(*q)[2] = at4; (*q)[1]; **q; *q;)                                                     \
    X(local_object, volatile int q = 1; q; (void)q; q, i += q; return i;)                                            \
    X(step_pointer, volatile char* q = at4; *q++; *++q; return q - (volatile char*)at4;)                             \
    /* Where a statement stands. */                                                                                  \
    X(body_if, if (i) v; if (!i) d; else l;)                                                                         \
    X(body_loops, do v; while (0); while (i--) l; for (int k = 0; k < 2; k++) d;)                                    \
    X(body_switch, switch (i) { case 1: v; break; default: l; } switch (i) case 1: d;)                               \
    X(label, goto to; to: v;)                                                                                        \
    X(block, { v; { l; } } d;)                                                                                       \
    X(extension, __extension__ v; __extension__ (l); (void)__extension__ d;)                                         \
    /* The parts of a `for`. */                                                                                      \
    X(for_first, for (v; 0; l) { })                                                                                  \
    X(for_last, for (int k = 0; k < 2; k++, v) { })                                                                  \
    X(for_last_alone, for (int k = 0; k++ < 2; v) l;)                                                                \
    X(for_last_void, for (int k = 0; k++ < 2; (void)v) { })                                                          \
    X(for_test, for (; v, 0; ) { })                                                                                  \
    X(for_struct, for (in; i--; *pin) l;)                                                                            \
    X(for_extension, for (__extension__ v; 0;); for (__extension__ (l), d; 0;); if (i) for (__extension__ in; 0;);)  \
    /* The left operand of a comma. */                                                                               \
    X(comma, v, 1;)                                                                                                  \
    X(comma_right, 1, v;)                                                                                            \
    X(comma_chain, v, l, d, v;)                                                                                      \
    X(comma_nested, (v, l), (d, 1); ((v, l), d);)                                                                    \
    X(comma_pointer, *p, 1; ps->m, 1; ps->bits, 1; ps->owns[1].q, 1;)                                                \
    X(comma_wide, in, 1; ld, 1; w128, 1; vec, 1; big, 1;)                                                            \
    X(comma_assignment, v = 1, l; plain = 2, v; plain = v, l; in = in2, d;)                                          \
    X(comma_struct_assignment, pin2 = in2, 1; *pin = in2, 1; *pin = i ? in2 : pin2, 1;)                              \
    X(comma_call, one_more(1), v, 1; v, one_more(1);)                                                                \
    X(comma_if, if (i) v, 1; if (i) *p, 1; if (!i) l; else d, 1;)                                                    \
    X(comma_loops, do v, 1; while (0); while (i--) *p, 1; for (i = 1; i--; ) l, 1;)                                  \
    X(comma_blocks, { } v, 1; { } *p, 1; if (i) { } l, 1; if (!i) { } else { } (d), 1;)                              \
    X(comma_switch, switch (i) { case 0: c, 1; case 0 ? 2 : 1: *p, 1; } switch (i) default: v, 1;)                   \
    X(comma_label, goto to; to: *p, 1; on: v, 1; if (0) goto on;)                                                    \
    X(comma_literal, (In){ 1, 2 }.a, v, 1; (volatile int){ 1 }, l, 1;)                                               \
    X(comma_conditional, i ? v, 1 : 2; plain = !i ? 1 : (l, 2); i ? 1 : 2, d;)                                       \
    X(comma_condition, if (v, i) l; while (d, 0) { } switch (c, 1) { } (h, i) && (e, 1);)                            \
    X(comma_subscript, p[(v, 1)]; p[l, 1]; pplain[(d, 1)] = 1;)                                                      \
    X(comma_argument, one_more((v, 1)); one_more(((void)l, 1)) + one_more((d, 2));)                                  \
    X(comma_initializer, int q = (v, 1), r[2] = { (l, 1), 2 }; In t = { 1, (d, 2) }; return q + r[0] + t.b;)         \
    X(comma_return, return v, 5;)                                                                                    \
    X(comma_value, return (v, 1) + (l, 2) * (d, 3);)                                                                 \
    X(comma_deep, return i + (i * (i + (i * (i + (i * (i + (i * (i + ((v, in, ld, ps->bits, big, w128), 7)))))))));) \
    X(comma_member, (1, ps)->m; (v, ps)->m; *(l, p); (d, p)[1];)                                                     \
    X(behind_pragma, _Pragma("pack()") v, 1; _Pragma("pack()") l, (d, 1); i = 1; _Pragma("pack()") c, h, 1;)         \
    /* A cast to void. */                                                                                            \
    X(cast, (void)v;)                                                                                                \
    X(cast_forms, (Nothing)v; (const void)l; (void)(d); ((void)c); (void)(void)h;)                                   \
    X(cast_operands, (void)*p; (void)p[1]; (void)ps->m; (void)s.bits; (void)*&v; (void)ps->own.q;)                   \
    X(cast_wide, (void)in; (void)ld; (void)w128; (void)vec; (void)big;)                                              \
    X(cast_plain_members, (void)ps->plain; (void)pvs->plain; (void)pplain[1];)                                       \
    X(cast_of_cast, (void)(int)v; (void)(char)l; (void)(void*)vp; (int)v; (unsigned)(int)v;)                         \
    X(cast_of_comma, (void)(v, l); (void)((void)v, d); (void)v, (void)l;)                                            \
    X(cast_arms, i ? (void)v : (void)l; !i ? (void)v : (void)0;)                                                     \
    X(cast_of_operator, (void)-v; (void)!l; (void)(v + 1); (void)(v == 1);)                                          \
    X(cast_of_assignment, (void)(v = 1); (void)(l += 1); (void)v++; (void)(*pin = in2); (void)(ld = 1);)             \
    /* A value that only a part of an expression is left of. */                                                      \
    X(conditional, i ? v : l; !i ? v : l; i ? v : 1; v ?: 1;)                                                        \
    X(conditional_struct, i ? in : *pin; !i ? in2 : in; (void)(i ? in : in2); (i ? in : in2).b;)                     \
    X(conditional_wide, i ? ld : 1.0L; ld ?: 1.0L; !i ? 1.0L : ld;)                                                  \
    X(conditional_pointer, *(i ? p : pplain); *(i ? pplain : p), 1; (i ? ps : ps)->m;)                               \
    X(conditional_middle, i ? v, pin2 = in2 : in2; ((i ? l, *pin = in2 : in)).b; ((i ? pin2 = in2 : in)).a, d;)      \
    X(conditional_last, i ? c, in : pin2; (!i ? pin2 = in2 : (h, in)); ((!i ? 1, pin2 : in)).b;)                     \
    X(behind_comma, (pin2 = in2, in); 1, (*pin = in2); (in, pin2 = in2); ((*pin = in2), (d));)                       \
    X(behind_commas, ((v, (ld = 1))); (1, ((l, (pin2 = in2)))); ((1, (pin2 = in2)), in);)                            \
    X(selected_arm, 1 ? v : l; 0 ? (void)v : (void)d; 1 ? (void)c : (void)h; plain ? (void)0 : (void)v;)             \
    /* What an assignment or a call left isn't read, but what stands beside one is. */                               \
    X(cutoff_assignment, plain = plain VU_56 + 1, in; plain = -plain VU_56 + 1, in; plain = - -plain VU_56 + 1, in;) \
    X(cutoff_behind, plain = - - -plain VU_56 + 1, in; plain = - - - -plain VU_56 + 1, in; (1, one);)                \
    X(cutoff_call, one_more(plain VU_56), in; one_more(plain VU_56 + 1), in; one_more(plain VU_56 + 1 + 1), in;)     \
    X(cutoff_destination, *pin = (i VU_56, in2); pvs->in = (i VU_56, in2); *pin = (- -i VU_56, in2);)                \
    X(beside_brackets, s.owns[plain = 1]; s.owns[1, plain = 1]; (1, s.owns[(1, plain = 0)]); pvs[plain = 0].in;)     \
    X(beside_conditional, !i ? pin2 = in2 : in; !i ? 1, pin2 = in2 : pvs->in; !i ? d, give_in() : in;)               \
    X(beside_operands, pin2 = !i ? pin2 : in2, in; !i ? in2 : (one, pvs->in); i ? in : (in2); !i ? 1 : (one, 2);)    \
    X(beside_block, ({ plain, pin2 = in2; in; }); ({ one; pin2 = in2; }); (1, ({ int x, y = 1; in; }));)             \
    X(beside_destination, (*pin = in2); pvs->in = in2, in; ((1, (*pin = give_in()))); pvs->in = in2;)                \
    X(logical, i && v; i || v; v && 1; v || l; !v;)                                                                  \
    X(arithmetic, v + 1; v * 0; v & 0; v - v; +v; -d; ~l; 0 * v;)                                                    \
    X(generic, _Generic(i, int: v, default: l); (void)_Generic(1.0, int: v, default: l); _Generic(i, int: *p), 1;)   \
    X(expect, __builtin_expect(v, 1); (void)__builtin_expect(*p, 0); __builtin_expect(l, 1), 1;)                     \
    X(prefetch, __builtin_prefetch(vp);)                                                                             \
    X(parts_of_real, __real__ v; __imag__ v; __imag__ ld;)                                                           \
    /* The typer gives up on so many operators. The object is read then, and the compile goes on. */                 \
    X(typer_limit, *&*&*&*&*&v; (void)*&*&*&*&*&l; ({ (void)(1, (*&*&*&*&*&d, 2)); 1; });)                           \
    /* Statement expressions: the last statement is the value, the others are statements like any. */                \
    X(block_value, ({ v; });)                                                                                        \
    X(block_first, ({ v; 1; }); ({ l; d; });)                                                                        \
    X(block_void, (void)({ v; }); ({ (void)l; }); ({ d; }), 1;)                                                      \
    X(block_struct, ({ in; }); (void)({ *pin; }); ({ in; }).a; ({ In t = in2; t; });)                                \
    X(block_control, ({ if (i) v; }); ({ if (!i) v; else l; }); ({ do d; while (0); }); ({ { c; } });)               \
    X(block_scope, ({ volatile int* q = at4; *q; }); ({ int v = i; v; }); ({ S* v = ps; v->m; });)                   \
    X(block_nested, ({ ({ v; l; }); }); ({ ({ in; }); d; }); ({ i ? v : l; });)                                      \
    X(block_assignment, ({ v = 1; }); ({ *pin = in2; }); ({ l = 1; d; });)                                           \
    X(block_used, int q = ({ v; l; }); return q + ({ d; 3; });)                                                      \
    /* What isn't read. */                                                                                           \
    X(written, v = 1; v = l; in = in2; ld = 1; f = 1; w128 = 1; b = 1; ps->bits = 1; big = big2;)                    \
    X(address, &v; &*p; &ps->m; (void)&in; &p[1]; &in.a; ps->list + 1;)                                              \
    X(unevaluated, sizeof v; (void)sizeof(v, 1); sizeof *p; _Alignof(__typeof__(v)); (void)sizeof((S*)0)->m;)        \
    X(dead, if (0) v; i || (v, 1); 0 && v; !i && (l, 1); return 1; v;)

#define VU_FUNCTION(NAME, ...)         \
    static long vu_##NAME(int i)       \
    {                                  \
        __VA_ARGS__                    \
        return 0;                      \
    }
VU_FORMS(VU_FUNCTION)

// A volatile parameter and volatile objects of every storage class, whose reads only their use here shows.
static long vu_storage(int i)
{
    static volatile int kept = 2;
    register volatile int quick = 3;
    volatile In pair = { 4, 5 };
    volatile int sized[i + 1];
    sized[i] = 6;
    kept;
    quick;
    pair;
    sized[i];
    (void)kept, (void)quick, (void)pair, (void)sized[i];
    kept, quick, pair.b, sized[i];
    return kept + quick + pair.a + pair.b + sized[i];
}

#define VU_ROW(NAME, ...) { #NAME, vu_##NAME },
const VuForm vu_forms[] = { VU_FORMS(VU_ROW) { "storage", vu_storage } };
const unsigned vu_form_count = sizeof(vu_forms) / sizeof(vu_forms[0]);
