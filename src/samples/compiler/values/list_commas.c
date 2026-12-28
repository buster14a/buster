// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Commas that belong to an element or an argument and don't end it: those in parentheses, where an array literal without a size counted them
// (#6727), and those between a `?` and its `:`, which need no parentheses (C17 6.5.15, #6717). list_commas_main.c prints what each function
// returns and what it shows.

#define LC_COUNT(...) (int)(sizeof((int[]){ __VA_ARGS__ }) / sizeof(int))
struct LcPair { int a, b; };
struct LcNest { struct LcPair pair; int z; };
extern int lc_add(int a, int b);
extern int lc_sum(int n, ...);
extern int lc_show(const void* bytes, unsigned long size);

int lc_count(int x) { return LC_COUNT(lc_add(1, 2), x) * 1000 + LC_COUNT((1, 2), lc_add(x, lc_add(x, 3)), 4) * 100 + LC_COUNT(_Generic(0, int: 1, default: 2)) * 10 + LC_COUNT(x, x ? 1, 2 : 3); }
int lc_count_offset(void) { return LC_COUNT(__builtin_offsetof(struct LcPair, b), ({ int y = 1, z = 2; y + z; }), sizeof(struct { int a, b; }), 1, ); }
int lc_count_designated(int x) { return LC_COUNT([3] = lc_add(1, 2), x ? 1, 2 : 3, [1] = x) * 10 + LC_COUNT([0 ? 1, 2 : 5] = 1); }
int lc_literal(int x) { return lc_show((int[]){ lc_add(x, 2), x ? 1, 2 : 3, 4 }, sizeof((int[]){ lc_add(x, 2), x ? 1, 2 : 3, 4 })); }
int lc_types(int x) { return _Generic(&(int[]){ lc_add(1, 2), x }, int (*)[2]: 2, int (*)[3]: 3, default: 9) * 10 + (int)sizeof(__typeof__((char[]){ lc_add(1, 2), x, x ? 1, 2 : 3 })); }
int lc_array(int x) { int a[] = { x ? 1, 2 : 3, lc_add(1, x), x ? x ? 4, 5 : 6, 7 : 8 }; return lc_show(a, sizeof a); }
int lc_rows(int x) { int a[][2] = { x ? 1, 2 : 3, 4, { x ? 5, 6 : 7, 8 }, 9 }; return lc_show(a, sizeof a); }
int lc_pair(int x) { struct LcPair p = { x ? 1, 2 : 3, 4 }; return lc_show(&p, sizeof p); }
int lc_pairs(int x)
{
    struct LcPair p = { 7, 8 }, q = { 1, 2 };
    struct LcPair a[] = { x ? 1, p : q, 4, x ? 5, 6 : 7, x ? p : q, { x ? 9, 10 : 11, 12 } };
    return lc_show(a, sizeof a);
}
int lc_nested(int x)
{
    struct LcPair p = { 7, 8 }, q = { 1, 2 };
    struct LcNest a[] = { x ? 1, p : q, x ? 2, 3 : 4, .5 > x ? q : p, 6 };
    return lc_show(a, sizeof a);
}
int lc_arguments(int x) { return lc_sum(3, x ? 1, 2 : 3, 4, x ? lc_add(1, 2), 5 : 6) + lc_add(x ? 1, 2 : 3, x ? 7 : 8) + __builtin_popcount(x ? 1, 7 : 1); }
int lc_generic(int x) { return _Generic(x ? 1, 2.0 : 3, double: 5, default: 6) * 10 + _Generic(0, int: x ? 1, 2 : 3, default: 4); }
int lc_expect(int x) { return __builtin_expect(x ? 1, 2 : 3, 1) * 10 + __builtin_constant_p(x ? 1, 2 : 3); }
static __attribute__((always_inline)) inline int lc_inner(int a, int b) { return a * 10 + b; }
int lc_inlined(int x) { return lc_inner(x ? 1, 2 : 3, 4); }

const struct LcPair lc_p = { 7, 8 }, lc_q = { 1, 2 };
struct LcPair lc_static[] = { 1 ? lc_p : lc_q, 4, 5, 0 ? 1, lc_p : lc_q, sizeof(int) == 4 ? lc_p : lc_q };
int lc_static_size = sizeof lc_static;
int lc_static_count[] = { LC_COUNT((int)(1, 2), 3), LC_COUNT(_Generic(0, int: 1, default: 2), 3, 4) };
