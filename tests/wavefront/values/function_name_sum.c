// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// A function's name plus a count that is 0 at run time is the function's address (#6169). The optimizer once added in the
// type of the function's result, with addsd for a double, and in 32 bits for an int. A sum of 32 bits shows only if the
// program is loaded above 4 GB, so the values suite links this with -pie. How far another count steps is function_step.c's
// question, so the functions return 0 for one.
double fn_double(void)
{
    return 3;
}

int fn_int(int x)
{
    return x;
}

long fn_double_plus(long k)
{
    const long sum = (long)(fn_double + k);
    return k == 0 ? sum : 0;
}

long fn_int_plus(int k)
{
    const long sum = (long)(fn_int + k);
    return k == 0 ? sum : 0;
}
