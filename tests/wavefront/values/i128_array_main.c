// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints every result of i128_array.c (#5575); the values suite builds this with clang.

#include <stdio.h>

unsigned ia_shape(void);
unsigned ia_roundtrip(void);
unsigned long long ia_signed_hi(int which);
unsigned long long ia_signed_lo(int which);
unsigned long long ia_unsigned_hi(int which);
unsigned long long ia_unsigned_lo(int which);

int main(void)
{
    printf("shape %u\n", ia_shape());
    printf("roundtrip %u\n", ia_roundtrip());
    for (int which = 0; which < 2; which += 1)
    {
        printf("signed %d %016llx %016llx\n", which, ia_signed_hi(which), ia_signed_lo(which));
        printf("unsigned %d %016llx %016llx\n", which, ia_unsigned_hi(which), ia_unsigned_lo(which));
    }
    return 0;
}
