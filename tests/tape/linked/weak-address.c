// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4300: every truth use must test a weak function's runtime address.

extern long weak_function(void) __attribute__((weak));
extern long weak_object __attribute__((weak));

int check_weak_address(int defined)
{
    int errors = 0;
    long value = weak_function ? weak_function() : 7;
    errors += value != (defined ? 31 : 7);
    value = weak_function && weak_function() ? 1 : 7;
    errors += value != (defined ? 1 : 7);
    value = 7;
    if (weak_function)
    {
        value = 1;
    }
    errors += value != (defined ? 1 : 7);
    value = 7;
    while (weak_function)
    {
        value = 1;
        break;
    }
    errors += value != (defined ? 1 : 7);
    errors += (!weak_function ? 7 : 1) != (defined ? 1 : 7);
    errors += (!!weak_function ? 1 : 7) != (defined ? 1 : 7);
    errors += (&weak_function ? 1 : 7) != (defined ? 1 : 7);
    errors += (weak_function != 0 ? 1 : 7) != (defined ? 1 : 7);
    errors += ((long)weak_function == 0 ? 7 : 1) != (defined ? 1 : 7);
    long (*pointer)(void) = weak_function;
    errors += (pointer ? 1 : 7) != (defined ? 1 : 7);
    errors += (&weak_object ? 1 : 7) != (defined ? 1 : 7);
    errors += (weak_function || 0) != defined;
    errors += (weak_function && 1) != defined;
    return errors;
}
