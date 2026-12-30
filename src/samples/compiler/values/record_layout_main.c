// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints what record_layout.c has: the layouts, the bytes of its objects and the values passed by value. The values
// suite builds this with clang, so every struct crosses from one compiler to the other.

#include <stdio.h>
#include <string.h>

#include "record_layout.h"

extern const unsigned long rl_layout[];
extern struct RlNest rl_nest;
extern struct RlAnon rl_anon;
extern struct RlDeep rl_deep;
extern struct RlPost rl_post;
extern union RlUnnamed rl_unnamed;
extern union RlUnionBit rl_union_bit;
extern union RlUnionPost rl_union_post[3];
extern struct RlQualified rl_qualified;
extern struct RlPack2 rl_pack2;
extern struct RlMember rl_member;
extern struct RlTagged rl_tagged;
extern struct RlDeclarator rl_declarator;

struct RlNest rl_make_nest(int x, char c);
long rl_take_nest(struct RlNest n, int k);
struct RlAnon rl_make_anon(int a);
long rl_take_anon(int k, struct RlAnon n);
union RlUnionBit rl_make_union_bit(int v);
int rl_take_union_bit(union RlUnionBit u, int k);
struct RlDeep rl_make_deep(long v);
long rl_take_deep(struct RlDeep d, int k);
void rl_bits(struct RlPost* post, struct RlPack2* pack, struct RlMember* member, union RlUnionPost* u, int v);
unsigned long rl_local(void);

static void rl_show(const char* name, const void* object, size_t size)
{
    const unsigned char* bytes = object;
    printf("%s %zu:", name, size);
    for (size_t i = 0u; i < size; i += 1u)
    {
        printf(" %02x", bytes[i]);
    }
    printf("\n");
}

int main(void)
{
    for (unsigned i = 0u; rl_layout[i] != 0u; i += 1u)
    {
        printf("%lu%c", rl_layout[i], rl_layout[i + 1u] != 0u ? ' ' : '\n');
    }
    rl_show("nest", &rl_nest, sizeof rl_nest);
    rl_show("anon", &rl_anon, sizeof rl_anon);
    rl_show("deep", &rl_deep, sizeof rl_deep);
    rl_show("post", &rl_post, sizeof rl_post);
    rl_show("unnamed", &rl_unnamed, sizeof rl_unnamed);
    rl_show("union_bit", &rl_union_bit, sizeof rl_union_bit);
    rl_show("union_post", &rl_union_post, sizeof rl_union_post);
    rl_show("qualified", &rl_qualified, sizeof rl_qualified);
    rl_show("pack2", &rl_pack2, sizeof rl_pack2);
    rl_show("member", &rl_member, sizeof rl_member);
    rl_show("tagged", &rl_tagged, sizeof rl_tagged);
    rl_show("declarator", &rl_declarator, sizeof rl_declarator);

    const struct RlNest nest = rl_make_nest(7, 'c');
    const struct RlAnon anon = rl_make_anon(7);
    const union RlUnionBit bit = rl_make_union_bit(-1);
    const struct RlDeep deep = rl_make_deep(99);
    rl_show("made nest", &nest, sizeof nest);
    rl_show("made anon", &anon, sizeof anon);
    rl_show("made deep", &deep, sizeof deep);
    printf("%ld %ld %d %d %ld\n", rl_take_nest(nest, 3), rl_take_anon(4, anon), bit.m, rl_take_union_bit(bit, 5), rl_take_deep(deep, 5));

    for (int v = 0; v >= -1; v -= 1)
    {
        struct RlPost post;
        struct RlPack2 pack;
        struct RlMember member;
        union RlUnionPost u;
        memset(&post, ~v, sizeof post);
        memset(&pack, ~v, sizeof pack);
        memset(&member, ~v, sizeof member);
        memset(&u, ~v, sizeof u);
        rl_bits(&post, &pack, &member, &u, v);
        rl_show("post", &post, sizeof post);
        rl_show("pack2", &pack, sizeof pack);
        rl_show("member", &member, sizeof member);
        rl_show("union_post", &u, sizeof u);
    }
    printf("%lu\n", rl_local());
    return 0;
}
