// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints what the two units of the linkage fixture for always_inline functions compute (#6080).
#include <stdio.h>

int al_calls_a(int x);
int al_calls_b(int x);
int al_before(int x);
int al_after(int x);
int al_later(int x);
int al_address(int x);
int (*al_pointer_a(void))(int);
int (*al_pointer_b(int later))(int);

int main(void)
{
    for (int x = -2; x < 9; x += 3)
    {
        printf("%d: %d %d %d %d\n", x, al_calls_a(x), al_calls_b(x), al_before(x), al_after(x));
        printf("%d: %d %d %d\n", x, al_pointer_a()(x), al_pointer_b(0)(x), al_pointer_b(1)(x));
    }
    printf("%d %d\n", al_pointer_a() == al_address && al_pointer_b(0) == al_address, al_pointer_b(1) == al_later);
    return 0;
}
