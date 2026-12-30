// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
#include "pointer_params.h"
#include <stdio.h>

long pp_one(PpTestTable a)
{
    return (long)a;
}

long pp_sum(long a, PpTestTable b, PpRowTable c, PpTestTables d, PpBytes e, PpTests f)
{
    return a + (long)b * 3 + (long)c * 5 + (long)d * 7 + (long)e * 11 + (long)f * 13;
}

long pp_mixed(PpBytes a, int b, PpTestTable c, char d, long e, PpTestTable f, PpTestTable on_the_stack)
{
    return (long)a + b * 3 + (long)c * 5 + d * 7 + e * 11 + (long)f * 13 + (long)on_the_stack * 17;
}

int main(void)
{
    const int values[2] = {-7, -300};
    for (int which = 0; which < 6; which += 1)
    {
        printf("%ld %ld\n", pointer_params(which, -5, values), pointer_params(which, 9, values));
    }
    return 0;
}
