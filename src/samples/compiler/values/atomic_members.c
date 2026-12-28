// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Members behind _Atomic pointers (#5754) in a unit whose tables of structs and of members grow while it is read (#5349): 320 structs
// with 16 members each, all different by their places. first_* read a struct's members when it is new, and again_* do once
// all others are there, by every way to a member. wf_test_atomic_members checks that both tables grow for such a unit.
#include "atomic_members.h"

struct Late;
_Atomic(struct Late*) late;
struct Late* late_place(void)
{
    return late;
}

#define DEFINE_FIRST(a, b, c)                                                                              \
    _Atomic(struct M##a##b##c*) at##a##b##c;                                                               \
    struct M##a##b##c* _Atomic row##a##b##c[2];                                                            \
    unsigned long first_##a##b##c(void)                                                                    \
    {                                                                                                      \
        return at##a##b##c->m0 + at##a##b##c->m7 * 3ul + (*at##a##b##c).m15 * 5ul + row##a##b##c[1]->in.n; \
    }
EACH(DEFINE_FIRST)

struct Late
{
    char pad[5];
    int x;
    struct
    {
        short hidden;
    };
    unsigned bits : 5;
};
int late_members(void)
{
    late->bits = 9;
    late->hidden += 4;
    return late->x + late->hidden * 10 + late->bits * 1000 + (int)((char*)&late->x - late->pad) * 100000;
}

#define DEFINE_AGAIN(a, b, c)                                                            \
    unsigned long again_##a##b##c(struct M##a##b##c* _Atomic* p, struct M##a##b##c* new) \
    {                                                                                    \
        at##a##b##c = new;                                                               \
        at##a##b##c->m3 += 2;                                                            \
        ++*p;                                                                            \
        unsigned long sum = (*p)->m0;                                                    \
        sum += (*p)++->m15 * 3ul;                                                        \
        sum += p[0]->m9 * 5ul + at##a##b##c->m3 * 7ul;                                   \
        sum += (--at##a##b##c)->in.n * 11ul;                                             \
        return sum + (++at##a##b##c)->m12 * 13ul;                                        \
    }
EACH(DEFINE_AGAIN)
