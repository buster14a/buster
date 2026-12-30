// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Layouts of structs and unions whose members are nested, anonymous or bit-fields, with packed, `aligned` and
// `#pragma pack` (#6117, #6118, #6119), or have attributes inside a list of declarators (#5573). record_layout_main.c,
// which clang builds, prints the sizes, alignments and offsets this unit has beside the bytes of its initialized
// objects, and passes and returns the types by value.

#include "record_layout.h"

struct RlNest rl_nest = { { 0x01020304 }, 0x55 };
struct RlAnon rl_anon = { 1, { 2 }, 3 };
struct RlDeep rl_deep = { 'a', { 'b', { .y = 0x1122334455667788L } }, 5, { { 6, 7 }, { 8, 9 } }, 'z' };
struct RlPost rl_post = { 3, -5, { 'q', 0x01020304 }, 0x7777, 9, { 4, 5 } };
union RlUnnamed rl_unnamed = { 'c' };
union RlUnionBit rl_union_bit = { -1 };
union RlUnionPost rl_union_post[3] = { { .b = 0x1ff }, { .b = 1 }, { .c = 'x' } };
struct RlQualified rl_qualified = { 'k', { 11 }, 12 };
struct RlPack2 rl_pack2 = { 5, 0x12345678, 0x0fedcba987654321L, 'e' };
struct RlMember rl_member = { 1, { 2 }, 3, 2, 51, 0x1abcdef1 };
struct RlTagged rl_tagged = { 'a', { 6 }, 'b' };
struct RlDeclarator rl_declarator = { 1, 0, 2, 3, 4, 0, 5, 6, 7, 8, 0, { 9, 10 }, { 11, 12, 13, 14 }, { 15 }, { 16 }, { 0 }, 17 };

#define RL_TYPE(T) sizeof(T), _Alignof(T)
#define RL_AT(T, m) __builtin_offsetof(T, m)

// Ends with 0, which no entry before it is.
const unsigned long rl_layout[] = {
    RL_TYPE(struct RlNest), RL_AT(struct RlNest, c),
    RL_TYPE(struct RlAnon), RL_AT(struct RlAnon, z), RL_AT(struct RlAnon, b),
    RL_TYPE(struct RlDeep), RL_AT(struct RlDeep, inner), RL_AT(struct RlDeep, x), RL_AT(struct RlDeep, y), RL_AT(struct RlDeep, s), RL_AT(struct RlDeep, arr[1].p), RL_AT(struct RlDeep, last),
    RL_TYPE(struct RlPost), RL_AT(struct RlPost, c), RL_AT(struct RlPost, d), RL_AT(struct RlPost, e), RL_AT(struct RlPost, f), RL_AT(struct RlPost, g), RL_AT(struct RlPost, h),
    RL_TYPE(union RlUnnamed), RL_TYPE(union RlUnionBit), RL_TYPE(union RlUnionPost),
    RL_TYPE(struct RlQualified), RL_AT(struct RlQualified, z), RL_AT(struct RlQualified, d),
    RL_TYPE(struct RlPack2), RL_AT(struct RlPack2, d), RL_TYPE(struct RlPackAligned), RL_AT(struct RlPackAligned, c), RL_TYPE(union RlPack8),
    RL_TYPE(struct RlMember), RL_AT(struct RlMember, m), RL_AT(struct RlMember, b),
    RL_TYPE(struct RlTagged), RL_AT(struct RlTagged, m), RL_AT(struct RlTagged, d),
    RL_TYPE(struct RlTypedef), RL_AT(struct RlTypedef, i),
    RL_TYPE(struct RlDeclarator), RL_AT(struct RlDeclarator, b), RL_AT(struct RlDeclarator, c), RL_AT(struct RlDeclarator, d), RL_AT(struct RlDeclarator, e), RL_AT(struct RlDeclarator, f), RL_AT(struct RlDeclarator, g), RL_AT(struct RlDeclarator, h),
    RL_AT(struct RlDeclarator, i), RL_AT(struct RlDeclarator, j), RL_AT(struct RlDeclarator, k), RL_AT(struct RlDeclarator, l), RL_AT(struct RlDeclarator, m), RL_AT(struct RlDeclarator, o), RL_AT(struct RlDeclarator, p), RL_AT(struct RlDeclarator, q), RL_AT(struct RlDeclarator, r),
    RL_TYPE(struct RlDeclaratorPacked), RL_AT(struct RlDeclaratorPacked, b), RL_AT(struct RlDeclaratorPacked, c), RL_AT(struct RlDeclaratorPacked, d), RL_AT(struct RlDeclaratorPacked, e),
    0u,
};

struct RlNest rl_make_nest(int x, char c)
{
    struct RlNest n;
    n.m.x = x;
    n.c = c;
    return n;
}

long rl_take_nest(struct RlNest n, int k)
{
    return n.m.x * 3L + n.c + k;
}

struct RlAnon rl_make_anon(int a)
{
    struct RlAnon n = { a, { a + 1 }, a + 2 };
    return n;
}

long rl_take_anon(int k, struct RlAnon n)
{
    return n.a * 100L + n.z * 10 + n.b + k;
}

union RlUnionBit rl_make_union_bit(int v)
{
    union RlUnionBit u = { v };
    return u;
}

int rl_take_union_bit(union RlUnionBit u, int k)
{
    return u.m * 10 + k;
}

struct RlDeep rl_make_deep(long v)
{
    struct RlDeep d = rl_deep;
    d.y = v;
    d.arr[1].p = 77;
    d.last = 'Z';
    return d;
}

long rl_take_deep(struct RlDeep d, int k)
{
    return d.y + d.arr[1].p + d.last + d.inner + k;
}

// Every bit-field takes all ones in a zero object, then zero in an object of ones.
void rl_bits(struct RlPost* post, struct RlPack2* pack, struct RlMember* member, union RlUnionPost* u, int v)
{
    post->a = (unsigned)v;
    post->b = v;
    pack->a = v;
    pack->b = v;
    pack->c = v;
    member->c = (char)v;
    member->d = v;
    member->e = v;
    u->b = v;
}

// The same rules for types of a block's own scope.
unsigned long rl_local(void)
{
    struct __attribute__((packed)) Local
    {
        char c;
        union
        {
            int i;
            long : 3;
        } u;
        struct __attribute__((packed, aligned(2)))
        {
            char a;
            int z;
        };
    };
    struct Local l = { 1, { 2 }, { 3, 4 } };
    return sizeof l * 1000000u + RL_AT(struct Local, u) * 100000u + RL_AT(struct Local, z) * 1000u + (unsigned long)(l.c + l.u.i + l.a + l.z);
}
