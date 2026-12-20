// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints every function of gnu_asm.c; check.sh builds this with clang.
#include <stdio.h>

extern int ga_barrier(int);
extern int ga_barrier_two(int, int);
extern int ga_barrier_rw(int);
extern int ga_underscore_barrier(int);
extern int ga_use_rename(int);
extern int ga_macro_barrier(int);

int ga_real_impl(int v)
{
    return v + 17;
}

int main(void)
{
    printf("%d %d %d %d %d %d\n",
           ga_barrier(37),
           ga_barrier_two(11, 5),
           ga_barrier_rw(-4),
           ga_underscore_barrier(-9),
           ga_use_rename(25),
           ga_macro_barrier(13));
    return 0;
}
