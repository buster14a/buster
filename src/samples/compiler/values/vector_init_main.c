// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
#include <stdio.h>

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
V4 vi_local(V4), vi_literal(const V4*), vi_sum(V4, V4), vi_call(V4), vi_unsigned(U4), vi_bits(F4), vi_dropped(V4), vi_lanes(V4), vi_elements(V4, V4, int);
S4 vi_small(S4);
void vi_large(const L4*, L4*);
void vi_large_overlap(const L4Near*, L4Near*);
struct Held vi_members(V4, U4, S4);
int vi_loop(V4, int);
extern int vi_makes, vi_others;
V4 vi_once(int), vi_excess(int), vi_excess_lane(int), vi_arm(int), vi_volatile(volatile V4*), vi_excess_member(int), vi_constant_first(V4, V4, int), vi_constant_lanes(V4, int), vi_literal_first(int);

static void print(const char* name, V4 v)
{
    printf("%s %d %d %d %d\n", name, v[0], v[1], v[2], v[3]);
}

// V, and how often its function called the two that count, which start again.
static void print_calls(const char* name, V4 v)
{
    print(name, v);
    printf("%d %d\n", vi_makes, vi_others);
    vi_makes = 0;
    vi_others = 0;
}

int main(void)
{
    const V4 x = { 1, -2, 3, 4 }, y = { 10, 20, 30, 40 };
    const S4 z = { 5, 6, 7, 8 };
    const L4 large[2] = { { 1 }, { 11, 12, 13, -14 } };
    L4 out;
    print("local", vi_local(x));
    print("literal", vi_literal(&x));
    print("sum", vi_sum(x, y));
    print("call", vi_call(x));
    print("unsigned", vi_unsigned((U4){ 1, 2, 3, ~0u }));
    print("bits", vi_bits((F4){ 1, 2, -3, 0.5f }));
    print("dropped", vi_dropped(x));
    print("lanes", vi_lanes(x));
    const S4 s = vi_small(z);
    vi_large(large, &out);
    long near[6] = { 21, 22, 23, 24, 25, 26 };
    vi_large_overlap((const L4Near*)near, (L4Near*)(near + 2));
    printf("overlap %ld %ld %ld %ld %ld %ld\n", near[0], near[1], near[2], near[3], near[4], near[5]);
    printf("small %d %d %d %d large %ld %ld %ld %ld\n", s[0], s[1], s[2], s[3], out[0], out[1], out[2], out[3]);
    for (int i = 0; i < 3; i++)
    {
        const struct Held h = vi_members((V4){ i, 7, 8, 9 }, (U4){ 1, 2, 3, 4 }, z);
        print("member", h.v);
        printf("%d %d %d %d %d %d\n", h.before, h.s[0][0], h.s[0][3], h.s[1][0], h.s[1][3], h.after);
    }
    for (int i = 0; i < 5; i++)
    {
        print("element", vi_elements(x, y, i));
    }
    printf("loop %d\n", vi_loop(x, 9));
    print_calls("once", vi_once(3));
    print_calls("excess", vi_excess(4));
    print_calls("excess lane", vi_excess_lane(5));
    print_calls("excess member", vi_excess_member(6));
    print_calls("arm", vi_arm(0));
    print_calls("arm", vi_arm(7));
    for (int i = 0; i < 4; i++)
    {
        print_calls("constant first", vi_constant_first(x, y, i));
    }
    print_calls("constant lanes", vi_constant_lanes(x, 3));
    print("literal first", vi_literal_first(3));
    volatile V4 watched = { 5, 6, 7, 8 };
    print_calls("volatile", vi_volatile(&watched));
    return 0;
}
