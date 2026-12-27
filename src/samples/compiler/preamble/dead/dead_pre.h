// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

#ifndef DEAD_PRE_H
#define DEAD_PRE_H
// Names that the units' dead code uses first, so that a symbol for one appears and is taken back (#6319).
struct dead_pair
{
    long a;
    int b;
};
typedef struct dead_pair dead_pair;
extern int dead_object;
extern dead_pair dead_pairs[4];
int dead_call(int);
long dead_other(const dead_pair*);
_Noreturn void dead_stop(int);
static inline int dead_small(int x)
{
    return dead_call(x) + 1;
}
#define DEAD_IF(c, x) do { if (c) { x; } } while (0)
#define DEAD_A 1
#define DEAD_B 2
#define DEAD_C 3
#define DEAD_D 4
#define DEAD_E 5
#define DEAD_F 6
#define DEAD_G 7
#define DEAD_H 8
#endif
