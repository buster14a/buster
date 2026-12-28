// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

#ifndef ALIGNS_H
#define ALIGNS_H
// Objects with alignments that a unit can raise (#6063). Behind these headers, each unit has them as they are here.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define ALIGNED(n) __attribute__((aligned(n)))
extern int al_x;
extern int al_y ALIGNED(32);
extern int al_z ALIGNED(8) __attribute__((visibility("hidden")));
struct AlS
{
    char c;
    int m ALIGNED(16);
    struct
    {
        int in;
    };
};
extern struct AlS al_s;
static inline int al_header(void)
{
    return (int)(_Alignof(al_x) + _Alignof(al_y) + _Alignof(al_z) + _Alignof(al_s.m) + _Alignof(al_s.in));
}
_Static_assert(_Alignof(al_x) == 4 && _Alignof(al_y) == 32 && _Alignof(al_z) == 8, "aligns wrong");
#endif
