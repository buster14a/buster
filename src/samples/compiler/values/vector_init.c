// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// A list whose first value is a vector gives a vector object all of it, as clang has it, and not one lane. gcc refuses these lists.
typedef int V4 __attribute__((vector_size(16)));
typedef unsigned U4 __attribute__((vector_size(16)));
typedef float F4 __attribute__((vector_size(16)));
typedef short S4 __attribute__((vector_size(8)));
typedef long L4 __attribute__((vector_size(32)));
typedef long L4Near __attribute__((vector_size(32), aligned(1)));
struct Held
{
    char before;
    V4 v;
    S4 s[2];
    int after;
};

V4 vi_local(V4 x)
{
    V4 r = { x };
    return r;
}
V4 vi_literal(const V4* x)
{
    return (V4){ *x };
}
V4 vi_sum(V4 x, V4 y)
{
    return (V4){ x * 2 + y };
}
V4 vi_call(V4 x)
{
    return (V4){ vi_local(x), };
}
S4 vi_small(S4 x)
{
    return (S4){ -x };
}
void vi_large(const L4* x, L4* out)
{
    *out = (L4){ x[1] };
}
void vi_large_overlap(const L4Near* x, L4Near* out)
{
    *out = (L4Near){ *x };
}
V4 vi_unsigned(U4 x)
{
    V4 r = { x };
    return r;
}
V4 vi_bits(F4 x)
{
    return (V4){ x };
}
V4 vi_dropped(V4 x)
{
    return (V4){ x, 7, 8 };
}
V4 vi_lanes(V4 x)
{
    return (V4){ x[3], x[2], x[1] };
}
struct Held vi_members(V4 x, U4 y, S4 z)
{
    struct Held list[3] = { { 1, x, { z, { z[0] } }, 2 }, { 3, { y }, { { z + z } }, 4 }, { .s[1] = { z }, .v = { x }, .after = 5 } };
    return list[x[0]];
}
V4 vi_elements(V4 x, V4 y, int i)
{
    V4 list[5] = { x, { y }, { 9 }, [3 ... 4] = { x + y } };
    return list[i];
}
// The vector is evaluated once, and the values behind it, which have no object, never: clang leaves them out.
int vi_makes, vi_others;
V4 vi_make(int a)
{
    vi_makes++;
    return (V4){ a, a + 1, a + 2, a + 3 };
}
int vi_other(void)
{
    return ++vi_others;
}
V4 vi_once(int a)
{
    V4 r = { vi_make(a) };
    return r;
}
V4 vi_excess(int a)
{
    return (V4){ vi_make(a), vi_other(), vi_other() };
}
V4 vi_excess_lane(int a)
{
    return (V4){ a, 2, 3, 4, vi_other() };
}
V4 vi_excess_member(int a)
{
    struct Held h = { 1, { vi_make(a), vi_other() }, { { a } }, vi_other() };
    return h.v * 10 + h.after + h.s[0][0];
}
V4 vi_arm(int a)
{
    return (V4){ a ? vi_make(a) : (vi_other(), vi_make(9)) };
}
// A value that begins with a constant can be a vector as well, and one that begins with a vector a lane.
V4 vi_constant_first(V4 x, V4 y, int a)
{
    V4 r = { 2 * x };
    V4 list[4] = { 3 - x, { 1 ? x : y }, { 'a' * y }, { 1.5 > 1 ? r : y } };
    struct Held h = { 1, { 10000000000 ? y : x }, { { 1 + a, 2 }, 2 * (S4){ 1, 2 } }, 3 };
    return (V4){ 1 && a ? vi_make(a) : x } + list[a & 3] * 10 + h.v + h.s[0][0] * 100 + h.s[1][1] * 1000;
}
// A compound literal at the start isn't all of the value where an operator, a member or a subscript comes behind it.
struct Lanes
{
    int at[2];
    V4 v;
};
V4 vi_literal_first(int a)
{
    V4 r = { (V4){ 4, 3, 2, a } + 1 };
    V4 list[4] = { (V4){ 1, a } * 2, ((V4){ 5, 6, 7, 8 }) - r, { ((V4){ 9 }) }, { (V4){ 3, a }[1], (V4){ 0, 0, 7 }[2] } };
    struct Held h = { 1, (V4){ a, 2, 3 } << 1, { { (S4){ 1, 2 } | 4 } }, 5 };
    struct Lanes lanes = { { (struct Lanes){ { a, 6 } }.at[1], 8 }, { (struct Lanes){ .v = { 1, 2, a } }.v } };
    return r + list[0] * 10 + list[1] * 100 + list[2] * 1000 + list[3] * 10000 + h.v * 100000 + h.s[0][1] + lanes.v * 1000000 + lanes.at[0];
}
V4 vi_constant_lanes(V4 x, int a)
{
    return (V4){ 7 * a, 1 ? a : 5, 0 ?: 6 } + (V4){ x[1], 2 } + (V4){ 1, 2, 3, 4 };
}
V4 vi_volatile(volatile V4* x)
{
    return (V4){ *x };
}
int vi_loop(V4 x, int n)
{
    int sum = 0;
    for (int i = 0; i < n; i++)
    {
        V4 step = { x + i };
        x = (V4){ step };
        sum += x[i & 3];
    }
    return sum;
}
