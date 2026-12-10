// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4732: fabs, fabsf and fabsl through <math.h> are builtins clang inlines at -O0, so the program needs no libm: the
// object refers to none of them. Arguments of each sign, zeros, a conversion by the prototype and nested calls.

#include <math.h>
#include <stdio.h>

int main(int count, char** arguments)
{
    (void)arguments;
    const double d = -2.5 * count;
    const float f = -1.25f * (float)count;
    const long double l = -3.75L * count;
    printf("%g %g %Lg %g %g %Lg %g %g\n", fabs(d), fabsf(f), fabsl(l), fabs(-0.0), fabsf(-0.0f), fabsl(d), fabs(d * 2 + fabs(d)), fabs(f) + fabsf(f));
    return 0;
}
