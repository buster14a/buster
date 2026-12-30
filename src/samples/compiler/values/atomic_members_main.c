// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
#include <stdio.h>

#include "atomic_members.h"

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
extern _Atomic(struct Late*) late;
struct Late* late_place(void);
int late_members(void);

// Each struct's bytes, a value for each place and number.
static void fill(void* p, unsigned long n, unsigned seed)
{
    for (unsigned long i = 0; i < n; i++)
    {
        ((unsigned char*)p)[i] = (unsigned char)((seed + i) * 41 >> 2);
    }
}

#define RUN(a, b, c)                                                                                                       \
    {                                                                                                                      \
        extern _Atomic(struct M##a##b##c*) at##a##b##c;                                                                    \
        extern struct M##a##b##c* _Atomic row##a##b##c[2];                                                                 \
        unsigned long first_##a##b##c(void), again_##a##b##c(struct M##a##b##c* _Atomic*, struct M##a##b##c*);             \
        static struct M##a##b##c list[4];                                                                                  \
        fill(list, sizeof(list), a##b##c);                                                                                 \
        list[2].m3 = a##b##c;                                                                                              \
        at##a##b##c = list + 1;                                                                                            \
        row##a##b##c[0] = list;                                                                                            \
        row##a##b##c[1] = list + 3;                                                                                        \
        const unsigned long first = first_##a##b##c();                                                                     \
        const unsigned long again = again_##a##b##c(row##a##b##c, list + 2);                                               \
        printf("%d %lu %lu %ld %ld\n", a##b##c, first, again, (long)(at##a##b##c - list), (long)(row##a##b##c[0] - list)); \
    }

int main(void)
{
    EACH(RUN)
    static struct Late object = { .x = 7, .hidden = 3 };
    late = &object;
    printf("late %d", late_place() == &object);
    printf(" %d\n", late_members());
    return 0;
}
