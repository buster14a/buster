// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Driver for deferred_asm_desc.c.

#include <stdio.h>

int deferred_asm_desc_run(int seed);

int main(void)
{
    printf("%d %d %d\n", deferred_asm_desc_run(0), deferred_asm_desc_run(3), deferred_asm_desc_run(-5));
    return 0;
}
