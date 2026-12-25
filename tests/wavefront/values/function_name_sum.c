// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// A function's name plus a count that is 0 at run time is the function's address (#6169). The optimizer once added in the
// type of the function's result, with addsd for a double, and in 32 bits for an int. A sum of 32 bits shows only if the
// program is loaded above 4 GB, so the values suite links this with -pie. The step for other counts is function_step.c's.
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
    return (long)(fn_double + k);
}

long fn_int_plus(int k)
{
    return (long)(fn_int + k);
}
