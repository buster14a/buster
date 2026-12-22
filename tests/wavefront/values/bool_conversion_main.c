// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints every function of bool_conversion.c; the values suite builds this with clang.
#include <stdio.h>

unsigned bc_globals(void);
unsigned bc_bitfield_store(void);
unsigned bc_incdec(void);
unsigned bc_compound(void);
unsigned bc_pointer_store(void);
unsigned bc_initializers(void);

int main(void)
{
    printf("globals %u\n", bc_globals());
    printf("bitfield %u\n", bc_bitfield_store());
    printf("incdec %u\n", bc_incdec());
    printf("compound %u\n", bc_compound());
    printf("pointer %u\n", bc_pointer_store());
    printf("initializers %u\n", bc_initializers());
    return 0;
}
